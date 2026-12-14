"""Compile explicitly reviewed inter-edition registration facts, offline only.

This is a research projection, not the CE career transfer engine. No active
TEAM/EXTRA/POOL/CE or CAR writer; unknown ownership and absence of an observation
never establish a transfer or a loan return.
"""
from copy import deepcopy
from collections import Counter
from datetime import date
import re
import json
from pathlib import Path

from roster_import_guards import source_key
from season_config import year_value, installed_year

SCHEMA='SWOS_ANNUAL_COUNTRY_DECISIONS_1'


def day(value):
    if not isinstance(value,str) or not re.fullmatch(r'\d{4}-\d{2}-\d{2}',value):
        raise ValueError('explicit civil date required')
    return date.fromisoformat(value)


def cutoff_day(year):
    return date(year_value(year),7,1)


def evidence(value):
    if not isinstance(value,str) or not value.strip():raise ValueError('missing reviewed evidence')


def sources(value):
    if not isinstance(value,list) or not value or any(not isinstance(s,dict) or not any(
            isinstance(s.get(k),str) and s[k].strip() for k in ('url','ref')) for s in value):
        raise ValueError('missing reviewed sources')


def club(inventory,key):
    row=inventory['clubs'].get(key) if isinstance(key,str) else None
    if not row or not row.get('country') or row.get('bindingState') not in ('ACTIVE_NATIVE','REVIEWED_POOL'):
        raise ValueError('unresolved exact native club: '+str(key))
    return row


def registration(inventory,value):
    if not isinstance(value,dict) or set(value)!={'clubKey','ownerClubKey','loan'}:
        raise ValueError('registration needs explicit club, owner and loan fields')
    registered=club(inventory,value['clubKey'])
    owner=value['ownerClubKey'];loan=value['loan']
    if owner is not None:club(inventory,owner)
    if loan is None:
        if owner is not None and owner!=registered['clubKey']:
            raise ValueError('different owner requires explicit loan evidence')
    else:
        if (not isinstance(loan,dict) or set(loan)!={'start','end'} or owner is None or
                owner==registered['clubKey']):raise ValueError('unresolved loan owner/registration')
        start=day(loan['start'])
        if loan['end'] is not None and day(loan['end'])<start:raise ValueError('loan end before start')
    return deepcopy(value)


def baseline(inventory,base_year=2026):
    """Only exact linked identities with a witnessed active cutoff are a seed."""
    cutoff=cutoff_day(base_year).isoformat()
    result={}
    for key,owners in inventory['claims'].items():
        if len(owners)!=1:continue
        p=inventory['players'][owners[0]]
        if (p.get('membershipCutoff')!=cutoff or p.get('placeholder') or
                p.get('bindingState') not in ('ACTIVE_NATIVE','REVIEWED_POOL') or not p.get('country')):continue
        result[key]={'source':key[0],'sourceId':key[1],'playerUuid':p['playerUuid'],
                     'name':p.get('fullName') or p['nativeName'],'cutoff':cutoff,
                     'registration':{'clubKey':p['clubKey'],'ownerClubKey':None,'loan':None},
                     'ownershipState':'UNKNOWN'}
    return result


def event_step(inventory,before,event,when):
    sources(event.get('sources'));evidence(event.get('evidence'))
    after=registration(inventory,event.get('after'));kind=event.get('kind')
    a,b=before,after
    if kind=='TRANSFER':
        if a['clubKey']==b['clubKey'] or a['loan'] is not None or b['loan'] is not None or b['ownerClubKey']!=b['clubKey']:
            raise ValueError('transfer registration/ownership conflict; unresolved loans require review')
    elif kind=='LOAN_START':
        if (a['loan'] is not None or a['ownerClubKey']!=a['clubKey'] or b['loan'] is None or
                b['clubKey']==a['clubKey'] or b['ownerClubKey']!=a['clubKey'] or day(b['loan']['start'])!=when):
            raise ValueError('loan start owner, clubs or date conflict')
    elif kind=='LOAN_RETURN':
        if (a['loan'] is None or when<day(a['loan']['start']) or b['loan'] is not None or
                b['clubKey']!=a['ownerClubKey'] or b['ownerClubKey']!=a['ownerClubKey']):
            raise ValueError('loan return requires explicit previous loan and owner')
    else:raise ValueError('unsupported registration event: '+str(kind))
    return after


