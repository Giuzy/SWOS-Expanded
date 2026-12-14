"""Read exact current native roster identities for review, never for a runtime move.

The 2627 roster is an initial-world baseline, not a future-edition membership
ledger. Names may be used for review leads only. National copies and historical
club aliases are not second owners.
"""
from collections import Counter, defaultdict
import json
import re
from pathlib import Path

from native_roster_scope import raw_key, active_rows, national_scope
from roster_import_guards import source_key
from verified_extra_batch import checksum


def native_inventory(root):
    root = Path(root)
    world = root/'data_json/worlds/2627'
    manifest_path = world/'competitions/team_files.json'
    map_path = root/'docs/NATIONAL_ROSTER_SOURCE_MAP_2627.json'
    if not manifest_path.is_file() or not map_path.is_file():
        return None
    def read(path):
        return json.loads(path.read_text(encoding='utf-8-sig'))
    def load(folder):
        return {p.name:read(p) for p in sorted((world/folder).glob('*.json'))}
    teams, extras = load('teams'), load('squad_extras')
    if not teams:
        return None
    manifest=read(manifest_path)
    skipped=active_rows(teams,extras,manifest)
    _, associations=national_scope(read(map_path)['records'],manifest)
    def active(row):
        return raw_key(row) not in skipped and row['team']['country_number'] not in range(80,86)
    overlays={}
    for file,doc in extras.items():
        for row in doc['teams']:
            if not active(row):continue
            raw=raw_key(row)
            if raw in overlays:raise ValueError('duplicate active EXTRA: '+raw)
            overlays[raw]=(file,row)
    clubs, players, claims = {}, {}, defaultdict(list)
    counts=defaultdict(Counter)
    for file,doc in teams.items():
        for row in doc['teams']:
            if not active(row):continue
            raw=raw_key(row); head=row['team']; uid=row['uuid']
            if checksum(row['players'])!=row['checksum'] or len(row['players'])!=16:
                raise ValueError('native base checksum/size mismatch: '+raw)
            ext_file,ext=overlays.pop(raw,(file,None))
            if ext is not None and (ext_file!=file or ext['uuid']!=uid or ext['checksum']!=row['checksum'] or
                    any(ext['team'].get(k)!=head[k] for k in ('country_number','team_ordinal')) or len(ext['extra_players'])>14):
                raise ValueError('native overlay mismatch: '+raw)
            assoc=associations.get(head['country_number'],set())
            country=next(iter(assoc)) if len(assoc)==1 else None
            c=counts[country];c['clubs']+=1
            label_conflict=bool(ext and ext['team'].get('team_name')!=head['team_name'])
            if label_conflict:c['labelConflicts']+=1
            club={'clubKey':uid,'stableClub':raw,'country':country,'name':head['team_name'],'file':file,'players':[],
                  'bindingState':'REVIEW_NATIVE_LABEL' if label_conflict else 'ACTIVE_NATIVE'}
            if label_conflict:club['extraName']=ext['team'].get('team_name')
            clubs[uid]=club
            for slot,person in enumerate(row['players']+(ext['extra_players'] if ext else [])):
                pid=person['uuid']
                if pid in players:raise ValueError('duplicate active player UUID: '+pid)
                placeholder=bool(re.match(r'^(TEST|RESERVE)(?:\s|$)',person['player_name'],re.I))
                research=person.get('research',{})
                key=source_key(research.get('source'),research.get('source_id'))
                info={'playerUuid':pid,'clubKey':uid,'stableClub':raw,'country':country,'file':file,
                      'slot':slot,'nativeName':person['player_name'],'position':person['position'],
                      'shirt':person['shirt_number'],'nationality':person['nationality'],
                      'placeholder':placeholder,'bindingState':club['bindingState'],'source':key[0] if key else None,'sourceId':key[1] if key else None,
                      'membershipCutoff':research.get('membership_cutoff'),'fullName':research.get('full_name')}
                players[pid]=info;club['players'].append(pid);c['records']+=1
                c['placeholder' if placeholder else 'real']+=1
                if key and not placeholder:
                    claims[key].append(pid);c['providerLinked']+=1
    if overlays:raise ValueError('orphan active EXTRA: '+','.join(sorted(overlays)))
    return {'clubs':clubs,'players':players,'claims':claims,'counts':counts}


