"""Reviewed future packed-pool candidate, using the existing registration ledger."""
from collections import Counter
from copy import deepcopy
from pathlib import Path
import hashlib
import json
from annual_registration import cutoff_day, evidence, sources
from native_roster_scope import national_scope

POOL = 'competitions/bottom_pools.json'


def digest(value):
    return hashlib.sha256(json.dumps(value, sort_keys=True, ensure_ascii=False,
                                    separators=(',', ':'), allow_nan=False).encode()).hexdigest()


def native_view(raw, unsigned=False):
    """The codec uses signed int8; JSON also carries equivalent 128..223 nationalities."""
    parse,_=codec();player=parse(raw)
    if unsigned:
        if not 128<=raw[0]<224:raise ValueError('invalid unsigned nationality witness')
        player['nationality']=raw[0]
    return player


def unsigned_nationality(player, raw):
    return type(player.get('nationality')) is int and 128<=raw[0]<224 and player['nationality']==raw[0]


def packed_placeholder(name):
    if isinstance(name,str):name=name.encode('ascii')
    return name.split(b' ')[0] in (b'TEST',b'RESERVE')


def native_uuid(value):
    evidence(value)
    if not value.isascii() or '\0' in value or len(value)>127:
        raise ValueError('invalid native UUID encoding')


def native_binding(row, slots):
    """Optional lossless identity metadata for a club converted from TEAM.

    Packed records remain the only player attribute payload in the pool.
    Metadata retains UUIDs and fields absent from PlayerFile, with slot hashes.
    """
    binding = row['roster'].get('nativeBinding')
    if binding is None:
        return None
    if (not isinstance(binding, dict) or set(binding) != {'clubUuid','teamFields','players'} or
            not isinstance(binding['teamFields'], dict) or not isinstance(binding['players'], list)):
        raise ValueError('invalid native pool identity metadata')
    native_uuid(binding['clubUuid'])
    parse, _ = codec(); seen = set(); ids = set()
    for person in binding['players']:
        slot = person['slot']; meta = person['metadata']
        if (set(person)-{'slot','sha256','metadata','unsignedNationality'} or
                ('unsignedNationality' in person and person['unsignedNationality'] is not True) or
                type(slot) is not int or slot not in slots or slot in seen or
                person['sha256'] != slots[slot]['sha256'] or not isinstance(meta,dict) or
                set(meta).intersection(parse(bytes.fromhex(slots[slot]['record'])))):
            raise ValueError('stale or invalid native pool person metadata')
        native_view(bytes.fromhex(slots[slot]['record']),person.get('unsignedNationality',False))
        native_uuid(meta['uuid'])
        if meta['uuid'] in ids:raise ValueError('duplicate native pool player UUID')
        seen.add(slot);ids.add(meta['uuid'])
    if seen != set(slots) or seen != set(range(len(seen))) or not 16<=len(seen)<=30:
        raise ValueError('incomplete native pool identity metadata')
    return binding


def refresh_binding(roster, records, old, bindings=()):
    """Retain stored UUID/metadata on ordinary and reviewed mixed pool updates."""
    binding=roster.get('nativeBinding')
    if binding is None:return
    prior={p['slot']:p for p in binding['players']}
    reviewed={p['slot']:p for p in bindings}
    parse,_=codec();people=[];ids=set()
    for slot,raw in enumerate(records):
        if slot in reviewed:
            record=reviewed[slot]['nativeRecord'];unsigned=unsigned_nationality(record,raw)
            meta={k:deepcopy(v) for k,v in record.items() if k not in parse(raw)}
            if meta.get('uuid')!=reviewed[slot]['playerUuid']:
                raise ValueError('reviewed pool UUID mismatch')
        else:
            previous=old['slots'].get(slot)
            if previous is None or slot not in prior:
                raise ValueError('new pool slot lacks reviewed identity')
            expect=bytearray.fromhex(previous['record']);expect[2]=raw[2]
            if expect!=raw:raise ValueError('pool slot changed without reviewed identity')
            meta=deepcopy(prior[slot]['metadata']);unsigned=prior[slot].get('unsignedNationality',False)
        if meta['uuid'] in ids:raise ValueError('duplicate converted pool identity')
        ids.add(meta['uuid'])
        people.append(dict(slot=slot,sha256=hashlib.sha256(raw).hexdigest(),metadata=meta,
                           **({'unsignedNationality':True} if unsigned else {})))
    binding['players']=people


