"""Read-only inter-edition comparisons by source IDs, never automatic removals."""
from season_config import output_dir, year_value, season_map, cutoff
from roster_import_guards import source_key
from collections import defaultdict
import re
from datetime import date
from roster_storage import load_snapshot, atomic, read
from import_candidates import build, qid, tm_id

def roster_index(target,year):
    clubs=build(target,year)["clubs"]
    result={}
    for club in clubs:
        key=source_key(club.get('source'),club.get('sourceId'))
        if key is None or key in result:raise ValueError('Invalid or duplicate annual club identity')
        result[key]=club
    return result

def league_memberships(club):
    """Compare league identity and level, not the expected change of season label."""
    return sorted({(str(m['competitionId']),str(m.get('level','?'))) for m in club['memberships']})


def indexed_targets(data,year):
    result={}
    for target in data['targets']:
        code=target['fifa']
        if not isinstance(code,str) or not re.fullmatch(r'[A-Z]{3}',code) or code in result:
            raise ValueError('Invalid or duplicate annual target country')
        result[code]=roster_index(target,year)
    return result


def player_index(countries):
    """Provider IDs are global to that provider, never to all providers combined.

    Multiple observed memberships are retained (loans, partial lists, etc.).
    They are not proof of simultaneous registration or of a transfer.
    """
    players={}
    for code,clubs in sorted(countries.items()):
        for (source,cid),club in sorted(clubs.items()):
            for p in club['players']:
                key=source_key(p.get('source'),p.get('sourceId'))
                if key is None or key[0]!=source:
                    raise ValueError('Invalid annual player/provider identity')
                record=players.setdefault(key,{'names':set(),'memberships':set(),'fields':defaultdict(set)})
                record['names'].add(p['name'])
                for m in p['memberships']:
                    record['memberships'].add((code,source,cid,str(m['competitionId'])))
                # Preserve reported labels/values by field, not computed age or
                # conversion of source ratings into SWOS skill values.
                for o in p.get('profileObservations',[]):
                    if o.get('kind') in ('birthDate','nationality','citizenship') and isinstance(o.get('value'),str):
                        record['fields'][o['kind']].add(o['value'])
                for o in p.get('positionObservations',[]):
                    if isinstance(o.get('raw'),str) and o['raw'].strip():
                        record['fields']['position'].add(o['raw'])
    return players


def compare_player_indexes(old,new):
    """Global comparison, routed to affected countries without creating moves."""
    result=defaultdict(list)
    for key in sorted(set(old)&set(new)):
        a,b=old[key],new[key]
        if a==b:continue
        old_clubs={m[:3] for m in a['memberships']};new_clubs={m[:3] for m in b['memberships']}
        changes={field:{'before':sorted(a['fields'].get(field,())), 'after':sorted(b['fields'].get(field,()))}
                 for field in sorted(set(a['fields'])|set(b['fields']))
                 if a['fields'].get(field,set())!=b['fields'].get(field,set())}
        row={'source':key[0],'sourceId':key[1], 'oldNames':sorted(a['names']),'newNames':sorted(b['names']),
             'oldMemberships':[list(m) for m in sorted(a['memberships'])],
             'newMemberships':[list(m) for m in sorted(b['memberships'])],
             'observedFieldChanges':changes,
             'membershipChange': 'MULTIPLE_CLUB_OBSERVATIONS_REVIEW' if len(old_clubs)>1 or len(new_clubs)>1 else
                                 'CLUB_CHANGE_OBSERVED_REVIEW' if old_clubs!=new_clubs else
                                 'SAME_CLUB_OBSERVED',
             'scope':'SOURCE_OBSERVATION_NOT_TRANSFER_OR_CUTOFF'}
        for code in sorted({m[0] for m in old_clubs|new_clubs}):
            result[code].append(row)
    return result


