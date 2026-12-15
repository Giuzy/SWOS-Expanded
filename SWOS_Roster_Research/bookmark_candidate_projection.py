"""Project current bookmark observations into the existing nominal EXTRA shard.
Lookup joins are review leads, never native identity or July-1 certification.
"""
from copy import deepcopy
from collections import defaultdict


def project(code, target, native, own, shard, lookup, selected, norm, position, projection, version):
    out = deepcopy(shard)
    if out.get('schema') != 'SWOS_NOMINAL_EXTRA_CANDIDATES_1' or out.get('country') != code:
        raise ValueError('EXTRA candidate shard scope mismatch')
    owners = defaultdict(list)
    for key, t in target['targets'].items():
        cid = lookup(t['name'])
        if cid:
            owners[str(cid)].append(key)
    entries = {c['clubKey']: c for c in out['clubs']}
    if len(entries) != len(out['clubs']):
        raise ValueError('duplicate candidate club UUID')
    seen = defaultdict(set)
    for club in out['clubs']:
        for g in club['groups']:
            for o in g['observations']:
                if o['source'] == 'EFEM':
                    seen[str(o['sourceId'])].add((club['clubKey'], g['normalizedName']))
    players = defaultdict(list)
    for row in own.values():
        if row.get('kind') == 'players' and row.get('version') == version:
            cid = selected(row, 'clubSourceId')
            if isinstance(cid, str):
                players[cid].append(row)
    added = 0
    for cid, keys in sorted(owners.items()):
        # Only one catalogue target, and a real existing native record.
        if len(keys) != 1 or not keys[0].startswith('native:'):
            continue
        uid = keys[0][7:]
        n = native.get(uid)
        c = own.get('clubs:'+cid, {})
        if not n or c.get('version') != version or c.get('id') != cid or c.get('kind') != 'clubs':
            continue
        if n['name'] != target['targets'][keys[0]]['name']:
            continue
        # All original observations remain in Store. Do not generate NEW
        # publication candidates for an already full real 2627 roster.
        if n.get('occupied_slots',0)>=30 and not n.get('test_slots',0):
            continue
        club = entries.get(uid)
        if club and (club.get('association') != code or club.get('file') != n['file'] or norm(club['name']) != norm(n['name'])):
            continue
        for row in players.get(cid, []):
            pid = row.get('id')
            if row.get('kind') != 'players' or row.get('version') != version or not isinstance(pid,str) or not pid.isdigit():
                continue
            if selected(row,'clubSourceId') != cid:
                continue
            name = selected(row,'name')
            if not isinstance(name,str) or not norm(name) or norm(name) in n['players']:
                continue
            k = norm(name)
            if seen[pid] - {(uid,k)}:
                continue
            urls = sorted({o.get('url') for o in row.get('fields',{}).get('name',[])
                           if o.get('source') == 'EFEM' and o.get('value') == name and isinstance(o.get('url'),str)
                           and o['url'].startswith('https://')})
            if not urls:
                continue
            url = urls[0]
            # Do not relabel a complementary FM position as EFEM evidence.
            raw_positions = {(o['value'], o['url']) for o in row.get('fields',{}).get('position',[])
                             if o.get('source') == 'EFEM' and isinstance(o.get('value'),str)
                             and isinstance(o.get('url'),str) and o['url'].startswith('https://')}
            pos = []
            if len({value for value,_ in raw_positions}) == 1:
                for value,source_url in sorted(raw_positions):
                    for obs_position in position(value, 'EFEM', 'CURRENT_SQUAD_NOT_JULY1_OR_EDITION', source_url, pid):
                        if obs_position not in pos:
                            pos.append(obs_position)
            # Same source person/edition: preserve biographical observations,
            # never infer a birthday from age or citizenship from nationality.
            from player_profiles import dob, evidence, merge_profiles, projection as profile_projection
            profiles=[]
            for key,kind in (('dateOfBirth','birthDate'),('nationality','nationality'),('age','reportedAge')):
                for raw in row.get('fields',{}).get(key,[]):
                    if raw.get('source')!='EFEM' or not isinstance(raw.get('url'),str):
                        continue
                    value=dob(raw.get('value')) if kind=='birthDate' else raw.get('value')
                    profiles+=evidence(kind,value,'EFEM',raw['url'],scope='SOURCE_CURRENT_NOT_JULY1_MEMBERSHIP')
            profiles=merge_profiles(profiles)
            obs = {'source':'EFEM','sourceId':pid,'clubSourceId':cid,'name':name,
                   'season':'CURRENT_SQUAD_NOT_JULY1_OR_EDITION','evidence':url,
                   'positionObservations':pos}
            if profiles:obs['profileObservations']=profiles
            if club is None:
                club = {'clubKey':uid,'name':n['name'],'file':n['file'],'association':code,
                        'status':'CANDIDATES','groups':[], 'existingRealNames':len(n['players']),
                        'testSlots':n.get('test_slots',0),'existingExtras':n.get('extra_count',0),
                        'placement':'BASE_AND_EXTRA_REVIEW' if n.get('test_slots') else 'EXTRA_CANDIDATE'}
                out['clubs'].append(club)
                entries[uid] = club
            groups = [g for g in club['groups'] if g['normalizedName'] == k]
            if len(groups) > 1:
                continue
            if groups:
                g = groups[0]
                if obs in g['observations']:
                    continue
                g['observations'].append(obs)
                if profiles:
                    g['profileObservations']=merge_profiles(g.get('profileObservations'),profiles)
                for p in pos:
                    if p not in g.setdefault('positionObservations',[]):
                        g['positionObservations'].append(p)
                ids = {(o['source'],o['sourceId']) for o in g['observations']}
                if len(ids) > 1:
                    g['status'] = 'IDENTITY_REVIEW'
                    g['positionCandidate'] = {'group':None,'swosRole':None,'swosCode':None,'status':'IDENTITY_REVIEW'}
                    g.pop('profileCandidate',None)
                elif g.get('status') != 'IDENTITY_REVIEW':
                    g['positionCandidate'] = projection(g['positionObservations'])
                    if g.get('profileObservations'):
                        g['profileCandidate']=profile_projection(g['profileObservations'],'2026-07-01')
            else:
                club['groups'].append({'name':name,'normalizedName':k,'observations':[obs],
                    'positionObservations':pos,'positionCandidate':projection(pos),'status':'CURRENT_SQUAD_REVIEW'})
                if profiles:
                    club['groups'][-1].update(profileObservations=profiles,profileCandidate=profile_projection(profiles,'2026-07-01'))
            club['status'] = 'CANDIDATES'
            seen[pid].add((uid,k))
            added += 1
    return out, added


