"""Shared, read-only integrity checks for nominal and verified roster inputs.
No evidence promotion, identity inference, or TEAM/EXTRA writes.
"""
import re


def source_key(source, ident):
    if not isinstance(source, str) or not source.strip() or isinstance(ident, bool):
        return None
    if not isinstance(ident, (str, int)) or not str(ident).strip():
        return None
    return source, str(ident)


def conflicting_proofs(proofs):
    """Reject every inconsistent proof for the same provider ID, not first-wins.

    Exact repetitions remain eligible for the existing idempotence guard. A
    different proof, even for the same club, needs review; no field is selected
    here. This only compares reviewed inputs, not historical nominal leads.
    """
    first, conflicts = {}, set()
    for proof in proofs:
        key = source_key(proof.get('source'), proof.get('sourceId'))
        if key is None:
            continue
        if key in first and first[key] != proof:
            conflicts.add(key)
        else:
            first.setdefault(key, proof)
    return conflicts


def register_source(index, key, club, player_uuid, full_name, game_name):
    """Record one active owner after the caller has excluded native aliases."""
    if key is None:
        raise ValueError('invalid native research source ID')
    owner = (club, player_uuid, full_name, game_name)
    if key in index and index[key] != owner:
        raise ValueError('source ID already assigned to different active player records: %s:%s' % key)
    index[key] = owner


def existing_source_status(owner, club, proof, norm):
    if owner[0] != club:
        return 'SOURCE_OTHER_CLUB_REVIEW'
    # Prefer the stored full name if one exists. Older native records may only
    # have a game name; this is a no-op check, not an alias or rename decision.
    actual = owner[2] or owner[3]
    proposed = proof.get('fullName') if owner[2] else proof.get('gameName')
    if not isinstance(proposed, str) or not norm(proposed) or norm(actual) != norm(proposed):
        return 'SOURCE_NAME_REVIEW'
    return 'SOURCE_ALREADY_PRESENT'


def valid_country(code):
    return isinstance(code, str) and (code == 'UNMAPPED' or re.fullmatch(r'[A-Z]{3}', code) is not None)


def validate_index_scope(index, year):
    if not isinstance(index, dict) or index.get('schema') != 'SWOS_NOMINAL_IMPORT_INDEX_1' or index.get('researchYear') != year:
        raise ValueError('EXTRA candidate index year/schema mismatch')


def index_counts(index, year):
    validate_index_scope(index, year)
    rows = index.get('extras')
    if not isinstance(rows, list):
        raise ValueError('invalid EXTRA index rows')
    counts = {}
    for row in rows:
        if not isinstance(row, dict) or not valid_country(row.get('country')):
            raise ValueError('invalid EXTRA index country')
        code = row['country']
        pair = (row.get('clubs'), row.get('nameGroups'))
        if code in counts or any(type(n) is not int or n < 0 for n in pair):
            raise ValueError('duplicate country or invalid EXTRA index counts: ' + code)
        counts[code] = pair
    return counts


def shard_summary(packet, code):
    if (not valid_country(code) or not isinstance(packet, dict)
            or packet.get('schema') != 'SWOS_NOMINAL_EXTRA_CANDIDATES_1'
            or packet.get('country') != code or not isinstance(packet.get('clubs'), list)):
        raise ValueError('EXTRA candidate shard scope mismatch: ' + str(code))
    clubs = packet['clubs']
    if any(not isinstance(c, dict) or not isinstance(c.get('groups'), list) for c in clubs):
        raise ValueError('invalid EXTRA candidate groups: ' + code)
    return {'country': code, 'clubs': len(clubs), 'nameGroups': sum(len(c['groups']) for c in clubs)}


def selftest():
    def fails(fn, *args):
        try:
            fn(*args)
        except ValueError:
            return
        raise AssertionError('invalid input accepted')

    a = {'source': 'EFEM', 'sourceId': '12', 'clubKey': 'a', 'fullName': 'One'}
    b = dict(a, clubKey='b')
    c = dict(a, fullName='Two')
    d = dict(a, sourceId='13')
    assert conflicting_proofs([a, dict(a), d]) == set()
    assert conflicting_proofs([a, b, d]) == conflicting_proofs([d, b, a]) == {('EFEM', '12')}
    assert conflicting_proofs([a, c]) == {('EFEM', '12')}
    assert source_key('EFEM', 12) == ('EFEM', '12')
    assert source_key('EFEM', None) is None and source_key('EFEM', True) is None
    assert source_key('', '12') is None
    sources = {}
    key = ('EFEM', '12')
    register_source(sources, key, 'a', 'p1', 'One', 'ONE')
    register_source(sources, key, 'a', 'p1', 'One', 'ONE')
    fails(register_source, sources, key, 'a', 'p2', 'One', 'ONE')
    fails(register_source, sources, key, 'b', 'p1', 'One', 'ONE')
    assert existing_source_status(sources[key], 'a', a, str.casefold) == 'SOURCE_ALREADY_PRESENT'
    assert existing_source_status(sources[key], 'a', c, str.casefold) == 'SOURCE_NAME_REVIEW'
    assert existing_source_status(sources[key], 'b', b, str.casefold) == 'SOURCE_OTHER_CLUB_REVIEW'
    assert existing_source_status(('a', 'p1', None, 'ONE'), 'a', dict(a, gameName='ONE'), str.casefold) == 'SOURCE_ALREADY_PRESENT'
    shard = {'schema': 'SWOS_NOMINAL_EXTRA_CANDIDATES_1', 'country': 'ENG', 'clubs': [{'groups': [{}]}]}
    row = shard_summary(shard, 'ENG')
    index = {'schema': 'SWOS_NOMINAL_IMPORT_INDEX_1', 'researchYear': 2026, 'extras': [row]}
    assert index_counts(index, 2026) == {'ENG': (1, 1)}
    fails(index_counts, dict(index, extras=[row, row]), 2026)
    fails(index_counts, dict(index, extras=[dict(row, clubs=True)]), 2026)
    fails(index_counts, dict(index, extras=[dict(row, nameGroups=-1)]), 2026)
    fails(index_counts, index, 2027)
    fails(shard_summary, shard, 'ITA')
    fails(shard_summary, dict(shard, clubs=[{}]), 'ENG')
    assert shard_summary(dict(shard, country='UNMAPPED'), 'UNMAPPED')['nameGroups'] == 1
    print('PASS roster import guards: conflicting reviewed proofs, active source owners, shard/index scope')


if __name__ == '__main__':
    selftest()
