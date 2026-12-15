"""Whole-club storage conversion inside the reviewed annual K/R/C release.

Only an already compiled structural target is accepted (IDs, membership,
slots and CE data belong to K/C). The existing annual publisher installs the
result. No second catalogue, allocation, match logic, or save writer.
"""
from copy import deepcopy
import hashlib
import json
from annual_registration import cutoff_day, evidence, sources
from native_roster_scope import raw_key
from verified_extra_batch import checksum
import annual_pool

WORLD='data_json/worlds/2627/'
POOL=WORLD+annual_pool.POOL
KIT_FIELDS=tuple(tuple(side+'_'+key for key in ('shirt_type','stripes_color','basic_color','shorts_color','socks_color'))
                 for side in ('primary','secondary'))
STRUCTURAL={'country_number','team_ordinal','global_team_number','league','team_name','coach_name'}|{k for side in KIT_FIELDS for k in side}


def placeholder(p):
    return p.get('player_name','').split(' ')[0].upper() in ('TEST','RESERVE')


def native_records(team, extra):
    if len(team['players'])!=16 or checksum(team['players'])!=team['checksum']:
        raise ValueError('invalid native base checksum')
    if extra is not None and (extra['uuid']!=team['uuid'] or extra['checksum']!=team['checksum'] or
            any(extra['team'].get(k)!=team['team'][k] for k in ('country_number','team_ordinal','team_name'))):
        raise ValueError('invalid native EXTRA identity')
    players=team['players']+(extra['extra_players'] if extra else [])
    annual_pool.native_uuid(team['uuid'])
    for p in players:annual_pool.native_uuid(p['uuid'])
    if not 16<=len(players)<=30 or len({p['uuid'] for p in players})!=len(players):
        raise ValueError('invalid native roster identity/cardinality')
    return players


def pack(team, extra, target):
    """Native JSON -> existing packed pool roster + only non-packed identity metadata."""
    players=native_records(team,extra);parse,encode=annual_pool.codec()
    if target['native_name']!=team['team']['team_name'] or target.get('administrative_test') is not False:
        raise ValueError('pool target is not the reviewed native identity')
    roster=target['roster']
    if roster.get('template')!='TEST_ZERO' or roster.get('base_slots')!=16:
        raise ValueError('invalid compiled pool roster template')
    packed=[];meta=[];shirts=set()
    for i,p in enumerate(players):
        raw=encode(p);unsigned=annual_pool.unsigned_nationality(p,raw);parsed=annual_pool.native_view(raw,unsigned)
        if len(raw)!=38 or raw[0]>=224 or any(p.get(k)!=v for k,v in parsed.items()) or encode(parsed)!=raw:
            raise ValueError('native player cannot round-trip to packed pool')
        name=bytes(raw[3:26]).split(b'\0')[0]
        if (not name or b'\0' not in raw[3:26] or (placeholder(p) and not annual_pool.packed_placeholder(name)) or
                not 1<=raw[2]<=99 or raw[2] in shirts):
            raise ValueError('packed pool reader requires valid names and distinct shirts')
        # UUIDs, not display names, identify this complete native roster.
        shirts.add(raw[2]);packed.append(raw)
        meta.append({'slot':i,'sha256':hashlib.sha256(raw).hexdigest(),
                     'metadata':{k:deepcopy(v) for k,v in p.items() if k not in parsed},
                     **({'unsignedNationality':True} if unsigned else {})})
    if packed[0][26]>>5:raise ValueError('first pool slot must be goalkeeper')
    new={'real_players':[{'slot':i,'record':b.hex()} for i,b in enumerate(packed[:16])],
         'extra_players':[b.hex() for b in packed[16:]],
         'nativeBinding':{'clubUuid':team['uuid'],'teamFields':{k:deepcopy(v) for k,v in team['team'].items() if k not in STRUCTURAL},
                          'players':meta}}
    head=team['team'];coach=head['coach_name'];kits=[[head[k] for k in side] for side in KIT_FIELDS]
    if len(coach.encode('ascii'))>23 or '\0' in coach or any(type(v) is not int or not 0<=v<=(3 if i==0 else 10) for kit in kits for i,v in enumerate(kit)):
        raise ValueError('club appearance cannot round-trip to shared pool')
    if coach:new['coach']=coach
    new['kit']=kits
    for k,v in new.items():
        if k in roster and roster[k]!=v and not (k in ('real_players','extra_players') and not roster[k]):
            raise ValueError('compiled pool target would overwrite existing data: '+k)
    roster.update(new)
    target['identity_status']='REAL_NAME_TEST_PLAYERS' if any(map(placeholder,players)) else 'REAL_NAME_REAL_PLAYERS'


