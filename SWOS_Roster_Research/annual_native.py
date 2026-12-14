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
from season_config import output_dir, year_value, installed_year
import annual_pool

ROOT=Path(__file__).resolve().parents[1]
SCHEMA='SWOS_ANNUAL_NATIVE_CANDIDATE_1'


def stage(inventory, projection, documents, teams, extras, manifest, year, *,
          pool_doc, pool_index, binding_documents, base_year=2026):
    """Return native-format replacements for explicitly reviewed affected clubs.

    Slot order and shirt numbers are supplied facts, not an assignment policy.
    Existing native player records/UUIDs are carried unchanged except shirts.
    Full membership and ownership evidence stays in the annual projection.
    """
    if projection['state'] not in ('VERIFIED_RESEARCH_PARTIAL','MISSING_REVIEWED_DECISIONS'):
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
    if any('nativePoolBindings' in d for d in binding_documents.values()):
        inventory=annual_pool.bind_registration_inventory(inventory,pool_index,binding_documents,base_year=base_year)
    membership={uid:set(c['players']) for uid,c in inventory['clubs'].items()}
    packed=annual_pool.materialize_bound_records(inventory,pool_index,players,membership)
    affected=set(); reviewed={}
    for r in projection['ready']:
        pid=r['playerUuid']
        if pid not in players or pid in reviewed:
            raise ValueError('new/unbound or duplicate annual identity requires native K/R review')
        native=inventory['players'][pid]
        if (native['placeholder'] or native['bindingState'] not in ('ACTIVE_NATIVE','REVIEWED_POOL') or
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
            if (uid not in owners or uid in selections or row.get('state')!='V' or row.get('cutoff')!=cutoff_day(year).isoformat()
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
    pool_members={c['poolId']:membership[uid] for uid,c in inventory['clubs'].items()
                  if c['bindingState']=='REVIEWED_POOL'}
    mixed_required={inventory['clubs'][uid]['poolId'] for uid in affected if uid not in owners}
    pool_out,pool_ids,pool_people=annual_pool.stage(pool_doc,pool_index,documents,year,
        pool_members=pool_members,required=mixed_required,players=players,packed=packed)
    missing={uid for uid in affected if uid in owners}-set(selections)
    if missing:raise ValueError('missing reviewed full roster order: '+','.join(sorted(missing)))
    if not selections and not pool_ids and not projection['ready']:
        raise ValueError('no reviewed native roster selections')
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
            pid=slot['playerUuid'];p=deepcopy(players[pid]);p['shirt_number']=slot['shirt']
            if pid in packed:annual_pool.require_native_roundtrip(p,packed[pid],slot['shirt'])
            roster.append(p)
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
    return team_out,extra_out,sorted(selections),pool_out,pool_ids,pool_people


def publish(root,year,*,apply=False):
    """Publish an isolated native-format candidate, never active world files."""
    root=Path(root).resolve();year=year_value(year);base_year=installed_year(root)
    if year<=base_year:raise ValueError('future native staging must follow active cutoff')
    compiler=str(ROOT/'tools/data_compiler')
    if compiler not in sys.path:sys.path.insert(0,compiler)
    import publish_files
    import native_clubs
    output=output_dir(root,year)/'annual_delta/native_candidate'
    if output.resolve()!=output:raise ValueError('native candidate path redirected')
    prefix=output.relative_to(root).as_posix()
    guard=publish_files.snapshot_guard(root,('data_json/worlds/2627/teams/*.json',
        'data_json/worlds/2627/squad_extras/*.json','data_json/worlds/2627/competitions/team_files.json',
        'data_json/worlds/2627/'+annual_pool.POOL, 'data_json/worlds/2627/competitions/leagues.json',
        'docs/NATIONAL_ROSTER_SOURCE_MAP_2627.json','sorgenti/src/world.c',prefix+'/**/*.json')+
        tuple(decision_directory(root,y).relative_to(root).as_posix()+'/*.json' for y in range(2027,year+1)))
    inventory=native_inventory(root);projection=plan_edition(root,year,inventory)
    result={'researchYear':year,'baselineYear':base_year,'scope':'NATIVE_FORMAT_CANDIDATE_NOT_GAME_WORLD','path':prefix,'written':0,
            'registrationState':projection['state'],'reviewedRegistrations':len(projection['ready'])}
    if projection['state'] not in ('VERIFIED_RESEARCH_PARTIAL','MISSING_REVIEWED_DECISIONS'):
        return dict(result,status='BLOCKED',reason=projection['state'])
    documents=read_decisions(root,year)
    if not projection['ready'] and any(d.get('nativeRosters') for d in documents.values()):
        return dict(result,status='BLOCKED',reason='MISSING_REVIEWED_NATIVE_REGISTRATIONS')
    base=root/'data_json/worlds/2627'
    def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
    def load(name):return {p.name:read(p) for p in sorted((base/name).glob('*.json'))}
    try:
        pool_doc,pool_index=annual_pool.inventory(root,inventory)
        binding_documents=read_decisions(root,base_year+1)
        teams,extras,team_manifest=load('teams'),load('squad_extras'),read(base/'competitions/team_files.json')
        def plan(p,d,y):
            return stage(inventory,p,d,teams,extras,team_manifest,y,pool_doc=pool_doc,
                         pool_index=pool_index,binding_documents=binding_documents,base_year=base_year)
        if projection['ready'] or any(d.get('nativePoolRosters') for d in documents.values()):
            td,xd,clubs,pool_out,pool_ids,pool_people=plan(projection,documents,year)
        else:
            td,xd,clubs,pool_out,pool_ids,pool_people={},{},[],pool_doc,[],{}
        from annual_membership import stage as stage_membership
        transitions=stage_membership(root,year,inventory,teams,extras,team_manifest,td,xd)
        if not td and not xd and not pool_ids and not transitions:
            return dict(result,status='BLOCKED',reason=projection['state'])
        # Never silently revert a previously reviewed identity or pool roster.
        current={(r['source'],r['sourceId']) for r in projection['ready']}
        for y in range(base_year+1,year):
            earlier=plan_edition(root,y,inventory); prior_docs=read_decisions(root,y)
            if {(r['source'],r['sourceId']) for r in earlier['ready']}-current:
                raise ValueError('MISSING_CURRENT_REVIEW_OF_PRIOR_REGISTRATION')
            if earlier['ready'] or any(d.get('nativePoolRosters') for d in prior_docs.values()):
                _,_,_,_,prior_pools,_=plan(earlier,prior_docs,y)
                if set(prior_pools)-set(pool_ids):raise ValueError('MISSING_CURRENT_REVIEW_OF_PRIOR_POOL_ROSTER')
    except (ValueError,TypeError,KeyError,AttributeError,OSError) as exc:
        return dict(result,status='BLOCKED',reason=str(exc))
    docs={f'{prefix}/{folder}/{file}':native_clubs.encode(d) for folder,group in (('teams',td),('squad_extras',xd)) for file,d in group.items()}
    if pool_ids:docs[prefix+'/'+annual_pool.POOL]=native_clubs.encode(pool_out)
    manifest={'schema':SCHEMA,'researchYear':year,'baselineYear':base_year,'formatWorld':'2627','scope':result['scope'],
              'clubs':clubs,'registrations':projection['ready'],
              'rosterReviews':[r for d in read_decisions(root,year).values() for r in d.get('nativeRosters',[])],
              'baseFiles':{f'{folder}/{file}':hashlib.sha256((base/folder/file).read_bytes()).hexdigest()
                           for folder,group in (('teams',td),('squad_extras',xd)) for file in sorted(group)
                           if (base/folder/file).is_file()},
              'files':{p[len(prefix)+1:]:hashlib.sha256(b).hexdigest() for p,b in sorted(docs.items())}}
    if transitions:
        manifest['clubTransitionReviews']=transitions
        manifest['baseFiles']['competitions/leagues.json']=hashlib.sha256((base/'competitions/leagues.json').read_bytes()).hexdigest()
    if pool_ids:
        manifest['poolIds']=pool_ids
        if pool_people:manifest['poolPersonBindings']=pool_people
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


def release_review(root, year):
    """Activation preflight only. Never overlay a future roster on a past START.

    Reuse the exact candidate planner (including its read set and byte-for-byte
    comparison). A real release requires a complete new cutoff world and a
    matching runtime, not merely a different roster folder.
    """
    import re
    from annual_clubs import review as review_clubs
    root=Path(root).resolve();year=year_value(year)
    candidate=publish(root,year,apply=False)
    clubs=review_clubs(root,year)
    manifest=root/candidate['path']/'manifest.json'
    source=root/'sorgenti/src/world.c'
    match=re.search(r'kFirstYear\[WORLD_COUNT\]\s*=\s*\{\s*1996\s*,\s*(\d+)\s*\}',
                    source.read_text(encoding='utf-8-sig')) if source.is_file() else None
    start=int(match[1]) if match else None
    blockers=[]
    if candidate['status']=='BLOCKED':
        blockers.append({'code':'ROSTER_CANDIDATE_BLOCKED','reason':candidate['reason']})
    elif not manifest.is_file():
        blockers.append({'code':'ROSTER_CANDIDATE_NOT_PUBLISHED'})
    if clubs['state']=='BLOCKED':
        blockers.append({'code':'CLUB_TRANSITION_REVIEW_BLOCKED','count':len(clubs['blocked'])})
    if start!=year:
        blockers.append({'code':'RUNTIME_START_YEAR_MISMATCH','configured':start,'requested':year})
    # The current candidate is a delta of the active roster baseline. It does
    # not include new-START membership, competition cutoff history, fixtures,
    # ranking seeds or the release gate. Never certify it as a complete world.
    blockers.append({'code':'COMPLETE_FUTURE_CUTOFF_WORLD_REQUIRED'})
    blockers.append({'code':'COMPLETE_REVIEWED_CUTOFF_PACKAGE_REQUIRED'})
    return {'status':'BLOCKED','scope':'ACTIVATION_PREFLIGHT_NO_WRITES',
            'researchYear':year,'runtimeStartYear':start,'candidate':candidate,
            'clubTransitionReview':{'state':clubs['state'],'ready':len(clubs['ready']),
                                    'blocked':len(clubs['blocked'])},'blockers':blockers,'written':0}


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
    mixed_selftest()
    membership_selftest()



def mixed_selftest():
    """One reviewed candidate covers both storage directions and pool-to-pool."""
    from tempfile import TemporaryDirectory
    from annual_registration import SCHEMA as DECISION_SCHEMA
    parse,encode=annual_pool.codec()
    with TemporaryDirectory() as td:
        root=Path(td);base=root/'data_json/worlds/2627'
        def put(p,d):
            p.parent.mkdir(parents=True,exist_ok=True);p.write_text(json.dumps(d),encoding='utf-8')
        def packed(label,i):
            return bytes([8,3,i+1])+f'{label} PLAYER {i}'.encode().ljust(23,b'\0')+bytes([(0 if i==0 else 6)<<5,0,4,0x12,0x34,0x56,9,0,0,0,0,0])
        def native(i):
            p=dict(parse(packed('TEAM',i)),uuid='a'+str(i))
            if i in (0,16):p['research']={'source':'TM','source_id':'a'+str(i),'membership_cutoff':'2026-07-01','full_name':'Team player '+str(i),'other_verified_fact':'preserve me'}
            return p
        ps=[native(i) for i in range(17)];h={'country_number':8,'team_ordinal':0,'team_name':'TEAM'}
        put(base/'teams/ENG.json',{'type':'team','country':8,'teams':[{'uuid':'a','checksum':checksum(ps[:16]),'team':h,'players':ps[:16]}]})
        put(base/'squad_extras/ENG.json',{'type':'squad_extras','world':'2627','country':8,'teams':[{'uuid':'a','checksum':checksum(ps[:16]),'team':h,'extra_players':ps[16:]}]})
        put(base/'competitions/team_files.json',{})
        put(root/'docs/NATIONAL_ROSTER_SOURCE_MAP_2627.json',{'records':[{'fifa':'ENG','expanded':{'nationality':8},'source':{'team_file':8}}]})
        def pool(pid):
            return {'pool_id':pid,'key':f'8:{98+pid}','proposed_native_file':8,'proposed_native_ordinal':97+pid,'country':8,
                    'name':'POOL '+str(pid),'native_name':'POOL '+str(pid),'home_pyramid_division':1,'identity_status':'REAL_NAME_REAL_PLAYERS',
                    'administrative_test':False,'roster':{'template':'TEST_ZERO','base_slots':16,
                    'real_players':[{'slot':i,'record':packed('POOL'+str(pid),i).hex()} for i in range(16)],
                    'extra_players':[packed('POOL'+str(pid),16).hex()]}}
        pool_doc={'schema':1,'world':'2627','roster_template':{'id':'TEST_ZERO','player':{'name':'TEST','price':0,'skills':[0]*7,'stats':[0]*4}},'clubs':[pool(1),pool(2)]}
        put(base/annual_pool.POOL,pool_doc)
        _,idx=annual_pool.inventory(root,native_inventory(root));src=[{'ref':'synthetic review'}]
        def bind(pid,slots):
            row=idx[pid]
            return {'poolId':pid,'poolKey':row['poolKey'],'expectedRowSha256':row['expectedRowSha256'],'state':'V',
                    'cutoff':'2026-07-01','membershipEvidence':'synthetic baseline','sources':src,
                    'players':[{'sourceSlot':i,'sha256':row['slots'][i]['sha256'],'source':'TM','sourceId':f'p{pid}-{i}',
                                'fullName':f'Pool {pid} player {i}','identityEvidence':'synthetic identity',
                                'membershipEvidence':'synthetic membership','sources':src} for i in slots]}
        uuid=lambda sid:annual_pool.pool_player_uuid('TM',sid)
        transfers=[('a0','a0','a','POOL:1'),('p1-0',uuid('p1-0'),'POOL:1','a'),
                   ('a16','a16','a','POOL:1'),('p1-16',uuid('p1-16'),'POOL:1','POOL:2'),('p2-16',uuid('p2-16'),'POOL:2','a')]
        reg=lambda uid:{'clubKey':uid,'ownerClubKey':uid,'loan':None}
        def transfer(sid,uid,origin,dest,year):
            return {'state':'V','kind':'CONTINUING','source':'TM','sourceId':sid,'playerUuid':uid,'name':sid,
                    'cutoff':f'{year}-07-01','before':reg(origin),'previousOwnershipEvidence':'synthetic owner',
                    'registration':reg(dest),'events':[{'kind':'TRANSFER','date':f'{year}-06-01','after':reg(dest),'sources':src,'evidence':'synthetic transfer'}],
                    'identityEvidence':'synthetic identity','membershipEvidence':'synthetic membership','sources':src}
        def pick(uid,slot):return {'playerUuid':uid,'shirt':slot+1}
        def roster(pid,replacements,year):
            row=idx[pid]
            return {'poolId':pid,'poolKey':row['poolKey'],'expectedRowSha256':row['expectedRowSha256'],'state':'V','cutoff':f'{year}-07-01',
                    'membershipEvidence':'synthetic full roster','sources':src,'slots':[pick(replacements[i],i) if i in replacements else
                    {'sourceSlot':i,'sha256':row['slots'][i]['sha256'],'shirt':i+1} for i in range(17)]}
        def decision(year,forward):
            first,last=(uuid('p1-0'),uuid('p2-16')) if forward else ('a0','a16')
            return {'schema':DECISION_SCHEMA,'country':'ENG','researchYear':year,'approvedBy':'synthetic',
                    'registrations':[transfer(sid,uid,origin if forward else dest,dest if forward else origin,year) for sid,uid,origin,dest in transfers],
                    'nativeRosters':[{'clubKey':'a','stableClub':'8:1','state':'V','cutoff':f'{year}-07-01','sources':src,'membershipEvidence':'synthetic full roster',
                                     'slots':[pick(first,0)]+[pick('a'+str(i),i) for i in range(1,16)]+[pick(last,16)]}],
                    'nativePoolRosters':[roster(1,{0:'a0' if forward else uuid('p1-0'),16:'a16' if forward else uuid('p1-16')},year),
                                         roster(2,{16:uuid('p1-16') if forward else uuid('p2-16')},year)]}
        d=decision(2027,True);d['nativePoolBindings']=[bind(1,[0,16]),bind(2,[16])]
        f=decision_directory(root,2027)/'ENG.json';put(f,d)
        before={p:p.read_bytes() for p in base.rglob('*.json')}
        for change in ('missing pool','unbound moved','duplicate','wrong hash','missing team','wrong shirt','stale binding'):
            bad=deepcopy(d)
            if change=='missing pool':bad['nativePoolRosters'].pop()
            elif change=='unbound moved':bad['nativePoolRosters'][0]['slots'][1:3]=bad['nativePoolRosters'][0]['slots'][1:3][::-1]
            elif change=='duplicate':bad['nativePoolRosters'][0]['slots'][16]=pick('a0',16)
            elif change=='wrong hash':bad['nativePoolRosters'][0]['slots'][1]['sha256']='stale'
            elif change=='missing team':bad['nativeRosters']=[]
            elif change=='wrong shirt':bad['nativePoolRosters'][0]['slots'][1]['shirt']=1
            else:bad['nativePoolBindings'][0]['players'][0]['sha256']='stale'
            put(f,bad);result=publish(root,2027,apply=True);assert result['status']=='BLOCKED',result
            assert not (root/result['path']).exists()
        put(f,d);preview=publish(root,2027);assert preview['status']=='PREVIEW' and preview['files']==4,preview
        assert publish(root,2027,apply=True)['written']==4
        out=root/preview['path'];read=lambda p:json.loads(p.read_text())
        t=read(out/'teams/ENG.json')['teams'][0];x=read(out/'squad_extras/ENG.json')['teams'][0]
        assert t['players'][0]['uuid']==uuid('p1-0') and encode(t['players'][0])==packed('POOL1',0)
        assert x['extra_players'][0]['uuid']==uuid('p2-16') and encode(x['extra_players'][0])==packed('POOL2',16)
        assert t['checksum']==x['checksum']==checksum(t['players'])
        pools=read(out/annual_pool.POOL)['clubs'];bindings=read(out/'manifest.json')['poolPersonBindings']
        assert bytes.fromhex(pools[0]['roster']['real_players'][0]['record'])==packed('TEAM',0)
        assert bytes.fromhex(pools[0]['roster']['extra_players'][0])==packed('TEAM',16)
        assert bytes.fromhex(pools[1]['roster']['extra_players'][0])==packed('POOL1',16)
        assert bindings['1'][0]['playerUuid']=='a0' and bindings['1'][1]['nativeRecord']==ps[16]
        assert bindings['2'][0]['playerUuid']==uuid('p1-16')
        for pid in (1,2):
            for i in range(1,16):assert pools[pid-1]['roster']['real_players'][i]==pool_doc['clubs'][pid-1]['roster']['real_players'][i]
            for b in bindings[str(pid)]:
                raw=pools[pid-1]['roster']['real_players'][b['slot']]['record'] if b['slot']<16 else pools[pid-1]['roster']['extra_players'][b['slot']-16]
                assert hashlib.sha256(bytes.fromhex(raw)).hexdigest()==b['sha256']
        assert publish(root,2027,apply=True)['status']=='ALREADY_CURRENT'
        world_source=root/'sorgenti/src/world.c';world_source.parent.mkdir(parents=True,exist_ok=True)
        world_source.write_text('static const uint16_t kFirstYear[WORLD_COUNT] = { 1996, 2026 };',encoding='utf-8')
        preflight=release_review(root,2027)
        assert preflight['status']=='BLOCKED' and preflight['runtimeStartYear']==2026 and preflight['written']==0
        assert {b['code'] for b in preflight['blockers']}=={'RUNTIME_START_YEAR_MISMATCH','COMPLETE_FUTURE_CUTOFF_WORLD_REQUIRED','COMPLETE_REVIEWED_CUTOFF_PACKAGE_REQUIRED'}
        assert preflight['candidate']['status']=='PREVIEW'
        f2=decision_directory(root,2028)/'ENG.json';d2=decision(2028,False)
        bad=deepcopy(d2);bad['nativePoolRosters'].pop();put(f2,bad);assert publish(root,2028)['status']=='BLOCKED'
        put(f2,d2);result=publish(root,2028,apply=True);assert result['status']=='PUBLISHED_CANDIDATE',result
        out2=root/result['path']
        assert read(out2/'teams/ENG.json')['teams'][0]['players']==ps[:16]
        assert read(out2/'squad_extras/ENG.json')['teams'][0]['extra_players']==ps[16:]
        assert read(out2/annual_pool.POOL)==pool_doc
        assert publish(root,2028,apply=True)['written']==0
        assert all(p.read_bytes()==b for p,b in before.items())
    print('PASS annual mixed TEAM/EXTRA/POOL: reciprocal and pool-to-pool transfers, 2028 replay, exact packed bytes, UUID metadata, seven negative reviews, no-op and unchanged baseline')

def membership_selftest():
    from tempfile import TemporaryDirectory
    from annual_registration import SCHEMA as DECISION_SCHEMA
    from verified_extra_batch import SKILLS
    from squad_limit_profile import league_id
    with TemporaryDirectory() as td:
        root=Path(td);base=root/'data_json/worlds/2627'
        def put(p,d):
            p.parent.mkdir(parents=True,exist_ok=True);p.write_text(json.dumps(d),encoding='utf-8')
        rows=[]
        for i in range(4):
            uid='club'+str(i)
            ps=[{'uuid':f'{uid}p{j}','player_name':f'PLAYER {uid}{j}','shirt_number':j+1,
                 'position':j%7,'nationality':8,'price':0,**dict.fromkeys(SKILLS,0)} for j in range(16)]
            rows.append({'uuid':uid,'checksum':checksum(ps),'team':{'country_number':8,'team_ordinal':i,
                         'team_name':uid,'league':i//2},'players':ps})
        put(base/'teams/ENG.json',{'type':'team','country':8,'teams':rows})
        put(base/'competitions/team_files.json',{})
        put(base/'competitions/leagues.json',{'leagues':[{'comp':{'type':0,'team_number':8,'comp_id':7},'divisions':[{'teams':2},{'teams':2}]}]})
        put(root/'docs/NATIONAL_ROSTER_SOURCE_MAP_2627.json',{'records':[{'fifa':'ENG','expanded':{'nationality':8},'source':{'team_file':8}}]})
        save=root/'save/AUTO2627.CAR';save.parent.mkdir();save.write_bytes(b'old career fixture, not a real CAR')
        src=[{'ref':'synthetic review'}]
        def membership(y,d):
            return {'state':'V','cutoff':f'{y}-07-01','competitionId':str(league_id((8,7,d))),
                    'pyramid':'ENG','level':d+1,'sources':src,'evidence':'synthetic membership'}
        def move(y,i,a,b):
            uid='club'+str(i)
            return {'state':'V','date':f'{y}-06-20','kind':'PROMOTION' if b<a else 'RELEGATION',
                    'club':{'clubKey':uid,'source':'TM','sourceId':uid,'name':uid},
                    'from':membership(y-1,a),'to':membership(y,b),'sources':src,'evidence':'synthetic decision',
                    'identityEvidence':'synthetic exact binding','outcomeEvidence':'synthetic sporting result','outcomeSources':src}
        def doc(y,transitions):
            return {'schema':DECISION_SCHEMA,'country':'ENG','researchYear':y,'approvedBy':'synthetic',
                    'registrations':[],'leagueTransitions':transitions}
        f=decision_directory(root,2027)/'ENG.json'
        valid=doc(2027,[move(2027,0,0,1),move(2027,2,1,0)])
        def identity(name):
            return {'clubKey':'club1','source':'TM','sourceId':'club1','name':name}
        rename={'state':'V','date':'2027-06-20','kind':'RENAME','sources':src,
                'evidence':'synthetic rename','identityEvidence':'same club',
                'before':[identity('club1')],'after':[identity('Renamed Club')]}
        ext={'uuid':'club1','checksum':rows[1]['checksum'],'team':{k:rows[1]['team'][k] for k in ('country_number','team_ordinal','team_name')},'extra_players':[]}
        put(base/'squad_extras/ENG.json',{'type':'squad_extras','world':'2627','country':8,'teams':[ext]})
        put(f,dict(valid,clubLifecycle=[dict(rename,before=[identity('Wrong club')])]))
        assert publish(root,2027)['status']=='BLOCKED'
        valid['clubLifecycle']=[rename]
        baseline={p:p.read_bytes() for p in base.rglob('*.json')}
        for bad in (doc(2027,valid['leagueTransitions'][:1]),doc(2027,[move(2027,0,1,0),move(2027,2,0,1)]),
                    doc(2027,[move(2027,8,0,1),move(2027,2,1,0)])):
            put(f,bad);assert publish(root,2027,apply=True)['status']=='BLOCKED'
        put(f,valid);preview=publish(root,2027);assert preview['status']=='PREVIEW',preview
        assert publish(root,2027,apply=True)['written']==3
        out=root/preview['path'];data=json.loads((out/'teams/ENG.json').read_text())['teams']
        assert [r['team']['league'] for r in data]==[1,0,0,1]
        assert all(r['players']==old['players'] and r['checksum']==old['checksum'] and r['uuid']==old['uuid'] for r,old in zip(data,rows))
        assert len(json.loads((out/'manifest.json').read_text())['clubTransitionReviews'])==3
        assert data[1]['team']['team_name']=='RENAMED CLUB'
        assert json.loads((out/'squad_extras/ENG.json').read_text())['teams'][0]['team']['team_name']=='RENAMED CLUB'
        # Data-only activation rehearsal: actual native inventory reader, no second EXE.
        from shutil import copytree, copy2
        with TemporaryDirectory() as testdir:
            sandbox=Path(testdir);dest=sandbox/'data_json/worlds/2627'
            copytree(base,dest);(sandbox/'docs').mkdir()
            copy2(root/'docs/NATIONAL_ROSTER_SOURCE_MAP_2627.json',sandbox/'docs')
            copy2(out/'teams/ENG.json',dest/'teams/ENG.json')
            copy2(out/'squad_extras/ENG.json',dest/'squad_extras/ENG.json')
            restored=native_inventory(sandbox)
            assert set(restored['clubs'])=={r['uuid'] for r in rows}
            assert restored['clubs']['club1']['bindingState']=='ACTIVE_NATIVE' and restored['clubs']['club1']['name']=='RENAMED CLUB'
            assert set(restored['players'])=={p['uuid'] for r in rows for p in r['players']}
            assert [r['team']['league'] for r in json.loads((dest/'teams/ENG.json').read_text())['teams']]==[1,0,0,1]
        assert publish(root,2027,apply=True)['status']=='ALREADY_CURRENT'
        f2=decision_directory(root,2028)/'ENG.json';put(f2,doc(2028,[]))
        assert publish(root,2028)['status']=='BLOCKED'
        put(f2,doc(2028,[move(2028,0,1,0),move(2028,2,0,1)]))
        result=publish(root,2028,apply=True);assert result['status']=='PUBLISHED_CANDIDATE',result
        assert json.loads((root/result['path']/'teams/ENG.json').read_text())['teams'][1]['team']['team_name']=='RENAMED CLUB'
        assert all(p.read_bytes()==b for p,b in baseline.items()) and save.read_bytes()==b'old career fixture, not a real CAR'
        assert release_review(root,2027)['status']=='BLOCKED'
    print('PASS annual native league membership: balanced exchange, exact origin, unchanged player data, prior review and preserved baseline')


if __name__=='__main__':selftest()
