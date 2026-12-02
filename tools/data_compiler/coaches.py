#!/usr/bin/env python3
"""Independent coaches database (separate from clubs, loadable on its own).

One file per world, never mixed:  data_json/coaches/2627.json   and   data_json/coaches/9697.json
{"schema": "swos-coaches-1", "world": "2627", "nextId": N, "coaches": [ <coach>, ... ]}

A coach is one PERSON with a permanent id ("K2627-000001"). A club refers to its coach ONLY by that id; a change of
club changes `current` and appends to `career`, never creates a person. Per group of data the record keeps a state
(V verified, P partial/draft, I information only, NA not applicable, ? unknown) and its sources:

  name        {full, given, family}                  full always; given/family only when a source gives them
  birth       {date YYYY-MM-DD | null, place}        state + sources
  nationality ["ITA", ...]                           FIFA codes, state + sources
  current     {club: "country:slot" | null, since, status EMPLOYED | UNEMPLOYED | UNKNOWN}   status UNEMPLOYED only when verified
  career      [{club, clubKey, from, to, role, sources}]          periods of office
  tactics     {preferred: [SWOS tactic names], used: [{tactic, club, season}]}   only what a source states
  honours     [{club, competition, season, sources}]               trophies WON AS COACH
  future      {stats, reputation, abilities, contracts, careerRecord}  placeholders, always null: no formula or value now
  playerLink  {playerId: null, note}                  a former player who became a coach keeps his identity link
  identity    {key, status, homonyms: [ids]}          key = normalized name + birth date; status CERTAIN | UNVERIFIED | HOMONYM

Identity rule (no guess): two records are the same person only when normalized name AND birth date agree. Without a
birth date a new record is NEVER merged by name alone: same name = flagged HOMONYM of each other. Ids are never reused
or renumbered; `merge` is idempotent (running the same input twice changes nothing).
"""
import json
import os
import re
import unicodedata
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DIR = ROOT / 'data_json/coaches'
SCHEMA = 'swos-coaches-1'
WORLDS = ('2627', '9697')
STATES = ('V', 'P', 'I', 'NA', '?')
STATUS = ('EMPLOYED', 'UNEMPLOYED', 'UNKNOWN')


def norm(s):
    s = unicodedata.normalize('NFKD', s or '').encode('ascii', 'ignore').decode().lower()
    return re.sub(r'[^a-z0-9]+', '', s)


def path(world):
    if world not in WORLDS:
        raise ValueError('unknown world')
    return DIR / (world + '.json')


def empty(world):
    return {'schema': SCHEMA, 'world': world, 'nextId': 1, 'coaches': []}


def load(world, p=None):
    p = Path(p or path(world))
    if not p.exists():
        return empty(world)
    d = json.loads(p.read_text(encoding='utf-8'))
    validate(d, world)
    return d


def encode(d):
    return (json.dumps(d, ensure_ascii=False, indent=1, sort_keys=False) + '\n').encode('utf-8')


def save(d, p=None):
    p = Path(p or path(d['world']))
    data = encode(d)
    if p.exists() and p.read_bytes() == data:
        return False
    p.parent.mkdir(parents=True, exist_ok=True)
    tmp = p.with_suffix('.tmp')
    tmp.write_bytes(data)
    os.replace(tmp, p)
    return True


def group(state='?', value=None, sources=None):
    return {'state': state, 'value': value, 'sources': sources or []}


def new_record(world, cid, full, given=None, family=None):
    return {'id': cid,
            'name': {'full': full, 'given': given, 'family': family, 'state': 'V' if full else '?', 'sources': []},
            'birth': {'date': None, 'place': None, 'state': '?', 'sources': []},
            'nationality': {'value': [], 'state': '?', 'sources': []},
            'current': {'club': None, 'since': None, 'status': 'UNKNOWN', 'state': '?', 'sources': []},
            'career': [],
            'tactics': {'preferred': [], 'used': [], 'state': '?', 'sources': []},
            'honours': [],
            'future': {'stats': None, 'reputation': None, 'abilities': None, 'contracts': None, 'careerRecord': None},
            'playerLink': {'playerId': None, 'note': None},
            'identity': {'key': None, 'status': 'UNVERIFIED', 'homonyms': []}}


def identity_key(rec):
    b = rec['birth'].get('date')
    return norm(rec['name']['full']) + ('|' + b if b else '')


