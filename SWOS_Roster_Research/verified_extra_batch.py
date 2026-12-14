"""Offline, read-only planning of verified roster additions and TEST replacements. Never runs in the game.

Inputs are the already-loaded canonical TEAM/EXTRA documents, original candidate
shards, national map and packed pool names. Output contains replacement TEAM/EXTRA documents in memory. Publish them together in the normal reviewed Git
commit, not by a second runtime writer or by altering the research SQLite.
"""
from copy import deepcopy
import re
import unicodedata
import uuid
from hashlib import sha1
import json
from pathlib import Path
from native_roster_scope import raw_key, active_rows, national_scope
from roster_import_guards import (source_key, conflicting_proofs, register_source,
                                  existing_source_status, index_counts, shard_summary)

# Same UUID namespace and match checksum as sorgenti/scripts/world_import.py.
NAMESPACE = uuid.UUID('af19cc5a-6529-537b-935b-407bd73b75fb')
SKILLS = ('passing', 'velocity', 'heading', 'tackling', 'control', 'speed', 'finishing')
CUTOFF = '2026-07-01'


def norm(value):
    value = str(value).casefold().translate(str.maketrans({'ø': 'o', 'ł': 'l', 'ð': 'd', 'þ': 'th'}))
    return ''.join(c for c in unicodedata.normalize('NFKD', value) if c.isalnum())


def canonical(club_id, slot=None):
    key = '2627/team/' + club_id
    if slot is not None:
        key += '/player/' + str(slot)
    return str(uuid.uuid5(NAMESPACE, key))


def checksum(players):
    return sha1(bytes(x for p in players for x in (p['position'] & 7, *(p[k] & 15 for k in SKILLS), p['price'] & 255))).hexdigest()[:16]