def inventory(root, native):
    """Use exact existing pool ID/raw slot; labels and packed records are not person IDs."""
    root = Path(root); base = root/'data_json/worlds/2627'
    path = base/POOL
    if not path.is_file():return None, {}
    def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
    doc = read(path)
    if (doc.get('schema'), doc.get('world')) != (1, '2627') or not isinstance(doc.get('clubs'), list):
        raise ValueError('invalid packed pool baseline')
    _, associations = national_scope(read(root/'docs/NATIONAL_ROSTER_SOURCE_MAP_2627.json')['records'],
                                     read(base/'competitions/team_files.json'))
    active = {r['stableClub'] for r in native['clubs'].values()}
    ids, raws, keys = {}, set(), set()
    club_uuids=set(native['clubs']);player_uuids=set(native['players'])
    from roster_import_guards import source_key
    claims=set(native['claims'])
    for row in doc['clubs']:
        pid, file, ordinal = (row[k] for k in ('pool_id', 'proposed_native_file', 'proposed_native_ordinal'))
        key = row['key']; raw = f'{file}:{ordinal+1}'
        if (type(pid) is not int or pid <= 0 or pid in ids or raw in raws or key in keys or raw in active
                or type(file) is not int or not 0 <= file < 255 or 80 <= file <= 85
                or type(ordinal) is not int or not 0 <= ordinal < 256):
            raise ValueError('duplicate or invalid packed pool identity: '+str(key))
        raws.add(raw); keys.add(key)
        codes = associations.get(row['country'], set()); cc = next(iter(codes)) if len(codes)==1 else None
        roster = row['roster']; slots = {}
        for slot, encoded in [(r['slot'], r['record']) for r in roster.get('real_players', [])]+list(enumerate(roster.get('extra_players', []),16)):
            if type(slot) is not int or not 0 <= slot < 30 or slot in slots or not isinstance(encoded,str):
                raise ValueError('invalid packed pool slot: '+key)
            b = bytes.fromhex(encoded)
            if len(b)!=38 or b[0]>=224:raise ValueError('invalid packed pool record: '+key)
            slots[slot] = {'slot':slot,'sha256':hashlib.sha256(b).hexdigest(),'record':encoded,
                           'name':b[3:26].split(b'\0')[0].decode('ascii'),'shirt':b[2]}
        issues=[]
        if cc is None:issues.append('COUNTRY_UNRESOLVED')
        binding=native_binding(row,slots)
        placeholders=[s for s in slots.values() if packed_placeholder(s['name'])]
        converted_mixed=binding is not None and row.get('identity_status')=='REAL_NAME_TEST_PLAYERS' and bool(placeholders)
        if row.get('administrative_test') is not False or (row.get('identity_status')!='REAL_NAME_REAL_PLAYERS' and not converted_mixed):issues.append('CLUB_REVIEW_REQUIRED')
        if roster.get('base_slots')!=16 or roster.get('template')!='TEST_ZERO' or set(slots)!=set(range(len(slots))) or not 16<=len(slots)<=30:issues.append('INCOMPLETE_ROSTER')
        if any(not s['name'] or not 1<=s['shirt']<=99 for s in slots.values()) or (placeholders and not converted_mixed):issues.append('UNREVIEWED_OR_INVALID_PLAYER')
        names=[s['name'] for s in slots.values() if not (converted_mixed and packed_placeholder(s['name']))]
        if (binding is None and len(set(names))!=len(names)) or len({s['shirt'] for s in slots.values()})!=len(slots):issues.append('AMBIGUOUS_ROSTER')
        if binding is not None:
            uid=binding['clubUuid'];people={p['metadata']['uuid'] for p in binding['players']}
            if uid in club_uuids or people & player_uuids:raise ValueError('converted pool UUID collision')
            club_uuids.add(uid);player_uuids.update(people)
            for person in binding['players']:
                research=person['metadata'].get('research',{})
                provider=source_key(research.get('source'),research.get('source_id'))
                if provider is not None:
                    if provider in claims:raise ValueError('converted pool provider identity collision')
                    claims.add(provider)
        ids[pid]={'poolId':pid,'poolKey':key,'rawClub':raw,'country':cc,'name':row['name'],'nativeLabel':row['native_name'],
                  'expectedRowSha256':digest(row),'slots':slots,'issues':issues,'placeholderSlots':[s['slot'] for s in placeholders],
                  **({'clubUuid':binding['clubUuid'],'nativeBinding':binding} if binding is not None else {})}
    return doc,ids


