"""One modern-world replacement from a fully reviewed compiler cutoff.

The prepared directory is a data/source delta, never a playable second game.
The current K/R/C writers must have compiled its sporting facts first. This
module verifies and publishes that exact delta; it does not invent a cutoff,
allocate identities or generate a competition rule. A rebuild is mandatory.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import sys
import tempfile

from annual_clubs import project, review as review_clubs
from annual_registration import evidence, sources, read_decisions, cutoff_day
from native_identity_review import native_inventory
from season_config import installed_year, year_value
import annual_pool

ROOT = Path(__file__).resolve().parents[1]
WORLD = 'data_json/worlds/2627/'
INI = WORLD+'WORLD.ini'
BAKED = 'sorgenti/src/world_data.c'
CLOCK = 'sorgenti/src/world.c'
BUILD = 'sorgenti/include/build_info.h'
EXACT = {BAKED, 'data_json/coaches/2627.json', 'docs/NATIONAL_ROSTER_SOURCE_MAP_2627.json',
         'diagnostica/squad_extras_2627_manifest.json'}
SCHEMA = 'SWOS_ANNUAL_REPLACEMENT_1'
for folder in ('tools/data_compiler','tools/competition_research'):
    path=str(ROOT/folder)
    if path not in sys.path:sys.path.insert(0,path)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def allowed(rel):
    p=Path(rel)
    if p.is_absolute() or '\\' in rel or any(x.startswith('.') for x in p.parts):return False
    return (rel in EXACT or rel==INI or
            (rel.startswith(WORLD) and p.suffix.lower()=='.json') or
            bool(re.fullmatch(re.escape(WORLD)+r'amiga/data/(?:TEAM\.\d{3}|WORLD)',rel,re.I)))


def snapshot(root, *, delta=False):
    root=Path(root).resolve()
    paths=(root.rglob('*') if delta else list((root/WORLD).rglob('*'))+[root/p for p in EXACT])
    out={}
    for p in paths:
        rel=p.relative_to(root).as_posix()
        if p.is_symlink() or p.resolve()!=p:
            raise ValueError('redirected release path: '+rel)
        if not p.exists():continue
        if getattr(p.lstat(),'st_file_attributes',0)&0x400:
            raise ValueError('redirected release path: '+rel)
        if p.is_dir():continue
        if not p.is_file():raise ValueError('unexpected release path: '+rel)
        if not allowed(rel):
            if delta:raise ValueError('non-cutoff file in prepared delta: '+rel)
            # Ignore only the common publisher's own backups/staging files.
            if '.compiler_backups' in p.parts or p.suffix=='.tmp':continue
            raise ValueError('unexpected active cutoff file: '+rel)
        out[rel]=p.read_bytes()
    return out


def describe(root, prepared, year):
    root=Path(root).resolve();prepared=Path(prepared).resolve();year=year_value(year)
    if root==prepared or not prepared.is_dir() or prepared.is_relative_to(root):
        raise ValueError('prepared delta must be a separate data-only directory')
    base_year=installed_year(root)
    if year!=base_year+1:raise ValueError('replacement must follow the installed cutoff by one year')
    old=snapshot(root);delta=snapshot(prepared,delta=True);final=old|delta
    from annual_storage import stage
    final,conversions=stage(root,old,final,year,read_decisions(root,year))
    if not {INI,BAKED,WORLD+'competitions/leagues.json',WORLD+'competitions/league_calendar.json',
            WORLD+'competitions/ce_competitions.json',WORLD+'competitions/team_files.json',
            'docs/NATIONAL_ROSTER_SOURCE_MAP_2627.json'}<=set(final):
        raise ValueError('complete native cutoff inputs required')
    return {'schema':SCHEMA,'fromYear':base_year,'year':year,'cutoff':cutoff_day(year).isoformat(),
            'baseFiles':{p:sha(b) for p,b in sorted(old.items())},
            'finalFiles':{p:sha(b) for p,b in sorted(final.items())},
            'storageConversions':conversions},old,final


def pool_memberships(clubs, logical_rows, families, pool_doc, pools):
    """Installed pool membership, not a real lower-division CE definition.

    POOL:<parent league ID> identifies the reserve group of that exact native
    league. Never infer a native pool from an outside-division number or name.
    Shared rows carry their own country/division in the actual CE pool file.
    """
    if pool_doc is None:
        return
    from squad_limit_profile import league_id
    def target(country, comp, division):
        ident = str(league_id((country,comp,division)))
        if ident not in families.get((country,division),set()):
            raise ValueError('pool parent is not an installed native league')
        return 'POOL:'+ident
    for group in pool_doc.get('countries',[]):
        country = group['country']
        for p in group.get('pyramids',[]):
            if p.get('native_pool') is not True:
                continue
            membership=target(country,p['comp_id'],p['division'])
            for key in p['pool_keys']:
                candidates=logical_rows.get(key,[])
                if (not key.startswith(str(country)+':') or len(candidates)!=1):
                    raise ValueError('unresolved or ambiguous native pool key: '+key)
                c=clubs[candidates[0]]
                if c['country']!=group.get('code') or c['membership'] is not None:
                    raise ValueError('native pool key already assigned or foreign: '+key)
                c['membership']=membership
    for row in pool_doc['clubs']:
        c=clubs[pools[row['pool_id']].get('clubUuid') or 'POOL:'+str(row['pool_id'])]
        if pools[row['pool_id']]['rawClub']!=c['stableClub']:
            raise ValueError('shared pool raw identity mismatch')
        division=row['home_pyramid_division']
        poss=families.get((row['country'],division),set())
        # Division 15 is the existing unassigned reserve marker, not a league.
        if division!=15 and len(poss)==1 and c['country'] is not None:
            c['membership']='POOL:'+next(iter(poss))
            c['division']=division


def catalogue(root):
    from squad_limit_profile import league_id
    from native_roster_scope import raw_key
    inv=native_inventory(root)
    if not inv:raise ValueError('missing native inventory')
    if any(c['bindingState']!='ACTIVE_NATIVE' for c in inv['clubs'].values()):
        raise ValueError('native label conflicts must be resolved')
    base=Path(root)/WORLD
    def read(rel):return json.loads((base/rel).read_text(encoding='utf-8-sig'))
    families={}
    for r in read('competitions/leagues.json')['leagues']:
        c=r['comp']
        if c['type']==0:
            for d in range(len(r['divisions'])):
                families.setdefault((c['team_number'],d),set()).add(str(league_id((c['team_number'],c['comp_id'],d))))
    manifest=read('competitions/team_files.json')
    parents={r['number']:r.get('country',r['number']) for r in manifest.get('files',[])}
    aliases={a['from']:a['to'] for a in manifest.get('aliases',[])}
    prior_raw={}
    for src in aliases:
        dst=src;seen=set()
        while dst in aliases:
            if dst in seen:raise ValueError('cyclic native club alias')
            seen.add(dst);dst=aliases[dst]
        prior_raw.setdefault(dst,[]).append(src)
    clubs={};logical_rows={}
    for file in sorted({c['file'] for c in inv['clubs'].values()}):
        for row in read('teams/'+file)['teams']:
            uid=row['uuid'];c=inv['clubs'].get(uid)
            if not c:continue
            if c['file']!=file or c['stableClub']!=raw_key(row):continue
            if uid in clubs:raise ValueError('duplicate active native club: '+uid)
            t=row['team'];number=t['country_number'];parent=parents.get(number,number)
            poss=families.get((parent,t.get('league')),set())
            logical=f"{parent}:{t['team_ordinal']+1+(256 if number!=parent else 0)}"
            logical_rows.setdefault(logical,[]).append(uid)
            clubs[uid]=dict(c,membership=next(iter(poss)) if len(poss)==1 else None,
                            division=t.get('league'),storage='TEAM',
                            priorRawAliases=sorted(prior_raw.get(c['stableClub'],[])))
    pool_doc,pools=annual_pool.inventory(root,inv)
    for pid,r in pools.items():
        uid=r.get('clubUuid') or 'POOL:'+str(pid)
        if uid in clubs:raise ValueError('duplicate continuing pool club UUID')
        clubs[uid]={'clubKey':uid,'stableClub':r['rawClub'],'country':r['country'],
                               'name':r['name'],'nativeLabel':r['nativeLabel'],'membership':None,'division':None,'storage':'POOL'}
    if len(clubs)!=len(inv['clubs'])+len(pools):raise ValueError('native or pool identity collision')
    pool_memberships(clubs,logical_rows,families,pool_doc,pools)
    return clubs,inv


def reconcile(old,new,items,conversions=()):
    """Verify already compiled lifecycle and native membership; never write it."""
    from native_clubs import ascii_upper
    removed,added,renamed,moved=set(),set(),set(),set()
    old=dict(old);converted={}
    for witness in conversions:
        uid=witness['clubUuid'];source=witness['fromKey']
        a=old.get(source);b=new.get(uid)
        if (uid in converted or not a or not b or (source!=uid and uid in old) or
                (a['country'],a['storage'],a['stableClub'])!=(witness['country'],witness['fromStorage'],witness['fromRaw']) or
                (b['country'],b['storage'],b['stableClub'])!=(witness['country'],witness['toStorage'],witness['toRaw']) or
                a['storage']==b['storage']):raise ValueError('compiled club storage witness mismatch: '+uid)
        if source!=uid:old[uid]=old.pop(source)
        converted[uid]=witness
    def match(c,key):
        row=c.get(key['clubKey'])
        if not row or ascii_upper(row['name'],16)!=ascii_upper(key['name'],16):
            raise ValueError('compiled club identity/name mismatch: '+key['clubKey'])
        return row
    for item in items:
        r=item['decision'];country=item['country']
        if item['field']=='clubLifecycle':
            before={x['clubKey'] for x in r['before']};after={x['clubKey'] for x in r['after']}
            if any(match(old,x)['country']!=country for x in r['before']) or any(match(new,x)['country']!=country for x in r['after']):
                raise ValueError('foreign lifecycle identity')
            removed.update(before-after);added.update(after-before)
            for uid in before&after:
                if old[uid]['name']!=new[uid]['name']:renamed.add(uid)
        else:
            uid=r['club']['clubKey'];a=old.get(uid);b=new.get(uid)
            if (not a or not b or a['country']!=country or b['country']!=country or
                    a['membership']!=r['from']['competitionId'] or b['membership']!=r['to']['competitionId'] or
                    a['membership'] is None or b['membership'] is None):
                raise ValueError('compiled membership requires exact before/after CE IDs: '+uid)
            moved.add(uid)
    if set(converted)-moved or set(converted)&(removed|added):
        raise ValueError('storage conversion requires reviewed continuing league movement')
    if removed!=set(old)-set(new) or added!=set(new)-set(old):raise ValueError('unreviewed or missing compiled lifecycle change')
    raw={x['stableClub']:k for k,x in old.items()}
    for uid,b in new.items():
        if b['stableClub'] in raw and raw[b['stableClub']]!=uid:raise ValueError('raw club slot reused for a different identity')
        if uid not in old:continue
        a=old[uid]
        if a['country']!=b['country'] or (a['storage']!=b['storage'] and uid not in converted):
            raise ValueError('complex storage change needs exact K/C identity reconciliation: '+uid)
        if a['stableClub']!=b['stableClub'] and uid not in converted and (a['storage']!='TEAM' or uid not in moved or
                a['stableClub'] not in b.get('priorRawAliases',[])):
            raise ValueError('native raw change needs reviewed movement and exact compiled alias: '+uid)
        old_name,new_name=(a.get('nativeLabel',a['name']),b.get('nativeLabel',b['name'])) if uid in converted else (a['name'],b['name'])
        if old_name!=new_name and uid not in renamed:raise ValueError('unreviewed native rename: '+uid)
        if (a['membership'],a['division'])!=(b['membership'],b['division']) and uid not in moved:raise ValueError('unreviewed native membership change: '+uid)
    return {'removed':len(removed),'added':len(added),'renamed':len(renamed),'moved':len(moved)}


def fingerprint(files,year):
    ini=files[INI].decode('utf-8-sig');source=files[BAKED].decode('utf-8-sig')
    m=re.findall(r'^fingerprint\s*=\s*([0-9a-f]{16})\s*$',ini,re.M)
    b=re.findall(r'case WORLD_2627:\s*return "([0-9a-f]{16})";',source)
    if (len(m)!=1 or m!=b or not re.search(r'^tag\s*=\s*2627\s*$',ini,re.M) or
            not re.search(r'^name\s*=\s*World '+str(year)+'-'+str((year+1)%100).zfill(2)+r'\s*$',ini,re.M)):
        raise ValueError('compiled WORLD.ini/year/fingerprint mismatch')
    return m[0]


def release(root,prepared,year,approval,*,apply=False,years=2):
    import gate
    import publish_files
    root=Path(root).resolve();prepared=Path(prepared).resolve()
    if type(years) is not int or years<2:raise ValueError('annual release requires at least two CE years')
    source_guard=publish_files.snapshot_guard(root,(CLOCK,BUILD,'save/*.CAR','save/*.CAR.legacy-*',
          'docs/competition_research/closure/countries/*/*.json'))
    description,old,final=describe(root,prepared,year)
    def guard():
        source_guard()
        if snapshot(root)!=old or describe(root,prepared,year)[0]!=description:
            raise OSError('reviewed cutoff changed during staging')
    if not isinstance(approval,dict) or any(approval.get(k)!=v for k,v in description.items()) or approval.get('state')!='V':
        raise ValueError('exact reviewed whole-cutoff hashes required')
    sources(approval.get('sources'));evidence(approval.get('evidence'));evidence(approval.get('approvedBy'))
    if fingerprint(old,description['fromYear'])==fingerprint(final,year):raise ValueError('new cutoff needs a new compiled fingerprint')
    if review_clubs(root,year)['state']=='BLOCKED':raise ValueError('blocked historical club review')
    transitions=project(year,read_decisions(root,year))['ready']
    clock=(root/CLOCK).read_bytes();build=(root/BUILD).read_bytes()
    ver=approval.get('version','');oldver=re.search(rb'^#define SWOS_EXPANDED_VERSION "([0-9.]+)"',build,re.M)
    if not oldver or not isinstance(ver,str) or not re.fullmatch(r'\d{1,4}\.\d{1,4}\.\d{1,6}',ver) or tuple(map(int,ver.split('.')))<=tuple(map(int,oldver[1].decode().split('.'))):
        raise ValueError('explicit newer build version required')
    new_clock,n=re.subn(rb'(kFirstYear\[WORLD_COUNT\]\s*=\s*\{\s*1996\s*,\s*)'+str(description['fromYear']).encode()+rb'(\s*\})',lambda m:m[1]+str(year).encode()+m[2],clock)
    if n!=1:raise ValueError('ambiguous compiled start year')
    new_build=build.replace(oldver[0],b'#define SWOS_EXPANDED_VERSION "'+ver.encode()+b'"',1)
    before,oldinv=catalogue(root)
    with tempfile.TemporaryDirectory(prefix='swos_cutoff_data_') as td:
        stage=Path(td)
        for p,b in final.items():
            dest=stage/p;dest.parent.mkdir(parents=True,exist_ok=True);dest.write_bytes(b)
        after,newinv=catalogue(stage)
        movement=reconcile(before,after,transitions,description['storageConversions'])
        for key in oldinv['claims'].keys()&newinv['claims'].keys():
            if len(oldinv['claims'][key])==len(newinv['claims'][key])==1 and oldinv['claims'][key]!=newinv['claims'][key]:
                raise ValueError('continuing player provider identity changed UUID: '+str(key))
        rep=gate.run({},years=years,start_year=year,data_root=stage)
        if (not rep.get('ok') or rep.get('startYear')!=year or rep.get('skipped') or
                any(c['blocked'] for c in rep.get('competitions',[])) or
                rep.get('viewer',{}).get('built')!=rep.get('definitions') or
                rep.get('viewer',{}).get('routeFailed') or rep.get('viewer',{}).get('regionConflicts')):
            raise ValueError('new-cutoff CE gate blocked: '+str(rep.get('error') or 'blocked definition or route'))
    docs={p:b for p,b in final.items() if old.get(p)!=b};docs.update({CLOCK:new_clock,BUILD:new_build})
    guard()
    written=publish_files.publish(docs,root,guard=guard) if apply else 0
    return {'status':'PUBLISHED_REBUILD_REQUIRED' if apply else 'VERIFIED_REPLACEMENT_PREVIEW',
            'year':year,'cutoff':description['cutoff'],'changedFiles':sorted(docs),'written':written,
            'clubChanges':movement,'gate':{'years':years,'checks':rep['checks'],'restores':rep['restores']},
            'scope':'ONE_ACTIVE_MODERN_SOURCE_RELEASE_NOT_WINDOWS_GAMEPLAY'}


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--year',required=True,type=int);p.add_argument('--prepared',required=True,type=Path)
    p.add_argument('--review-file',type=Path);p.add_argument('--apply',action='store_true')
    a=p.parse_args()
    try:
        if a.apply and not a.review_file:raise ValueError('--apply requires complete reviewed cutoff')
        result=(release(ROOT,a.prepared,a.year,json.loads(a.review_file.read_text(encoding='utf-8-sig')),apply=a.apply)
                if a.review_file else describe(ROOT,a.prepared,a.year)[0])
        print(json.dumps(result,ensure_ascii=False,indent=2))
    except (OSError,ValueError,TypeError,KeyError) as e:
        print(json.dumps({'status':'BLOCKED','reason':str(e)},ensure_ascii=False));raise SystemExit(2)


if __name__=='__main__':main()