def annual_baseline(inventory,country,reports):
    if inventory is None:return {'state':'MISSING_NATIVE_BASELINE','world':'2627'}
    counts=inventory['counts']; scoped=dict(counts.get(country,{}));total=Counter()
    for c in counts.values():total.update(c)
    for c in (scoped,total):c['unlinkedReal']=c.get('real',0)-c.get('providerLinked',0)
    for report in reports:
        data=report['data']
        availability=data.get('playerObservationAvailability',{})
        for row in data.get('playerObservationChanges',[])+availability.get('newlyObserved',[])+availability.get('notReobserved',[]):
            key=source_key(row.get('source'),row.get('sourceId'))
            owners=inventory['claims'].get(key,[])
            row['nativeBaseline']={'state':('EXACT_PROVIDER_ID' if inventory['players'][owners[0]].get('bindingState','ACTIVE_NATIVE')=='ACTIVE_NATIVE' else 'REVIEW_NATIVE_LABEL') if len(owners)==1 else 'AMBIGUOUS_PROVIDER_ID' if owners else 'UNLINKED',
                                   'owners':[inventory['players'][pid] for pid in owners],
                                   'scope':'2627_INITIAL_WORLD_NOT_PREVIOUS_EDITION_MEMBERSHIP'}
            for field in ('oldMemberships','newMemberships','memberships'):
                if field not in row:continue
                row[field+'NativeTargets']=[inventory['clubs'][m[2]]['stableClub'] if m[1]=='NATIVE_UUID' and
                    m[2] in inventory['clubs'] and inventory['clubs'][m[2]]['country']==m[0] and
                    inventory['clubs'][m[2]].get('bindingState','ACTIVE_NATIVE')=='ACTIVE_NATIVE' else None for m in row[field]]
    return {'state':'CURRENT_2627_BASELINE','world':'2627','countryCounts':scoped,'worldCounts':dict(total),
            'unmappedClubs':counts.get(None,{}).get('clubs',0),
            'labelConflicts':[{'stableClub':c['stableClub'],'country':c['country'],'name':c['name'],'extraName':c['extraName']}
                              for c in inventory['clubs'].values() if c.get('bindingState')=='REVIEW_NATIVE_LABEL'],
            'scope':'IDENTITY_REVIEW_ONLY_NOT_FUTURE_MEMBERSHIP'}