def review(root,native,country=None):
    _, rows=inventory(root,native)
    out=[dict(r,slots=[{k:v for k,v in s.items() if k!='record'} for s in r['slots'].values()])
         for r in rows.values() if country is None or r['country']==country]
    return {'scope':'PACKED_POOL_REVIEW_NOT_PERSON_IDENTITY','pools':out,'counts':dict(Counter(
        'BLOCKED' if r['issues'] else 'REVIEW_REQUIRED' for r in out))}


def stage(doc, index, documents, year, *, pool_members=None, required=(), players=None, packed=None):
    """One pool planner: same-slot reviews or complete reviewed mixed rosters."""
    out=deepcopy(doc); selected=set(); people={}
    pool_members=pool_members or {}; players=players or {}; packed=packed or {}
    for cc, decision in sorted(documents.items()):
        reviews=decision.get('nativePoolRosters',[])
        if not isinstance(reviews,list):raise ValueError('nativePoolRosters must be a list')
        for row in reviews:
            if not isinstance(row,dict):raise ValueError('invalid pool roster review')
            pid=row.get('poolId'); old=index.get(pid)
            if (type(pid) is not int or not old or pid in selected or old['issues'] or old['country']!=cc
                    or row.get('poolKey')!=old['poolKey'] or row.get('expectedRowSha256')!=old['expectedRowSha256']
                    or row.get('state')!='V' or row.get('cutoff')!=cutoff_day(year).isoformat()):
                raise ValueError('incomplete, stale, duplicate or foreign pool roster review: '+str(pid))
            sources(row.get('sources'));evidence(row.get('membershipEvidence'))
            slots=row.get('slots')
            if (pid in required or any(isinstance(key,str) for key in pool_members.get(pid,())) or
                    (isinstance(slots,list) and any(isinstance(c,dict) and 'playerUuid' in c for c in slots))):
                records,bindings=mixed_roster(pid,old,slots,pool_members,players,packed)
                people[str(pid)]=bindings
                target=next(r for r in out['clubs'] if r['pool_id']==pid)['roster']
                target['real_players']=[{'slot':i,'record':b.hex()} for i,b in enumerate(records[:16])]
                target['extra_players']=[b.hex() for b in records[16:]]
                refresh_binding(target,records,old,bindings)
                selected.add(pid)
                continue
            if not isinstance(slots,list) or len(slots)!=len(old['slots']):raise ValueError('complete same-club pool order required')
            records=[];seen=set();shirts=set()
            for position, choice in enumerate(slots):
                if not isinstance(choice,dict):raise ValueError('invalid pool slot selection')
                slot=choice.get('sourceSlot'); shirt=choice.get('shirt'); src=old['slots'].get(slot)
                if (type(slot) is not int or slot!=position or not src or slot in seen or choice.get('sha256')!=src['sha256']
                        or type(shirt) is not int or not 1<=shirt<=99 or shirt in shirts):
                    raise ValueError('changed/duplicate pool record or shirt')
                b=bytearray.fromhex(src['record']);b[2]=shirt
                records.append(b);seen.add(slot);shirts.add(shirt)
            if records[0][26]>>5 != 0:raise ValueError('pool base first slot must be goalkeeper')
            target=next(r for r in out['clubs'] if r['pool_id']==pid)['roster']
            target['real_players']=[{'slot':i,'record':b.hex()} for i,b in enumerate(records[:16])]
            target['extra_players']=[b.hex() for b in records[16:]]
            refresh_binding(target,records,old)
            selected.add(pid)
    if set(required)-selected:raise ValueError('missing reviewed full mixed pool roster')
    return out,sorted(selected),people


def codec():
    import sys
    path=str(Path(__file__).resolve().parents[1]/'sorgenti/scripts')
    if path not in sys.path:sys.path.insert(0,path)
    from swos_team_file import parse_player, encode_player
    return parse_player,encode_player