def unmatched_player_observations(old,new):
    """Provider IDs present in one snapshot only, never entrants/departures.

    Compare global provider identity sets before routing rows to countries, so
    a cross-border observation is not a new person or a retirement.
    """
    result=defaultdict(lambda:{'newlyObserved':[],'notReobserved':[]})
    for key in sorted(set(old)^set(new)):
        added=key in new;record=(new if added else old)[key]
        side='newlyObserved' if added else 'notReobserved'
        row={'source':key[0],'sourceId':key[1],
             'names':sorted(record['names']),'memberships':[list(m) for m in sorted(record['memberships'])],
             'observedFields':{k:sorted(v) for k,v in sorted(record['fields'].items())},
             'scope':'NEW_SOURCE_OBSERVATION_NOT_NEW_REGISTRATION' if added else 'NOT_REOBSERVED_NOT_DEPARTURE'}
        for country in sorted({m[0] for m in record['memberships']}):result[country][side].append(row)
    return result


def player_changes(before,after):
    return compare_player_indexes(player_index(before),player_index(after))


def evidence_day(value):
    """Accept an explicit valid civil date, not lexical junk or an unknown year."""
    if not isinstance(value,str) or not re.fullmatch(r'\d{4}-\d{2}-\d{2}(?:T\d{2}:\d{2}:\d{2}(?:\.\d+)?Z)?',value):
        return None
    try:
        if 'T' in value:
            from datetime import datetime
            datetime.fromisoformat(value.replace('Z','+00:00'))
        return date.fromisoformat(value[:10])
    except ValueError:return None


def native_observation_index(gaps,year):
    """Existing native club UUIDs are a separate namespace from nominal IDs.

    Compare only correctly scoped, edition-labelled observations (WD dated
    club evidence uses the existing July 1 condition). Never bind a player to
    a native slot, and never infer departure from a partial 2026 baseline.
    """
    from alternative_sources import norm
    import uuid
    result={}
    seasons=season_map(year); day=date.fromisoformat(cutoff(year)[:10])
    for uid,owner in sorted(gaps.items()):
        code=owner.get('association')
        if not isinstance(code,str) or not re.fullmatch(r'[A-Z]{3}',code):continue
        try:
            if str(uuid.UUID(uid))!=uid:continue
        except (ValueError,TypeError,AttributeError):continue
        wd_clubs={qid(x) for x in owner.get('identity_candidates',[])}-{None}
        for field,source,pidfield,clubfield,parse,clubrows in (
            ('players','WD','player','club',qid,None),
            ('alternative_players','OFB','player','clubQid',qid,'alternative_clubs'),
            ('transfermarkt_players','TM','transfermarktPlayerId','transfermarktClubId',tm_id,'transfermarkt_clubs')):
            for row in owner.get(field,[]):
                pid,cid=parse(row.get(pidfield)),parse(row.get(clubfield))
                if not pid or not cid:continue
                if source=='WD':
                    start,end=evidence_day(row.get('start')),evidence_day(row.get('end'))
                    if (wd_clubs!={cid} or start is None or start>day or
                            (row.get('end') and (end is None or end<=day))):continue
                else:
                    season=seasons.get(row.get('season'))
                    if not season or row.get('country')!=code or row.get('scope')!='SEASON_CANDIDATE_NOT_JULY1':continue
                    matches={parse(c.get(clubfield)) for c in owner.get(clubrows,[]) if c.get('country')==code and
                             seasons.get(c.get('season'))==season and norm(c.get('club',''))==norm(owner.get('name',''))}-{None}
                    if matches!={cid}:continue
                key=(source,pid)
                record=result.setdefault(key,{'names':set(),'memberships':set(),'fields':defaultdict(set)})
                if isinstance(row.get('playerLabel'),str):record['names'].add(row['playerLabel'])
                record['memberships'].add((code,'NATIVE_UUID',uid,str(row.get('competition') or '?')))
                for o in row.get('profileObservations',[]):
                    if o.get('kind') in ('birthDate','nationality','citizenship') and isinstance(o.get('value'),str):
                        record['fields'][o['kind']].add(o['value'])
                for o in row.get('positionObservations',[]):
                    if isinstance(o.get('raw'),str) and o['raw'].strip():record['fields']['position'].add(o['raw'])
    return result