def binding_leads(inventory,country,research):
    """Existing-player review targets from saved observations, not auto joins.

    Reuse the nominal source scope for dated WD/TM/OFB observations. EFEM
    matching requires a unique same-country club label and unique source
    membership/name observations. Neither path certifies identity or cutoff.
    """
    if inventory is None:return []
    from import_candidates import extras_for_club
    from alternative_sources import norm
    from efem_roster_source import VERSION
    clubs={uid:c for uid,c in inventory['clubs'].items() if c['country']==country and c['bindingState']=='ACTIVE_NATIVE'}
    names={uid:defaultdict(list) for uid in clubs}
    for uid,c in clubs.items():
        for pid in c['players']:
            p=inventory['players'][pid]
            if not p['placeholder']:names[uid][norm(p['nativeName'])].append(pid)
    results=defaultdict(list)
    def add(uid,label,observation):
        matches=names[uid].get(norm(label),[])
        key=source_key(observation.get('source'),observation.get('sourceId'))
        if len(matches)!=1 or key is None:return
        p=inventory['players'][matches[0]]
        if p['sourceId'] or inventory['claims'].get(key):return
        if observation not in results[(uid,p['playerUuid'])]:results[(uid,p['playerUuid'])].append(observation)
    for uid,owner in research.get('existing_club_gaps',{}).items():
        if uid not in clubs or owner.get('association')!=country:continue
        c=clubs[uid]
        # Empty exclusion set only for this read-only projection of existing names.
        observed=extras_for_club(uid,owner,dict(c,players=set()))
        for g in observed['groups']:
            for o in g['observations']:add(uid,g['name'],o)
    own=research.get('efemResearch',{})
    def exact(row,field):
        values={o['value'] for o in row.get('fields',{}).get(field,[]) if o.get('source')=='EFEM' and
                o.get('version')==VERSION and isinstance(o.get('value'),str) and o['value'].strip()}
        return next(iter(values)) if len(values)==1 else None
    club_labels=defaultdict(list)
    for uid,c in clubs.items():club_labels[norm(c['name'])].append(uid)
    routes=defaultdict(list)
    for key,row in own.items():
        if row.get('kind')!='clubs' or row.get('version')!=VERSION or key!='clubs:'+str(row.get('id')):continue
        label=exact(row,'name');hits=club_labels.get(norm(label),[]) if label else []
        if len(hits)==1:routes[hits[0]].append(row['id'])
    provider={ids[0]:uid for uid,ids in routes.items() if len(ids)==1}
    for key,row in own.items():
        if row.get('kind')!='players' or row.get('version')!=VERSION or key!='players:'+str(row.get('id')):continue
        cid,label=exact(row,'clubSourceId'),exact(row,'name')
        if cid not in provider or not label:continue
        urls=sorted({o['url'] for o in row.get('fields',{}).get('name',[]) if o.get('source')=='EFEM' and
                     o.get('version')==VERSION and o.get('value')==label and isinstance(o.get('url'),str) and o['url'].startswith('https://')})
        if urls:add(provider[cid],label,{'source':'EFEM','sourceId':row['id'],'clubSourceId':cid,'name':label,
                    'evidence':urls[0],'season':'CURRENT_SQUAD_NOT_JULY1_OR_EDITION','storeKey':key})
    out=[]
    for (uid,pid),observations in sorted(results.items()):
        p=inventory['players'][pid]
        out.append({'clubKey':uid,'existingPlayerUuid':pid,'expectedNativeName':p['nativeName'],
                    'native':p,'observations':observations,'state':'P','scope':'EXISTING_IDENTITY_REVIEW_NOT_VERIFIED_BINDING'})
    return out


def selftest():
    from copy import deepcopy
    info={'playerUuid':'p','clubKey':'a','country':'ENG','nativeName':'PLAYER'}
    inv={'clubs':{'a':{'stableClub':'8:1','country':'ENG'}},'players':{'p':info},
         'claims':{('TM','1'):['p']},'counts':{'ENG':Counter(real=2,providerLinked=1,clubs=1)}}
    row={'source':'TM','sourceId':'1','oldMemberships':[['ENG','NATIVE_UUID','a','L']],
         'newMemberships':[['ITA','NATIVE_UUID','a','M']]}
    rows=[{'data':{'playerObservationChanges':[row]}}]
    before=deepcopy(inv);result=annual_baseline(inv,'ENG',rows)
    assert inv==before and result['countryCounts']['unlinkedReal']==1
    assert row['nativeBaseline']['owners']==[info] and row['oldMembershipsNativeTargets']==['8:1']
    assert row['newMembershipsNativeTargets']==[None]
    inv['claims'][('TM','1')].append('p')
    annual_baseline(inv,'ENG',rows);assert row['nativeBaseline']['state']=='AMBIGUOUS_PROVIDER_ID'
    assert annual_baseline(None,'ENG',[])['state']=='MISSING_NATIVE_BASELINE'
    from efem_roster_source import VERSION
    info.update(placeholder=False,bindingState='ACTIVE_NATIVE',sourceId=None)
    inv['clubs']['a'].update(name='CLUB',players=['p'],bindingState='ACTIVE_NATIVE')
    def row(kind,id,**fields):return {'kind':kind,'id':id,'version':VERSION,'fields':{k:[{'source':'EFEM','version':VERSION,'value':v,'url':'https://example.invalid'}] for k,v in fields.items()}}
    source={'efemResearch':{'clubs:5':row('clubs','5',name='Club'),'players:7':row('players','7',name='Player',clubSourceId='5')}}
    leads=binding_leads(inv,'ENG',source)
    assert len(leads)==1 and leads[0]['existingPlayerUuid']=='p' and leads[0]['state']=='P'
    assert binding_leads(inv,'ITA',source)==[]
    source['efemResearch']['clubs:6']=row('clubs','6',name='Club')
    assert binding_leads(inv,'ENG',source)==[]
    print('PASS native annual identity baseline: exact provider claims, scoped club targets, unresolved counts and candidate leads')
