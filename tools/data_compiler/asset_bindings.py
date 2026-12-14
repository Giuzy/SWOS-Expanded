"""Derived local crest assets from explicit canonical decisions, never name joins.

No UI or sporting reader is changed. The manifest is a technical projection
for the future approved renderer; original source images remain untouched.
"""
import json
import sys
from pathlib import Path
from copy import deepcopy
from collections import Counter
import publish_files
import verified_inputs

ROOT=Path(__file__).resolve().parents[2]
DEST='assets/crests/2627'
SCHEMA='SWOS_NATIVE_CREST_BINDINGS_1'


def read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def native_targets(root,country):
    """Existing active native identity only: no allocation or guest aliases."""
    folder=str(ROOT/'SWOS_Roster_Research')
    if folder not in sys.path:sys.path.insert(0,folder)
    from native_roster_scope import raw_key, active_rows, national_scope
    world=root/'data_json/worlds/2627'; base=world/'competitions'
    docs={p:read(p) for p in (world/'teams').glob('*.json')}
    manifest=read(base/'team_files.json') if (base/'team_files.json').is_file() else {}
    skipped=active_rows(docs,{},manifest)
    _,associations=national_scope(read(root/'docs/NATIONAL_ROSTER_SOURCE_MAP_2627.json')['records'],manifest)
    targets={}
    for doc in docs.values():
        for row in doc['teams']:
            raw=raw_key(row)
            if raw in skipped or associations.get(row['team']['country_number'])!={country}:continue
            if row['team']['country_number'] in range(80,86):continue
            targets['club:'+row['uuid']]={'stableClub':raw,'uuid':row['uuid']}
    for row in read(base/'ce_competitions.json')['competitions']:
        if associations.get(row.get('country'))=={country} and isinstance(row.get('packet_key'),str):
            targets['ce:'+str(row['id'])]={'ceId':row['id'],'packetKey':row['packet_key']}
    for row in read(base/'leagues.json')['leagues']:
        c=row['comp']
        if c.get('type')!=0 or associations.get(c['team_number'])!={country}:continue
        for d in range(len(row['divisions'])):
            key='league:%d:%d:%d'%(c['team_number'],c['comp_id'],d)
            targets[key]={'leagueId':row['id'],'countryNumber':c['team_number'],'compId':c['comp_id'],'division':d}
    return targets


def plan(root,country,bindings,targets,manifest,read_section):
    """Accept only V bindings to a known native target, without replacing valid assets."""
    from efem_assets import stored_crest, stored_competition_crest
    from country_data import ROSTER
    if manifest.get('schema')!=SCHEMA or manifest.get('world')!='2627' or not isinstance(manifest.get('bindings'),dict):
        raise ValueError('Invalid native crest manifest')
    result=deepcopy(manifest);docs={};lines=[]
    counts=Counter(b.get('key') for b in bindings if isinstance(b,dict) and isinstance(b.get('key'),str))
    for b in bindings:
        try:
            if not isinstance(b,dict) or not isinstance(b.get('key'),str):
                raise ValueError('invalid asset binding')
            key=b['key']
            if counts[key]!=1 or key not in targets:
                raise ValueError('ambiguous or unresolved native target')
            if not verified_inputs.same_value(b.get('identity'),targets[key]):
                raise ValueError('native target identity changed')
            field=verified_inputs.materialize({'fields':{'crest':b['crest']}},read_section)['fields']['crest']
            if not verified_inputs.valid_v(field):raise ValueError('crest not verified')
            value=field['value']; cid=value['sourceId']; rel=value['crestFile']; digest=value['crestSha256']
            if not isinstance(value.get('source'),str) or not value['source'].strip() or not isinstance(cid,str) or not cid.isdigit():
                raise ValueError('invalid source identity')
            validator=stored_crest if key.startswith('club:') else stored_competition_crest
            if not validator(root/ROSTER,rel,digest,country,cid):
                raise ValueError('local source raster missing, wrong owner or corrupt')
            source=(root/ROSTER/rel).resolve()
            data=source.read_bytes()
            # Exact source bytes again after validating the file, not just its name.
            import hashlib
            if hashlib.sha256(data).hexdigest()!=digest:raise ValueError('local raster changed')
            destination=DEST+'/images/'+digest+source.suffix
            entry={'country':country,'identity':targets[key],'source':value['source'],'sourceId':cid,
                   'file':destination,'sha256':digest,'sources':deepcopy(field['sources'])}
            old=result['bindings'].get(key)
            if old is not None and not verified_inputs.same_value(old,entry):
                raise ValueError('existing asset binding differs; preserve and review')
            p=root/destination
            if p.exists() and p.read_bytes()!=data:raise ValueError('existing asset bytes differ; preserve')
            if not p.exists():docs[destination]=data
            result['bindings'][key]=entry
            lines.append(('ALREADY_CURRENT ' if old==entry and p.is_file() else 'READY ')+key)
        except (ValueError,TypeError,KeyError,OSError,AttributeError) as exc:
            lines.append('BLOCKED '+str(b.get('key','?') if isinstance(b,dict) else '?')+': '+str(exc))
    if result!=manifest:docs[DEST+'/manifest.json']=result
    return docs,lines