def one(inventory,previous,year,country,row):
    """One reviewed cutoff record; intermediate events are explicit facts."""
    key=source_key(row.get('source'),row.get('sourceId'))
    if key is None or row.get('state')!='V':raise ValueError('unverified player identity')
    sources(row.get('sources'));evidence(row.get('identityEvidence'));evidence(row.get('membershipEvidence'))
    target=cutoff_day(year);prior=cutoff_day(year-1)
    if day(row.get('cutoff'))!=target:raise ValueError('wrong target cutoff')
    final=registration(inventory,row.get('registration'))
    if final['loan']:
        if day(final['loan']['start'])>target:raise ValueError('loan starts after cutoff')
        if final['loan']['end'] is not None and day(final['loan']['end'])<target:
            raise ValueError('loan expiry before cutoff; actual return or extension needs evidence')
    events=row.get('events')
    if not isinstance(events,list):raise ValueError('explicit event list required')
    name=row.get('name');evidence(name)
    if previous is None:
        # A missing source ID is not a new person. Only an explicit reviewed
        # new identity may enter this future *research* projection, no UUID allocation.
        if (row.get('kind')!='NEW_REGISTRATION' or row.get('playerUuid') is not None or
                key in inventory['claims'] or row.get('before') is not None or events):
            raise ValueError('missing previous verified cutoff or new identity decision')
        evidence(row.get('newIdentityEvidence'))
        if club(inventory,final['clubKey'])['country']!=country:raise ValueError('wrong new registration country')
    else:
        if row.get('kind')!='CONTINUING' or previous['cutoff']!=prior.isoformat() or row.get('playerUuid')!=previous['playerUuid']:
            raise ValueError('previous cutoff/player identity mismatch')
        before=registration(inventory,row.get('before'))
        old=previous['registration']
        if before['clubKey']!=old['clubKey'] or club(inventory,old['clubKey'])['country']!=country:
            raise ValueError('wrong previous registration/country')
        if previous.get('ownershipState')=='UNKNOWN':
            if before!=old:evidence(row.get('previousOwnershipEvidence'))
            if before['loan'] and day(before['loan']['start'])>prior:raise ValueError('previous loan starts after previous cutoff')
        elif before!=old:raise ValueError('previous verified ownership/loan changed')
        last=prior;current=before
        for event in events:
            when=day(event.get('date'))
            if not last<when<=target:raise ValueError('events must be ordered within edition, not after cutoff')
            current=event_step(inventory,current,event,when);last=when
        if current!=final:raise ValueError('cutoff registration differs from reviewed event chain')
    result = {'source':key[0],'sourceId':key[1],'name':name,'playerUuid':row.get('playerUuid'),
            'cutoff':target.isoformat(),'registration':final,'ownershipState':'VERIFIED' if final['ownerClubKey'] else 'UNKNOWN',
            'decisionCountry':country,'registrationCountry':club(inventory,final['clubKey'])['country'],
            'before':deepcopy(row.get('before')),'previousOwnershipEvidence':row.get('previousOwnershipEvidence'),
            'newIdentityEvidence':row.get('newIdentityEvidence'),
            'events':deepcopy(events),'sources':deepcopy(row['sources']),'identityEvidence':row['identityEvidence'],
            'membershipEvidence':row['membershipEvidence'],'scope':'VERIFIED_EDITION_RESEARCH_NOT_RUNTIME_MOVE'}
    # Preserve the storage boundary across later editions and intermediate loans.
    registrations = [final, row.get('before')] + [ev.get('after') for ev in events]
    if (previous and previous.get('touchesPool')) or any(
            club(inventory, r[k]).get('bindingState') == 'REVIEWED_POOL'
            for r in registrations if r is not None
            for k in ('clubKey', 'ownerClubKey') if r[k] is not None):
        result['touchesPool'] = True
    return result


