"""How much NEW data a research run really added (read only, never touches the data).

snapshot() counts what the research keeps on disk; report(before, after, counters) writes the lines for the log:
the new items per kind, the totals, and, when nothing new came, the most frequent reasons found in the run's output.
"""
import json
import re
import sqlite3
import hashlib
import unicodedata
import sys
from collections import defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'SWOS_Roster_Research'))
from efem_fallback_policy import usable_historical, PLAYER_ESTIMATES


def _json(p):
    try:
        return json.loads(Path(p).read_text(encoding='utf-8'))
    except (OSError, ValueError):
        return None


def _sqlite_counts(path, sql):
    try:
        con = sqlite3.connect('file:%s?mode=ro' % Path(path).as_posix(), uri=True, timeout=1)
        try:
            return dict(con.execute(sql).fetchall())
        finally:
            con.close()
    except (sqlite3.Error, OSError):
        return {}


CLUB_FIELDS=("name","manager","managerRecordId","crest","crestFile","kitColors","kitPattern",
    "tactic","recommendedTactic","chairman","ca","pa","reputation","training","youth","coaching",
    "recruit","squadValue","transferBudget","wageBudget","stadiumCapacity")
PLAYER_FIELDS=("name","club","clubSourceId","nationality","position","age","ca","pa","value","wage",
    "contract","maxPotential","predictedPotential")
UNKNOWN={"","unknown","n/a","na","-","–","—","?","not available","unavailable","not listed",
         "loading","data could not be loaded","not disclosed","unavailable efem"}


def roster_database(out,args=()):
    args=tuple(args)
    restart=("--restart-from-json" in args or not args or
             any(a in args for a in ("--fm-only","--efem-first")) or
             args in (("--export-only",),("--recover-snapshot",)))
    return Path(out)/("research.sqlite3.restart" if restart else "research.sqlite3")


def is_efem_run(mode,args):
    if mode!="GIOCATORI":return False
    args=tuple(args)
    if "--year" in args:
        i=args.index("--year")
        if i+1>=len(args) or args[i+1]!="2026":return False
    return True


def published_efem(out):
    manifest=Path(out)/"candidates.json"
    if not manifest.exists():return {}
    obj=json.loads(manifest.read_text(encoding="utf-8-sig"))
    if "storage" not in obj:return obj.get("efemResearch",{})
    if obj["storage"]!="COUNTRY_SHARDS_V1":raise ValueError("Unknown roster snapshot schema")
    result={}
    for code in obj["countries"]:
        if code!="UNMAPPED" and not re.fullmatch(r"[A-Z]{3}",code):raise ValueError("Invalid country shard")
        shard=json.loads((manifest.parent/"countries"/(code+".json")).read_text(encoding="utf-8-sig"))
        if "efemResearch" in shard:
            if code in result or not isinstance(shard["efemResearch"],dict):raise ValueError("Invalid EFEM country shard")
            result[code]=shard["efemResearch"]
    return result


def active_efem(out,db):
    # Before the first execution, the published shards are the work DB's seed.
    if not db.exists():return published_efem(out),"published seed (work DB not created)"
    con=sqlite3.connect(db.resolve().as_uri()+"?mode=ro",uri=True,timeout=2)
    try:
        rows={}
        for ident,code,payload in con.execute("SELECT id,country,payload FROM records WHERE kind='efem'"):
            if ident!=code or not re.fullmatch(r"[A-Z]{3}",code) or code in rows:raise ValueError("Invalid EFEM database country")
            own=json.loads(payload)
            if not isinstance(own,dict):raise ValueError("Invalid EFEM database payload")
            rows[code]=own
        return rows,db.name
    finally:con.close()


def effective(row,key):
    history=row.get("fields",{}).get(key,[])
    for source in ("EFEM","FM"):
        for o in reversed(history):
            v=o.get("value")
            if o.get("source")==source and isinstance(v,str) and v.strip().casefold() not in UNKNOWN:
                return source,v
    return None


def crest_exists(out,relative,digest):
    if not isinstance(relative,str) or not isinstance(digest,str):return False
    if not re.fullmatch(r"crests/[A-Z0-9]{3}/[0-9]+/[a-f0-9]{64}\.(png|jpg|webp)",relative):return False
    if Path(relative).stem!=digest:return False
    try:
        p=(Path(out)/relative).resolve()
        return p.is_relative_to(Path(out).resolve()) and p.stat().st_size<=4*1024*1024 and hashlib.sha256(p.read_bytes()).hexdigest()==digest
    except OSError:return False


