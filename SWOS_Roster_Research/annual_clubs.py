"""Validate explicitly reviewed club changes in the existing annual decisions.

Provider observations remain leads. This is not a new catalogue, a sporting
algorithm, a native-ID allocator, or a writer of CE membership.
"""
from collections import Counter
from copy import deepcopy
from pathlib import Path
import re

from annual_registration import SCHEMA, cutoff_day, day, evidence, sources, read_decisions
from roster_import_guards import source_key
from season_config import year_value


def identity(obj):
    if not isinstance(obj, dict) or set(obj) != {'clubKey', 'source', 'sourceId', 'name'}:
        raise ValueError('explicit club identity required')
    evidence(obj['clubKey']); evidence(obj['name'])
    key = source_key(obj['source'], obj['sourceId'])
    if key is None:
        raise ValueError('invalid club provider identity')
    return obj['clubKey'], key


def review_header(row, year):
    if not isinstance(row, dict) or row.get('state') != 'V':
        raise ValueError('club change not explicitly verified')
    when = day(row.get('date'))
    if not cutoff_day(year-1) < when <= cutoff_day(year):
        raise ValueError('club change outside annual cutoff interval')
    sources(row.get('sources')); evidence(row.get('evidence'))
    evidence(row.get('identityEvidence'))


def identities(rows):
    if not isinstance(rows, list):
        raise ValueError('explicit before/after identities required')
    keys = [identity(row) for row in rows]
    if len({k for k, _ in keys}) != len(keys) or len({p for _, p in keys}) != len(keys):
        raise ValueError('duplicate club identities in change')
    return dict(keys)


def lifecycle(row, year):
    review_header(row, year)
    before, after = identities(row.get('before')), identities(row.get('after'))
    kind = row.get('kind')
    shared = set(before) & set(after)
    if any(before[k] != after[k] for k in shared):
        raise ValueError('continuing club has conflicting provider identity')
    if any(b != a and before[b] == after[a] for b in before for a in after):
        raise ValueError('provider identity reused for different club; resolve identity first')
    if kind == 'RENAME':
        valid = len(before) == len(after) == len(shared) == 1 and row['before'][0]['name'] != row['after'][0]['name']
    elif kind == 'FOUNDATION':
        valid = not before and len(after) == 1
    elif kind == 'DISSOLUTION':
        valid = len(before) == 1 and not after
    elif kind == 'MERGER':
        valid = len(before) >= 2 and len(after) == 1
    elif kind == 'REFOUNDATION':
        valid = len(before) == len(after) == 1 and not shared
    else:
        raise ValueError('unsupported club lifecycle event')
    if not valid:
        raise ValueError('invalid club lifecycle identities/cardinality')
    return deepcopy(row)


def membership(obj, year):
    if not isinstance(obj, dict) or obj.get('state') != 'V' or obj.get('cutoff') != cutoff_day(year).isoformat():
        raise ValueError('verified membership at exact cutoff required')
    evidence(obj.get('competitionId')); evidence(obj.get('pyramid'))
    sources(obj.get('sources')); evidence(obj.get('evidence'))
    if type(obj.get('level')) is not int or obj['level'] < 1:
        raise ValueError('explicit positive pyramid level required')
    return obj


def movement(row, year):
    review_header(row, year)
    identity(row.get('club'))
    a, b = membership(row.get('from'), year-1), membership(row.get('to'), year)
    if a['pyramid'] != b['pyramid']:
        raise ValueError('different pyramids require separate reviewed membership decisions')
    if a['competitionId'] == b['competitionId'] and a['level'] == b['level']:
        raise ValueError('no league membership change')
    # The outcome is a separate reviewed fact. A change in level alone does
    # not establish a sporting promotion, a relegation or a playoff result.
    kind = row.get('kind')
    evidence(row.get('outcomeEvidence')); sources(row.get('outcomeSources'))
    if kind == 'PROMOTION':
        valid = b['level'] < a['level'] and a['competitionId'] != b['competitionId']
    elif kind == 'RELEGATION':
        valid = b['level'] > a['level'] and a['competitionId'] != b['competitionId']
    elif kind in ('ADMINISTRATIVE', 'REORGANIZATION', 'LATERAL'):
        valid = kind != 'LATERAL' or b['level'] == a['level']
    else:
        raise ValueError('unsupported club membership outcome')
    if not valid:
        raise ValueError('reviewed outcome conflicts with the two league memberships')
    return deepcopy(row)