def validate(d, world=None):
    """Structure, ids, identity, dates, honours, career. Raises ValueError with the first problem."""
    if d.get('schema') != SCHEMA or (world and d.get('world') != world) or d.get('world') not in WORLDS:
        raise ValueError('schema/world mismatch')
    ids, keys = set(), {}
    for c in d['coaches']:
        cid = c.get('id')
        if not re.fullmatch(r'K%s-\d{6}' % d['world'], cid or ''):
            raise ValueError('bad id %r' % cid)
        if cid in ids:
            raise ValueError('duplicate id ' + cid)
        ids.add(cid)
        if not c['name'].get('full'):
            raise ValueError(cid + ': name missing')
        for g in ('name', 'birth', 'nationality', 'current', 'tactics'):
            if c[g].get('state') not in STATES:
                raise ValueError('%s: %s state' % (cid, g))
            if c[g]['state'] == 'V' and g != 'name' and not c[g].get('sources'):
                raise ValueError('%s: %s is V without sources' % (cid, g))
        b = c['birth'].get('date')
        if b and not re.fullmatch(r'\d{4}-\d{2}-\d{2}', b):
            raise ValueError(cid + ': birth date format')
        if c['current'].get('status') not in STATUS:
            raise ValueError(cid + ': current.status')
        if c['current']['status'] == 'UNEMPLOYED' and c['current']['state'] != 'V':
            raise ValueError(cid + ': UNEMPLOYED needs a verified state')
        for p in c['career']:
            f, t = p.get('from'), p.get('to')
            if f and t and f > t:
                raise ValueError('%s: career period from %s after to %s' % (cid, f, t))
        for h in c['honours']:
            if not (h.get('competition') and h.get('season') and h.get('sources')):
                raise ValueError(cid + ': honour needs competition, season and a source')
        k = c['identity'].get('key')
        if k and k in keys and '|' in k:
            raise ValueError('same person twice: %s and %s' % (cid, keys[k]))
        keys[k] = cid
    nid = d.get('nextId', 0)
    if d['coaches'] and nid <= max(int(c['id'][-6:]) for c in d['coaches']):
        raise ValueError('nextId behind the highest id')
    return d


def find(d, full, birth=None):
    """Existing record of the same person: name AND birth date (when both known). Returns (record|None, ambiguous ids)."""
    n = norm(full)
    same = [c for c in d['coaches'] if norm(c['name']['full']) == n]
    if birth:
        for c in same:
            if c['birth'].get('date') == birth:
                return c, []
        undated = [c for c in same if not c['birth'].get('date')]
        return None, [c['id'] for c in undated]   # a dated person never absorbs an undated namesake silently
    return None, [c['id'] for c in same]


def ensure(d, full, birth=None, given=None, family=None, club_key=None):
    """The record of this person, created when absent. A dated record is found by name+birth; an undated one is
    found only by the same name AND the same club (the club tie is the only evidence we have); every other
    same-name record is a HOMONYM, never a merge. Returns (record, created)."""
    rec, amb = find(d, full, birth)
    if rec:
        return rec, False
    if not birth:
        for cid in amb:
            c = next(x for x in d['coaches'] if x['id'] == cid)
            if club_key and c['current'].get('club') == club_key:
                return c, False
    cid = 'K%s-%06d' % (d['world'], d['nextId'])
    d['nextId'] += 1
    rec = new_record(d['world'], cid, full, given, family)
    if birth:
        rec['birth']['date'] = birth
    rec['identity']['key'] = identity_key(rec)
    rec['identity']['status'] = 'CERTAIN' if birth else 'UNVERIFIED'
    d['coaches'].append(rec)
    if amb:
        rec['identity']['status'] = 'HOMONYM'
        rec['identity']['homonyms'] = list(amb)
        for cid2 in amb:
            c = next(x for x in d['coaches'] if x['id'] == cid2)
            if rec['id'] not in c['identity']['homonyms']:
                c['identity']['homonyms'].append(rec['id'])
            if c['identity']['status'] == 'UNVERIFIED':
                c['identity']['status'] = 'HOMONYM'
    return rec, True


def set_current(rec, club_key, since=None, sources=None, status='EMPLOYED', state='P'):
    """A change of club: close the previous period, never a new person."""
    cur = rec['current']
    if cur.get('club') == club_key and cur.get('status') == status:
        return False
    if cur.get('club') and cur.get('club') != club_key:
        for p in rec['career']:
            if p.get('clubKey') == cur['club'] and not p.get('to'):
                p['to'] = since
    rec['current'] = {'club': club_key, 'since': since, 'status': status, 'state': state, 'sources': sources or []}
    if club_key and not any(p.get('clubKey') == club_key and not p.get('to') for p in rec['career']):
        rec['career'].append({'club': None, 'clubKey': club_key, 'from': since, 'to': None, 'role': 'head coach',
                              'sources': sources or []})
    return True


def rebind_club(db, old_ref, new_key):
    """A club that was only a draft reference becomes a native club: the SAME persons now point at its native key.
    Returns the number of records changed (0 when nothing refers to old_ref: idempotent)."""
    n = 0
    for c in db['coaches']:
        hit = False
        if c['current'].get('club') == old_ref:
            c['current']['club'] = new_key
            hit = True
        for p in c['career']:
            if p.get('clubKey') == old_ref:
                p['clubKey'] = new_key
                hit = True
        n += hit
    return n


def add_honour(rec, club, competition, season, sources):
    key = (norm(club), norm(competition), season)
    for h in rec['honours']:
        if (norm(h['club']), norm(h['competition']), h['season']) == key:
            return False
    rec['honours'].append({'club': club, 'competition': competition, 'season': season, 'sources': sources})
    return True