def efem_effective(raw,out,coach_ids=None):
    if not isinstance(raw,dict):raise ValueError("Invalid EFEM country inventory")
    result={}
    for code,own in raw.items():
        if not re.fullmatch(r"[A-Z]{3}",code) or not isinstance(own,dict):raise ValueError("Invalid EFEM country")
        rows={}
        for key,row in own.items():
            kind=row.get("kind");ident=str(row.get("id",""))
            if kind not in ("clubs","players") or key!=kind+":"+ident or not ident.isdigit():
                raise ValueError("Invalid EFEM record key")
            fields={k:o for k in row.get("fields",{}) if (o:=effective(row,k)) is not None}
            if kind=="clubs":
                if "crestFile" in fields and not crest_exists(out,fields["crestFile"][1],fields.get("crestSha256",("",None))[1]):
                    fields.pop("crestFile",None)
                if coach_ids is not None and "managerRecordId" in fields and fields["managerRecordId"][1] not in coach_ids:
                    fields.pop("managerRecordId",None)
            item={"kind":kind,"id":ident,"fields":fields}
            historical={}
            for edition,packet in row.get("historical",{}).items():
                if not re.fullmatch(r"\d+\.\d+\.\d+",edition) or tuple(map(int,edition.split(".")))>=(27,0,0):
                    raise ValueError("Invalid historical EFEM version")
                if packet.get("source")!="EFEM_HISTORICAL" or packet.get("scope")!="HISTORICAL_FALLBACK_NOT_CURRENT_MEMBERSHIP_OR_NATIVE_BINDING":
                    raise ValueError("Invalid historical EFEM scope")
                vals={k:o["value"] for k,o in packet.get("fields",{}).items()
                      if isinstance(o.get("value"),str) and o["value"].strip().casefold() not in UNKNOWN}
                if vals:historical[edition]=vals
            if historical:item["historical"]=historical
            estimates={k:(o["version"],o["value"]) for k in sorted(PLAYER_ESTIMATES)
                       if (o:=usable_historical(row,k))}
            if estimates:item["usableHistorical"]=estimates
            if fields or historical:rows[key]=item
        if rows:result[code]=rows
    return result


def efem_report(before,after):
    """Effective slots, not country SQLite blobs, and never count both sources twice."""
    lines=[];added=changed=removed=0
    for code in sorted(set(before)|set(after)):
        old=before.get(code,{});new=after.get(code,{})
        groups=defaultdict(list)
        for row in new.values():
            if row["kind"]!="players":continue
            f=row["fields"]
            cid=f.get("clubSourceId",("",None))[1];name=f.get("name",("",None))[1]
            if cid and name and f.get("club"):
                nn="".join(c for c in unicodedata.normalize("NFKD",name).casefold() if c.isalnum())
                if nn:groups[cid,nn].append(row["id"])
        sizes=defaultdict(int)
        for (cid,_),ids in groups.items():
            if len(ids)==1:sizes[cid]+=1
        clubs=[r for r in new.values() if r["kind"]=="clubs" and r["fields"]]
        full=sum(sizes[r["id"]]>=30 for r in clubs)
        deficit=sum(max(0,30-sizes[r["id"]]) for r in clubs)
        lines.append("  EFEM %s | rose fonte >=30: %d/%d | giocatori mancanti alla quota: %d"%(code,full,len(clubs),deficit))
        for kind,required in (("clubs",CLUB_FIELDS),("players",PLAYER_FIELDS)):
            o={k:r["fields"] for k,r in old.items() if r["kind"]==kind and r["fields"]}
            n={k:r["fields"] for k,r in new.items() if r["kind"]==kind and r["fields"]}
            oldfields={(rid,k):v for rid,f in o.items() for k,v in f.items()}
            newfields={(rid,k):v for rid,f in n.items() for k,v in f.items()}
            plus=set(newfields)-set(oldfields);minus=set(oldfields)-set(newfields)
            upd={k for k in set(newfields)&set(oldfields) if newfields[k]!=oldfields[k]}
            added+=len(plus);changed+=len(upd);removed+=len(minus)
            keys=list(required)+sorted(({k for _,k in oldfields}|{k for _,k in newfields})-set(required))
            parts=[]
            for field in keys:
                sources=defaultdict(int)
                for f in n.values():
                    if field in f:sources[f[field][0]]+=1
                inc=sum(k==field for _,k in plus);up=sum(k==field for _,k in upd);lost=sum(k==field for _,k in minus)
                part="%s %d/%d (E:%d F:%d"%(field,sources["EFEM"]+sources["FM"],len(n),sources["EFEM"],sources["FM"])
                if inc or up or lost:part+="; +%d ~%d -%d"%(inc,up,lost)
                parts.append(part+")")
            label="club" if kind=="clubs" else "giocatori"
            lines.append("    %s %d (+%d, -%d): %s"%(label,len(n),len(set(n)-set(o)),len(set(o)-set(n)),"; ".join(parts)))
    return lines,added,changed,removed