def unpack(pool, index, team, extra, legacy_players=None):
    """Packed pool -> existing TEAM/EXTRA rows; never mint a person from a slot."""
    if index.get('issues'):
        raise ValueError('pool roster/identity not fully reviewed: '+', '.join(index['issues']))
    if team['team']['team_name']!=pool['native_name']:
        raise ValueError('compiled TEAM target name mismatch')
    binding=annual_pool.native_binding(pool,index['slots'])
    if binding is not None:
        if team['uuid']!=binding['clubUuid']:raise ValueError('continuing club UUID changed')
        meta={r['slot']:r['metadata'] for r in binding['players']}
        unsigned={r['slot'] for r in binding['players'] if r.get('unsignedNationality')}
    else:
        meta=legacy_players or {};unsigned=set()
    slots=index['slots'];parse,encode=annual_pool.codec()
    if set(meta)!=set(slots) or set(slots)!=set(range(len(slots))) or not 16<=len(slots)<=30:
        raise ValueError('complete reviewed pool player UUIDs required')
    players=[]
    for i in range(len(slots)):
        raw=bytes.fromhex(slots[i]['record']);p=annual_pool.native_view(raw,i in unsigned)
        if set(p)&set(meta[i]) or 'uuid' not in meta[i]:raise ValueError('invalid native person metadata')
        p.update(deepcopy(meta[i]))
        if encode(p)!=raw:raise ValueError('packed pool player cannot round-trip to TEAM')
        players.append(p)
    if (len({p['uuid'] for p in players})!=len(players) or (binding is None and any(map(placeholder,players))) or
            len({p['shirt_number'] for p in players})!=len(players) or players[0]['position']!=0):
        raise ValueError('invalid continuing pool roster identity')
    # The structural target is already supplied by K/R/C. Only empty/TEST
    # roster slots or byte-identical complete records may be replaced.
    for old,new in ((team['players'],players[:16]),(extra['extra_players'] if extra else [],players[16:])):
        if old!=new and any(not placeholder(p) for p in old):
            raise ValueError('compiled TEAM target would overwrite real players')
    head=team['team'];roster=pool['roster']
    if 'coach' in roster and head['coach_name']!=roster['coach']:
        raise ValueError('compiled TEAM coach differs from pool')
    if 'kit' in roster and [[head[k] for k in side] for side in KIT_FIELDS]!=roster['kit']:
        raise ValueError('compiled TEAM kits differ from pool')
    if binding is not None:
        if set(binding['teamFields'])&STRUCTURAL:raise ValueError('stored metadata contains structural fields')
        head.update(deepcopy(binding['teamFields']))
    team['players']=players[:16];team['checksum']=checksum(team['players'])
    return {'uuid':team['uuid'],'checksum':team['checksum'],
            'team':{k:head[k] for k in ('country_number','team_ordinal','team_name')},'extra_players':players[16:]}


def team_rows(files):
    return {p:json.loads(b) for p,b in files.items() if p.startswith((WORLD+'teams/',WORLD+'squad_extras/')) and p.endswith('.json')}


def native_at(docs, uid, raw):
    found=[(p,r) for p,d in docs.items() if p.startswith(WORLD+'teams/') for r in d['teams']
           if r['uuid']==uid and raw_key(r)==raw]
    if len(found)!=1:raise ValueError('missing or ambiguous exact TEAM club: '+uid)
    path,team=found[0];xp=path.replace('/teams/','/squad_extras/')
    overlays=[r for r in docs.get(xp,{'teams':[]})['teams'] if r['uuid']==uid and raw_key(r)==raw]
    if len(overlays)>1:raise ValueError('duplicate EXTRA binding')
    return path,team,xp,overlays[0] if overlays else None


def pool_at(doc,pid,raw):
    rows=[r for r in doc['clubs'] if r['pool_id']==pid and f"{r['proposed_native_file']}:{r['proposed_native_ordinal']+1}"==raw]
    if len(rows)!=1:raise ValueError('missing or ambiguous exact pool club')
    return rows[0]