def project(inventory,previous,year,documents,*,historical_keys=()):
    """Compile a whole edition. Duplicate provider claims block all claimants."""
    year=year_value(year)
    if year<2027:raise ValueError('annual decisions start after 2026')
    records=[]
    for country,doc in sorted(documents.items()):
        if (not re.fullmatch(r'[A-Z]{3}',country) or not isinstance(doc,dict) or doc.get('schema')!=SCHEMA or
                doc.get('researchYear')!=year or doc.get('country')!=country or not isinstance(doc.get('registrations'),list)):
            raise ValueError('invalid annual decision document: '+country)
        evidence(doc.get('approvedBy'))
        for row in doc['registrations']:
            if not isinstance(row,dict):raise ValueError('invalid reviewed registration row')
            records.append((country,row))
    counts=Counter(source_key(r.get('source'),r.get('sourceId')) for _,r in records)
    ready={};blocked=[]
    for country,row in records:
        key=source_key(row.get('source'),row.get('sourceId'))
        try:
            if key is None or counts[key]!=1:raise ValueError('invalid or competing annual provider claims')
            if key in historical_keys and row.get('kind')=='NEW_REGISTRATION':
                raise ValueError('previously known identity cannot be declared new')
            ready[key]=one(inventory,previous.get(key),year,country,row)
        except (ValueError,TypeError,KeyError,AttributeError) as exc:
            blocked.append({'country':country,'source':row.get('source'),'sourceId':row.get('sourceId'),'reason':str(exc)})
    return ready,blocked


def decision_directory(root,year):
    year=year_value(year)
    if year<2027:raise ValueError('annual decisions start after 2026')
    return Path(root)/'docs/competition_research/closure/countries'/f'{year%100:02d}{(year+1)%100:02d}'


def read_decisions(root,year):
    root=Path(root).resolve();folder=decision_directory(root,year)
    if not folder.resolve().is_relative_to(root):raise ValueError('annual decision directory outside repository')
    documents={}
    for path in sorted(folder.glob('*.json')):
        if not re.fullmatch(r'[A-Z]{3}',path.stem) or not path.resolve().is_relative_to(root):
            raise ValueError('invalid annual decision path: '+str(path))
        documents[path.stem]=json.loads(path.read_text(encoding='utf-8-sig'))
    return documents


def plan_edition(root,year,inventory):
    """Replay explicit reviewed snapshots, never previously derived output."""
    year=year_value(year);base_year=installed_year(root)
    if year<=base_year:raise ValueError('annual decisions must follow active cutoff')
    result={'researchYear':year,'baselineYear':base_year,'scope':'PARTIAL_REVIEWED_RESEARCH_NOT_GAME_WORLD',
            'seedCount':0,'inputCountries':[],'ready':[],'blocked':[],'priorIssues':[]}
    if inventory is None:return dict(result,state='MISSING_NATIVE_BASELINE')
    import annual_pool
    for edition in range(base_year+1,year+1):
        documents=read_decisions(root,edition)
        if edition == base_year+1:
            try:
                inventory = annual_pool.registration_inventory(root, inventory, documents, base_year=base_year)
            except (ValueError, TypeError, KeyError, AttributeError) as exc:
                return dict(result, state='BLOCKED', blocked=[{'reason':str(exc)}])
            previous=baseline(inventory,base_year);history=set(inventory['claims']);result['seedCount']=len(previous)
        elif any('nativePoolBindings' in d for d in documents.values()):
            return dict(result, state='BLOCKED', blocked=[{'reason':'pool baseline bindings belong to the first review after the active cutoff'}])
        ready,blocked=project(inventory,previous,edition,documents,historical_keys=history)
        for doc in documents.values():
            history.update(source_key(r.get('source'),r.get('sourceId')) for r in doc['registrations'])
        if edition<year:
            if blocked:result['priorIssues'].append({'researchYear':edition,'blocked':blocked})
        else:
            result.update(inputCountries=sorted(documents),ready=[ready[k] for k in sorted(ready)],blocked=blocked)
        previous=ready
    result['state']=('BLOCKED' if result['blocked'] or result['priorIssues'] else
                     'VERIFIED_RESEARCH_PARTIAL' if result['ready'] else 'MISSING_REVIEWED_DECISIONS')
    return result


