#!/usr/bin/env python3
"""Read-only Expanded catalogue survey; Wikidata candidates, not runtime data."""
import argparse, csv, hashlib, json, re, sys, time, unicodedata, urllib.parse, urllib.request, urllib.error
from pathlib import Path
from roster_storage import Store, StorageFailure, PublicationConflict, recover_snapshot, query_status_record, selftest as storage_selftest
from http_retry import fetch, HostCooldown, DeadlineExceeded, BLOCKED, INFLIGHT, NEXT
from research_status import report, outcome, progress, show_progress, WorkTotal
from research_noop import known_lead, selftest as noop_selftest
from player_roles import position_evidence, merge_positions
from season_config import output_dir, cutoff, year_value

HERE = Path(__file__).resolve().parent
MAP = Path('docs/NATIONAL_ROSTER_SOURCE_MAP_2627.json')
OUT = HERE / 'results_2627'
CACHE = OUT / 'sources'
ENDPOINT = 'https://query.wikidata.org/sparql'
CUTOFF = '2026-07-01T00:00:00Z'
REFRESH_WIKI = False
YEAR = 2026
PREFIX = '''PREFIX wd: <http://www.wikidata.org/entity/>
PREFIX wdt: <http://www.wikidata.org/prop/direct/>
PREFIX p: <http://www.wikidata.org/prop/>
PREFIX ps: <http://www.wikidata.org/prop/statement/>
PREFIX psv: <http://www.wikidata.org/prop/statement/value/>
PREFIX schema: <http://schema.org/>
PREFIX pq: <http://www.wikidata.org/prop/qualifier/>
PREFIX wikibase: <http://wikiba.se/ontology#>
PREFIX bd: <http://www.bigdata.com/rdf#>
PREFIX xsd: <http://www.w3.org/2001/XMLSchema#>
'''
LABEL = 'SERVICE wikibase:label { bd:serviceParam wikibase:language "en,it,mul". }'

def write_json(path, data):
    tmp = path.with_suffix(path.suffix + '.tmp')
    tmp.write_text(json.dumps(data, ensure_ascii=False, indent=2), encoding='utf-8')
    tmp.replace(path)

def update_changed(mapping, **fields):
    changed = False
    for key, value in fields.items():
        if key not in mapping or mapping[key] != value:
            mapping[key] = value
            changed = True
    return changed

class Checkpoint:
    """Avoid encoding, reading or replacing the full matrix on no-op steps."""
    def __init__(self, path, data, expected):
        self.path, self.data, self.expected = path, data, expected
        self.dirty = False

    def update(self, mapping, **fields):
        if update_changed(mapping, **fields):
            self.dirty = True

    def ensure(self, mapping, key, default):
        if key not in mapping:
            self.dirty = True
            mapping[key] = default
        return mapping[key]

    def append(self, seq, value):
        self.dirty = True
        seq.append(value)

    def save(self):
        if not self.dirty:
            return False
        if self.path.read_bytes() != self.expected:
            raise RuntimeError("Concurrent matrix change")
        write_json(self.path, self.data)
        self.expected = self.path.read_bytes()
        self.dirty = False
        return True

class SQLiteCheckpoint(Checkpoint):
    def __init__(self, path, data, store, publish_every=1, publish_seconds=30, clock=time.monotonic):
        super().__init__(path, data, None)
        self.store=store
        self.failed=False
        self.publish_every=max(1,publish_every)
        self.publish_seconds=publish_seconds
        self.clock=clock
        self.last_publish=clock()
        self.unpublished=0

    def save(self, force=False):
        if self.failed:raise StorageFailure("Roster checkpoint failed; close and reopen before continuing")
        changed=False
        try:
            if self.dirty:
                # Every changed checkpoint remains durable in SQLite/WAL.
                changed=self.store.save(self.data)
                self.dirty=False
                self.unpublished+=int(changed)
            if self.unpublished and (force or self.unpublished>=self.publish_every or self.clock()-self.last_publish>=self.publish_seconds):
                published=self.store.publish(semantic_only=True)
                report("Roster country JSON","SAVED" if published else "NO NEW DATA",f"{self.unpublished} durable SQLite checkpoints; "+("new research published" if published else "run metadata kept local"))
                self.unpublished=0
                self.last_publish=self.clock()
        except BaseException as exc:
            self.failed=True
            if isinstance(exc, StorageFailure) or not isinstance(exc, Exception):raise
            raise StorageFailure("Roster checkpoint failed: "+str(exc)) from exc
        return changed


def chunks(items, size):
    for i in range(0, len(items), size):
        yield items[i:i+size]

def qid(url):
    item = url.rsplit('/', 1)[-1]
    if not re.fullmatch(r'Q[1-9][0-9]*', item):
        raise ValueError('Invalid Wikidata entity: ' + url)
    return item

def values(items):
    return ' '.join('wd:' + qid(x) for x in sorted(set(items)))

def norm(name):
    return ''.join(c for c in unicodedata.normalize('NFKD', name).casefold() if c.isalnum())

def placeholder(name):
    return not name or bool(re.match(r'^(TEST|RESERVE)(?:[ _-]*[0-9]+|$)',name,re.I))

QUERY_MEMO={}

def query(sparql):
    q = PREFIX + sparql
    key = hashlib.sha256(q.encode()).hexdigest()
    dest = CACHE / (key + '.json')
    data = QUERY_MEMO.get(str(dest))
    if data is None and dest.exists():
        cached = json.loads(dest.read_text(encoding='utf-8'))
        if not REFRESH_WIKI and (cached.get('results',{}).get('bindings') or time.time()-dest.stat().st_mtime<7*86400):
            data=cached
    if data is None:
        req = urllib.request.Request(ENDPOINT, data=urllib.parse.urlencode({'query':q,'format':'json'}).encode(), headers={'User-Agent':'SWOS-Expanded-Roster-Research/1.1 (https://github.com/Giuzy/SWOS-Expanded/issues/2)','Accept':'application/sparql-results+json','Content-Type':'application/x-www-form-urlencoded'})
        data = json.loads(fetch(req, timeout=15, attempts=2, interval=3, total=35))
        if 'results' not in data or 'bindings' not in data['results']:
            raise ValueError('Unexpected query result')
        from roster_storage import atomic
        atomic(dest, data)
        dest.with_suffix('.rq').write_text(q, encoding='utf-8')
    QUERY_MEMO[str(dest)]=data
    if not data["results"]["bindings"]:
        print(f"DIAG WD zero rows | query={key[:12]} cache={dest.name}",flush=True)
    return [{k:v['value'] for k,v in row.items()} for row in data['results']['bindings']]

def league_query(codes):
    quoted = ' '.join(json.dumps(c) for c in codes)
    return f'''SELECT DISTINCT ?fifa ?country ?countryLabel ?league ?leagueLabel ?class WHERE {{
      VALUES ?fifa {{ {quoted} }}
      {{ ?country wdt:P3441 ?fifa. }} UNION {{ ?entity wdt:P3441 ?fifa; wdt:P1532 ?country. }} UNION {{ ?entity wdt:P3441 ?fifa; wdt:P17 ?country. }}
      ?league wdt:P17 ?country; wdt:P3983 1; wdt:P2094 ?class.
      VALUES ?class {{ wd:Q31930761 wd:Q35554451 }}
      # Other P2094 facets may describe age/status, not a different sex.
      FILTER NOT EXISTS {{ ?league (wdt:P2094|wdt:P641) ?excludedClass. VALUES ?excludedClass {{ wd:Q606060 wd:Q44418853 wd:Q44418672 wd:Q44418451 wd:Q44418152 wd:Q44408003 wd:Q44417973 wd:Q44417630 wd:Q45053375 wd:Q44417376 }} }}
      FILTER NOT EXISTS {{ ?league wdt:P576 ?end. FILTER(?end < "{CUTOFF}"^^xsd:dateTime) }}
      {LABEL}
    }}'''