def project(year, documents):
    """Check a whole edition, so conflicting identity claims cannot both pass."""
    year = year_value(year)
    if year < 2027:
        raise ValueError('club transitions start after 2026')
    ready, blocked, claims, events, moves = [], [], [], [], []
    for country, doc in sorted(documents.items()):
        if (not re.fullmatch(r'[A-Z]{3}', country) or not isinstance(doc, dict) or
                (doc.get('schema'), doc.get('country'), doc.get('researchYear')) != (SCHEMA, country, year)):
            raise ValueError('invalid annual club decision document')
        evidence(doc.get('approvedBy'))
        for field, validator in (('clubLifecycle', lifecycle), ('leagueTransitions', movement)):
            rows = doc.get(field, [])
            if not isinstance(rows, list):
                raise ValueError('invalid '+field)
            for i, row in enumerate(rows):
                label = {'country': country, 'field': field, 'index': i}
                try:
                    validated = validator(row, year)
                    members = row['before']+row['after'] if field == 'clubLifecycle' else [row['club']]
                    ids = set(identity(x) for x in members)
                    claims.extend((label, k, p) for k, p in ids)
                    if field == 'clubLifecycle':
                        events.extend((label, k) for k, _ in ids)
                    else:
                        moves.append((label, (row['club']['clubKey'], row['from']['pyramid'])))
                    ready.append((label, validated))
                except (ValueError, KeyError, TypeError, AttributeError) as exc:
                    blocked.append(dict(label, reason=str(exc)))
    by_key, by_provider = {}, {}
    for _, k, p in claims:
        by_key.setdefault(k, set()).add(p)
        by_provider.setdefault(p, set()).add(k)
    event_counts = Counter(k for _, k in events)
    move_counts = Counter(k for _, k in moves)
    bad = set()
    tag = lambda label: (label['country'], label['field'], label['index'])
    for label, k, p in claims:
        if len(by_key[k]) != 1 or len(by_provider[p]) != 1:
            bad.add(tag(label))
    for label, k in events:
        if event_counts[k] != 1:
            bad.add(tag(label))
    for label, k in moves:
        if move_counts[k] != 1:
            bad.add(tag(label))
    # Conflicting or ceased identities cannot receive a verified movement.
    ceased = {x['clubKey'] for label, r in ready if label['field']=='clubLifecycle'
              for x in r['before'] if x['clubKey'] not in {y['clubKey'] for y in r['after']}}
    out = []
    for label, row in ready:
        if tag(label) in bad or (label['field']=='leagueTransitions' and row['club']['clubKey'] in ceased):
            blocked.append(dict(label, reason='competing identity, lifecycle or movement claims'))
        else:
            out.append(dict(label, decision=row))
    return {'researchYear': year, 'state': 'BLOCKED' if blocked else 'REVIEWED_PARTIAL' if out else 'MISSING_REVIEWED_CLUB_DECISIONS',
            'scope': 'REVIEWED_FACTS_NOT_NATIVE_OR_CE_ACTIVATION', 'ready': out, 'blocked': blocked}


def replay(year, editions):
    """Replay reviewed facts across annual cutoffs, never infer missing facts.

    This is derived review state, not a second persistent club register. Only
    adjacent known memberships may be compared; no event is guessed in gaps.
    A blocked prior edition prevents later certification.
    """
    year = year_value(year)
    if year < 2027:
        raise ValueError('club transitions start after 2026')
    known, providers, retired, memberships = {}, {}, set(), {}
    result = project(year, {})
    for y in range(2027, year + 1):
        result = project(y, editions(y))
        if result['blocked']:
            if y != year:
                return dict(result, researchYear=year, blockedEdition=y, ready=[])
            return result
        errors = []
        # Validate all rows against the previous edition before applying any.
        for item in result['ready']:
            row = item['decision']
            life = item['field'] == 'clubLifecycle'
            members = row['before'] + row['after'] if life else [row['club']]
            reasons = set()
            for person in members:
                k, provider = identity(person)
                if k in retired:
                    reasons.add('retired club identity reused')
                if (k in known and known[k] != provider) or (provider in providers and providers[provider] != k):
                    reasons.add('club/provider identity conflicts with earlier review')
            if life:
                before = set(identities(row['before']))
                for k in set(identities(row['after'])) - before:
                    if k in known:
                        reasons.add('new club identity already observed in earlier review')
            else:
                k = row['club']['clubKey']; origin = row['from']
                prior = memberships.get((k, origin['pyramid']))
                if prior and prior['cutoff'] == origin['cutoff'] and any(prior[f] != origin[f] for f in ('competitionId', 'level')):
                    reasons.add('origin membership conflicts with previous reviewed destination')
            if reasons:
                errors.append({k: item[k] for k in ('country', 'field', 'index')} | {'reason': '; '.join(sorted(reasons))})
        if errors:
            return dict(result, researchYear=year, blockedEdition=y, state='BLOCKED', ready=[], blocked=errors)
        for item in result['ready']:
            row = item['decision']
            life = item['field'] == 'clubLifecycle'
            for person in (row['before'] + row['after'] if life else [row['club']]):
                k, provider = identity(person)
                known[k] = provider; providers[provider] = k
            if life:
                retired.update(set(identities(row['before'])) - set(identities(row['after'])))
            else:
                memberships[(row['club']['clubKey'], row['to']['pyramid'])] = row['to']
    return result


def review(root, year, country=None):
    """Use annual canonical decisions; never promote source observations."""
    result = replay(year, lambda y: read_decisions(Path(root), y))
    if country is not None:
        result['ready'] = [r for r in result['ready'] if r['country'] == country]
        result['blocked'] = [r for r in result['blocked'] if r['country'] == country]
    return result