def plan(team_docs, extra_docs, candidate_docs, national_records, pool_names, proofs, *, team_changes=None, manifest=None):
    """Return (replacement_docs, outcomes); no input mutation, no writes.

    A proof is an explicitly verified source join, not a nominal observation.
    Required: clubKey, clubId, source, sourceId, candidateName, fullName,
    gameName, fifa, position, shirt, cutoff, identityEvidence, membershipEvidence,
    sources (URLs). The caller must review actual evidence incl. aliases and
    senior registration; presence of these fields is NOT independent certification.
    pool_names must include all non-placeholder real packed pool player names.
    """
    owners, overlays, names, ids, observed, national = {}, {}, set(), set(), {}, {}
    existing_sources, aliases, associations = {}, {}, {}
    existing_records = {}
    def remember(name, identity):
        names.add(norm(name))
        parts = str(name).split()
        if parts and norm(parts[-1]):
            aliases.setdefault(norm(parts[-1]), set()).add(identity)
    national, associations = national_scope(national_records, manifest)
    alias_sources = active_rows(team_docs, extra_docs, manifest)
    # A migrated compiler club retains its original UUID and slot namespace.
    # Only historical raw keys actually present and validated by active_rows
    # can witness that origin; a bare manifest entry is not enough.
    origins = {}
    for doc in team_docs.values():
        for row in doc['teams']:
            if row['team']['country_number'] not in range(80, 86):
                head = row['team']
                origins.setdefault(row['uuid'], set()).add((head['country_number'], head['team_ordinal']))
    for folder, docs in (('TEAM', team_docs), ('EXTRA', extra_docs)):
        for file, doc in docs.items():
            if doc.get('type') != ('team' if folder == 'TEAM' else 'squad_extras'):
                raise ValueError('unexpected source type: ' + file)
            if folder == 'EXTRA' and str(doc.get('world')) != '2627':
                raise ValueError('wrong EXTRA world: ' + file)
            for row in doc['teams']:
                # National TEAM records are representations of people, not a
                # second club membership; do not treat them as duplicate clubs.
                if row['team']['country_number'] in range(80, 86) or raw_key(row) in alias_sources:
                    continue
                uid = row['uuid']
                index = owners if folder == 'TEAM' else overlays
                if uid in index:
                    raise ValueError('duplicate club key: ' + uid)
                index[uid] = (file, row)
                for p in row['players' if folder == 'TEAM' else 'extra_players']:
                    remember(p['player_name'], p['uuid'])
                    research = p.get('research', {})
                    if research.get('full_name'):
                        remember(research['full_name'], p['uuid'])
                    if research.get('source') and research.get('source_id'):
                        provider = source_key(research['source'], research['source_id'])
                        register_source(existing_sources, provider, uid, p['uuid'], research.get('full_name'), p['player_name'])
                        existing_records[provider] = p
                    if p['uuid'] in ids:
                        raise ValueError('duplicate player UUID: ' + p['uuid'])
                    ids.add(p['uuid'])
    for name in pool_names:
        remember(name, 'pool:' + norm(name))
    for doc in candidate_docs.values():
        if doc.get('schema') != 'SWOS_NOMINAL_EXTRA_CANDIDATES_1':
            raise ValueError('unexpected candidate schema')
        for club in doc['clubs']:
            for g in club['groups']:
                for o in g['observations']:
                    provider_key = source_key(o.get('source'), o.get('sourceId'))
                    if provider_key is None:
                        continue
                    key = (club['clubKey'], *provider_key)
                    observed.setdefault(key, set()).add((norm(g['name']), doc.get('country'), club.get('association'), club.get('file')))
    changed, outcomes, used_sources = {}, [], set()
    compiler_ns = uuid.uuid5(uuid.NAMESPACE_URL, 'https://us.swos.eu/team-data')
    team_out = team_changes if team_changes is not None else {}
    proofs = sorted(proofs, key=lambda p: (str(p.get('clubKey')), str(p.get('source')), str(p.get('sourceId'))))
    conflicts = conflicting_proofs(proofs)
    for p in proofs:
        key = (p.get('clubKey'), p.get('source'), str(p.get('sourceId')))
        uid = key[0]
        def reject(reason):
            outcomes.append((key, reason))
        provider_key = source_key(p.get('source'), p.get('sourceId'))
        if provider_key is None:
            reject('INVALID_SOURCE_ID'); continue
        if provider_key in conflicts:
            reject('CONFLICTING_REVIEWED_SOURCE'); continue
        if (p.get('cutoff') != CUTOFF or not isinstance(p.get('identityEvidence'), str) or not p['identityEvidence'].strip()
                or not isinstance(p.get('membershipEvidence'), str) or not p['membershipEvidence'].strip()
                or not isinstance(p.get('sources'), list) or not p['sources']
                or any(not isinstance(s, str) or not s.startswith('https://') for s in p['sources'])):
            reject('MISSING_VERIFIED_EVIDENCE'); continue
        candidate = norm(p.get('candidateName', ''))
        observations = observed.get(key, set())
        # Existing-player binding is explicitly reviewed, not a missing-name
        # candidate. A consumed provider group may also be absent. Both need
        # the reviewed association and exact active native identity below.
        # New players still require the nominal observation.
        consumed = not observations and (key[1:] in existing_sources or
            (isinstance(p.get('existingPlayerUuid'),str) and bool(p['existingPlayerUuid']) and
             isinstance(p.get('expectedNativeName'),str) and bool(p['expectedNativeName']) and
             isinstance(p.get('_reviewCountry'),str)))
        if not candidate or (not consumed and
                (len(observations) != 1 or next(iter(observations))[0] != candidate)):
            reject('SOURCE_ID_OR_CANDIDATE_MISMATCH'); continue
        if key[1:] in used_sources:
            reject('DUPLICATE_BATCH_SOURCE'); continue
        if uid not in owners:
            reject('CLUB_ID_MISMATCH'); continue
        file, original = owners[uid]
        base = next((r for r in team_out.get(file, team_docs[file])['teams'] if r['uuid'] == uid), None)
        head = base['team']
        raw_origins = origins[uid]
        native_ids = {'native:%d:%d' % pair for pair in raw_origins}
        # A reviewed club UUID already identifies the club. Derive a missing
        # compiler technical key only from the actual UUID-generating origin.
        # Legacy names/IDs are not reversible: their exact key is still needed.
        matching_origins = [pair for pair in raw_origins
                            if uid == str(uuid.uuid5(compiler_ns, '26-27/team/%d/%d' % pair))]
        club_id = p.get('clubId')
        if club_id is None and len(matching_origins) == 1:
            club_id = 'native:%d:%d' % matching_origins[0]
        if not isinstance(club_id, str):
            reject('CLUB_ID_MISMATCH'); continue
        compiler = club_id in native_ids and bool(matching_origins)
        legacy = club_id.startswith('club:') and canonical(club_id) == uid
        if not (compiler or legacy):
            reject('CLUB_ID_MISMATCH'); continue
        def slot_uuid(i):
            if legacy:
                return canonical(club_id, i)
            return str(uuid.uuid5(uuid.UUID(uid), ('player/%d' % i) if i < 16 else ('extra/%d' % (i-16))))
        if consumed:
            country = p.get('_reviewCountry')
            association, candidate_file = country, file
        else:
            _, country, association, candidate_file = next(iter(observations))
        if (not isinstance(country, str) or country != association or candidate_file != file
                or p.get('_reviewCountry', country) != country
                or associations.get(head['country_number']) != {country}):
            reject('ASSOCIATION_OR_FILE_MISMATCH'); continue
        if file in extra_docs and extra_docs[file].get('country') != head['country_number']:
            reject('OVERLAY_FILE_MISMATCH'); continue
        if provider_key in existing_sources:
            status = existing_source_status(existing_sources[provider_key], uid, p, norm)
            if 'existingPlayerUuid' in p and existing_sources[provider_key][1]!=p['existingPlayerUuid']:
                reject('EXISTING_PLAYER_UUID_MISMATCH'); continue
            if status == 'SOURCE_ALREADY_PRESENT':
                record = existing_records[provider_key]
                fields = {'position':p.get('position'), 'shirt_number':p.get('shirt'),
                          'nationality':national.get(p.get('fifa')) if isinstance(p.get('fifa'),str) else None}
                differences = sorted(k for k,v in fields.items() if type(v) is not int or v != record.get(k))
                if differences:
                    status = 'SOURCE_FIELD_CHANGE_REVIEW:' + ','.join(differences)
            reject(status); continue
        empty_overlay = {'type':'squad_extras','world':'2627','country':head['country_number'],
                         'source_fingerprint':'data-compiler','teams':[]}
        source_overlay = extra_docs.get(file, empty_overlay)
        old_file, old = overlays.get(uid, (file, None))
        roster = base['players']
        if len(roster) != 16 or checksum(roster) != base['checksum'] or old_file != file:
            reject('BASE_CHECKSUM_OR_BINDING'); continue
        current_doc = changed.get(file, source_overlay)
        current = next((r for r in current_doc['teams'] if r['uuid'] == uid), None)
        if current is not None and (current['checksum'] != base['checksum'] or any(current['team'].get(k) != head[k] for k in ('country_number', 'team_ordinal', 'team_name'))):
            reject('OVERLAY_BINDING'); continue
        extras = [] if current is None else current['extra_players']
        if any(x['uuid'] != slot_uuid(i) and
               not (i >= 16 and x['uuid'] == str(uuid.uuid5(uuid.UUID(uid), 'test30/%d' % (i-16))))
               for i, x in enumerate(roster + extras)):
            reject('NONCANONICAL_SLOT'); continue
        full, game = p.get('fullName'), p.get('gameName')
        role, shirt, fifa = p.get('position'), p.get('shirt'), p.get('fifa')
        if (not isinstance(full, str) or not norm(full) or not isinstance(game, str) or not game
                or game != game.upper() or not game.isascii() or not 1 <= len(game) <= 22
                or not re.fullmatch(r"[A-Z0-9 .'-]+", game) or type(role) is not int or not 0 <= role <= 7
                or type(shirt) is not int or not 1 <= shirt <= 99 or fifa not in national):
            reject('INVALID_PLAYER_FIELDS'); continue
        if 'existingPlayerUuid' in p:
            # Explicit reviewed identity join; never infer a person from a
            # name or attach a provider ID to a TEST slot. Retain all native
            # fields, UUID, checksum and any existing provenance.
            squad = roster + extras
            slots = [i for i,x in enumerate(squad) if x['uuid']==p['existingPlayerUuid']]
            if len(slots)!=1:
                reject('EXISTING_PLAYER_UUID_MISMATCH'); continue
            slot = slots[0]; old_player = squad[slot]
            if (old_player['player_name']=='TEST' or re.match(r'^(TEST|RESERVE)(?:\s|$)',old_player['player_name'],re.I)
                    or old_player['player_name']!=p.get('expectedNativeName')
                    or old_player['position']!=role or old_player['shirt_number']!=shirt
                    or old_player['nationality']!=national[fifa]):
                reject('EXISTING_PLAYER_FIELDS_REVIEW'); continue
            research = old_player.get('research',{})
            if research.get('source') or research.get('source_id'):
                reject('EXISTING_PLAYER_SOURCE_REVIEW'); continue
            if slot<16 and team_changes is None:
                reject('BASE_BINDING_REQUIRES_TEAM_PLAN'); continue
            player = deepcopy(old_player)
            player['research'] = dict(research, source=provider_key[0],source_id=provider_key[1],
                full_name=full,fifa=fifa,membership_cutoff=CUTOFF,identity_evidence=p['identityEvidence'],
                membership_evidence=p['membershipEvidence'],sources=list(p['sources']))
            if slot<16:
                if file not in team_out:team_out[file]=deepcopy(team_docs[file])
                target=next(r for r in team_out[file]['teams'] if r['uuid']==uid)
                target['players'][slot]=player
            else:
                if file not in changed:changed[file]=deepcopy(source_overlay)
                dest=next(r for r in changed[file]['teams'] if r['uuid']==uid)
                dest['extra_players'][slot-16]=player
            register_source(existing_sources,provider_key,uid,player['uuid'],full,player['player_name'])
            existing_records[provider_key]=player
            used_sources.add(provider_key)
            outcomes.append((key,'EXISTING_IDENTITY_BOUND'))
            continue
        if {norm(full), norm(game), candidate} & names:
            reject('NAME_ALREADY_PRESENT_OR_HOMONYM'); continue
        # Surname hits are review leads, not proof of the same person.
        # Require explicit per-existing-record clearances for these leads.
        possible = set()
        for label in (full, game, p['candidateName']):
            possible.update(aliases.get(norm(label.split()[-1]), ()))
        reviewed = p.get('reviewedAliases', [])
        if not isinstance(reviewed, list) or any(not isinstance(x, str) for x in reviewed) or possible - set(reviewed):
            reject('POSSIBLE_ALIAS_REVIEW:' + ','.join(sorted(possible))); continue
        squad = roster + extras
        # Exact TEST only, same role, preserve existing slot UUID and all real records.
        eligible = [i for i, x in enumerate(squad)
                    if x['player_name'] == 'TEST' and x['position'] == role
                    and (i >= 16 or team_changes is not None)]
        eligible = [i for i in eligible if not any(j != i and x['shirt_number'] == shirt for j, x in enumerate(squad))]
        replace_slot = min(eligible, key=lambda i: (i >= 16, squad[i]['shirt_number'] != shirt, i)) if eligible else None
        if replace_slot is None:
            if any(x['shirt_number'] == shirt for x in squad):
                reject('SHIRT_ALREADY_USED'); continue
            if len(extras) >= 14:
                reject('ROSTER_FULL'); continue
            if any(re.match(r'^(TEST|RESERVE)(?:\s|$)', x['player_name'], re.I) for x in roster):
                reject('BASE_PLACEHOLDER_REVIEW'); continue
            new_uuid = slot_uuid(len(squad))
            if new_uuid in ids:
                reject('PLAYER_UUID_COLLISION'); continue
        else:
            new_uuid = squad[replace_slot]['uuid']
        player = {'uuid': new_uuid, 'nationality': national[fifa], 'cached_match_value': 0,
                  'shirt_number': shirt, 'player_name': game, 'position': role, 'face': 0,
                  'flags': 0, 'cards': 0, 'injury': 0, 'status_bucket': 0,
                  **dict.fromkeys(SKILLS, 0), 'price': 0, 'goal_stats': [0, 0, 0, 0], 'form': 0,
                  'research': {'status': 'ATTRIBUTES_PENDING_ZERO', 'source': key[1], 'source_id': key[2],
                               'full_name': full, 'fifa': fifa, 'membership_cutoff': CUTOFF,
                               'identity_evidence': p['identityEvidence'], 'membership_evidence': p['membershipEvidence'],
                               'reviewed_aliases': sorted(possible),
                               'unknown_attributes': [*SKILLS, 'price', 'face'], 'sources': list(p['sources'])}}
        if file not in changed:
            changed[file] = deepcopy(source_overlay)
        dest = next((r for r in changed[file]['teams'] if r['uuid'] == uid), None)
        if dest is None:
            dest = {'uuid': uid, 'checksum': base['checksum'],
                    'team': {k: head[k] for k in ('country_number', 'team_ordinal', 'team_name')}, 'extra_players': []}
            changed[file]['teams'].append(dest)
        if replace_slot is None:
            dest['extra_players'].append(player)
            status = 'APPEND_PREPARED'
        elif replace_slot >= 16:
            dest['extra_players'][replace_slot-16] = player
            status = 'EXTRA_TEST_REPLACED'
        else:
            if file not in team_out:
                team_out[file] = deepcopy(team_docs[file])
            target = next(r for r in team_out[file]['teams'] if r['uuid'] == uid)
            target['players'][replace_slot] = player
            target['checksum'] = checksum(target['players'])
            dest['checksum'] = target['checksum']
            status = 'BASE_TEST_REPLACED'
        for label in (full, game, p['candidateName']):
            remember(label, new_uuid)
        ids.add(new_uuid); used_sources.add(key[1:])
        outcomes.append((key, status))
    return changed, outcomes


