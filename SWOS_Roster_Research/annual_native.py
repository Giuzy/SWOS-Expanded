"""Stage reviewed future roster changes in existing TEAM/EXTRA format.

This is an isolated research export, not a future game world, CE activation or
career writer. All affected clubs need explicit full roster order and shirts;
never infer transfers, departures, new UUIDs, TEST slots or missing records.
"""
from copy import deepcopy
from pathlib import Path
import hashlib
import json
import sys

from annual_registration import (plan_edition, read_decisions, decision_directory,
                                 cutoff_day, sources, evidence, club)
from native_identity_review import native_inventory
from native_roster_scope import raw_key, active_rows
from verified_extra_batch import checksum
from season_config import output_dir, year_value
import annual_pool

ROOT=Path(__file__).resolve().parents[1]
SCHEMA='SWOS_ANNUAL_NATIVE_CANDIDATE_1'


def stage(inventory, projection, documents, teams, extras, manifest, year):
    """Return native-format replacements for explicitly reviewed affected clubs.

    Slot order and shirt numbers are supplied facts, not an assignment policy.
    Existing native player records/UUIDs are carried unchanged except shirts.
    Full membership and ownership evidence stays in the annual projection.
    """
    if projection['state']!='VERIFIED_RESEARCH_PARTIAL':
        raise ValueError('verified annual registration data required')
    skipped=active_rows(teams,extras,manifest)
    owners={}; overlays={}; players={}
    for folder, docs in (('TEAM',teams),('EXTRA',extras)):
        for file,doc in docs.items():
            if doc.get('type')!=('team' if folder=='TEAM' else 'squad_extras'):
                raise ValueError('wrong native source type: '+file)
            if folder=='EXTRA' and str(doc.get('world'))!='2627':
                raise ValueError('wrong native EXTRA world: '+file)
            for row in doc['teams']:
                if raw_key(row) in skipped or 80<=row['team']['country_number']<=85:continue
                index=owners if folder=='TEAM' else overlays
                uid=row['uuid']
                if uid in index:raise ValueError('duplicate active native club: '+uid)
                index[uid]=(file,row)
                for p in row['players' if folder=='TEAM' else 'extra_players']:
                    if p['uuid'] in players:raise ValueError('duplicate active player UUID')
                    players[p['uuid']]=p
    if set(players)!=set(inventory['players']) or set(owners)!=set(inventory['clubs']):
        raise ValueError('native source inventory changed')
    membership={uid:set(c['players']) for uid,c in inventory['clubs'].items()}
    affected=set(); reviewed={}
    for r in projection['ready']:
        pid=r['playerUuid']
        if pid not in players or pid in reviewed:
            raise ValueError('new/unbound or duplicate annual identity requires native K/R review')
        native=inventory['players'][pid]
        if (native['placeholder'] or native['bindingState']!='ACTIVE_NATIVE' or
                (native.get('source'),native.get('sourceId'))!=(r['source'],r['sourceId'])):
            raise ValueError('annual native player identity changed: '+pid)
        origin=native['clubKey'];dest=r['registration']['clubKey']
        club(inventory,origin);club(inventory,dest)
        reviewed[pid]=r
        if origin!=dest:
            membership[origin].remove(pid);membership[dest].add(pid)
            affected.update((origin,dest))
    selections={}
    for country,doc in documents.items():
        rosters=doc.get('nativeRosters',[])
        if not isinstance(rosters,list):raise ValueError('nativeRosters must be a list')
        for row in rosters:
            if not isinstance(row,dict):raise ValueError('invalid native roster review')
            uid=row.get('clubKey')
            if (uid in selections or row.get('state')!='V' or row.get('cutoff')!=cutoff_day(year).isoformat()
                    or club(inventory,uid)['country']!=country or row.get('stableClub')!=inventory['clubs'][uid]['stableClub']):
                raise ValueError('duplicate, stale or foreign native roster review')
            sources(row.get('sources'));evidence(row.get('membershipEvidence'))
            slots=row.get('slots')
            if (not isinstance(slots,list) or not 16<=len(slots)<=30 or any(not isinstance(s,dict)
                    or not isinstance(s.get('playerUuid'),str) or type(s.get('shirt')) is not int
                    or not 1<=s['shirt']<=99 for s in slots)):
                raise ValueError('explicit 16..30 native slots and shirts required: '+uid)
            ids=[s['playerUuid'] for s in slots]; shirts=[s['shirt'] for s in slots]
            if len(set(ids))!=len(ids) or set(ids)!=membership[uid] or len(set(shirts))!=len(shirts):
                raise ValueError('native roster membership or shirt conflict: '+uid)
            selections[uid]=row
    missing=affected-set(selections)
    if missing:raise ValueError('missing reviewed full roster order: '+','.join(sorted(missing)))
    if not selections:raise ValueError('no reviewed native roster selections')
    team_out={}; extra_out={}
    for uid,row in sorted(selections.items()):
        file,base=owners[uid];head=base['team'];old_extra=overlays.get(uid)
        if (raw_key(base)!=inventory['clubs'][uid]['stableClub'] or len(base['players'])!=16 or
                checksum(base['players'])!=base['checksum']):raise ValueError('native TEAM witness changed: '+uid)
        if old_extra is not None and (old_extra[0]!=file or old_extra[1]['checksum']!=base['checksum'] or
                any(old_extra[1]['team'].get(k)!=head[k] for k in ('country_number','team_ordinal','team_name'))):
            raise ValueError('native EXTRA witness changed: '+uid)
        roster=[]
        for slot in row['slots']:
            p=deepcopy(players[slot['playerUuid']]);p['shirt_number']=slot['shirt'];roster.append(p)
        target=team_out.setdefault(file,deepcopy(teams[file]))
        out=next(r for r in target['teams'] if r['uuid']==uid and raw_key(r)==raw_key(base))
        out['players']=roster[:16];out['checksum']=checksum(out['players'])
        xd=extra_out.setdefault(file,deepcopy(extras.get(file,{'type':'squad_extras','world':'2627',
            'country':teams[file]['country'],'source_fingerprint':'data-compiler','teams':[]})))
        current=next((r for r in xd['teams'] if r['uuid']==uid and raw_key(r)==raw_key(base)),None)
        new={'uuid':uid,'checksum':out['checksum'],'team':{k:head[k] for k in ('country_number','team_ordinal','team_name')},
             'extra_players':roster[16:]}
        if current is None:xd['teams'].append(new)
        else:current.update(new)
    return team_out,extra_out,sorted(selections)