def stage(root, old, final, year, documents):
    """Produce deterministic final file bytes from a reviewed compiled delta."""
    reviews=[]
    for country,doc in sorted(documents.items()):
        rows=doc.get('nativeClubStorage',[])
        if not isinstance(rows,list):raise ValueError('nativeClubStorage must be a list')
        reviews.extend((country,r) for r in rows)
    if not reviews:return final,[]
    from native_identity_review import native_inventory
    from native_clubs import encode
    before=team_rows(old);after=team_rows(final)
    op=json.loads(old[POOL]);np=json.loads(final[POOL]);inv=native_inventory(root)
    _,index=annual_pool.inventory(root,inv)
    checked=None;proofs=[];changed=set();seen=set();pids=set()
    for country,r in reviews:
        if (r.get('state')!='V' or r.get('cutoff')!=cutoff_day(year).isoformat() or
                (r.get('fromStorage'),r.get('toStorage')) not in (('TEAM','POOL'),('POOL','TEAM'))):
            raise ValueError('verified opposite-storage cutoff required')
        for k in ('clubUuid','fromRaw','toRaw','identityEvidence','membershipEvidence'):evidence(r.get(k))
        sources(r.get('sources'));uid=r['clubUuid'];pid=r.get('poolId')
        if uid in seen or type(pid) is not int or pid<=0 or pid in pids:
            raise ValueError('duplicate club storage transition')
        seen.add(uid);pids.add(pid);source_raw=r['fromRaw'];target_raw=r['toRaw']
        if r['fromStorage']=='TEAM':
            _,t,_,x=native_at(before,uid,source_raw)
            if inv['clubs'].get(uid,{}).get('country')!=country:raise ValueError('foreign native storage source')
            p=pool_at(np,pid,target_raw)
            if (pid in index or type(op.get('storage',{}).get('next_pool_id')) is not int or
                    type(np.get('storage',{}).get('next_pool_id')) is not int or
                    not op['storage']['next_pool_id']<=pid<np['storage']['next_pool_id'] or
                    any(v['uuid']==uid for path,d in after.items() for v in d['teams'])):
                raise ValueError('source TEAM retained or pool ID reused')
            if (r.get('sourceSha256')!=annual_pool.digest({'team':t,'extra':x}) or
                    r.get('targetSha256')!=annual_pool.digest(p)):
                raise ValueError('stale compiled TEAM/POOL transition')
            pack(t,x,p);from_key=uid;changed.add(POOL)
        else:
            p=pool_at(op,pid,source_raw);idx=index[pid]
            if idx['country']!=country or any(v['pool_id']==pid for v in np['clubs']):
                raise ValueError('foreign pool source or source pool retained')
            path,t,xp,x=native_at(after,uid,target_raw)
            if uid in inv['clubs']:raise ValueError('target TEAM UUID already active')
            if (r.get('sourceSha256')!=annual_pool.digest(p) or
                    r.get('targetSha256')!=annual_pool.digest({'team':t,'extra':x})):
                raise ValueError('stale compiled POOL/TEAM transition')
            legacy=None
            if not idx.get('nativeBinding'):
                if checked is None:checked=annual_pool.bind_registration_inventory(inv,index,documents,base_year=year-1)
                club=checked['clubs'].get('POOL:'+str(pid),{});legacy={}
                for key in club.get('players',[]):
                    person=checked['players'][key]
                    legacy[person['slot']]={'uuid':key,'research':{'source':person['source'],'source_id':person['sourceId'],
                        'full_name':person['fullName'],'membership_cutoff':person['membershipCutoff']}}
            new=unpack(p,idx,t,x,legacy)
            if x is None:
                if new['extra_players']:
                    after.setdefault(xp,{'type':'squad_extras','world':'2627','country':after[path]['country'],
                                        'source_fingerprint':'data-compiler','teams':[]})['teams'].append(new)
                    changed.add(xp)
            else:x.update(new);changed.add(xp)
            changed.add(path);from_key=idx.get('clubUuid') or 'POOL:'+str(pid)
        proofs.append(dict(clubUuid=uid,fromKey=from_key,poolId=pid,country=country,fromStorage=r['fromStorage'],
                           toStorage=r['toStorage'],fromRaw=source_raw,toRaw=target_raw))
    result=dict(final)
    for path in sorted(changed):result[path]=encode(np if path==POOL else after[path])
    return result,proofs