def by_native_club(index):
    result=defaultdict(set)
    for key,person in index.items():
        for code,kind,uid,_ in person['memberships']:
            if kind=='NATIVE_UUID':result[(code,uid)].add(key)
    return result


def compare(before,after):
    def names(values):return [list(k) for k in sorted(values)]
    common=set(before)&set(after)
    changes=[]
    for k in sorted(common):
        a,b=before[k],after[k]
        pa={p["sourceId"] for p in a["players"]}
        pb={p["sourceId"] for p in b["players"]}
        la={m["competitionId"] for m in a["memberships"]}
        lb={m["competitionId"] for m in b["memberships"]}
        ma,mb=league_memberships(a),league_memberships(b)
        if a["name"]!=b["name"] or pa!=pb or ma!=mb:
            changes.append({"source":k[0],"sourceId":k[1],"oldName":a["name"],"newName":b["name"],
                "newlyObservedPlayerIds":sorted(pb-pa),"notReobservedPlayerIds":sorted(pa-pb),
                "oldCompetitionIds":sorted(la),"newCompetitionIds":sorted(lb),
                "oldLeagueMemberships":[list(m) for m in ma],"newLeagueMemberships":[list(m) for m in mb]})
    return {"newlyObservedClubIds":names(set(after)-set(before)),
            "notReobservedClubIds":names(set(before)-set(after)),"changedObservations":changes}