def publish(root,year,*,apply=False):
    """Publish an isolated native-format candidate, never active world files."""
    root=Path(root).resolve();year=year_value(year)
    if year<2027:raise ValueError('future native staging starts after 2026')
    compiler=str(ROOT/'tools/data_compiler')
    if compiler not in sys.path:sys.path.insert(0,compiler)
    import publish_files
    import native_clubs
    output=output_dir(root,year)/'annual_delta/native_candidate'
    if output.resolve()!=output:raise ValueError('native candidate path redirected')
    prefix=output.relative_to(root).as_posix()
    guard=publish_files.snapshot_guard(root,('data_json/worlds/2627/teams/*.json',
        'data_json/worlds/2627/squad_extras/*.json','data_json/worlds/2627/competitions/team_files.json',
        'data_json/worlds/2627/'+annual_pool.POOL,
        'docs/NATIONAL_ROSTER_SOURCE_MAP_2627.json',prefix+'/**/*.json')+
        tuple(decision_directory(root,y).relative_to(root).as_posix()+'/*.json' for y in range(2027,year+1)))
    inventory=native_inventory(root);projection=plan_edition(root,year,inventory)
    result={'researchYear':year,'scope':'NATIVE_FORMAT_CANDIDATE_NOT_GAME_WORLD','path':prefix,'written':0,
            'registrationState':projection['state'],'reviewedRegistrations':len(projection['ready'])}
    if projection['state'] not in ('VERIFIED_RESEARCH_PARTIAL','MISSING_REVIEWED_DECISIONS'):
        return dict(result,status='BLOCKED',reason=projection['state'])
    # The reviewed registration ledger may already describe a mixed-storage
    # transfer. Packed pool runtime identities are still slot-derived, so never
    # publish only its TEAM half or fabricate a native UUID for the other half.
    if any(r.get('touchesPool') for r in projection['ready']):
        return dict(result,status='BLOCKED',reason='POOL_PERSON_NATIVE_WRITER_NOT_CONNECTED')
    documents=read_decisions(root,year)
    try:
        pool_doc,pool_index=annual_pool.inventory(root,inventory)
        pool_out,pool_ids=annual_pool.stage(pool_doc,pool_index,documents,year)
        for y in range(2027,year):
            _, prior_pools=annual_pool.stage(pool_doc,pool_index,read_decisions(root,y),y)
            if set(prior_pools)-set(pool_ids):raise ValueError('MISSING_CURRENT_REVIEW_OF_PRIOR_POOL_ROSTER')
    except (ValueError,TypeError,KeyError,AttributeError) as exc:
        return dict(result,status='BLOCKED',reason=str(exc))
    if not pool_ids and projection['state']!='VERIFIED_RESEARCH_PARTIAL':
        return dict(result,status='BLOCKED',reason=projection['state'])
    if not projection['ready'] and any(d.get('nativeRosters') for d in documents.values()):
        return dict(result,status='BLOCKED',reason='MISSING_REVIEWED_NATIVE_REGISTRATIONS')
    # A previous reviewed identity cannot disappear and silently revert to 2026.
    current={(r['source'],r['sourceId']) for r in projection['ready']}
    prior=set()
    for y in range(2027,year):
        earlier=plan_edition(root,y,inventory)
        prior.update((r['source'],r['sourceId']) for r in earlier['ready'])
    if prior-current:return dict(result,status='BLOCKED',reason='MISSING_CURRENT_REVIEW_OF_PRIOR_REGISTRATION')
    base=root/'data_json/worlds/2627'
    def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
    def load(name):return {p.name:read(p) for p in sorted((base/name).glob('*.json'))}
    try:
        td,xd,clubs=stage(inventory,projection,documents,load('teams'),load('squad_extras'),
                          read(base/'competitions/team_files.json'),year) if projection['ready'] else ({},{},[])
    except (ValueError,TypeError,KeyError,AttributeError) as exc:
        return dict(result,status='BLOCKED',reason=str(exc))
    docs={f'{prefix}/{folder}/{file}':native_clubs.encode(d) for folder,group in (('teams',td),('squad_extras',xd)) for file,d in group.items()}
    if pool_ids:docs[prefix+'/'+annual_pool.POOL]=native_clubs.encode(pool_out)
    manifest={'schema':SCHEMA,'researchYear':year,'formatWorld':'2627','scope':result['scope'],
              'clubs':clubs,'registrations':projection['ready'],
              'rosterReviews':[r for d in read_decisions(root,year).values() for r in d.get('nativeRosters',[])],
              'baseFiles':{f'{folder}/{file}':hashlib.sha256((base/folder/file).read_bytes()).hexdigest()
                           for folder,group in (('teams',td),('squad_extras',xd)) for file in sorted(group)
                           if (base/folder/file).is_file()},
              'files':{p[len(prefix)+1:]:hashlib.sha256(b).hexdigest() for p,b in sorted(docs.items())}}
    if pool_ids:
        manifest['poolIds']=pool_ids
        manifest['poolRosterReviews']=[r for d in documents.values() for r in d.get('nativePoolRosters',[])]
        manifest['baseFiles'][annual_pool.POOL]=hashlib.sha256((base/annual_pool.POOL).read_bytes()).hexdigest()
    docs[prefix+'/manifest.json']=native_clubs.encode(manifest)
    guard()
    # Do not silently overwrite a different reviewed candidate or leave old files.
    existing={p.relative_to(root).as_posix() for p in output.rglob('*') if p.is_file()}
    if existing and (existing!=set(docs) or any((root/p).read_bytes()!=data for p,data in docs.items())):
        return dict(result,status='BLOCKED',reason='EXISTING_NATIVE_CANDIDATE_DIFFERS')
    if not apply:return dict(result,status='PREVIEW',clubs=clubs,poolIds=pool_ids,files=len(docs))
    written=publish_files.publish(docs,root,guard=guard)
    return dict(result,status='PUBLISHED_CANDIDATE' if written else 'ALREADY_CURRENT',clubs=clubs,poolIds=pool_ids,files=len(docs),written=written)