def historical_report(before,after):
    # Historical observations are counted independently; they cannot add to
    # current player/club counts, current membership or EFEM/FM effective slots.
    def flatten(rows):
        return {(rid,version,k):v for rid,row in rows.items()
                for version,fields in row.get("historical",{}).items() for k,v in fields.items()}
    lines=[];added=changed=removed=0
    for code in sorted(set(before)|set(after)):
        old=flatten(before.get(code,{}));new=flatten(after.get(code,{}))
        plus=set(new)-set(old);minus=set(old)-set(new)
        upd={k for k in set(new)&set(old) if new[k]!=old[k]}
        added+=len(plus);changed+=len(upd);removed+=len(minus)
        rows=after.get(code,{})
        editions=sorted({version for _,version,_ in set(new)|set(old)},key=lambda v:tuple(map(int,v.split("."))),reverse=True)
        for version in editions:
            fields=sum(v==version for _,v,_ in new)
            clubs=sum(r["kind"]=="clubs" and version in r.get("historical",{}) for r in rows.values())
            players=sum(r["kind"]=="players" and version in r.get("historical",{}) for r in rows.values())
            lines.append("  EFEM STORICO %s %s | club candidati %d | giocatori candidati %d | campi %d (+%d ~%d -%d); NON rose/campi correnti"%
                         (code,version,clubs,players,fields,sum(v==version for _,v,_ in plus),
                          sum(v==version for _,v,_ in upd),sum(v==version for _,v,_ in minus)))
    return lines,added,changed,removed


def usable_historical_report(before,after):
    """Eligible estimates only, never count as current data or membership."""
    def flatten(rows):
        return {(rid,k):v for rid,row in rows.items() for k,v in row.get("usableHistorical",{}).items()}
    lines=[]
    for code in sorted(set(before)|set(after)):
        old=flatten(before.get(code,{}));new=flatten(after.get(code,{}))
        counts=defaultdict(int)
        for version,_ in new.values():counts[version]+=1
        editions=", ".join(v+"="+str(counts[v]) for v in sorted(counts,key=lambda v:tuple(map(int,v.split("."))),reverse=True)) or "0"
        plus=len(set(new)-set(old));minus=len(set(old)-set(new))
        upd=sum(new[k]!=old[k] for k in set(new)&set(old))
        lines.append("  EFEM STORICO UTILIZZABILE %s | giocatori stesso club confermato %d | stime %d (+%d ~%d -%d) | %s; NON dati correnti certificati"%
                     (code,len({rid for rid,_ in new}),len(new),plus,upd,minus,editions))
    return lines


def country_scope(args):
    if "--country" not in args:return None
    i=args.index("--country")
    if i+1>=len(args) or not re.fullmatch(r"[A-Z]{3}",args[i+1].upper()):
        raise ValueError("Invalid EFEM country scope")
    return args[i+1].upper()


def scoped_efem(raw,out,coach_ids,code):
    if code is None:return efem_effective(raw,out,coach_ids)
    # Include the selected country even when it has no observations.
    result=efem_effective({code:raw.get(code,{})},out,coach_ids)
    result.setdefault(code,{})
    return result