def native_dirs(world):
    return ROOT / ('data_json/worlds/2627/teams' if world == '2627' else 'data_json/teams')


def import_native(db, teams_dir=None):
    """The coaches already in the game (OG / world team files): one record each, tied to the club by its key
    'country:ordinal+1'. The team files are only READ; a coach of two clubs with the same name is a HOMONYM
    (no merge without a birth date). Idempotent. Returns (created, linked)."""
    created = linked = 0
    for f in sorted(Path(teams_dir or native_dirs(db['world'])).glob('*.json')):
        try:
            d = json.loads(f.read_text(encoding='utf-8'))
        except (OSError, ValueError):
            continue
        for t in d.get('teams', []):
            tm = t.get('team') or {}
            name = (tm.get('coach_name') or '').strip()
            if not name or 'country_number' not in tm or 'team_ordinal' not in tm:
                continue
            key = '%d:%d' % (tm['country_number'], tm['team_ordinal'] + 1)
            src = [{'ref': '%s#%s' % (f.name, t.get('uuid')), 'url': None, 'note': 'native team file (existing OG data)'}]
            rec, new = ensure(db, name, None, club_key=key)
            created += new
            if set_current(rec, key, None, src, 'EMPLOYED', 'V'):
                linked += 1
    return created, linked


def selftest():
    d = empty('2627')
    a, ca = ensure(d, 'Antonio Conte', '1969-07-31')
    b, cb = ensure(d, 'ANTONIO CONTE', '1969-07-31')            # same person: same record, new casing
    assert ca and not cb and a is b and a['id'] == 'K2627-000001'
    set_current(a, '20:5', '2011-06', [{'url': 'https://example.org'}], 'EMPLOYED', 'V')
    set_current(a, '20:9', '2014-08', [{'url': 'https://example.org'}], 'EMPLOYED', 'V')    # change of club
    assert len(d['coaches']) == 1 and [p['to'] for p in a['career']] == ['2014-08', None]
    n1, _ = ensure(d, 'Marco Rossi', None, club_key='20:1')     # undated
    set_current(n1, '20:1', None, [], 'EMPLOYED', 'P')
    n2, c2 = ensure(d, 'Marco Rossi', None, club_key='20:1')    # same club evidence: same record
    assert n1 is n2 and not c2
    n3, c3 = ensure(d, 'Marco Rossi', None, club_key='20:2')    # other club, no birth: HOMONYM, not a merge
    assert c3 and n3['identity']['status'] == 'HOMONYM' and n1['id'] in n3['identity']['homonyms']
    n4, c4 = ensure(d, 'Marco Rossi', '1970-01-02')              # dated: a new person next to the undated ones
    assert c4 and n4['identity']['status'] == 'HOMONYM' and n4['birth']['date'] == '1970-01-02'
    assert add_honour(a, 'Juventus', 'Serie A', '2011-12', [{'url': 'https://example.org'}]) and \
        not add_honour(a, 'JUVENTUS', 'serie a', '2011-12', [{'url': 'https://example.org'}])
    assert rebind_club(d, '20:9', '187:5') == 1 and a['current']['club'] == '187:5' and rebind_club(d, '20:9', '187:5') == 0
    validate(d, '2627')
    import tempfile
    with tempfile.TemporaryDirectory() as td:
        p = Path(td) / 'c.json'
        assert save(d, p) and not save(d, p)                     # second save: identical bytes, nothing rewritten
        assert load('2627', p) == d
    for bad in ({'id': 'K9697-000001'}, ):
        e = json.loads(json.dumps(d))
        e['coaches'][0].update(bad)
        try:
            validate(e, '2627')
        except ValueError:
            pass
        else:
            raise AssertionError('wrong-world id accepted')
    e = json.loads(json.dumps(d))
    e['coaches'][0]['career'][0]['from'] = '2030-01'
    try:
        validate(e, '2627')
    except ValueError:
        pass
    else:
        raise AssertionError('inverted career accepted')
    e = json.loads(json.dumps(d))
    e['coaches'][1]['current']['status'] = 'UNEMPLOYED'
    try:
        validate(e, '2627')
    except ValueError:
        pass
    else:
        raise AssertionError('unverified UNEMPLOYED accepted')
    print('PASS coaches: permanent ids, identity by name+birth, homonyms never merged, club change keeps the person, idempotent save')


def main(argv):
    selftest()
    if '--import-native' in argv:
        for w in WORLDS:
            if not native_dirs(w).is_dir():
                continue
            db = load(w)
            c, l = import_native(db)
            validate(db, w)
            print('ALLENATORI %s: nuovi=%d collegati=%d totale=%d scritto=%s' % (w, c, l, len(db['coaches']), save(db)), flush=True)
    return 0


if __name__ == '__main__':
    raise SystemExit(main(__import__('sys').argv[1:]))