def clubs_query(leagues):
    return f'''SELECT DISTINCT ?league ?season ?seasonLabel ?start ?end ?year ?expected ?club ?clubLabel WHERE {{
      VALUES ?league {{ {values(leagues)} }}
      ?season wdt:P3450 ?league.
      OPTIONAL {{ ?season wdt:P580 ?start. }} OPTIONAL {{ ?season wdt:P582 ?end. }}
      OPTIONAL {{ ?season wdt:P585 ?year. }} OPTIONAL {{ ?season wdt:P1132 ?expected. }}
      FILTER((!BOUND(?start) && !BOUND(?year)) || (BOUND(?start) && ?start >= "{YEAR-1}-07-01T00:00:00Z"^^xsd:dateTime && ?start < "{YEAR+1}-01-01T00:00:00Z"^^xsd:dateTime) || (BOUND(?year) && YEAR(?year)={YEAR}))
      FILTER(!BOUND(?end) || ?end >= "{CUTOFF}"^^xsd:dateTime)
      FILTER NOT EXISTS {{ ?season (wdt:P2094|wdt:P641) ?excludedClass. VALUES ?excludedClass {{ wd:Q606060 wd:Q44418853 wd:Q44418672 wd:Q44418451 wd:Q44418152 wd:Q44408003 wd:Q44417973 wd:Q44417630 wd:Q45053375 wd:Q44417376 }} }}
      OPTIONAL {{ {{ ?season wdt:P1923 ?club. }} UNION {{ ?club wdt:P1344 ?season. }} }}
      {LABEL}
    }}'''

def players_query(clubs):
    return f'''SELECT DISTINCT ?club ?player ?playerLabel ?membership ?start ?end ?position ?positionLabel WHERE {{
      VALUES ?club {{ {values(clubs)} }}
      ?player wdt:P106 wd:Q937857; wdt:P21 wd:Q6581097; p:P54 ?membership.
      ?membership ps:P54 ?club; wikibase:rank ?rank.
      OPTIONAL {{ ?membership pq:P580 ?start. }}
      FILTER(?rank != wikibase:DeprecatedRank)
      OPTIONAL {{ ?player wdt:P413 ?position. }}
      OPTIONAL {{ ?membership pq:P582 ?end. }}
      FILTER(!BOUND(?start) || ?start <= "{CUTOFF}"^^xsd:dateTime)
      FILTER(!BOUND(?end) || ?end >= "{CUTOFF}"^^xsd:dateTime)
      FILTER NOT EXISTS {{ ?membership pq:P3831 ?role. FILTER(?role IN (wd:Q3246315,wd:Q18052877)) }}
      {LABEL}
    }}'''

def slot_counts(players):
    """Count actual records, not distinct normalized names or source observations."""
    return {'occupied_slots': len(players),
            'real_slots': sum(not placeholder(p.get('player_name')) for p in players),
            'test_slots': sum(placeholder(p.get('player_name')) for p in players),
            'exact_test_slots': sum(p.get('player_name') == 'TEST' for p in players)}


def existing_index(root):
    from native_roster_scope import active_rows
    index = {}
    scope = {'teams':{}, 'squad_extras':{}}
    for folder in ('teams','squad_extras'):
        for path in sorted((root/'data_json/worlds/2627'/folder).glob('*.json')):
            data = json.loads(path.read_text(encoding='utf-8-sig'))
            scope[folder][path.name] = {'teams':[]}
            for t in data.get('teams', []):
                team = t.get('team', {})
                name = team.get('team_name')
                if not name or team.get('country_number') in range(80,86):
                    continue
                key = (team.get('country_number'),team.get('team_ordinal'),t.get('uuid'))
                if key[2]:
                    scope[folder][path.name]['teams'].append({'uuid':key[2], 'team':{'country_number':key[0],'team_ordinal':key[1]}})
                matches = index.setdefault(norm(name), {})
                entry = matches.setdefault(key, {'name':name,'file':path.name,'uuid':t.get('uuid'),'country':key[0],'ordinal':key[1],'players':set()})
                ps=t.get('players',[])+t.get('extra_players',[])
                entry['players'].update(norm(x['player_name']) for x in ps if not placeholder(x.get('player_name')))
                for field,value in slot_counts(ps).items():
                    entry[field]=entry.get(field,0)+value
                entry['extra_count']=entry.get('extra_count',0)+len(t.get('extra_players',[]))
    manifest = root/'data_json/worlds/2627/competitions/team_files.json'
    aliases = active_rows(scope['teams'], scope['squad_extras'],
                          json.loads(manifest.read_text(encoding='utf-8-sig')) if manifest.is_file() else {})
    if aliases:
        index = {name:{k:v for k,v in matches.items() if '%d:%d' % (k[0], k[1]+1) not in aliases}
                 for name,matches in index.items()}
        index = {name:matches for name,matches in index.items() if matches}
    return index

def existing_queries(fifa,names):
    labels=" ".join("("+json.dumps(name,ensure_ascii=False)+" "+json.dumps(label,ensure_ascii=False)+"@en)" for name in sorted(set(names)) for label in sorted({name,name.title()}))
    return f"""PREFIX rdfs: <http://www.w3.org/2000/01/rdf-schema#>
    SELECT DISTINCT ?input ?club ?clubLabel WHERE {{
       VALUES (?input ?label) {{ {labels} }}
       {{ ?country wdt:P3441 {json.dumps(fifa)}. }} UNION {{ ?entity wdt:P3441 {json.dumps(fifa)}; (wdt:P1532|wdt:P17) ?country. }}
       ?club (rdfs:label|<http://www.w3.org/2004/02/skos/core#altLabel>) ?label; wdt:P17 ?country; wdt:P2094 ?class.
       VALUES ?class {{ wd:Q31930761 wd:Q35554451 }}
       FILTER NOT EXISTS {{ ?club (wdt:P2094|wdt:P641) ?excludedClass. VALUES ?excludedClass {{ wd:Q606060 wd:Q44418853 wd:Q44418672 wd:Q44418451 wd:Q44418152 wd:Q44408003 wd:Q44417973 wd:Q44417630 wd:Q45053375 wd:Q44417376 }} }}
       {LABEL}
    }}"""
def existing_query(fifa,name):
    return existing_queries(fifa,[name])

def identity_batches(gaps,known):
    groups={}
    for uid,e in sorted(gaps.items(),key=lambda x:(not bool(x[1].get("test_slots")),x[1].get("real_names",0),x[0])):
        if uid in known and e.get("association") and not e.get("identity_candidates"):
            groups.setdefault(e["association"],[]).append((uid,e))
    for code,entries in groups.items():
        for group in chunks(entries,12):
            yield code,group

def apply_identities(cp,entries,rows):
    for _,e in entries:
        ids=sorted({r["club"] for r in rows if r.get("input")==e["name"] and re.fullmatch(r"Q[1-9][0-9]*",str(r.get("club","")).rsplit("/",1)[-1])})
        if ids:cp.update(e,identity_candidates=ids)

def deferred_error(e):
    return isinstance(e,(HostCooldown,DeadlineExceeded,TimeoutError,urllib.error.URLError)) and (not isinstance(e,urllib.error.HTTPError) or e.code in (408,429,500,502,503,504))

def wiki_ready():
    host=urllib.parse.urlsplit(ENDPOINT).netloc
    worker=INFLIGHT.get(host)
    return time.monotonic()>=BLOCKED.get(host,0) and not (worker and worker.is_alive())

def merge_players(club,rows,known):
    # Preserve legacy evidence byte-for-byte; only prevent new duplicates.
    saved=list(club.get("players",[]))
    def key(p):
        membership=p.get("membership")
        try:player=qid(p["player"])
        except (ValueError,TypeError,AttributeError,KeyError):player=p.get("player")
        return (player,membership.rsplit("/",1)[-1] if membership else None,p.get("start"),p.get("end"))
    existing={key(p):p for p in saved}
    changed=False
    for raw in rows:
        p={k:v for k,v in raw.items() if k not in ("position","positionLabel")}
        pos=position_evidence(raw.get("positionLabel"),"Wikidata","CAREER_POSITION_NOT_EDITION",raw.get("player"),raw.get("position"))
        if pos:p["positionObservations"]=merge_positions(p.get("positionObservations"),pos)
        if p.get("playerLabel") and p.get("start") and p["start"]<=CUTOFF and (not p.get("end") or p["end"]>CUTOFF):
            k=key(p)
            if norm(p["playerLabel"]) not in known:
                if k not in existing:
                    saved.append(p);existing[k]=p
                else:
                    old=existing[k]
                    merged=merge_positions(old.get("positionObservations"),p.get("positionObservations"))
                    if merged!=old.get("positionObservations",[]):
                        replacement=dict(old,positionObservations=merged)
                        saved[saved.index(old)]=replacement;existing[k]=replacement;changed=True
    return update_changed(club, players=saved, status="P" if saved else "NO DATA") or changed