def plan_delta(root,year,*,scope):
    """Recompute derived observations from the saved source editions; no writes."""
    if scope not in ('rosters','competitions'):raise ValueError('Invalid delta scope')
    year=year_value(year)
    if year==2026:raise ValueError('Annual delta requires a previous research year')
    a,b=output_dir(root,year-1),output_dir(root,year)
    before=a/"candidates.json";after=b/"candidates.json"
    plans={}
    if scope=='rosters' and before.exists() and after.exists():
        previous_data=load_snapshot(before);current_data=load_snapshot(after)
        if previous_data.get("researchYear",2026)!=year-1 or current_data.get("researchYear",2026)!=year:
            raise ValueError("Annual roster delta source year mismatch")
        old=indexed_targets(previous_data,year-1)
        new=indexed_targets(current_data,year)
        old_players,new_players=player_index(old),player_index(new)
        players=compare_player_indexes(old_players,new_players)
        unmatched=unmatched_player_observations(old_players,new_players)
        for country in sorted(set(old)|set(new)):
            baseline = country in old and country in new
            result=compare(old[country],new[country]) if baseline else {
                'status':'NO_PREVIOUS_TARGET_BASELINE' if country not in old else 'NO_CURRENT_TARGET_OBSERVATIONS'}
            # Missing whole country/edition never manufactures a list of exits.
            plans[b/"annual_delta"/"clubs"/(country+".json")]=dict(result,country=country,previousYear=year-1,researchYear=year,
                playerObservationChanges=players.get(country,[]),
                playerObservationAvailability=unmatched.get(country,{'newlyObserved':[],'notReobserved':[]}),
                scope="Partial source observations; absence is not departure, dissolution or transfer")
        old_gaps=previous_data.get("existing_club_gaps",{})
        new_gaps=current_data.get("existing_club_gaps",{})
        old_index=native_observation_index(old_gaps,year-1)
        new_index=native_observation_index(new_gaps,year)
        native_changes=compare_player_indexes(old_index,new_index)
        native_unmatched=unmatched_player_observations(old_index,new_index)
        old_ids,new_ids=by_native_club(old_index),by_native_club(new_index)
        grouped={}
        for uid,owner in sorted(new_gaps.items()):
            code=owner.get('association')
            if not isinstance(code,str) or not re.fullmatch(r'[A-Z]{3}',code):continue
            previous=old_gaps.get(uid)
            p,q=old_ids.get((code,uid),set()),new_ids.get((code,uid),set())
            row={"clubKey":uid,"name":owner.get("name"),
                 "baseline":"PREVIOUS_PARTIAL_RESEARCH" if previous is not None else "NO_PREVIOUS_RESEARCH",
                 "previousScopedObservations":len(p),"currentScopedObservations":len(q)}
            if p and q:
                row.update(newlyObservedIds=[list(k) for k in sorted(q-p)],
                           notReobservedIds=[list(k) for k in sorted(p-q)])
            else:
                row['comparisonStatus']='NO_PREVIOUS_VALID_OBSERVATIONS' if not p else 'NO_CURRENT_VALID_OBSERVATIONS'
            grouped.setdefault(code,[]).append(row)
        for country in sorted(set(grouped)|set(native_changes)|set(native_unmatched)):
            plans[b/"annual_delta"/"existing_clubs"/(country+".json")]={"country":country,"researchYear":year,"previousYear":year-1,"scope":"Research observations only; 2026 extras baseline is not a complete roster","clubs":grouped.get(country,[]),"playerObservationChanges":native_changes.get(country,[]),"playerObservationAvailability":native_unmatched.get(country,{"newlyObserved":[],"notReobserved":[]})}
    previous=a/"competition_candidates";current=b/"competition_candidates"
    if scope=='competitions' and previous.exists() and current.exists():
        files=lambda folder:{p.stem:p for p in folder.glob('*.json') if re.fullmatch(r'[A-Z]{3}',p.stem)}
        oldfiles,newfiles=files(previous),files(current)
        for country in sorted(set(oldfiles)|set(newfiles)):
            old=competition_index(oldfiles[country],year-1,country) if country in oldfiles else None
            new=competition_index(newfiles[country],year,country) if country in newfiles else None
            if old is None or new is None:
                result={'status':'NO_PREVIOUS_TARGET_BASELINE' if old is None else 'NO_CURRENT_TARGET_OBSERVATIONS'}
            else:
                changes=[]
                for k in sorted(set(old)&set(new)):
                    x,y=old[k],new[k]
                    if x==y:continue
                    row={'identity':list(k),'oldNames':sorted(x['names']),'newNames':sorted(y['names']),
                         'oldParticipantObservation':x['observed'],'newParticipantObservation':y['observed'],
                         'oldParticipantState':x['participantState'],'newParticipantState':y['participantState'],
                         'oldParticipantAlternatives':[list(p) for p in sorted(x['alternatives'])],
                         'newParticipantAlternatives':[list(p) for p in sorted(y['alternatives'])]}
                    if x['observed'] and y['observed']:
                        row.update(newlyObservedEntrants=sorted(y['participants']-x['participants']),
                                   notReobservedEntrants=sorted(x['participants']-y['participants']))
                    changes.append(row)
                result={'newlyObservedCompetitions':[list(k) for k in sorted(set(new)-set(old))],
                        'notReobservedCompetitions':[list(k) for k in sorted(set(old)-set(new))],'changes':changes}
            plans[b/"annual_delta"/"competitions"/(country+".json")]=dict(result,country=country,researchYear=year,previousYear=year-1,
                scope='Observations only; promotion/relegation or rules not inferred')
    return plans


def write_delta(root,year,*,scope):
    for path,result in plan_delta(root,year,scope=scope).items():
        atomic(path,result)