def selftest():
    from tempfile import TemporaryDirectory
    from annual_registration import SCHEMA as DECISION_SCHEMA
    from verified_extra_batch import SKILLS
    with TemporaryDirectory() as td:
        root=Path(td);base=root/'data_json/worlds/2627'
        def put(p,d):
            p.parent.mkdir(parents=True,exist_ok=True);p.write_text(json.dumps(d),encoding='utf-8')
        def team(cc,uid,n):
            ps=[{'uuid':f'{uid}{i}', 'player_name':f'PLAYER {uid}{i}', 'shirt_number':i+1,
                 'position':i%7,'nationality':n,'price':0,**dict.fromkeys(SKILLS,0)} for i in range(16)]
            ps[0]['research']={'source':'TM','source_id':uid,'membership_cutoff':'2026-07-01'}
            h={'country_number':n,'team_ordinal':0,'team_name':cc}
            r={'uuid':uid,'checksum':checksum(ps),'team':h,'players':ps}
            put(base/'teams'/f'{cc}.json',{'type':'team','country':n,'teams':[r]})
            put(base/'squad_extras'/f'{cc}.json',{'type':'squad_extras','world':'2627','country':n,'teams':[]})
        team('ENG','a',8);team('ITA','b',20)
        put(base/'competitions/team_files.json',{})
        put(root/'docs/NATIONAL_ROSTER_SOURCE_MAP_2627.json',{'records':[
            {'fifa':cc,'expanded':{'nationality':n},'source':{'team_file':n}} for cc,n in (('ENG',8),('ITA',20))]})
        src=[{'ref':'synthetic review'}];reg=lambda uid:{'clubKey':uid,'ownerClubKey':uid,'loan':None}
        def decision(cc,uid,other,n):
            r={'state':'V','kind':'CONTINUING','source':'TM','sourceId':uid,'playerUuid':uid+'0','name':'Player '+uid,
               'cutoff':'2027-07-01','before':reg(uid),'previousOwnershipEvidence':'synthetic owner',
               'registration':reg(other),'events':[{'kind':'TRANSFER','date':'2027-06-01','after':reg(other),
               'sources':src,'evidence':'synthetic transfer'}],'identityEvidence':'synthetic identity',
               'membershipEvidence':'synthetic membership','sources':src}
            ids=[other+'0']+[uid+str(i) for i in range(1,16)]
            roster={'clubKey':uid,'stableClub':f'{n}:1','state':'V','cutoff':'2027-07-01','sources':src,
                    'membershipEvidence':'synthetic roster order','slots':[{'playerUuid':pid,'shirt':i+1} for i,pid in enumerate(ids)]}
            return {'schema':DECISION_SCHEMA,'country':cc,'researchYear':2027,'approvedBy':'synthetic reviewer',
                    'registrations':[r],'nativeRosters':[roster]}
        folder=decision_directory(root,2027);eng=decision('ENG','a','b',8);ita=decision('ITA','b','a',20)
        put(folder/'ENG.json',eng);put(folder/'ITA.json',ita)
        before={p:p.read_bytes() for p in base.rglob('*.json')}
        result=publish(root,2027);assert result['status']=='PREVIEW' and result['files']==5,result
        out=root/result['path'];assert not out.exists()
        assert publish(root,2027,apply=True)['written']==5
        saved={p:p.read_bytes() for p in out.rglob('*') if p.is_file()}
        for cc,uid in (('ENG','b'),('ITA','a')):
            r=json.loads((out/'teams'/f'{cc}.json').read_text())['teams'][0]
            x=json.loads((out/'squad_extras'/f'{cc}.json').read_text())['teams'][0]
            assert r['players'][0]['uuid']==uid+'0' and r['checksum']==x['checksum']==checksum(r['players'])
        assert publish(root,2027,apply=True)['status']=='ALREADY_CURRENT'
        assert all(p.read_bytes()==b for p,b in before.items())
        for change in ('missing','shirt','member','scope','order'):
            bad=deepcopy(eng)
            if change=='missing':bad['nativeRosters']=[]
            elif change=='shirt':bad['nativeRosters'][0]['slots'][1]['shirt']=1
            elif change=='member':bad['nativeRosters'][0]['slots'][0]['playerUuid']='a0'
            elif change=='scope':bad['nativeRosters'][0]['stableClub']='20:1'
            else:bad['nativeRosters'][0]['slots'].reverse()
            put(folder/'ENG.json',bad)
            result=publish(root,2027,apply=True);assert result['status']=='BLOCKED',result
            assert all(p.read_bytes()==b for p,b in saved.items())
        put(folder/'ENG.json',eng)
        assert publish(root,2028)['status']=='BLOCKED'
        assert all(p.read_bytes()==b for p,b in before.items())
    with TemporaryDirectory() as td:
        root=Path(td);base=root/'data_json/worlds/2627'
        team('ENG','a',8)
        put(base/'competitions/team_files.json',{})
        put(root/'docs/NATIONAL_ROSTER_SOURCE_MAP_2627.json',{'records':[{'fifa':'ENG','expanded':{'nationality':8},'source':{'team_file':8}}]})
        def packed(i):return (bytes([8,0,i+1])+('POOL '+str(i)).encode().ljust(23,b'\0')+bytes([(0 if i==0 else 6)<<5])).ljust(38,b'\0').hex()
        pool={'schema':1,'world':'2627','roster_template':{'id':'TEST_ZERO','player':{'name':'TEST','price':0,'skills':[0]*7,'stats':[0]*4}},
              'clubs':[{'pool_id':1,'key':'8:99','proposed_native_file':8,
              'proposed_native_ordinal':98,'country':8,'name':'POOL','native_name':'POOL','home_pyramid_division':1,'identity_status':'REAL_NAME_REAL_PLAYERS',
              'administrative_test':False,'roster':{'template':'TEST_ZERO','base_slots':16,
              'real_players':[{'slot':i,'record':packed(i)} for i in range(16)],'extra_players':[packed(16)]}}]}
        put(base/annual_pool.POOL,pool);before=(base/annual_pool.POOL).read_bytes()
        _,idx=annual_pool.inventory(root,native_inventory(root));old=idx[1];assert not old['issues']
        slots=[{'sourceSlot':i,'sha256':old['slots'][i]['sha256'],'shirt':({1:17,16:2}.get(i,i+1))} for i in range(17)]
        r={'poolId':1,'poolKey':'8:99','expectedRowSha256':old['expectedRowSha256'],'state':'V',
           'cutoff':'2027-07-01','membershipEvidence':'synthetic same roster','sources':[{'ref':'synthetic'}],'slots':slots}
        decision={'schema':DECISION_SCHEMA,'country':'ENG','researchYear':2027,'approvedBy':'synthetic','registrations':[],'nativePoolRosters':[r]}
        file=decision_directory(root,2027)/'ENG.json';put(file,decision)
        preview=publish(root,2027);assert preview['status']=='PREVIEW' and preview['poolIds']==[1] and preview['files']==2,preview
        assert publish(root,2027,apply=True)['written']==2
        candidate=root/preview['path']/annual_pool.POOL;after=json.loads(candidate.read_text())
        changed=bytes.fromhex(after['clubs'][0]['roster']['real_players'][1]['record'])
        assert changed[2]==17 and changed[:2]+changed[3:]==bytes.fromhex(packed(1))[:2]+bytes.fromhex(packed(1))[3:]
        assert publish(root,2027,apply=True)['written']==0 and (base/annual_pool.POOL).read_bytes()==before
        for bad in (dict(r,expectedRowSha256='stale'),dict(r,slots=slots[:-1]),dict(r,slots=[slots[1],slots[0]]+slots[2:]),dict(r,poolKey='8:98')):
            put(file,dict(decision,nativePoolRosters=[bad]));assert publish(root,2027,apply=True)['status']=='BLOCKED'
        put(file,dict(decision,nativeRosters=[{'clubKey':'a'}]));assert publish(root,2027)['status']=='BLOCKED'
        put(file,decision);assert publish(root,2028)['status']=='BLOCKED'
        assert (base/annual_pool.POOL).read_bytes()==before
    print('PASS annual packed pool candidate: exact slot witness, preserved slot identities, candidate-only publication/no-op, stale and incomplete blocked')
    print('PASS annual native candidate: explicit transfer swap, stable UUIDs, checksum, preview, publication, no-op and blocked incomplete/revised data')


if __name__=='__main__':selftest()