def selftest():
    def selected(row,k):
        return next((o['value'] for o in row.get('fields',{}).get(k,[])),None)
    def row(kind,id,**fields):
        return {'kind':kind,'id':id,'version':'27','fields':{k:[{'source':'EFEM','value':v,'url':'https://example.invalid/'+id}] for k,v in fields.items()}}
    target={'targets':{'native:u':{'name':'Club'}}}
    native={'u':{'name':'Club','file':'X.json','players':{'known'},'test_slots':1}}
    own={'clubs:1':row('clubs','1',name='Club'),'players:2':row('players','2',name='New',clubSourceId='1',dateOfBirth='2004-07-02',nationality='Ecuador'),
         'players:3':row('players','3',name='Known',clubSourceId='1')}
    old={'schema':'SWOS_NOMINAL_EXTRA_CANDIDATES_1','country':'ECU','clubs':[]}
    args=(lambda _: '1',selected,str.casefold,lambda *a:[],lambda a:{'status':'UNKNOWN'},'27')
    got,count=project('ECU',target,native,own,old,*args)
    assert count==1 and not old['clubs'] and got['clubs'][0]['groups'][0]['status']=='CURRENT_SQUAD_REVIEW'
    profile=got['clubs'][0]['groups'][0]['profileCandidate']
    assert profile['birthDate']=='2004-07-02' and profile['nationalityCandidates']==['Ecuador']
    assert project('ECU',target,native,own,got,*args)==(got,0)
    assert project('ECU',{'targets':dict(target['targets'],**{'native:v':{'name':'Club'}})},native,own,old,*args)==(old,0)
    print('PASS EFEM nominal projection, known names, ambiguous lookup, no-op')


if __name__ == '__main__':
    selftest()