def materialize_bound_records(inventory,index,players,membership):
    """Bind only reviewed people; retain unknown identities as same-slot witnesses.

    Tuple keys are private planner locators, never player UUIDs or runtime IDs.
    Raw packed bytes remain the authority for players staying in the pool.
    """
    parse, _=codec(); packed={}
    for uid,c in inventory['clubs'].items():
        if c['bindingState']!='REVIEWED_POOL':continue
        pid=c['poolId']; old=index[pid]
        bound={inventory['players'][key]['slot']:key for key in c['players']}
        for slot,row in old['slots'].items():
            key=bound.get(slot,(pid,slot)); raw=bytes.fromhex(row['record']);packed[key]=raw
            membership[uid].add(key)
            if slot in bound:
                info=inventory['players'][key]
                meta=deepcopy(info.get('nativeMetadata',{}));research=meta.pop('research',{})
                research.update(source=info['source'],source_id=info['sourceId'],full_name=info['fullName'],
                                membership_cutoff=info['membershipCutoff'])
                players[key]=dict(native_view(raw,info.get('unsignedNationality',False)),**meta);players[key].update(uuid=key,research=research)
    return packed


def require_native_roundtrip(player,raw,shirt):
    """Refuse a packed-to-JSON move if the existing codec would lose bytes."""
    _,encode=codec(); expected=bytearray(raw);expected[2]=shirt
    if encode(player)!=expected:raise ValueError('packed pool record cannot round-trip to native JSON')


def mixed_roster(pid,old,slots,pool_members,players,packed):
    parse,encode=codec()
    if pid not in pool_members or not isinstance(slots,list) or not 16<=len(slots)<=30:
        raise ValueError('mixed pool requires explicit binding and 16..30 reviewed slots')
    expected=pool_members[pid]; seen=set(); shirts=set(); names=set(); records=[]; bindings=[]
    for position,choice in enumerate(slots):
        if not isinstance(choice,dict):raise ValueError('invalid mixed pool slot')
        shirt=choice.get('shirt')
        if type(shirt) is not int or not 1<=shirt<=99 or shirt in shirts:
            raise ValueError('mixed pool shirt conflict')
        if set(choice)=={'sourceSlot','sha256','shirt'}:
            slot=choice['sourceSlot']; key=(pid,slot)
            src=old['slots'].get(slot) if type(slot) is int else None
            if slot!=position or not src or choice['sha256']!=src['sha256'] or key not in packed:
                raise ValueError('unbound pool person must remain in exact source slot')
            raw=bytearray(packed[key]);raw[2]=shirt
        elif set(choice)=={'playerUuid','shirt'} and isinstance(choice['playerUuid'],str):
            key=choice['playerUuid']; p=deepcopy(players.get(key))
            if p is None:raise ValueError('unknown mixed pool player UUID')
            p['shirt_number']=shirt
            if key in packed:
                raw=bytearray(packed[key]);raw[2]=shirt
            else:
                raw=encode(p)
                if any(p.get(k)!=v for k,v in native_view(raw,unsigned_nationality(p,raw)).items()):
                    raise ValueError('native player cannot round-trip to packed pool')
            # Packed runtime stores only the slot and 38 bytes. The candidate
            # manifest retains the person UUID and complete native metadata.
            bindings.append({'slot':position,'playerUuid':key,'sha256':hashlib.sha256(raw).hexdigest(),
                             'nativeRecord':p})
        else:raise ValueError('mixed pool slot requires player UUID or same-slot witness')
        name=bytes(raw[3:26]).split(b'\0')[0]
        if (key not in expected or key in seen or raw[0]>=224 or 0 not in raw[3:26]
                or not name or (packed_placeholder(name) and not (old.get('nativeBinding') and key==(pid,position)))
                or (not old.get('nativeBinding') and name in names and not packed_placeholder(name))):
            raise ValueError('mixed pool membership or packed record conflict')
        seen.add(key);shirts.add(shirt);names.add(name);records.append(raw)
    if seen!=expected:raise ValueError('incomplete reviewed mixed pool membership')
    if records[0][26]>>5!=0:raise ValueError('pool base first slot must be goalkeeper')
    return records,bindings


def pool_player_uuid(source, source_id):
    """Technical research identity, never an identity inferred from a pool slot."""
    import uuid
    return str(uuid.uuid5(uuid.NAMESPACE_URL, 'https://us.swos.eu/annual/pool-person/' +
                          json.dumps([source, source_id], ensure_ascii=False, separators=(',', ':'))))