def extra_candidates_by_name(owner,native_names):
    """Compute import review groups; never create a second roster or write TEAM."""
    groups={}
    for field in ("players","alternative_players","transfermarkt_players","wikidata_undated_players","wiki_squad_players"):
        for row in owner.get(field,[]):
            label=row.get("playerLabel")
            if placeholder(label):continue
            k=norm(label)
            if not k or k in native_names:continue
            groups.setdefault(k,[]).append((field,row))
    # Cross-source matches remain evidence, not extra people. Distinct IDs
    # with identical names must be reviewed, not silently merged/imported.
    return groups

def roster_metrics(results,targets,known,year):
    """Source candidates only, no cross-source identity assertion."""
    from import_candidates import build
    active={t["fifa"] for t in targets}
    owners=[t for t in results["targets"] if t["fifa"] in active]
    previews=[build(t,year) for t in owners]
    clubs=[c for p in previews for c in p["clubs"]]
    gaps=[(uid,e) for uid,e in results["existing_club_gaps"].items() if uid in known]
    def roles(obj):
        if isinstance(obj,dict):
            return len(obj.get("positionObservations",[]))+sum(roles(v) for k,v in obj.items() if k not in ("positionObservations","profileObservations"))
        if isinstance(obj,list):return sum(roles(v) for v in obj)
        return 0
    return {"countries_without_club_candidates":len(active)-sum(bool(p["clubs"]) for p in previews),
            "countries":len(active),"club_source_candidates":len(clubs),
            "archive_club_name_candidates":sum(len(p["archiveClubNameCandidates"]) for p in previews),
            "clubs_without_nominal_players":sum(c["nominalCount"]==0 for c in clubs),
            "nominal_player_observations":sum(c["nominalCount"] for c in clubs),
            "wiki_current_player_observations":sum(len(p["wikiCurrentSquadObservations"]) for p in previews),
            "extra_clubs_to_review":len(gaps),
            "extra_name_groups":sum(len(extra_candidates_by_name(e,known[uid])) for uid,e in gaps),
            "extra_clubs_without_native_extra":sum(not e.get("extra_count",0) for _,e in gaps),
            "role_evidence_items":sum(roles(o) for o in owners)+sum(roles(e) for _,e in gaps),
            "recorded_errors":len(results.get("errors",[]))}

def metric_line(label,metrics):
    print(label+" | "+" | ".join(f"{key}={value}" for key,value in metrics.items()),flush=True)