def country_projection(plan,country):
    return dict(plan,ready=[r for r in plan['ready'] if country in (r['decisionCountry'],r['registrationCountry'])],
                blocked=[r for r in plan['blocked'] if r.get('country') in (None,country)])


def publish_edition(root,year,*,apply=False,inventory_reader=None):
    """Publish only a derived verified research projection, never a game world.

    Replay the complete edition from explicit decisions. Do not overwrite a
    previous valid projection on missing/blocked input. The output is not an
    input to next year's plan, and is not a complete roster or transfer ledger.
    """
    import sys
    from season_config import output_dir
    from native_identity_review import native_inventory
    root=Path(root).resolve();year=year_value(year);base_year=installed_year(root)
    if year<=base_year:raise ValueError('annual decisions must follow active cutoff')
    compiler=str(Path(__file__).resolve().parents[1]/'tools/data_compiler')
    if compiler not in sys.path:sys.path.insert(0,compiler)
    import publish_files
    pattern=('data_json/worlds/2627/teams/*.json','data_json/worlds/2627/squad_extras/*.json',
             'data_json/worlds/2627/competitions/team_files.json','data_json/worlds/2627/competitions/bottom_pools.json',
             'docs/NATIONAL_ROSTER_SOURCE_MAP_2627.json','sorgenti/src/world.c')
    pattern+=tuple(decision_directory(root,y).relative_to(root).as_posix()+'/*.json' for y in range(base_year+1,year+1))
    target=output_dir(root,year)/'annual_delta/verified_registration.json'
    if target.resolve()!=target:raise ValueError('annual projection path must not be redirected')
    rel=target.relative_to(root).as_posix()
    guard=publish_files.snapshot_guard(root,pattern+(rel,))
    plan=plan_edition(root,year,(inventory_reader or native_inventory)(root))
    guard()
    if plan['state']!='VERIFIED_RESEARCH_PARTIAL':
        return dict(plan,publication='NOT_PUBLISHED',path=rel,written=0)
    projection=dict(plan,schema='SWOS_ANNUAL_VERIFIED_REGISTRATION_1',derived=True)
    if target.is_file():
        old=json.loads(target.read_text(encoding='utf-8-sig'))
        if old.get('schema')!=projection['schema'] or old.get('researchYear')!=year or old.get('derived') is not True:
            raise ValueError('unrecognized existing annual projection; preserve and review')
    if not apply:return dict(plan,publication='PREVIEW',path=rel,written=0)
    written=publish_files.publish({rel:projection},root,guard=guard)
    return dict(plan,publication='PUBLISHED' if written else 'ALREADY_CURRENT',path=rel,written=written)