def packed_pool_names(pool):
    """Real names in both packed pool base and EXTRA share the R dedup guard."""
    names = []
    for club in pool['clubs']:
        roster = club.get('roster', {})
        for hex_record in [p['record'] for p in roster.get('real_players', [])] + roster.get('extra_players', []):
            record = bytes.fromhex(hex_record)
            if len(record) != 38:
                raise ValueError('invalid packed pool player')
            name = record[3:26].split(b'\0', 1)[0].decode('latin-1').strip()
            if not name:
                raise ValueError('empty packed pool name')
            if name != 'TEST':
                names.append(name)
    return names


def prepare(root, proofs):
    """One read per input file, no file writes; use only from offline tooling."""
    root = Path(root)
    world = root / 'data_json/worlds/2627'
    research = root / 'SWOS_Roster_Research/results_2627/import_candidates'
    def read(path):
        return json.loads(path.read_text(encoding='utf-8-sig'))
    def load(folder):
        return {p.name: read(p) for p in sorted(folder.glob('*.json'))}
    teams, extras, candidates = load(world / 'teams'), load(world / 'squad_extras'), load(research / 'extras')
    manifest = read(root / 'diagnostica/squad_extras_2627_manifest.json')
    expected = {r['filename'] for r in manifest['country_files']}
    if not expected or not expected <= teams.keys() or not expected <= extras.keys():
        raise ValueError('incomplete native input files')
    index = read(research / 'INDEX.json')
    # The retained index is a completeness guard, not a sporting authority.
    expected = index_counts(index, 2026)
    actual = {}
    for file, doc in candidates.items():
        code = Path(file).stem
        summary = shard_summary(doc, code)
        actual[code] = (summary['clubs'], summary['nameGroups'])
    if not expected or expected != actual:
        raise ValueError('candidate shard/index mismatch')
    nationals = read(root / 'docs/NATIONAL_ROSTER_SOURCE_MAP_2627.json')['records']
    pool = read(world / 'competitions/bottom_pools.json')
    names = packed_pool_names(pool)
    team_changes = {}
    registry = read(world / 'competitions/team_files.json')
    changed, outcomes = plan(teams, extras, candidates, nationals, names, proofs,
                             team_changes=team_changes, manifest=registry)
    docs = {str((world / 'squad_extras' / file).relative_to(root)): doc for file, doc in changed.items()}
    docs.update({str((world / 'teams' / file).relative_to(root)): doc for file, doc in team_changes.items()})
    return docs, outcomes