def main(baseline=None):
    ap=argparse.ArgumentParser()
    ap.add_argument("--self-test",action="store_true")
    ap.add_argument("--repo-root",type=Path,default=HERE.parent)
    ap.add_argument("--year",type=year_value,default=2026,help="Starting calendar year; later years use separate all-country research output")
    ap.add_argument("--export-only",action="store_true")
    ap.add_argument("--recover-snapshot",action="store_true",help="Export existing SQLite data read-only to a new local recovery directory")
    ap.add_argument("--restart-from-json",action="store_true",help="Use separate resumable work DB seeded from published shards; preserve original SQLite and WAL")
    ap.add_argument("--refresh-wiki",action="store_true",help="Refresh cached Wikidata, Wikipedia and Transfermarkt responses")
    ap.add_argument("--skip-wikipedia",action="store_true")
    ap.add_argument("--prepare-import",action="store_true",help="Read published JSON only, generate country candidate lists; no downloads")
    ap.add_argument("--country",help="FIFA code for --prepare-import, --fm-only or --fm-report")
    fm_mode=ap.add_mutually_exclusive_group()
    fm_mode.add_argument("--fm-only","--efem-first",dest="fm_only",action="store_true",help="2627: EFEM first, FM only approved missing facts (legacy --fm-only alias)")
    fm_mode.add_argument("--fm-report","--efem-report",dest="fm_report",action="store_true",help="Report published EFEM country/field gaps without HTTP")
    fm_mode.add_argument("--skip-fm",action="store_true",help="Preserve the previous nominal research path")
    fm_mode.add_argument("--bookmark-gaps",action="store_true",help="2627: offline bookmark import and residual catalogue gap file for one country")
    ap.add_argument("--bookmark-archive",type=Path,action="append",default=[],help="Diagnostic override: explicit JSON/GZIP files; by default discover browser exports in the repository")
    ap.add_argument("--fm-refresh",action="store_true",help="Refresh successful FM page cache")
    ap.add_argument("--fm-max-pages",type=int,default=150,help="New HTTP pages per run; cached pages do not count")
    ap.add_argument("--fm-seeds",type=Path,help="Optional JSON: FIFA code to explicit FM27 nation page URLs")
    ap.add_argument("--skip-alternative",action="store_true")
    ap.add_argument("--alternative-only",action="store_true")
    ap.add_argument("--skip-transfermarkt",action="store_true")
    args=ap.parse_args()
    if args.bookmark_archive and not args.bookmark_gaps:ap.error("--bookmark-archive requires --bookmark-gaps")
    if args.bookmark_gaps:
        if args.year!=2026 or not args.country or args.self_test or args.prepare_import or args.export_only or args.recover_snapshot:
            ap.error("--bookmark-gaps requires one --country in 2627, without another mode")
        # The existing 2627 launcher uses this same active Store, not a second bookmark DB.
        args.restart_from_json=True
    if args.year==2026 and not (args.self_test or args.export_only or args.recover_snapshot or args.prepare_import or args.fm_report or args.bookmark_gaps):
        if args.skip_fm or args.alternative_only:ap.error("2627 source policy: EFEM first, FM only permitted field gaps")
        args.fm_only=True
    if args.fm_max_pages<1:ap.error("--fm-max-pages must be positive")
    if (args.fm_only or args.fm_report) and (args.prepare_import or args.export_only or args.recover_snapshot):ap.error("Choose one research mode")
    if (args.fm_only or args.fm_report) and args.year!=2026:ap.error("FM27 research belongs to 2627 only")
    global REFRESH_WIKI
    REFRESH_WIKI=args.refresh_wiki
    assert placeholder("TEST 1") and placeholder("RESERVE 2") and not placeholder("A B")
    assert slot_counts([{'player_name':'SAME NAME'},{'player_name':'SAME NAME'},
                        {'player_name':'TEST'},{'player_name':'RESERVE 2'}]) == {
        'occupied_slots':4,'real_slots':2,'test_slots':2,'exact_test_slots':1}
    assert "P2094 ?class" in league_query(["BHU"])
    c={};sample={"player":"Q1","playerLabel":"Real Name","start":"2026-01-01"}
    assert merge_players(c,[sample,sample],set()) and len(c["players"])==1
    assert not merge_players(c,[sample,sample],set())
    assert not merge_players(c,[dict(sample,player="https://www.wikidata.org/entity/Q1",playerLabel="Alias")],set())
    native={"joaosilva"}
    d={}
    merge_players(d,[dict(sample,player="Q2",playerLabel="João Silva")],native)
    assert not d["players"]
    grouped=extra_candidates_by_name({"players":[dict(sample,playerLabel="João Silva"),dict(sample,playerLabel="John Doe")],
                                      "transfermarkt_players":[{"playerLabel":"Joao Silva","transfermarktPlayerId":"99"}]},
                                     {"johndoe"})
    assert list(grouped)==["joaosilva"] and len(grouped["joaosilva"])==2
    assert not merge_players(c,[],set()) and c["status"]=="P"
    if args.self_test:
        from research_status import selftest as progress_selftest
        progress_selftest()
        from http_retry import selftest as http_selftest
        http_selftest()
        from tempfile import TemporaryDirectory
        with TemporaryDirectory() as folder:
            testpath=Path(folder)/"candidates.json"
            data={"players":[sample],"status":"P"}
            write_json(testpath,data)
            before=testpath.read_bytes()
            cp=Checkpoint(testpath,data,before)
            cp.update(data,status="P")
            assert not cp.save() and testpath.read_bytes()==before
            cp.update(data,status="NEW")
            assert cp.save() and json.loads(testpath.read_bytes())["status"]=="NEW"
            assert not cp.save()
            cp.update(data,status="NEXT")
            testpath.write_bytes(before)
            try:
                cp.save()
            except RuntimeError:
                assert testpath.read_bytes()==before
            else:
                raise AssertionError("Concurrent modification not detected")
        storage_selftest()
        noop_selftest()
        # Actual SQLite durability/reopen with JSON publication deferred.
        from roster_storage import atomic, load_snapshot
        with TemporaryDirectory() as folder:
            p=Path(folder)/"candidates.json";db=p.parent/"batch.sqlite3"
            original={"targets":[{"fifa":"CAM"}],"existing_club_gaps":{},"errors":[]}
            atomic(p,original)
            store=Store(p,db)
            try:
                data=store.load();tick=[0.]
                cp=SQLiteCheckpoint(p,data,store,publish_every=3,publish_seconds=30,clock=lambda:tick[0])
                cp.update(data["targets"][0],value=1);assert cp.save()
                assert load_snapshot(p)==original and store.load()==data
                cp.update(data["targets"][0],value=2);assert cp.save()
                assert load_snapshot(p)==original
                cp.update(data["targets"][0],value=3);assert cp.save()
                assert load_snapshot(p)==data and cp.unpublished==0
                cp.update(data["targets"][0],value=4);assert cp.save()
                tick[0]=31;assert not cp.save()
                assert load_snapshot(p)==data
                cp.update(data["targets"][0],value=5);assert cp.save()
                assert load_snapshot(p)["targets"][0]["value"]==4
            finally:store.close()
            reopened=Store(p,db)
            try:
                assert reopened.load()["targets"][0]["value"]==5
                reopened.publish();assert load_snapshot(p)==reopened.load()
            finally:reopened.close()
        from transfermarkt_source import Transfermarkt
        from roster_storage import atomic, load_snapshot
        with TemporaryDirectory() as folder:
            path=Path(folder)/"candidates.json"
            dbpath=path.parent/"test.sqlite3"
            initial={"targets":[{"fifa":"CAM","transfermarkt_clubs":[{"country":"CAM","club":"Boeung Ket","transfermarktClubId":"123"}]}],"existing_club_gaps":{},"errors":[]}
            atomic(path,initial)
            store=Store(path,dbpath)
            try:
                data=store.load()
                cp=SQLiteCheckpoint(path,data,store)
                tm=Transfermarkt(path.parent,cp,data,[],{})
                owner=data["targets"][0]
                # Genuine source error remains nonfatal and can be saved.
                tm.error("CAM/source",ValueError("bad source"))
                assert tm.error_count==1 and len(data["errors"])==1
                external=load_snapshot(path)
                external["targets"][0]["externalEdit"]="keep"
                for dest,value in store._publication(external).items():atomic(dest,value)
                def players(row,owner,known):
                    cp.append(cp.ensure(owner,"transfermarkt_players",[]),{"transfermarktPlayerId":"456"})
                    cp.save()
                tm.players=players
                try:tm.acquire("players",[{"fifa":"CAM"}])
                except PublicationConflict as exc:
                    assert exc.dbpath==dbpath and cp.failed and tm.error_count==1
                    assert len(data["errors"])==1 and load_snapshot(path)==external
                    assert store.load()==data and store.load()["targets"][0]["transfermarkt_players"][0]["transfermarktPlayerId"]=="456"
                    dest=recover_snapshot(exc.dbpath,path.parent/"recovery")
                    assert load_snapshot(dest/"candidates.json")==data
                else:raise AssertionError("Source handler masked publication conflict")
            finally:store.close()
        sample_gaps={"a":{"association":"ITA","name":"Same"},"b":{"association":"ENG","name":"Same"},"c":{"association":"ITA","name":"Other","identity_candidates":["Q9"]}}
        assert sorted((code,len(group)) for code,group in identity_batches(sample_gaps,set(sample_gaps)))==[("ENG",1),("ITA",1)]
        cp=Checkpoint(None,{},None)
        apply_identities(cp,[("a",sample_gaps["a"])],[{"input":"Other","club":"Q2"},{"input":"Same","club":"Q1"},{"input":"Same","club":"invalid"}])
        assert sample_gaps["a"]["identity_candidates"]==["Q1"] and "identity_candidates" not in sample_gaps["b"]
        assert deferred_error(HostCooldown("test")) and not deferred_error(ValueError("bad"))
        from player_profiles import selftest as profiles_selftest
        profiles_selftest()
        from player_roles import selftest as roles_selftest
        roles_selftest()
        from role_backfill import selftest as backfill_selftest
        backfill_selftest()
        from reep_source import selftest as reep_selftest
        reep_selftest()
        from domestic_catalog import selftest as catalogue_selftest
        catalogue_selftest()
        from official_rule_sources import selftest as official_selftest
        official_selftest()
        from wiki_sources import selftest as wiki_selftest
        wiki_selftest()
        from season_config import selftest as season_selftest
        season_selftest()
        from annual_delta import selftest as delta_selftest
        delta_selftest()
        from alternative_sources import selftest as alt_selftest
        alt_selftest()
        from transfermarkt_source import selftest as tm_selftest
        tm_selftest()
        from import_candidates import selftest as import_selftest
        import_selftest()
        from fm_roster_source import selftest as fm_selftest
        fm_selftest()
        from efem_roster_source import selftest as efem_selftest
        efem_selftest()
        from efem_bookmark import selftest as bookmark_selftest
        bookmark_selftest()
        from bookmark_discovery import selftest as discovery_selftest
        discovery_selftest()
        from bookmark_formats import selftest as formats_selftest
        formats_selftest()
        from sortitoutsi_bookmark import selftest as sortitoutsi_selftest
        sortitoutsi_selftest()
        print("Self-test PASS");return
    global YEAR, CUTOFF, OUT, CACHE
    YEAR=args.year;CUTOFF=cutoff(YEAR)
    root=args.repo_root.resolve();OUT=output_dir(root,YEAR);CACHE=OUT/"sources"
    raw=(root/MAP).read_bytes();national=json.loads(raw)["records"]
    if args.country:args.country=args.country.upper()
    from import_candidates import prepare as prepare_import
    out=OUT;preview=out/"import_candidates"
    if args.prepare_import:
        prepare_import(out/"candidates.json",preview,args.country,year=YEAR)
        if YEAR!=2026:
            from annual_delta import write_delta
            write_delta(root,YEAR,scope='rosters')
        return
    targets=[dict(fifa=r["fifa"],name=r["source"]["name"],new=r["expanded"]["globalNumber"]>=2560) for r in national if YEAR!=2026 or r["source"]["team_file"]==255]
    targets.sort(key=lambda r:(not r["new"],r["fifa"]))
    if args.country and not (args.fm_only or args.fm_report or args.bookmark_gaps):ap.error("--country requires --prepare-import, --fm-only, --fm-report or --bookmark-gaps")
    index=existing_index(root);path=OUT/"candidates.json"
    if args.fm_report:
        from roster_storage import load_snapshot
        from efem_roster_source import acquire
        acquire(root,OUT,national,index,Checkpoint(None,load_snapshot(path),None),only=args.country,report_only=True)
        return
    CACHE.mkdir(parents=True,exist_ok=True)
    if not path.exists() and YEAR!=2026:
        from roster_storage import atomic
        atomic(path,{"targets":[],"existing_club_gaps":{},"errors":[],"cutoff":CUTOFF,"status":"CANONICAL_NOMINAL_RESEARCH_NOT_RUNTIME","researchYear":YEAR})
    dbpath=OUT/('research.sqlite3.restart' if args.restart_from_json else 'research.sqlite3')
    print('Roster work database:',dbpath,flush=True)
    if args.recover_snapshot:
        print("Recovered SQLite snapshot:",recover_snapshot(dbpath,OUT/"sources"),flush=True)
        return
    store=Store(path,dbpath)
    results=store.load()
    if args.export_only:
        try:
            store.publish(semantic_only=True);prepare_import(path,preview,data=results,year=YEAR)
            if YEAR!=2026:
                from annual_delta import write_delta
                write_delta(root,YEAR,scope='rosters')
        finally:store.close()
        return
    # Recover/publish work from earlier interrupted or pre-checkpoint runs first.
    try:store.publish(semantic_only=True)
    except BaseException:
        store.close();raise
    cp=SQLiteCheckpoint(path,results,store,publish_every=20,publish_seconds=30)
    if results.get("researchYear",2026)!=YEAR:
        store.close();raise RuntimeError("Research year mismatch")
    if args.bookmark_gaps:
        try:
            from efem_bookmark import read_archive, merge_archive, merge_complement, worklist, scoped_target
            from bookmark_formats import STANDARD_SCHEMA, FM_SCHEMA, SORT_SCHEMA, SORT_STAFF_SCHEMA, merge_fmblog, merge_standard, fill_fm_gaps
            from sortitoutsi_bookmark import merge as merge_sortitoutsi, merge_staff as merge_sortitoutsi_staff, known_staff_clubs
            from bookmark_discovery import archive_paths, archive_for_country
            from efem_roster_source import plan, target_aliases
            import zlib
            countries=plan(root,OUT,national,index,only=args.country)
            if args.country not in countries:raise ValueError("Unknown country "+args.country)
            target=scoped_target(countries[args.country]);country=target["name"]
            aliases=target_aliases(root)
            print("BOOKMARK IMPORT",args.country,"catalogue targets",len(target["targets"]),flush=True)
            archives=args.bookmark_archive or archive_paths(root)
            automatic=not args.bookmark_archive
            print("BOOKMARK DISCOVERY",args.country,"files",len(archives),"repository" if automatic else "explicit diagnostic files",flush=True)
            failed=matched=duplicates=outside=0
            seen=set()
            for archive in archives:
                try:
                    obj,sha=read_archive(archive)
                    if automatic and not archive_for_country(obj,args.country,country,cp):
                        outside+=1
                        continue
                    if sha in seen:
                        duplicates+=1
                        continue
                    print("BOOKMARK ARCHIVE",archive,flush=True)
                    if obj.get("schema")=="SWOS_GAP_WORKLIST_V1":
                        merge_complement(cp,args.country,country,obj,sha,OUT,target,aliases)
                    elif obj.get('schema')==STANDARD_SCHEMA:
                        merge_standard(cp,args.country,country,obj,sha,OUT,target,aliases)
                    elif obj.get('schema')==FM_SCHEMA:
                        merge_fmblog(cp,args.country,country,obj,sha,OUT,target,aliases)
                    elif obj.get('schema')==SORT_SCHEMA:
                        merge_sortitoutsi(cp,args.country,country,obj,sha,OUT,target,aliases)
                    elif obj.get('schema')==SORT_STAFF_SCHEMA:
                        if not known_staff_clubs(cp,args.country,country,obj):
                            raise ValueError('Sortitoutsi staff requires matching scoped competition archive')
                        merge_sortitoutsi_staff(cp,args.country,country,obj,sha)
                    else:
                        merge_archive(cp,args.country,country,obj,sha,OUT,target,root,aliases)
                    seen.add(sha)
                    matched+=1
                except StorageFailure:raise
                except (OSError,ValueError,TypeError,KeyError,AttributeError,EOFError,zlib.error) as exc:
                    failed+=1
                    print("BOOKMARK ARCHIVE SKIPPED",archive,str(exc),flush=True)
            if not matched:
                print("BOOKMARK NO MATCHING ARCHIVES",args.country,"gap file uses existing Store",flush=True)
            fill_fm_gaps(cp,args.country,OUT,target,aliases)
            cp.save(force=True)
            from import_candidates import merge_bookmark_extras
            merge_bookmark_extras(cp,args.country,target,index,OUT/'import_candidates')
            worklist(cp,args.country,country,target,OUT,aliases,root=root)
            print("RESULT BOOKMARK IMPORT",args.country,"archives",len(archives),"processed",matched,
                  "duplicates",duplicates,"other country or empty",outside,"failed",failed,flush=True)
        finally:store.close()
        if failed and not matched:raise SystemExit(2)
        if failed:      # a refused archive is reported and left out; the archives that were read are in (user: no all-or-nothing)
            print("BOOKMARK WARNING",args.country,failed,"archive(s) refused and skipped, the others were imported",flush=True)
        return
    cp.update(results,status="CANONICAL_NOMINAL_RESEARCH_NOT_RUNTIME",map_sha256=hashlib.sha256(raw).hexdigest(),researchYear=YEAR)
    cp.ensure(results,"existing_club_gaps",{})
    cp.ensure(results,"errors",[])
    bycode={x["fifa"]:x for x in results["targets"]}
    for t in targets:cp.ensure(bycode,t["fifa"],dict(t,leagues=[],status="NO DATA"))
    cp.update(results,targets=list(bycode.values()))
    save=cp.save
    if YEAR==2026:
        try:
            from efem_roster_source import acquire
            print("\nPHASE EFEM 27.0.0 FIRST / FM approved missing facts only",flush=True)
            acquire(root,OUT,national,index,cp,only=args.country,budget=args.fm_max_pages,refresh=args.fm_refresh)
            save(force=True)
        finally:store.close()
        return
    query_failed=False
    query_status=dict(results.get("wikidataQueryStatus",{}))
    query_errors=[]
    def flush_query_status():
        cp.update(results,wikidataQueryStatus=dict(query_status))
        for error in query_errors:
            if error not in results["errors"]:cp.append(results["errors"],error)
        query_errors.clear()
        save(force=True)
    def tracked_query(q,phase="Wiki club bridge"):
        key=hashlib.sha256((PREFIX+q).encode()).hexdigest()
        try:rows=query(q)
        except Exception as e:
            query_status[key]=query_status_record({"phase":phase,"status":"DEFERRED" if deferred_error(e) else "ERROR","reason":str(e)},query_status.get(key))
            if not isinstance(e,HostCooldown):
                error={"phase":phase,"error":str(e)}
                if error not in query_errors:query_errors.append(error)
            raise
        query_status[key]=query_status_record({"phase":phase,"status":"COMPLETED" if rows else "NO DATA","rows":len(rows)},query_status.get(key))
        return rows
    def run(q,phase):
        nonlocal query_failed
        query_failed=False
        report("Wikidata "+phase,"SEARCHING")
        try:
            rows=tracked_query(q,phase)
            report("Wikidata "+phase,"FOUND" if rows else "NO DATA",f"{len(rows)} source rows; validation follows")
            return rows
        except Exception as e:
            query_failed=True
            report("Wikidata "+phase,"DEFERRED" if deferred_error(e) else "ERROR",str(e));return []
    def query_batches(jobs):
        pending=[]
        for payload,q,label in progress("Wikidata query batches",jobs,overall=True):
            rows=run(q,label)
            if query_failed:
                key=hashlib.sha256((PREFIX+q).encode()).hexdigest()
                if query_status.get(key,{}).get("status")=="DEFERRED":pending.append((payload,q,label))
            else:yield payload,rows
        if pending:
            host=urllib.parse.urlsplit(ENDPOINT).netloc
            wait=max(0,BLOCKED.get(host,0)-time.monotonic(),NEXT.get(host,0)-time.monotonic())
            if 0<wait<=60:
                report("Wikidata retry queue","DEFERRED",f"{len(pending)} jobs; waiting {wait:.0f}s after other batch work")
                time.sleep(wait+.05)
        retried=0
        for payload,q,label in progress("Wikidata deferred retry batches",pending,overall=True):
            host=urllib.parse.urlsplit(ENDPOINT).netloc
            worker=INFLIGHT.get(host)
            if BLOCKED.get(host,0)>time.monotonic() or (worker and worker.is_alive()):break
            rows=run(q,label);retried+=1
            if not query_failed:yield payload,rows
        if pending:report("Wikidata retry queue","COMPLETED",f"{retried}/{len(pending)} retry attempts; unresolved status retained")
        flush_query_status()
    from native_roster_scope import national_scope
    manifest=root/"data_json/worlds/2627/competitions/team_files.json"
    _,rawmap=national_scope(national,json.loads(manifest.read_text(encoding="utf-8-sig")) if manifest.is_file() else {})
    gaps=results["existing_club_gaps"];known={}
    for matches in index.values():
        for v in matches.values():
            uid=v["uuid"]
            if not uid:continue
            if YEAR==2026 and v["real_slots"]>=30 and not v["test_slots"]:continue
            # Later years collect complete observed rosters, not only absent names.
            known[uid]=v["players"] if YEAR==2026 else set()
            cs=rawmap.get(v["country"],set()) if not v["file"].startswith("GUESTS_") else set()
            e=cp.ensure(gaps,uid,{"name":v["name"],"file":v["file"],"players":[],"status":"NO DATA","identity_candidates":[]})
            # capacity_gap is the historical missing-real-player metric.
            # Keep it separate from free physical slots and normalized names.
            cp.update(e,real_names=len(v["players"]),real_slots=v["real_slots"],
                      occupied_slots=v["occupied_slots"],test_slots=v["test_slots"],
                      exact_test_slots=v["exact_test_slots"],extra_count=v["extra_count"],
                      free_slots=max(0,30-v["occupied_slots"]),
                      capacity_gap=max(0,30-v["real_slots"]),
                      association=next(iter(cs)) if len(cs)==1 else None)
    pool=root/"data_json/worlds/2627/competitions/bottom_pools.json"
    if pool.exists():
        for c in json.loads(pool.read_text(encoding="utf-8-sig")).get("clubs",[]):
            if c.get("administrative_test") or c.get("roster",{}).get("template")!="TEST_ZERO":continue
            key="pool:"+str(c["key"]);cs=rawmap.get(c.get("country"),set());known[key]=set()
            cp.ensure(gaps,key,{"name":c["name"],"file":"bottom_pools.json","players":[],"status":"NO DATA","identity_candidates":[],"association":next(iter(cs)) if len(cs)==1 else None,"test_slots":c["roster"].get("base_slots",16),"real_names":0})
    try:save()
    except BaseException:
        store.close();raise
    from transfermarkt_source import Transfermarkt
    from wiki_sources import Wiki, league_club_query, valid_club_name, qid as safe_qid
    from season_config import edition_label
    from domestic_catalog import Catalogue, eligible_league, observation_key as domestic_key
    catalogue=Catalogue(CACHE/'domestic_catalog',national,refresh=args.refresh_wiki,wikipedia=not args.skip_wikipedia and not args.alternative_only,rsssf=not args.skip_alternative)
    wiki=Wiki(CACHE,cp,results,tracked_query,refresh=args.refresh_wiki)
    tm=Transfermarkt(CACHE,cp,results,national,known,year=YEAR,refresh=args.refresh_wiki)
    def alternative(phase):
        if not args.skip_alternative:
            try:
                from alternative_sources import acquire
                acquire(results,cp,CACHE,root,known,phase=phase,year=YEAR)
                save()
            except StorageFailure:
                raise
            except Exception as e:
                error={"phase":"OpenFootballBase/"+phase,"error":str(e)}
                if error not in results["errors"]:cp.append(results["errors"],error)
                save();report("OpenFootballBase "+phase,"ERROR",str(e))
        if not args.skip_transfermarkt:
            tm.acquire(phase,targets)
            save()
    def collect_players(byclub):
        jobs=[(group,players_query(group),"Players "+",".join(qid(q) for q in group)) for group in chunks(sorted(byclub),5)]
        for group,rr in query_batches(jobs):
            label="Players "+",".join(qid(q) for q in group)
            added=0
            for q in group:
                for c,k in byclub[q]:
                    before=len(c.get("players",[]))
                    candidates=[r for r in rr if qid(r["club"])==qid(q)]
                    if merge_players(c,candidates,k):cp.dirty=True
                    for r in candidates:
                        if not r.get('start') and r.get('playerLabel') and norm(r['playerLabel']) not in k:
                            leads=cp.ensure(c,'wikidata_undated_players',[])
                            row=dict({k:v for k,v in r.items() if k not in ("position","positionLabel")},scope='MEMBERSHIP_DATE_UNKNOWN_NOT_JULY1')
                            pos=position_evidence(r.get("positionLabel"),"Wikidata","CAREER_POSITION_NOT_EDITION",r.get("player"),r.get("position"))
                            if pos:row["positionObservations"]=pos
                            from player_roles import enrich
                            matches=[old for old in leads if {k:v for k,v in old.items() if k not in ("positionObservations","profileObservations")}=={k:v for k,v in row.items() if k not in ("positionObservations","profileObservations")}]
                            if matches:enrich(cp,matches[0],row)
                            else:cp.append(leads,row)
                    added+=len(c.get("players",[]))-before
            save()
            report("Wikidata "+label,*outcome(len(rr),added))
    if baseline is None:baseline={}
    try:
        initial=roster_metrics(results,targets,known,YEAR)
        if not baseline:baseline.update(initial)
        metric_line("WORKLOAD initial",initial)
    except Exception as exc:report("Roster summary","ERROR",str(exc))
    try:
        show_progress("Roster phases",0,3)
        print("\nPHASE 1/3: clubs in new countries, then other inactive countries",flush=True)
        from import_candidates import build,needs_club_sources,archive_club_candidates
        from betexplorer_source import route as bet_route
        from sports_sources import routes as sports_routes, source_leads
        from season_config import season_map
        from alternative_sources import add_unique
        # Read FM club metadata references from the competition BAT, never
        # turn a global mod description into club or player observations.
        if YEAR==2026:
            for t in targets:
                code=t["fifa"];p=OUT/"competition_candidates"/(code+".json")
                if not p.exists():continue
                try:
                    packet=json.loads(p.read_text(encoding="utf-8-sig"))
                    if packet.get("country")!=code or packet.get("schema")!="SWOS_DOMESTIC_COMPETITION_CANDIDATES_1":continue
                    for lead in packet.get("externalSportsSourceLeads",[]):
                        if lead.get("source")=="Daveincid" and lead.get("sourceScope")=="GLOBAL_MOD_DESCRIPTION_NOT_COUNTRY_OR_CLUB_EVIDENCE":
                            leads=cp.ensure(bycode[code],"externalSportsSourceLeads",[])
                            if not known_lead(leads,lead):cp.append(leads,lead)
                except (OSError,ValueError):continue
        # The competition BAT is an independent writer. Its atomic per-country
        # files can be read, never modified here; import only scoped observations.
        for t in targets:
            code=t["fifa"];owner=bycode[code];p=OUT/"competition_candidates"/(code+".json")
            if not p.exists():continue
            try:
                other=json.loads(p.read_text(encoding="utf-8-sig"))
                if other.get("country")!=code or other.get("schema")!="SWOS_DOMESTIC_COMPETITION_CANDIDATES_1":raise ValueError("Competition shard identity mismatch")
            except (OSError,ValueError) as e:
                report("Competition candidates "+code,"ERROR",str(e));continue
            dest=cp.ensure(owner,"domestic_source_observations",[]);keys={domestic_key(v) for v in dest};added=0
            for packet in other.get("observations",[]):
                if packet.get("country")!=code or packet.get("kind")!="LEAGUE_DIVISION" or not season_map(YEAR).get(packet.get("season")) or not packet.get("participants"):continue
                if packet.get("source") in ("RSSSF","BetExplorer","GlobalSportsArchive") and packet.get("identityEvidence") is True and packet.get("scope")=="SEASON_PARTICIPANT_LABELS_NOT_JULY1":
                    key=domestic_key(packet)
                    if key not in keys:cp.append(dest,packet);keys.add(key);added+=1
                elif packet.get("source")=="Transfermarkt" and packet.get("scope")=="SEASON_CANDIDATE_NOT_JULY1" and packet.get("fields",{}).get("participants") in ("P","V"):
                    cid=packet.get("sourceId","");url=packet.get("sourceUrl","");country_url=packet.get("countryEvidence","")
                    if not re.fullmatch(r"[A-Z0-9]+",cid) or url not in ({f"https://www.transfermarkt.com/-/startseite/wettbewerb/{cid}/saison_id/{YEAR}",f"https://www.transfermarkt.com/-/startseite/wettbewerb/{cid}/saison_id/{YEAR-1}"} if packet.get("season")==str(YEAR) else {f"https://www.transfermarkt.com/-/startseite/wettbewerb/{cid}/saison_id/{YEAR}"}) or not re.fullmatch(r"https://www\.transfermarkt\.com/wettbewerbe/national/wettbewerbe/[1-9][0-9]*/saison_id/"+str(YEAR),country_url):continue
                    from transfermarkt_source import NON_LEAGUE
                    if NON_LEAGUE.search(packet.get("name","")):continue
                    for v in packet["participants"]:
                        if not re.fullmatch(r"[1-9][0-9]*",str(v.get("sourceId",""))) or not valid_club_name(v.get("name","")):continue
                        row={"club":v["name"],"transfermarktClubId":str(v["sourceId"]),"country":code,"competition":cid,"competitionName":packet["name"],"level":1,"season":packet["season"],"source":url,"scope":"SEASON_CANDIDATE_NOT_JULY1"}
                        added+=int(add_unique(cp,owner,"transfermarkt_clubs",row))
            save()
            if added:report("Competition candidates "+code,"ACQUIRED",f"{added} reused scoped source observations")
        # Independent archives first, even when one previous source has clubs.
        missing={t["fifa"] for t in targets if needs_club_sources(bycode[t["fifa"]],YEAR) or (bet_route(t["fifa"],YEAR) and not any(p.get("source")=="BetExplorer" for p in bycode[t["fifa"]].get("domestic_source_observations",[])))}
        missing.update(t["fifa"] for t in targets if sports_routes(t["fifa"],YEAR) and not any(p.get("source")=="GlobalSportsArchive" and p.get("participants") for p in bycode[t["fifa"]].get("domestic_source_observations",[])))
        total=WorkTotal("Domestic roster countries",len(targets),"missing club coverage or scoped sports source",len(missing))
        for t in total.walk(targets,lambda t:t["fifa"] in missing):
            code=t["fifa"];owner=bycode[code]
            packets,seeds,errors=catalogue.country(code,YEAR)
            leads=cp.ensure(owner,"externalSportsSourceLeads",[])
            for lead in source_leads(code,YEAR):
                if not known_lead(leads,lead):cp.append(leads,lead)
            observations=cp.ensure(owner,"domestic_source_observations",[])
            keys={domestic_key(p) for p in observations}
            for p in packets:
                key=domestic_key(p)
                if key not in keys:cp.append(observations,p);keys.add(key)
            for error in errors:
                row={"phase":"Domestic catalogue/"+code,"error":str(error)}
                if row not in results["errors"]:cp.append(results["errors"],row)
            if not args.alternative_only:
                for seed in seeds:
                    if seed.get("kind")=="LEAGUE_DIVISION" and eligible_league(seed) and not any(safe_qid(x["league"])==safe_qid(seed["league"]) for x in owner["leagues"]):
                        cp.append(owner["leagues"],dict(seed,seasons=[]))
            save()
        alternative("clubs")
        if YEAR==2026 and not args.skip_alternative:
            from official_rule_sources import Sources as OfficialSources, Cache as OfficialCache
            from domestic_catalog import ALIASES
            official=OfficialSources(OfficialCache(CACHE/"official_discovery",args.refresh_wiki),national,ALIASES)
            # Countries with unresolved club/roster names, including existing
            # active-country EXTRA/TEST gaps. Never bind names from link text.
            pending_codes={t["fifa"] for t in targets if needs_club_sources(bycode[t["fifa"]],YEAR)
                or not bycode[t["fifa"]].get("transfermarkt_clubs")}
            active_codes={e.get("association") for e in gaps.values()
                if e.get("association") and (e.get("test_slots",0) or e.get("capacity_gap",0))}
            # Existing storage preserves arbitrary root metadata; one entry per
            # country, not one copy per club. The canonical roster is untouched.
            country_leads=cp.ensure(results,"officialCountrySourceLeads",{})
            for code in sorted(pending_codes|active_codes):
                leads=official.country(code,{"participants","players"},YEAR)
                if leads:
                    dest=cp.ensure(country_leads,code,[])
                    for lead in leads:
                        if not known_lead(dest,lead):cp.append(dest,lead)
                save()
        if not args.alternative_only:
            # All already collected archive names remain usable on retry, not
            # only freshly downloaded packets. Name/country bridge stays review.
            jobs=[]
            for t in targets:
                code=t["fifa"];owner=bycode[code]
                linked={norm(r.get("sourceLabel","")) for r in owner.get("wiki_club_leads",[]) if r.get("country")==code and safe_qid(r.get("club"))}
                leads={r["name"]:r for r in archive_club_candidates(owner,YEAR) if norm(r["name"]) not in linked}
                for group in chunks(sorted(leads),12):
                    jobs.append(((code,owner,leads,group),existing_queries(code,group),"Archive club identities "+code))
            for (code,owner,leads,group),rows in query_batches(jobs):
                for name in group:
                    matches={safe_qid(row.get("club")):row for row in rows if row.get("input")==name and safe_qid(row.get("club")) and valid_club_name(row.get("clubLabel",""))}
                    if len(matches)==1:
                        row=next(iter(matches.values()))
                        wiki.add(owner,"wiki_club_leads",dict(row,country=code,sourceLabel=name,sourceUrl=leads[name]["evidence"][0]["url"],scope="ARCHIVE_NAME_IDENTITY_REVIEW_NOT_EDITION"))
                save()
        if not args.alternative_only:
            pending=[]
            for t in targets:
                code=t["fifa"]
                if any(eligible_league(l) for l in bycode[code]["leagues"]) and not args.refresh_wiki:
                    report("Wikidata League "+code,"SKIPPED","existing league candidates")
                else:pending.append(code)
            league_jobs=[(group,league_query(group),"Leagues "+",".join(group)) for group in chunks(pending,5)]
            for group,rr in query_batches(league_jobs):
                for code in group:
                    owner=bycode[code];added=0;found=0
                    for row in rr:
                        if row.get("fifa")!=code or not safe_qid(row.get("league")) or not eligible_league(row) or not valid_club_name(row.get("leagueLabel","")):continue
                        found+=1
                        if not any(safe_qid(x["league"])==safe_qid(row["league"]) for x in owner["leagues"]):
                            cp.append(owner["leagues"],dict(row,seasons=[]));added+=1
                    if not query_failed:
                        cp.update(owner,status="P" if owner["leagues"] else "NO DATA")
                        report("Wikidata League "+code,*outcome(found,added))
                    save()
            byleague={}
            for t in (bycode[x["fifa"]] for x in targets):
                for l in t["leagues"]:
                    if eligible_league(l):byleague.setdefault(l["league"],[]).append(l)
            edition_jobs=[((league,ls),clubs_query([league]),"Edition "+qid(league)) for league,ls in byleague.items()]
            for (league,ls),rr in query_batches(edition_jobs):
                label="Edition "+qid(league);added=0
                for r in rr:
                    if safe_qid(r.get("league"))!=safe_qid(league) or not safe_qid(r.get("season")) or not edition_label(r.get("seasonLabel",""),YEAR) or not valid_club_name(r.get("seasonLabel","")):continue
                    for l in ls:
                        s=next((s for s in l["seasons"] if s["season"]==r["season"]),None)
                        if s is None:
                            s={k:v for k,v in r.items() if k not in ("club","clubLabel","league")};s["clubs"]=[];cp.append(l["seasons"],s)
                        if safe_qid(r.get("club")) and valid_club_name(r.get('clubLabel','')) and not any(x["club"]==r["club"] for x in s["clubs"]):
                            cp.append(s["clubs"],{"club":r["club"],"name":r.get("clubLabel",qid(r["club"])),"players":[],"status":"NO DATA"});added+=1
                save()
                if not query_failed:report("Wikidata "+label,*outcome(sum(bool(x.get("club")) for x in rr),added))
            # P118 is a league/club identity lead, not proof of the 2026 edition.
            for t in progress("Wikidata league identity countries",targets,overall=True):
                owner=bycode[t['fifa']]
                for l in owner['leagues']:
                    if not eligible_league(l) or any(s.get('clubs') for s in l.get('seasons',[])):continue
                    for row in run(league_club_query([l['league']]),'League clubs '+t['fifa']+'/'+qid(l['league'])):
                        if valid_club_name(row.get('clubLabel','')):
                            wiki.add(owner,'wiki_club_leads',dict(row,country=t['fifa'],scope='LEAGUE_IDENTITY_NOT_EDITION'))
                    save()
        flush_query_status()
        prepare_import(path,preview,include_extras=False,data=results,year=YEAR)
        show_progress("Roster phases",1,3)
        print("\nPHASE 2/3: players of discovered clubs",flush=True)
        try:metric_line("WORKLOAD players",roster_metrics(results,targets,known,YEAR))
        except Exception as exc:report("Roster summary","ERROR",str(exc))
        alternative("players")
        if not args.alternative_only:
            byclub={}
            for t in (bycode[x["fifa"]] for x in targets):
                for l in t["leagues"]:
                    if not eligible_league(l):continue
                    for s in l["seasons"]:
                        for c in s["clubs"]:byclub.setdefault(c["club"],[]).append((c,set()))
            collect_players(byclub)
        if not args.skip_wikipedia and not args.alternative_only:
            for t in progress("Wikipedia roster countries",targets,overall=True):
                wiki.target(bycode[t['fifa']]);save()
        from role_backfill import backfill
        def run_role(q,label):
            rows=run(q,label)
            return None if query_failed else rows
        print("\nPHASE 2/3: backfill missing roles, birth dates and nationalities on existing country observations",flush=True)
        backfill([bycode[t["fifa"]] for t in targets],cp,tm,run_role,YEAR,allow_tm=not args.skip_transfermarkt,allow_wd=not args.alternative_only)
        flush_query_status()
        prepare_import(path,preview,include_extras=False,data=results,year=YEAR)
        show_progress("Roster phases",2,3)
        print("\nPHASE 3/3: existing club roster gaps / extra players",flush=True)
        try:metric_line("WORKLOAD extras",roster_metrics(results,targets,known,YEAR))
        except Exception as exc:report("Roster summary","ERROR",str(exc))
        alternative("extras")
        if not args.alternative_only:
            byclub={}
            jobs=[(entries,existing_queries(code,[e["name"] for _,e in entries]),"Club identities "+code+" ("+str(len(entries))+")") for code,entries in identity_batches(gaps,known)]
            for entries,rows in query_batches(jobs):
                apply_identities(cp,entries,rows);save()
            extra_jobs=sorted(gaps.items(),key=lambda x:(not bool(x[1].get("test_slots")),x[1].get("real_names",0),x[0]))
            eligible={uid for uid,e in extra_jobs if uid in known and e.get("association")}
            extra_total=WorkTotal("Wikidata EXTRA club review",len(extra_jobs),"eligible clubs",len(eligible))
            for uid,e in extra_total.walk(extra_jobs,lambda job:job[0] in eligible):
                if uid not in known or not e.get("association"):
                    report("Wikidata extras "+e["name"],"SKIPPED","not eligible or association unresolved")
                    continue
                qs=e.get("identity_candidates",[])
                if len(qs)==1:
                    report("Wikidata extras "+e["association"]+"/"+e["name"],"FOUND","unique identity candidate; player search follows")
                    byclub.setdefault(qs[0],[]).append((e,known[uid]))
                elif qs:report("Wikidata extras "+e["association"]+"/"+e["name"],"REVIEW","ambiguous identity")
            collect_players(byclub)
        if not args.skip_wikipedia and not args.alternative_only:
            wiki.bridge([row for uid,e in gaps.items() if uid in known for row in e.get('transfermarkt_clubs',[])])
            save()
            extra_jobs=sorted(gaps.items())
            eligible={uid for uid,e in extra_jobs if uid in known and e.get("association")}
            extra_total=WorkTotal("Wikipedia EXTRA clubs",len(extra_jobs),"eligible clubs",len(eligible))
            for uid,e in extra_total.walk(extra_jobs,lambda job:job[0] in eligible):
                if uid in known and e.get('association'):
                    wiki.extra(e,known[uid]);save()
        print("\nPHASE 3/3: backfill missing roles, birth dates and nationalities on already collected EXTRA observations",flush=True)
        backfill(gaps.values(),cp,tm,run_role,YEAR,allow_tm=not args.skip_transfermarkt,allow_wd=not args.alternative_only)
        if not args.skip_alternative:
            from reep_source import backfill as reep_backfill
            reep_backfill([bycode[t["fifa"]] for t in targets]+list(gaps.values()),cp,CACHE)
    finally:
        try:
            if not cp.failed:
                flush_query_status();store.publish(semantic_only=True)
        finally:store.close()
    groups=[extra_candidates_by_name(e,known[uid]) for uid,e in gaps.items() if uid in known]
    prepare_import(path,preview,data=results,year=YEAR)
    if YEAR!=2026:
        from annual_delta import write_delta
        write_delta(root,YEAR,scope='rosters')
    show_progress("Roster phases",3,3)
    if baseline:
        try:
            final_metrics=roster_metrics(results,targets,known,YEAR)
            metric_line("RESULT roster net changes (source candidates, not downloads or unique people)",
                        {k:final_metrics[k]-baseline[k] for k in ("club_source_candidates","archive_club_name_candidates","nominal_player_observations","wiki_current_player_observations","extra_name_groups","role_evidence_items","recorded_errors")})
            metric_line("RESULT roster remaining",final_metrics)
        except Exception as exc:report("Roster summary","ERROR",str(exc))
    print("\nEXTRA review: distinct missing club/name groups",sum(map(len,groups)),
          "multi-observation groups",sum(len(v)>1 for g in groups for v in g.values()),
          "(not certified players)",flush=True)
    print("Canonical nominal matrix updated. NO DATA unresolved; P candidates; runtime unchanged. Errors:",len(results["errors"]))