def run(root,country,apply,domains):
    import country_operational
    from country_data import ROSTER
    root=Path(root).resolve()
    # No approved source mapping => no asset publication, no empty manifest.
    approval=country_operational.approval(root,country) or {}
    if not approval.get('crestBindings'):return []
    guard=publish_files.snapshot_guard(root,publish_files.CE_READ_SET+(
        ROSTER+'/crests/**/*',ROSTER+'/competition_crests/**/*',DEST+'/**/*')) if apply else None
    approval=country_operational.approval(root,country) or {}
    bindings=approval.get('crestBindings',[])
    if not isinstance(bindings,list):raise ValueError('crestBindings must be a list')
    bindings=[b for b in bindings if not isinstance(b,dict) or
              (('K' in domains and str(b.get('key','')).startswith('club:')) or
               ('C' in domains and not str(b.get('key','')).startswith('club:')))]
    if not bindings:return []
    mf=root/DEST/'manifest.json'
    manifest=read(mf) if mf.exists() else {'schema':SCHEMA,'world':'2627','bindings':{}}
    docs,lines=plan(root,country,bindings,native_targets(root,country),manifest,
                    lambda section:country_operational.section(root,country,'2627',section)['data'])
    written=publish_files.publish(docs,root,guard=guard) if apply and docs else 0
    return ['CREST '+line for line in lines]+['RESULT CREST | files planned=%d | written=%d | renderer not connected'%(len(docs),written)]


def selftest():
    from tempfile import TemporaryDirectory
    from country_data import ROSTER
    from hashlib import sha256
    import struct,zlib
    def chunk(tag,raw):
        return struct.pack('>I',len(raw))+tag+raw+struct.pack('>I',zlib.crc32(tag+raw)&0xffffffff)
    png=b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('>IIBBBBB',1,1,8,2,0,0,0))+chunk(b'IDAT',zlib.compress(b'\0\0\0\0'))+chunk(b'IEND',b'')
    with TemporaryDirectory() as td:
        root=Path(td);digest=sha256(png).hexdigest();rel='crests/ECU/42/'+digest+'.png'
        p=root/ROSTER/rel;p.parent.mkdir(parents=True);p.write_bytes(png)
        targets={'club:a':{'stableClub':'50:1','uuid':'a'}}
        row={'key':'club:a','identity':deepcopy(targets['club:a']),'crest':{'state':'V','sources':[{'ref':'synthetic review'}],
             'value':{'source':'EFEM','sourceId':'42','crestFile':rel,'crestSha256':digest}}}
        mf={'schema':SCHEMA,'world':'2627','bindings':{}}
        docs,lines=plan(root,'ECU',[row],targets,mf,lambda _:None)
        assert len(docs)==2 and lines==['READY club:a'] and not mf['bindings']
        assert publish_files.publish(docs,root)==2
        docs,lines=plan(root,'ECU',[row],targets,read(root/DEST/'manifest.json'),lambda _:None)
        assert not docs and lines==['ALREADY_CURRENT club:a']
        bad=deepcopy(row);bad['identity']['uuid']='other'
        assert not plan(root,'ECU',[bad],targets,mf,lambda _:None)[0]
        assert not plan(root,'ITA',[row],targets,mf,lambda _:None)[0]
        assert not plan(root,'ECU',[row,row],targets,mf,lambda _:None)[0]
    print('PASS native crest projection: exact identity, local bytes, no-op, wrong owner and duplicates')