def selftest():
    from roster_import_guards import selftest as guard_test
    guard_test()
    def record(name):
        return (bytes(3)+name.encode('ascii').ljust(23,bytes(1))+bytes(12)).hex()
    assert packed_pool_names({'clubs':[{'roster':{'real_players':[{'record':record('REAL BASE')}],
        'extra_players':[record('TEST'),record('REAL EXTRA')]}}]})==['REAL BASE','REAL EXTRA']
    club = 'club:eng.example'
    uid = canonical(club)
    base = [{'uuid': canonical(club, i), 'player_name': 'BASE ' + str(i), 'position': 0,
             'shirt_number': i + 1, 'price': 1, **dict.fromkeys(SKILLS, 0)} for i in range(16)]
    row = {'uuid': uid, 'checksum': checksum(base), 'team': {'country_number': 8, 'team_ordinal': 1, 'team_name': 'EXAMPLE'}, 'players': base}
    teams = {'ENG.json': {'type': 'team', 'teams': [row]}}
    extras = {'ENG.json': {'type': 'squad_extras', 'world': '2627', 'country': 8, 'teams': []}}
    groups = [{'name': name, 'observations': [{'source': 'TM', 'sourceId': str(i)}]} for i, name in enumerate(('Player One', 'Player Two', 'Player Three'), 1)]
    candidates = {'ENG': {'schema': 'SWOS_NOMINAL_EXTRA_CANDIDATES_1', 'country': 'ENG', 'clubs': [{'clubKey': uid, 'association': 'ENG', 'file': 'ENG.json', 'groups': groups}]}}
    nationals = [{'fifa': 'ENG', 'expanded': {'nationality': 8}, 'source': {'team_file': 8}}]
    def proof(i, name, shirt):
        return {'clubKey': uid, 'clubId': club, 'source': 'TM', 'sourceId': str(i), 'candidateName': name,
                'fullName': name, 'gameName': name.upper(), 'fifa': 'ENG', 'position': 6, 'shirt': shirt,
                'cutoff': CUTOFF, 'identityEvidence': 'synthetic identity', 'membershipEvidence': 'synthetic membership',
                'sources': ['https://example.invalid/synthetic']}
    a, b, c = proof(1, 'Player One', 30), proof(2, 'Player Two', 31), proof(3, 'Player Three', 31)
    before = deepcopy((teams, extras, candidates))
    out, results = plan(teams, extras, candidates, nationals, [], [c, b, a])
    assert [r[1] for r in results] == ['APPEND_PREPARED', 'APPEND_PREPARED', 'SHIRT_ALREADY_USED']
    ps = out['ENG.json']['teams'][0]['extra_players']
    assert [x['uuid'] for x in ps] == [canonical(club, 16), canonical(club, 17)]
    assert all(x['price'] == 0 and x['nationality'] == 8 for x in ps)
    guest = deepcopy(row)
    guest['team'].update(country_number=187, team_ordinal=10)
    migrated = dict(teams, **{'GUESTS.json': {'type':'team','teams':[guest]}})
    result, status = plan(migrated, extras, candidates, nationals, [], [a],
                          manifest={'aliases':[{'from':'187:11','to':'8:2'}]})
    assert status[0][1] == 'APPEND_PREPARED' and result == {'ENG.json':{'type':'squad_extras','world':'2627','country':8,'teams':[dict(out['ENG.json']['teams'][0],extra_players=ps[:1])]}}
    # Compiler-generated club migrated without regenerating club/player UUIDs.
    ns = uuid.uuid5(uuid.NAMESPACE_URL, 'https://us.swos.eu/team-data')
    cu = str(uuid.uuid5(ns, '26-27/team/187/10'))
    cb = deepcopy(row); cb['uuid'] = cu
    for i, player in enumerate(cb['players']):
        player['uuid'] = str(uuid.uuid5(uuid.UUID(cu), 'player/%d' % i))
    old = deepcopy(cb); old['team'].update(country_number=187, team_ordinal=10)
    ct = {'ENG.json':{'type':'team','teams':[cb]}, 'GUESTS.json':{'type':'team','teams':[old]}}
    cc = deepcopy(candidates); cc['ENG']['clubs'][0]['clubKey'] = cu
    mf = {'aliases':[{'from':'187:11','to':'8:2'}]}
    for ref in ('native:187:10','native:8:1'):
        cp = dict(a, clubKey=cu, clubId=ref)
        changed, status = plan(ct, extras, cc, nationals, [], [cp], manifest=mf)
        assert status[0][1]=='APPEND_PREPARED'
        assert changed['ENG.json']['teams'][0]['extra_players'][0]['uuid']==str(uuid.uuid5(uuid.UUID(cu),'extra/0'))
        assert plan(ct, changed, cc, nationals, [], [cp], manifest=mf)[1][0][1]=='SOURCE_ALREADY_PRESENT'
        assert plan(ct, changed, cc, nationals, [], [dict(cp,clubId='native:187:99')], manifest=mf)[1][0][1]=='CLUB_ID_MISMATCH'
    auto = dict(a, clubKey=cu)
    del auto['clubId']
    assert plan(ct, extras, cc, nationals, [], [auto], manifest=mf)[1][0][1]=='APPEND_PREPARED'
    bad_auto = dict(a); del bad_auto['clubId']
    assert plan(teams, extras, candidates, nationals, [], [bad_auto])[1][0][1]=='CLUB_ID_MISMATCH'
    # Without the actual historical row, a bare alias cannot prove origin.
    assert plan({'ENG.json':ct['ENG.json']},extras,cc,nationals,[],[dict(a,clubKey=cu,clubId='native:187:10')],manifest=mf)[1][0][1]=='CLUB_ID_MISMATCH'
    created, outcome = plan(teams, {}, candidates, nationals, [], [a])
    assert outcome[0][1] == 'APPEND_PREPARED' and created['ENG.json']['country'] == 8
    assert created['ENG.json']['teams'][0]['extra_players'] == ps[:1]
    assert (teams, extras, candidates) == before
    assert plan(teams, out, candidates, nationals, [], [a])[1][0][1] == 'SOURCE_ALREADY_PRESENT'
    assert plan(teams, out, {}, nationals, [], [dict(a,_reviewCountry='ENG')])[1][0][1] == 'SOURCE_ALREADY_PRESENT'
    assert plan(teams, out, {}, nationals, [], [dict(a,_reviewCountry='ITA')])[1][0][1] == 'ASSOCIATION_OR_FILE_MISMATCH'
    assert plan(teams, extras, {}, nationals, [], [dict(a,_reviewCountry='ENG')])[1][0][1] == 'SOURCE_ID_OR_CANDIDATE_MISMATCH'
    assert plan(teams, out, candidates, nationals, [], [dict(a, fullName='Different Person')])[1][0][1] == 'SOURCE_NAME_REVIEW'
    unchanged, review = plan(teams, out, candidates, nationals, [], [dict(a,shirt=35,position=5)])
    assert not unchanged and review[0][1]=='SOURCE_FIELD_CHANGE_REVIEW:position,shirt_number'
    blocked, outcomes = plan(teams, extras, candidates, nationals, [], [a, dict(a, shirt=33), b])
    assert [s for _, s in outcomes] == ['CONFLICTING_REVIEWED_SOURCE'] * 2 + ['APPEND_PREPARED']
    assert len(blocked['ENG.json']['teams'][0]['extra_players']) == 1
    assert blocked['ENG.json']['teams'][0]['extra_players'][0]['research']['source_id'] == '2'
    assert plan(teams, extras, candidates, nationals, [], [dict(a, clubKey='foreign'), a])[0] == {}
    assert plan(teams, extras, candidates, nationals, [], [dict(a, sourceId=None)])[1][0][1] == 'INVALID_SOURCE_ID'
    assert [s for _, s in plan(teams, extras, candidates, nationals, [], [a, dict(a)])[1]] == ['APPEND_PREPARED', 'DUPLICATE_BATCH_SOURCE']
    duplicate = deepcopy(out)
    duplicate['ENG.json']['teams'][0]['extra_players'][1]['research']['source_id'] = '1'
    try:
        plan(teams, duplicate, candidates, nationals, [], [])
    except ValueError as exc:
        assert 'different active player records' in str(exc)
    else:
        raise AssertionError('duplicate native source accepted')
    assert (teams, extras, candidates) == before
    assert plan(teams, extras, candidates, nationals, ['Player One'], [a])[1][0][1] == 'NAME_ALREADY_PRESENT_OR_HOMONYM'
    assert plan(teams, extras, candidates, nationals, ['A. ONE'], [a])[1][0][1].startswith('POSSIBLE_ALIAS_REVIEW:')
    assert plan(teams, extras, candidates, nationals, ['A. ONE'], [dict(a, reviewedAliases=['pool:aone'])])[1][0][1] == 'APPEND_PREPARED'
    assert plan(teams, extras, candidates, nationals, [], [dict(a, cutoff='2026-07-02')])[1][0][1] == 'MISSING_VERIFIED_EVIDENCE'
    assert plan(teams, extras, candidates, nationals, [], [dict(a, fifa='XXX')])[1][0][1] == 'INVALID_PLAYER_FIELDS'
    assert plan(teams, extras, candidates, nationals, [], [dict(a, sourceId='99')])[1][0][1] == 'SOURCE_ID_OR_CANDIDATE_MISMATCH'
    assert plan(teams, extras, candidates, nationals, [], [dict(a, clubId='club:eng.other')])[1][0][1] == 'CLUB_ID_MISMATCH'
    full = deepcopy(out)
    full['ENG.json']['teams'][0]['extra_players'] = [dict(ps[0], uuid=canonical(club, i), player_name='EXTRA '+str(i), shirt_number=40+i) for i in range(16, 30)]
    for record in full['ENG.json']['teams'][0]['extra_players']:
        record.pop('research', None)
    assert plan(teams, full, candidates, nationals, [], [a])[1][0][1] == 'ROSTER_FULL'
    # Reviewed provider binding to a real existing slot, without replacing it.
    bindteams=deepcopy(teams); bindrow=bindteams['ENG.json']['teams'][0]
    bindrow['players'][0].update(nationality=8,position=6,shirt_number=30)
    bindrow['checksum']=checksum(bindrow['players'])
    proof_bind=dict(a,existingPlayerUuid=bindrow['players'][0]['uuid'],expectedNativeName='BASE 0')
    binding={}; before_bind=deepcopy(bindteams)
    ex,rs=plan(bindteams,extras,candidates,nationals,[],[proof_bind],team_changes=binding)
    assert not ex and rs[0][1]=='EXISTING_IDENTITY_BOUND' and bindteams==before_bind
    actual=binding['ENG.json']['teams'][0]
    assert actual['checksum']==bindrow['checksum'] and actual['players'][1:]==bindrow['players'][1:]
    assert {k:v for k,v in actual['players'][0].items() if k!='research'}==bindrow['players'][0]
    assert plan(binding,extras,candidates,nationals,[],[proof_bind])[1][0][1]=='SOURCE_ALREADY_PRESENT'
    isolated={}
    assert plan(bindteams,extras,{},nationals,[],[dict(proof_bind,_reviewCountry='ENG')],team_changes=isolated)[1][0][1]=='EXISTING_IDENTITY_BOUND'
    assert plan(bindteams,extras,{},nationals,[],[dict(proof_bind,_reviewCountry='ITA')],team_changes={})[1][0][1]=='ASSOCIATION_OR_FILE_MISMATCH'
    assert plan(bindteams,extras,{},nationals,[],[proof_bind],team_changes={})[1][0][1]=='SOURCE_ID_OR_CANDIDATE_MISMATCH'
    assert plan(bindteams,extras,candidates,nationals,[],[dict(proof_bind,expectedNativeName='WRONG')],team_changes={})[1][0][1]=='EXISTING_PLAYER_FIELDS_REVIEW'
    assert plan(binding,extras,candidates,nationals,[],[dict(proof_bind,existingPlayerUuid='wrong')])[1][0][1]=='EXISTING_PLAYER_UUID_MISMATCH'
    # Two sequential TEST replacements exercise current base/overlay checksums.
    test_teams = deepcopy(teams)
    test_row = test_teams['ENG.json']['teams'][0]
    for i in (0, 1):
        test_row['players'][i].update(player_name='TEST', position=6)
    test_row['checksum'] = checksum(test_row['players'])
    test_before = deepcopy(test_teams)
    team_updates = {}
    overlay, rs = plan(test_teams, extras, candidates, nationals, [], [a,b], team_changes=team_updates)
    assert [r[1] for r in rs] == ['BASE_TEST_REPLACED'] * 2
    new_row = team_updates['ENG.json']['teams'][0]
    assert new_row['players'][0]['uuid'] == canonical(club, 0)
    assert new_row['players'][2:] == test_row['players'][2:]
    assert new_row['checksum'] == overlay['ENG.json']['teams'][0]['checksum'] == checksum(new_row['players'])
    assert test_teams == test_before
    assert plan(team_updates, overlay, candidates, nationals, [], [a])[1][0][1] == 'SOURCE_ALREADY_PRESENT'
    extra_test = deepcopy(out)
    extra_test['ENG.json']['teams'][0]['extra_players'][0] = dict(ps[0], player_name='TEST', uuid=str(uuid.uuid5(uuid.UUID(uid), 'test30/0')))
    extra_test['ENG.json']['teams'][0]['extra_players'][0].pop('research')
    x, rs = plan(teams, extra_test, candidates, nationals, [], [dict(c, shirt=30)])
    assert rs[0][1] == 'EXTRA_TEST_REPLACED' and x['ENG.json']['teams'][0]['extra_players'][0]['uuid'] == extra_test['ENG.json']['teams'][0]['extra_players'][0]['uuid']
    assert norm('Þórður Ø Ł') == 'thord urol'.replace(' ', '')


if __name__ == '__main__':
    selftest()
    print('verified EXTRA batch planner: PASS (synthetic only)')