def launch():
    # Reopen at most once after a live publication mismatch. The previous
    # checkpoint is committed, and main's old owner/list references are closed.
    # Store validates/merges compatible snapshots BEFORE another HTTP request.
    baseline={}
    for attempt in range(2):
        try:
            main(baseline)
            return
        except PublicationConflict as exc:
            if exc.retryable and attempt==0:
                print("ROSTER RECOVERY — RETRY: reopening committed checkpoint and reconciling published observations",flush=True)
                continue
            print("ROSTER RECOVERY — CONFLICT: "+str(exc),flush=True)
            try:
                dest=recover_snapshot(exc.dbpath,exc.dbpath.parent/"sources")
            except Exception as error:
                print("ROSTER RECOVERY — ERROR: "+str(error),flush=True)
                print("Original SQLite and JSON preserved. Send this window log.",flush=True)
            else:
                print("ROSTER RECOVERY — SAVED: "+str(dest),flush=True)
                print("Original SQLite and JSON preserved. Conflicting observations need review; send this window log.",flush=True)
            raise SystemExit(2)
        except StorageFailure as exc:
            print("ROSTER STORAGE — ERROR: "+str(exc),flush=True)
            print("Stopped without retrying the failed checkpoint. Preserve SQLite/WAL and JSON; send this window log.",flush=True)
            raise SystemExit(2)

if __name__=="__main__":launch()