def review_country(root,year,country):
    """Review current source snapshots, never stale previously generated deltas."""
    from pathlib import Path
    root=Path(root).resolve();year=year_value(year)
    if year==2026:raise ValueError('Annual review requires a previous research year')
    if not isinstance(country,str) or not re.fullmatch(r'[A-Z]{3}',country):
        raise ValueError('Expected exact FIFA country code')
    a,b=output_dir(root,year-1),output_dir(root,year)
    result={'country':country,'researchYear':year,'previousYear':year-1,
            'scope':'REVIEW_ONLY_NOT_RUNTIME_UPDATE','sections':{}}
    for scope,paths in (('rosters',(a/'candidates.json',b/'candidates.json')),
                        ('competitions',(a/'competition_candidates',b/'competition_candidates'))):
        missing=[str(p.relative_to(root)) for p in paths if not p.exists()]
        if missing:
            result['sections'][scope]={'state':'MISSING_EDITION_SOURCE','missing':missing,'reports':[]}
            continue
        plans=plan_delta(root,year,scope=scope)
        reports=[{'kind':p.parent.name,'data':v} for p,v in sorted(plans.items()) if v['country']==country]
        result['sections'][scope]={'state':'OBSERVATIONS_FOR_REVIEW' if reports else 'NO_COUNTRY_OBSERVATIONS','reports':reports}
    from native_identity_review import native_inventory, annual_baseline
    from annual_registration import plan_edition, country_projection
    inventory=native_inventory(root)
    result['nativeBaseline']=annual_baseline(inventory,country,result['sections']['rosters']['reports'])
    result['verifiedRegistrations']=country_projection(plan_edition(root,year,inventory),country)
    from annual_clubs import review as review_clubs
    result['verifiedClubTransitions']=review_clubs(root,year,country)
    return result


def competition_index(file,year,country):
    """Undated identity leads do not prove an entrant list for this edition."""
    data=read(file)
    if data.get('country',country)!=country or data.get('researchYear',year)!=year:
        raise ValueError('Annual competition delta source scope mismatch: '+str(file))
    groups={};seasons=season_map(year)
    for row in data.get('observations',[]):
        if row.get('country',country)!=country:raise ValueError('Foreign annual competition observation')
        key=source_key(row.get('source'),row.get('sourceId'))
        kind=row.get('kind')
        if key is None or not isinstance(kind,str) or not kind:continue
        season=row.get('season')
        if season and season not in seasons:continue
        group=groups.setdefault((*key,kind),{'names':set(),'participants':set(),'observed':False,
                                             'participantState':'NO_DATED_PARTICIPANTS','alternatives':set()})
        group['names'].add(row.get('name') or '')
        if season in seasons:
            entrants={str(p['sourceId']) for p in row.get('participants',[]) if source_key(key[0],p.get('sourceId'))}
            if entrants:
                group['alternatives'].add(tuple(sorted(entrants)))
    for group in groups.values():
        if len(group['alternatives'])==1:
            group['participants']=set(next(iter(group['alternatives'])))
            group['observed']=True
            group['participantState']='SINGLE_OBSERVED_LIST_NOT_CERTIFIED'
        elif group['alternatives']:
            group['participantState']='CONFLICTING_OR_PARTIAL_LISTS'
    return groups