def snapshot(mode=None,args=()):
    s = {}
    out=ROOT/"SWOS_Roster_Research/results_2627"
    efem=is_efem_run(mode,args)
    workdb=roster_database(out,args) if efem else out/"research.sqlite3"
    if efem:
        try:
            if any(a in args for a in ("--fm-report","--efem-report")):
                raw,origin=published_efem(out),"published shards (offline report)"
            else:raw,origin=active_efem(out,workdb)
            coaches=_json(ROOT/"data_json/coaches/2627.json")
            coach_ids={r["id"] for r in coaches["coaches"]} if coaches is not None else set()
            code=country_scope(args)
            s["__efem"]=scoped_efem(raw,out,coach_ids,code)
            s["__efem_origin"]=origin
            if code:s["__efem_country"]=code
        except (OSError,ValueError,TypeError,KeyError,sqlite3.Error) as e:
            s["__efem_error"]=str(e)
    obs = parts = files = 0
    for f in (ROOT / 'SWOS_Roster_Research/results_2627/competition_candidates').glob('*.json'):
        d = _json(f) or {}
        files += 1
        for o in d.get('observations', []):
            obs += 1
            parts += len(o.get('participants') or [])
    s['competizioni: osservazioni di campionato/coppa'] = obs
    s['competizioni: partecipanti osservati'] = parts
    for k, v in _sqlite_counts(workdb,
                               'select kind,count(*) from records group by kind').items():
        s['giocatori/club: record "%s"' % k] = v
    for k, v in _sqlite_counts(ROOT / 'SWOS_Roster_Research/ea_local/stats.sqlite3',
                               'select edition,count(*) from players group by edition').items():
        s['statistiche EA: giocatori %s' % k] = v
    s['club nuovi: bozze (divisa, allenatore, tattica)'] = len(list((ROOT / 'docs/competition_research/packets/2627/clubs').rglob('*.json'))) \
        if (ROOT / 'docs/competition_research/packets/2627/clubs').is_dir() else 0
    for w in ('2627', '9697'):
        d = _json(ROOT / ('data_json/coaches/%s.json' % w))
        s['allenatori %s' % w] = len(d['coaches']) if d else 0
    d = _json(ROOT / 'data_json/worlds/2627/competitions/club_locations.json')
    s['posizioni club verificate'] = len(d.get('clubs', [])) if d else 0
    return s


def report(before, after, counters, mode):
    lines = ['', 'RIEPILOGO RICERCA %s' % mode]
    new_total = 0
    if after.get('__efem_country'):
        lines.append('  Stato selezionato: '+after['__efem_country']+' | altri contatori generali separati')
    for k in sorted(after):
        if k.startswith('__'):continue
        if mode=='GIOCATORI' and ('__efem' in after or '__efem_error' in after) and k.startswith('giocatori/club: record '):continue
        n = after[k] - before.get(k, 0)
        if n:
            lines.append('  NUOVI  %+6d  %s (%d -> %d)' % (n, k, before.get(k, 0), after[k]))
            new_total += max(n, 0)
    if mode=="GIOCATORI" and ("__efem" in after or "__efem_error" in after):
        lines.append("  COPERTURA EFEM/FM PER NAZIONE (E=EFEM, F=FM; +nuovo, ~aggiornato, -non piu presente)")
        if "__efem" in after and "__efem" in before:
            lines.append("  Database: %s -> %s"%(before.get("__efem_origin","?"),after.get("__efem_origin","?")))
            detail,add,upd,lost=efem_report(before["__efem"],after["__efem"])
            lines.extend(detail or ["  Nessuna osservazione EFEM/FM salvata"])
            lines.append("  DATI NUOVI IN QUESTA ESECUZIONE: %d (campi EFEM/FM; altri contatori separati sopra)"%add)
            lines.append("  VALORI AGGIORNATI EFEM/FM: %d | campi non piu presenti: %d"%(upd,lost))
            history,hadd,hupd,hlost=historical_report(before["__efem"],after["__efem"])
            lines.extend(history)
            lines.append("  CAMPI STORICI SEPARATI: +%d ~%d -%d (non correnti)"%(hadd,hupd,hlost))
            lines.extend(usable_historical_report(before["__efem"],after["__efem"]))
            new_total+=add+upd+hadd+hupd
        else:
            lines.append("  DELTA EFEM NON DISPONIBILE: "+str(before.get("__efem_error") or after.get("__efem_error") or "baseline non disponibile"))
            if "__efem" in after:
                lines.extend(efem_report(after["__efem"],after["__efem"])[0])
                lines.extend(historical_report(after["__efem"],after["__efem"])[0])
                lines.extend(usable_historical_report(after["__efem"],after["__efem"]))
            lines.append("  DATI NUOVI EFEM/FM: NON MISURABILI")
    else:lines.append('  DATI NUOVI IN QUESTA ESECUZIONE: %d' % new_total)
    lines.append('  esiti: trovati=%d | nessun dato=%d | errori=%d | timeout=%d | limiti 429=%d | fonte saltata=%d | interruzioni=%d' % (
        counters.get('found', 0), counters.get('nodata', 0), counters.get('error', 0), counters.get('timeout', 0),
        counters.get('429', 0), counters.get('skipped', 0), counters.get('interrupted', 0)))
    if counters.get('preflight_failed'):
        lines.append('  Verifica automatica non superata: ricerca online non avviata.')
    elif not new_total and not (mode=='GIOCATORI' and ('__efem_error' in before or '__efem_error' in after)):
        why = counters.get('why', {})
        top = sorted(why.items(), key=lambda kv: -kv[1])[:5]
        lines.append('  nessun dato nuovo: ' + ('; '.join('%s x%d' % kv for kv in top) if top else 'ricerca già completa o interrotta subito'))
        lines.append('  suggerimento: rilancia (riprende dai dati salvati) o controlla la rete se compaiono molti timeout/429')
    return lines