def selftest():
    def c(uid,cc):return {'clubKey':uid,'country':cc,'bindingState':'ACTIVE_NATIVE'}
    inv={'clubs':{'a':c('a','ENG'),'b':c('b','ITA')},'players':{},'claims':{}}
    key=('TM','1');src=[{'ref':'synthetic reviewed evidence'}]
    permanent=lambda uid:{'clubKey':uid,'ownerClubKey':uid,'loan':None}
    initial={key:{'source':'TM','sourceId':'1','playerUuid':'p','cutoff':'2026-07-01',
                  'registration':{'clubKey':'a','ownerClubKey':None,'loan':None},'ownershipState':'UNKNOWN'}}
    loan={'clubKey':'b','ownerClubKey':'a','loan':{'start':'2027-01-01','end':'2027-06-30'}}
    def ev(kind,day,after):return {'kind':kind,'date':day,'after':after,'sources':src,'evidence':'synthetic'}
    row={'state':'V','kind':'CONTINUING','source':'TM','sourceId':'1','playerUuid':'p','name':'Player','cutoff':'2027-07-01',
         'before':permanent('a'),'previousOwnershipEvidence':'synthetic owner','registration':permanent('a'),
         'events':[ev('LOAN_START','2027-01-01',loan),ev('LOAN_RETURN','2027-06-30',permanent('a'))],
         'identityEvidence':'synthetic','membershipEvidence':'synthetic cutoff','sources':src}
    def doc(rows,cc='ENG',year=2027):return {'schema':SCHEMA,'researchYear':year,'country':cc,'approvedBy':'synthetic','registrations':rows}
    original=deepcopy((inv,initial,row));ready,bad=project(inv,initial,2027,{'ENG':doc([row])})
    assert not bad and ready[key]['registration']==permanent('a') and (inv,initial,row)==original
    still_loan=dict(row,events=row['events'][:1],registration=loan)
    assert project(inv,initial,2027,{'ENG':doc([still_loan])})[1] # expired loan is unresolved, never an inferred return
    active_loan=dict(loan,loan=dict(loan['loan'],end='2027-12-31'))
    still_loan=dict(row,events=[ev('LOAN_START','2027-01-01',active_loan)],registration=active_loan)
    assert project(inv,initial,2027,{'ENG':doc([still_loan])})[0][key]['registration']==active_loan
    assert project(inv,initial,2027,{'ENG':doc([dict(row,events=row['events'][:1])])})[1]
    assert project(inv,initial,2027,{'ENG':doc([row,row])})[1]
    assert project(inv,initial,2027,{'ITA':doc([row],'ITA')})[1]
    future=dict(row,cutoff='2028-07-01',events=[ev('TRANSFER','2028-02-01',permanent('b'))],registration=permanent('b'))
    assert project(inv,initial,2028,{'ENG':doc([future],year=2028)})[1]
    after,bad=project(inv,ready,2028,{'ENG':doc([future],year=2028)})
    assert not bad and after[key]['registration']==permanent('b')
    new=dict(row,kind='NEW_REGISTRATION',sourceId='2',playerUuid=None,before=None,events=[],newIdentityEvidence='synthetic new identity')
    assert project(inv,initial,2027,{'ENG':doc([new])})[0][('TM','2')]['playerUuid'] is None
    from tempfile import TemporaryDirectory
    with TemporaryDirectory() as temp:
        folder=decision_directory(temp,2027);folder.mkdir(parents=True)
        (folder/'ENG.json').write_text(json.dumps(doc([new])),encoding='utf-8')
        first=plan_edition(temp,2027,inv)
        assert first['state']=='VERIFIED_RESEARCH_PARTIAL' and len(first['ready'])==1
        folder2=decision_directory(temp,2028);folder2.mkdir(parents=True)
        (folder2/'ENG.json').write_text(json.dumps(doc([dict(new,cutoff='2028-07-01')],year=2028)),encoding='utf-8')
        assert plan_edition(temp,2028,inv)['state']=='BLOCKED'
        assert plan_edition(temp,2029,inv)['priorIssues']
        assert not country_projection(first,'ITA')['ready']
        assert plan_edition(temp,2027,None)['state']=='MISSING_NATIVE_BASELINE'
        preview=publish_edition(temp,2027,inventory_reader=lambda _:inv)
        target=Path(temp)/preview['path']
        assert preview['publication']=='PREVIEW' and not target.exists()
        assert publish_edition(temp,2027,apply=True,inventory_reader=lambda _:inv)['written']==1
        saved=target.read_bytes();mtime=target.stat().st_mtime_ns
        assert publish_edition(temp,2027,apply=True,inventory_reader=lambda _:inv)['publication']=='ALREADY_CURRENT'
        assert target.read_bytes()==saved and target.stat().st_mtime_ns==mtime
        (folder/'ENG.json').write_text(json.dumps(doc([new,new])),encoding='utf-8')
        assert publish_edition(temp,2027,apply=True,inventory_reader=lambda _:inv)['publication']=='NOT_PUBLISHED'
        assert target.read_bytes()==saved
        (folder/'ENG.json').write_text(json.dumps(doc([new])),encoding='utf-8')
        def changed(_):
            (folder/'ENG.json').write_text(json.dumps(doc([new,new])),encoding='utf-8')
            return inv
        try:publish_edition(temp,2027,apply=True,inventory_reader=changed)
        except OSError:pass
        else:raise AssertionError('changed annual input accepted')
        assert target.read_bytes()==saved
    # Synthetic exact pool witness: same registration/event code in both directions.
    from annual_pool import bind_registration_inventory, pool_player_uuid
    index={1:{'country':'ENG','poolKey':'8:99','rawClub':'8:99','name':'Pool',
              'expectedRowSha256':'rowhash','issues':[],
              'slots':{0:{'name':'POOL PERSON','shirt':1,'sha256':'recordhash'}}}}
    ni=deepcopy(inv)
    ni['clubs']['a']['stableClub']='8:1';ni['clubs']['b']['stableClub']='20:1'
    ni['players']['p']={'playerUuid':'p','clubKey':'a','country':'ENG','nativeName':'Player',
                       'bindingState':'ACTIVE_NATIVE','membershipCutoff':'2026-07-01'}
    ni['claims'][key]=['p']
    binding={'poolId':1,'poolKey':'8:99','expectedRowSha256':'rowhash','state':'V',
             'cutoff':'2026-07-01','membershipEvidence':'synthetic club','sources':src,
             'players':[{'sourceSlot':0,'sha256':'recordhash','source':'TM','sourceId':'2',
                         'identityEvidence':'synthetic person','membershipEvidence':'synthetic cutoff',
                         'sources':src,'fullName':'Pool Person'}]}
    bd={'ENG':dict(doc([]),nativePoolBindings=[binding])}
    snapshot=deepcopy(ni)
    mixed=bind_registration_inventory(ni,index,bd)
    pid=pool_player_uuid('TM','2')
    assert ni==snapshot and mixed['players'][pid]['clubKey']=='POOL:1'
    seed=baseline(mixed)
    def transfer_row(source_id,uid,origin,dest):
        return dict(row,sourceId=source_id,playerUuid=uid,before=permanent(origin),
                    registration=permanent(dest),events=[ev('TRANSFER','2027-06-01',permanent(dest))])
    two=[transfer_row('1','p','a','POOL:1'),transfer_row('2',pid,'POOL:1','b')]
    ready,bad=project(mixed,seed,2027,{'ENG':doc(two)})
    assert not bad and len(ready)==2 and all(r['touchesPool'] for r in ready.values())
    assert ready[('TM','2')]['playerUuid']==pid and ready[key]['registration']['clubKey']=='POOL:1'
    for patch in ({'expectedRowSha256':'stale'}, {'players':binding['players']*2},
                  {'players':[dict(binding['players'][0],sourceId='1')]},
                  {'players':[dict(binding['players'][0],sha256='stale')]}):
        try:bind_registration_inventory(ni,index,{'ENG':dict(doc([]),nativePoolBindings=[dict(binding,**patch)])})
        except ValueError:pass
        else:raise AssertionError('unsafe pool binding accepted')
    assert ni==snapshot
    later=dict(two[1],cutoff='2028-07-01',before=permanent('b'),registration=permanent('b'),events=[])
    next_ready,next_bad=project(mixed,ready,2028,{'ITA':doc([later],'ITA',2028)})
    assert not next_bad and next_ready[('TM','2')]['touchesPool']
    assert country_projection({'ready':[],'blocked':[{'reason':'global'}]},'ITA')['blocked']
    print('PASS annual mixed TEAM/POOL reviewed registration: both directions, stable source identity, stale and duplicate rejected')
    print('PASS annual verified registration: transfer, loan start/return, explicit cutoff, duplicate/foreign and missing prior guards')


if __name__=='__main__':selftest()