def selftest():
    year = 2027
    src = [{'ref': 'synthetic federation decision'}]
    def club(k, name=None):
        return {'clubKey': k, 'source': 'TM', 'sourceId': k, 'name': name or k}
    common = {'state': 'V', 'date': '2027-06-20', 'sources': src, 'evidence': 'reviewed official decision', 'identityEvidence': 'reviewed distinct identities'}
    def event(kind, a, b):
        return dict(common, kind=kind, before=a, after=b)
    def member(y, c, level):
        return {'state': 'V', 'cutoff': f'{y}-07-01', 'competitionId': c, 'pyramid': 'ENG national', 'level': level, 'sources': src, 'evidence': 'reviewed membership'}
    def move(k, kind, a, b):
        return dict(common, kind=kind, club=club(k), **{'from': a, 'to': b}, outcomeEvidence='reviewed sporting or administrative outcome', outcomeSources=src)
    events = [event('RENAME',[club('a','Old')],[club('a','New')]), event('FOUNDATION',[],[club('b')]),
              event('DISSOLUTION',[club('c')],[]), event('MERGER',[club('d'),club('e')],[club('f')]),
              event('REFOUNDATION',[club('g')],[club('h')])]
    movements = [move('a','PROMOTION',member(2026,'L2',2),member(2027,'L1',1)),
                 move('i','RELEGATION',member(2026,'L1',1),member(2027,'L2',2)),
                 move('j','ADMINISTRATIVE',member(2026,'L3',3),member(2027,'L2',2)),
                 move('k','LATERAL',member(2026,'G1',3),member(2027,'G2',3))]
    doc = {'schema': SCHEMA,'country':'ENG','researchYear':year,'approvedBy':'synthetic review','registrations':[],
           'clubLifecycle':events,'leagueTransitions':movements}
    assert len(project(year, {'ENG':doc})['ready']) == 9
    assert project(year,{})['state']=='MISSING_REVIEWED_CLUB_DECISIONS'
    for bad in (dict(events[2],sources=[]), dict(events[4],after=[club('g')]), dict(events[0],date='2027-07-02'),
                dict(events[3],before=[club('d')]), dict(events[1],state='P')):
        assert project(year,{'ENG':dict(doc,clubLifecycle=[bad],leagueTransitions=[])})['state']=='BLOCKED'
    for bad in (dict(movements[0],kind='RELEGATION'), dict(movements[0],outcomeSources=[]),
                dict(movements[0], **{'to':member(2026,'L1',1)}),
                dict(movements[0], **{'to':dict(member(2027,'L1',1),pyramid='regional')})):
        assert project(year,{'ENG':dict(doc,clubLifecycle=[],leagueTransitions=[bad])})['state']=='BLOCKED'
    assert project(year,{'ENG':dict(doc,leagueTransitions=movements+[movements[0]])})['state']=='BLOCKED'
    assert project(year,{'ENG':dict(doc,leagueTransitions=[move('c','PROMOTION',member(2026,'L2',2),member(2027,'L1',1))])})['state']=='BLOCKED'
    other = dict(doc,country='ITA',clubLifecycle=[event('FOUNDATION',[],[dict(club('z'),sourceId='a')])],leagueTransitions=[])
    result=project(year,{'ENG':doc,'ITA':other})
    assert result['state']=='BLOCKED' and len(result['blocked'])==3
    print('PASS annual club review: five lifecycle kinds, sporting/administrative movements, cutoff and conflicting identities')
    # A previous real-world decision is not discarded when a new archive arrives.
    nextdoc = dict(doc, researchYear=2028, clubLifecycle=[], leagueTransitions=[])
    def later(row):
        return dict(row, date='2028-06-20')
    def chain(row, field='leagueTransitions'):
        return replay(2028, lambda y: {'ENG':doc} if y==2027 else {'ENG':dict(nextdoc, **{field:[later(row)]})})
    correct = move('a','RELEGATION',member(2027,'L1',1),member(2028,'L2',2))
    assert chain(correct)['state']=='REVIEWED_PARTIAL'
    assert chain(move('a','PROMOTION',member(2027,'L3',3),member(2028,'L1',1)))['state']=='BLOCKED'
    assert chain(move('c','PROMOTION',member(2027,'L2',2),member(2028,'L1',1)))['state']=='BLOCKED'
    assert chain(event('FOUNDATION',[],[club('b')]),'clubLifecycle')['state']=='BLOCKED'
    assert chain(dict(correct,club=dict(club('a'),sourceId='other')))['state']=='BLOCKED'
    assert chain(event('FOUNDATION',[],[dict(club('z'),sourceId='c')]),'clubLifecycle')['state']=='BLOCKED'
    assert chain(event('RENAME',[club('a','New')],[club('a','Newest')]),'clubLifecycle')['state']=='REVIEWED_PARTIAL'
    assert replay(2028, lambda y: {'ENG':dict(doc,leagueTransitions=movements+[movements[0]])} if y==2027 else {'ENG':nextdoc})['blockedEdition']==2027
    assert replay(2029, lambda y: {'ENG':doc} if y==2027 else {})['state']=='MISSING_REVIEWED_CLUB_DECISIONS'
    print('PASS annual club history: consecutive movement, retired identities, prior conflicts and sparse years')