PATTERNS = (('found', re.compile(r'— (?:FOUND|ACQUIRED|COMPLETE)')),
            ('nodata', re.compile(r'— NO DATA')),
            ('error', re.compile(r'— ERROR')),
            ('timeout', re.compile(r'timed out|TIMEOUT|DeadlineExceeded', re.I)),
            ('429', re.compile(r'HTTP Error 429|Too Many Requests')),
            ('skipped', re.compile(r'SKIPPED')))
REASON = re.compile(r'— (?:ERROR|NO DATA) \((.*)\)\s*$')


def count_line(counters, line):
    for key, rx in PATTERNS:
        if rx.search(line):
            counters[key] = counters.get(key, 0) + 1
    m = REASON.search(line)
    if m:
        r = re.sub(r'[0-9a-f]{12,}|\d+', '#', m.group(1))[:70]
        counters.setdefault('why', {})
        counters['why'][r] = counters['why'].get(r, 0) + 1


def efem_delta_selftest():
    from tempfile import TemporaryDirectory
    def observation(kind,ident,fields):
        return {"kind":kind,"id":ident,"fields":{k:[{"source":src,"value":v} for src,v in values] for k,values in fields.items()}}
    club=observation("clubs","42",{"name":[("EFEM","Palm")],"ca":[("FM","99"),("EFEM","44")]})
    player=observation("players","7",{"name":[("EFEM","Player")],"club":[("FM","Palm")],
                                     "clubSourceId":[("FM","42")],"ca":[("EFEM","30")]})
    assert effective(club,"ca")==("EFEM","44")
    with TemporaryDirectory() as td:
        out=Path(td);db=roster_database(out,("--efem-first",))
        assert db.name=="research.sqlite3.restart"
        assert roster_database(out,("--country","ALB")).name=="research.sqlite3"
        assert active_efem(out,db)[0]=={}
        # sqlite3.Connection's context manager commits/rolls back but does not close.
        # Close before reading or removing the temporary DB (Windows locks open files).
        from contextlib import closing
        with closing(sqlite3.connect(db)) as con:
            with con:
                con.execute("CREATE TABLE records(kind TEXT,id TEXT,country TEXT,payload TEXT)")
                con.execute("INSERT INTO records VALUES (?,?,?,?)",("efem","ALB","ALB",json.dumps({"clubs:42":club,"players:7":player})))
        try:
            con.execute("SELECT 1")
        except sqlite3.ProgrammingError:
            pass
        else:
            raise AssertionError("Temporary SQLite writer is still open")
        raw,origin=active_efem(out,db)
        assert origin=="research.sqlite3.restart" and set(raw)=={"ALB"}
        after=efem_effective(raw,out);before=efem_effective({"ALB":{"clubs:42":club}},out)
        lines,add,upd,lost=efem_report(before,after)
        assert add==4 and upd==0 and lost==0 and any("EFEM ALB" in x and "29" in x for x in lines)
        assert any("ca 1/1 (E:1 F:0" in x for x in lines)
        assert efem_report(after,after)[1:]==(0,0,0)
        history={"source":"EFEM_HISTORICAL","scope":"HISTORICAL_FALLBACK_NOT_CURRENT_MEMBERSHIP_OR_NATIVE_BINDING",
                 "name":"Old Player","clubSourceId":"42","fields":{"name":{"value":"Old Player"},"ca":{"value":"33"}}}
        oldplayer=observation("players","8",{})
        oldplayer["historical"]={"26.2.0":history}
        oldclub=dict(club,historical={"26.0.0":dict(history,name="Palm",fields={"pa":{"value":"60"}})})
        mixed=efem_effective({"ALB":{"clubs:42":oldclub,"players:7":player,"players:8":oldplayer}},out)
        assert efem_report(after,mixed)[1:]==(0,0,0)
        assert historical_report(after,mixed)[1:]==(3,0,0)
        assert historical_report(mixed,mixed)[1:]==(0,0,0)
        assert any("giocatori 1" in x for x in efem_report(after,mixed)[0])
        lines=report({"__efem":after},{"__efem":mixed},{},"GIOCATORI")
        assert any("CAMPI STORICI SEPARATI: +3" in x for x in lines)
        assert any("STORICO UTILIZZABILE ALB" in x and "stime 0" in x for x in lines)
        url="https://efem.club/players/7-Player"
        def cur(value):
            return [{"source":"EFEM","version":"27.0.0","url":url,"value":value}]
        player2={"kind":"players","id":"7","version":"27.0.0",
            "fields":{"name":cur("Player"),"club":cur("Palm"),"clubSourceId":cur("42"),"dateOfBirth":cur("2000-01-01")},
            "historical":{"26.2.0":dict(history,name="Player",dateOfBirth="2000-01-01",
                         fields={"ca":{"value":"33","url":"https://efem.club/players/26.2.0/7-Player"}})}}
        confirmed=efem_effective({"ALB":{"clubs:42":club,"players:7":player2}},out)
        assert confirmed["ALB"]["players:7"]["usableHistorical"]=={"ca":("26.2.0","33")}
        assert "ca" not in confirmed["ALB"]["players:7"]["fields"]
        assert any("stime 1 (+1" in x for x in usable_historical_report({},confirmed))
        player2["fields"]["clubSourceId"]=cur("99")
        moved=efem_effective({"ALB":{"clubs:42":club,"players:7":player2}},out)
        assert any("stime 0 (+0 ~0 -1)" in x for x in usable_historical_report(confirmed,moved))
        assert not any("nessun dato nuovo:" in x for x in lines)
        other=efem_effective({"ENG":{"clubs:42":club}},out)
        assert len([x for x in efem_report({},dict(after,**other))[0] if "rose fonte" in x])==2
        assert country_scope(["--efem-first","--country","alb"])=="ALB"
        assert country_scope(["--efem-report"]) is None
        scoped=scoped_efem(dict(raw,ENG=raw["ALB"]),out,None,"ALB")
        assert set(scoped)=={"ALB"}
        assert scoped_efem(raw,out,None,"ITA")=={"ITA":{}}
        lines=report({"__efem":scoped},{"__efem":scoped,"__efem_country":"ALB"},{"preflight_failed":1},"GIOCATORI")
        assert any("Stato selezionato: ALB" in x for x in lines)
        assert any("ricerca online non avviata" in x for x in lines)
        assert not any("suggerimento:" in x for x in lines)
        # Exercise removal explicitly, before TemporaryDirectory cleanup.
        db.unlink()
        assert not db.exists()


def selftest():
    efem_delta_selftest()
    c = {}
    for l in ('Transfermarkt clubs PLE — NO DATA (no eligible records from this source)',
              'X — ERROR (The read operation timed out)', 'Y — FOUND (9 eligible club candidates)'):
        count_line(c, l)
    assert c['nodata'] == 1 and c['error'] == 1 and c['found'] == 1 and c['timeout'] == 1
    r = report({'a': 5}, {'a': 8, 'b': 0}, c, 'TEST')
    assert any('+3  ' in l for l in r) and any('DATI NUOVI IN QUESTA ESECUZIONE: 3' in l for l in r)
    r2 = report({'a': 5}, {'a': 5}, c, 'TEST')
    assert any('nessun dato nuovo' in l for l in r2)
    s = snapshot()
    assert 'allenatori 2627' in s and s == snapshot()          # read only, repeatable
    print('PASS research_delta: new data counted per kind, outcome counters, reasons when nothing is new')


if __name__ == '__main__':
    selftest()