def bind_registration_inventory(native, index, documents, *, base_year=2026):
    """Extend the existing annual registration ledger, not the native game roster.

    A reviewed active-cutoff club/slot/hash witness is mandatory. Source person identity
    is distinct from the slot and is never inferred from a name or an absence.
    """
    from roster_import_guards import source_key
    out = deepcopy(native)
    selected = set();stored_claims={}
    for pid,row in index.items():
        for person in row.get('nativeBinding',{}).get('players',[]):
            meta=person['metadata'];research=meta.get('research',{})
            key=source_key(research.get('source'),research.get('source_id'))
            if key is not None:
                if key in stored_claims:raise ValueError('duplicate stored pool provider identity')
                stored_claims[key]=(pid,person['slot'],meta['uuid'])
    for country, decision in sorted(documents.items()):
        reviews = decision.get('nativePoolBindings', [])
        if not isinstance(reviews, list):
            raise ValueError('nativePoolBindings must be a list')
        for review in reviews:
            if not isinstance(review, dict):
                raise ValueError('invalid pool identity binding')
            pid = review.get('poolId')
            old = index.get(pid)
            if (type(pid) is not int or old is None or pid in selected or
                    old['country'] != country or 'CLUB_REVIEW_REQUIRED' in old['issues'] or
                    review.get('poolKey') != old['poolKey'] or
                    review.get('expectedRowSha256') != old['expectedRowSha256'] or
                    review.get('state') != 'V' or review.get('cutoff') != cutoff_day(base_year).isoformat()):
                raise ValueError('stale, duplicate or unverified pool club binding')
            sources(review.get('sources')); evidence(review.get('membershipEvidence'))
            club_key = old.get('clubUuid') or 'POOL:' + str(pid)
            if club_key in out['clubs'] or any(c['stableClub'] == old['rawClub'] for c in out['clubs'].values()):
                raise ValueError('pool club identity collision')
            club = {'clubKey':club_key, 'stableClub':old['rawClub'], 'country':country,
                    'name':old['name'], 'players':[], 'bindingState':'REVIEWED_POOL', 'poolId':pid}
            out['clubs'][club_key] = club
            bindings = review.get('players')
            if not isinstance(bindings, list):
                raise ValueError('explicit pool person bindings required (may be empty for club-only)')
            used = set()
            for binding in bindings:
                if not isinstance(binding, dict):
                    raise ValueError('invalid pool person binding')
                slot = binding.get('sourceSlot')
                record = old['slots'].get(slot)
                key = source_key(binding.get('source'), binding.get('sourceId'))
                if (type(slot) is not int or record is None or slot in used or
                        record['name'].upper().split(' ')[0] in ('', 'TEST', 'RESERVE') or
                        binding.get('sha256') != record['sha256'] or key is None or key in out['claims']):
                    raise ValueError('unverified or competing pool person identity')
                evidence(binding.get('identityEvidence')); evidence(binding.get('membershipEvidence'))
                sources(binding.get('sources')); evidence(binding.get('fullName'))
                stored_row=next((p for p in old.get('nativeBinding',{}).get('players',[]) if p['slot']==slot),None)
                stored=stored_row['metadata'] if stored_row is not None else None
                if stored is not None:
                    prior=stored.get('research',{})
                    prior_key=source_key(prior.get('source'),prior.get('source_id'))
                    if prior_key is not None and prior_key!=key:raise ValueError('stored pool provider identity changed')
                uid = stored['uuid'] if stored is not None else pool_player_uuid(*key)
                if key in stored_claims and stored_claims[key]!=(pid,slot,uid):
                    raise ValueError('provider already belongs to a different stored pool person')
                if uid in out['players']:
                    raise ValueError('pool person UUID collision')
                info = {'playerUuid':uid, 'clubKey':club_key, 'stableClub':old['rawClub'],
                        'country':country, 'slot':slot, 'nativeName':record['name'],
                        'fullName':binding['fullName'], 'shirt':record['shirt'],
                        'placeholder':False, 'bindingState':'REVIEWED_POOL',
                        'source':key[0], 'sourceId':key[1], 'membershipCutoff':cutoff_day(base_year).isoformat(),
                        'poolRecordSha256':record['sha256'],
                        **({'nativeMetadata':deepcopy(stored),'unsignedNationality':stored_row.get('unsignedNationality',False)} if stored is not None else {})}
                out['players'][uid] = info
                out['claims'][key] = [uid]
                club['players'].append(uid)
                used.add(slot)
            selected.add(pid)
    return out


def registration_inventory(root, native, documents, *, base_year=2026):
    # No extra read or changes to the old TEAM-only path without explicit reviews.
    if not any('nativePoolBindings' in d for d in documents.values()):
        return native
    _, index = inventory(root, native)
    return bind_registration_inventory(native, index, documents, base_year=base_year)