def selftest():
    from native_identity_review import selftest as native_selftest
    native_selftest()
    from annual_clubs import selftest as club_selftest
    club_selftest()
    from annual_registration import selftest as registration_selftest
    registration_selftest()
    a={("TM","1"):{"name":"Old","players":[{"sourceId":"7"}],"memberships":[{"competitionId":"L"}]}}
    b={("TM","1"):{"name":"New","players":[{"sourceId":"8"}],"memberships":[{"competitionId":"M"}]}}
    c=compare(a,b)["changedObservations"][0]
    assert c["newlyObservedPlayerIds"]==["8"] and c["notReobservedPlayerIds"]==["7"]
    assert c["oldCompetitionIds"]==["L"] and c["newCompetitionIds"]==["M"]

    # Global source identities: same numeric ID at another provider is not a join.
    def club(cid, league, pid, name, level=1):
        return {'source':'TM','sourceId':cid,'name':cid,'memberships':[{'competitionId':league,'level':level}],
                'players':[{'source':'TM','sourceId':pid,'name':name,'memberships':[{'competitionId':league}],
                            'positionObservations':[{'raw':'Goalkeeper'}]}]}
    x=club('1','L','7','Player');y=club('2','M','7','Player')
    old={'ENG':{('TM','1'):x}};new={'ITA':{('TM','2'):y}}
    assert player_changes(old,old)=={}
    delta=player_changes(old,new)
    assert delta['ENG']==delta['ITA'] and delta['ENG'][0]['membershipChange']=='CLUB_CHANGE_OBSERVED_REVIEW'
    assert delta['ITA'][0]['oldMemberships']==[['ENG','TM','1','L']]
    from copy import deepcopy
    both=deepcopy(new);both['ENG']=old['ENG']
    assert player_changes(old,both)['ENG'][0]['membershipChange']=='MULTIPLE_CLUB_OBSERVATIONS_REVIEW'
    changed=deepcopy(x);changed['memberships'][0]['level']=2
    assert compare(old['ENG'],{('TM','1'):changed})['changedObservations'][0]['newLeagueMemberships']==[['L','2']]
    changed=deepcopy(x);changed['players'][0]['profileObservations']=[{'kind':'nationality','value':'Italy'}]
    assert player_changes(old,{'ENG':{('TM','1'):changed}})['ENG'][0]['observedFieldChanges']=={'nationality':{'before':[],'after':['Italy']}}
    assert player_changes(old,{})=={}
    unmatched=unmatched_player_observations(player_index(old),player_index({}))
    assert unmatched['ENG']['notReobserved'][0]['scope']=='NOT_REOBSERVED_NOT_DEPARTURE'
    assert not unmatched_player_observations(player_index(old),player_index(new))
    fresh=unmatched_player_observations({},player_index(new))
    assert fresh['ITA']['newlyObserved'][0]['scope']=='NEW_SOURCE_OBSERVATION_NOT_NEW_REGISTRATION'
    changed=deepcopy(x);changed['source']='OFB';changed['players'][0]['source']='OFB'
    assert player_changes(old,{'ENG':{('OFB','1'):changed}})=={}
    from uuid import uuid4
    akey,bkey=str(uuid4()),str(uuid4())
    def gap(code,cid,year):
        row={'country':code,'scope':'SEASON_CANDIDATE_NOT_JULY1','season':str(year),'club':'Club',
             'transfermarktClubId':cid,'transfermarktPlayerId':'7','playerLabel':'Player','competition':'L'}
        return {'association':code,'name':'Club','transfermarkt_clubs':[row],'transfermarkt_players':[row]}
    native_old=native_observation_index({akey:gap('ENG','1',2026)},2026)
    native_new=native_observation_index({bkey:gap('ITA','2',2027)},2027)
    assert compare_player_indexes(native_old,native_new)['ITA'][0]['newMemberships']==[['ITA','NATIVE_UUID',bkey,'L']]
    assert native_observation_index({akey:gap('ENG','1',2026)},2027)=={}
    bad=gap('ITA','2',2027);bad['transfermarkt_clubs']=[]
    assert native_observation_index({bkey:bad},2027)=={}
    assert by_native_club(native_new)=={('ITA',bkey):{('TM','7')}}
    assert evidence_day('2027-02-30') is None and evidence_day('2027-07-01T99:00:00Z') is None
    assert evidence_day('2027-07-01T00:00:00Z')==date(2027,7,1)
    from tempfile import TemporaryDirectory
    from pathlib import Path
    with TemporaryDirectory() as td:
        root=Path(td)
        def target(code,cid,year):
            row=gap(code,cid,year)['transfermarkt_players'][0]
            return {'fifa':code,'transfermarkt_clubs':[dict(row,level=1,competitionName='League')],
                    'transfermarkt_players':[row]}
        prev,current=output_dir(root,2026),output_dir(root,2027)
        atomic(prev/'candidates.json',{'researchYear':2026,'targets':[target('ENG','1',2026)],'existing_club_gaps':{akey:gap('ENG','1',2026)}})
        atomic(current/'candidates.json',{'researchYear':2027,'targets':[target('ITA','2',2027)],'existing_club_gaps':{bkey:gap('ITA','2',2027)}})
        original={f:f.read_bytes() for f in root.rglob('*.json')}
        preview=review_country(root,2027,'ITA')
        assert preview['sections']['rosters']['state']=='OBSERVATIONS_FOR_REVIEW'
        assert preview['sections']['competitions']['state']=='MISSING_EDITION_SOURCE'
        assert {f:f.read_bytes() for f in root.rglob('*.json')}==original
        write_delta(root,2027,scope='rosters')
        folder=current/'annual_delta'/'clubs'
        e,i=read(folder/'ENG.json'),read(folder/'ITA.json')
        assert e['status']=='NO_CURRENT_TARGET_OBSERVATIONS' and i['status']=='NO_PREVIOUS_TARGET_BASELINE'
        assert e['playerObservationChanges']==i['playerObservationChanges'] and len(i['playerObservationChanges'])==1
        assert all(f.read_bytes()==b for f,b in original.items())
        report=read(current/'annual_delta'/'existing_clubs'/'ITA.json')
        assert len(report['playerObservationChanges'])==1
        assert report['clubs'][0]['comparisonStatus']=='NO_PREVIOUS_VALID_OBSERVATIONS'
        assert 'notReobservedIds' not in report['clubs'][0]
        before={f:(f.read_bytes(),f.stat().st_mtime_ns) for f in root.rglob('*.json')}
        write_delta(root,2027,scope='rosters')
        assert before=={f:(f.read_bytes(),f.stat().st_mtime_ns) for f in root.rglob('*.json')}
        c={'country':'ENG','source':'TM','sourceId':'L','kind':'LEAGUE_DIVISION','name':'League'}
        pp=prev/'competition_candidates'/'ENG.json';cc=current/'competition_candidates'/'ENG.json'
        atomic(pp,{'country':'ENG','observations':[dict(c,season='2026',participants=[{'sourceId':'1'}])]})
        atomic(cc,{'country':'ENG','observations':[c,dict(c,season='2026',participants=[{'sourceId':'2'}])]})
        write_delta(root,2027,scope='competitions')
        out=current/'annual_delta'/'competitions'/'ENG.json'
        change=read(out)['changes'][0]
        assert not change['newParticipantObservation'] and 'notReobservedEntrants' not in change
        atomic(cc,{'country':'ENG','observations':[dict(c,season='2027',participants=[{'sourceId':'2'}])]})
        write_delta(root,2027,scope='competitions')
        change=read(out)['changes'][0]
        assert change['notReobservedEntrants']==['1'] and change['newlyObservedEntrants']==['2']
        atomic(cc,{'country':'ENG','observations':[
            dict(c,season='2027',participants=[{'sourceId':'2'}]),
            dict(c,season='2027',participants=[{'sourceId':'3'}])]})
        write_delta(root,2027,scope='competitions')
        change=read(out)['changes'][0]
        assert change['newParticipantState']=='CONFLICTING_OR_PARTIAL_LISTS'
        assert change['newParticipantAlternatives']==[['2'],['3']]
        assert 'newlyObservedEntrants' not in change and 'notReobservedEntrants' not in change
        saved=out.read_bytes();atomic(cc,{'country':'ITA','observations':[]})
        try:write_delta(root,2027,scope='competitions')
        except ValueError:pass
        else:raise AssertionError('foreign competition snapshot accepted')
        assert out.read_bytes()==saved
        (current/'candidates.json').unlink()
        atomic(cc,{'country':'ENG','observations':[]})
        missing=review_country(root,2027,'ITA')
        assert missing['sections']['rosters']['state']=='MISSING_EDITION_SOURCE'
        assert not missing['sections']['rosters']['reports'] and (folder/'ITA.json').exists()
    print('PASS annual delta: provider identity, cross-country observations, levels, profile changes, native scope, missing baselines and no-op')
