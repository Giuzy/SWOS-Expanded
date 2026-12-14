#!/usr/bin/env python3
"""Deterministic CE competition ids (cups and multi-phase competitions, low byte 2).

id = (country << 16) | (slot << 8) | 2, the scheme of every existing definition
(Italian Supercup 0x140102, Australia Cup 0x2c0502, Copa Libertadores 0xc80102).
`country` is the OG country index; confederations use the pseudo-countries the
existing ids already use (CONMEBOL/FIFA 200, UEFA 201) and the next numbers for
the others.

Rules, in this order:
  1. an id already in the ledger for the same identity key is reused (SAVE/CONTINUE keep it);
  2. an existing definition of the same country with the same normalized name is
     recognized and its id reused (never duplicated);
  3. otherwise the lowest free slot of that country is assigned and written to the
     ledger, so the same run twice changes nothing.
The ledger (docs/competition_research/ids/ce_ids.json) is the single place that
remembers assignments; collisions with any definition or ledger entry are errors.
"""
import json
import os
import re
import unicodedata
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
LEDGER = ROOT / 'docs/competition_research/ids/ce_ids.json'
CE_FILE = ROOT / 'data_json/worlds/2627/competitions/ce_competitions.json'
PSEUDO = {'CONMEBOL': 200, 'FIFA': 200, 'UEFA': 201, 'CONCACAF': 202, 'CAF': 203, 'AFC': 204, 'OFC': 205}


def norm(s):
    s = unicodedata.normalize('NFKD', s or '').encode('ascii', 'ignore').decode().lower()
    return re.sub(r'[^a-z0-9]+', '', s)


def make_id(country, slot):
    return (country << 16) | (slot << 8) | 2


def validate_ledger(led):
    if not isinstance(led, dict) or led.get('schema') != 1 or not isinstance(led.get('ids'), dict):
        raise ValueError('invalid CE identity ledger')
    values = led['ids']
    if any(not isinstance(k, str) or not k or type(v) is not int or v <= 0
           for k, v in values.items()):
        raise ValueError('invalid CE identity ledger entry')
    if len(set(values.values())) != len(values):
        raise ValueError('duplicate CE identity ledger assignment')
    return led


def load_ledger(path=LEDGER):
    try:
        data = json.loads(Path(path).read_text(encoding='utf-8'))
    except FileNotFoundError:
        # A first import may legitimately have no ledger yet.
        return {'schema': 1, 'ids': {}}
    return validate_ledger(data)


def save_ledger(led, path=LEDGER):
    validate_ledger(led)
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    text = json.dumps(led, ensure_ascii=False, indent=1, sort_keys=True) + '\n'
    if path.exists() and path.read_text(encoding='utf-8') == text:
        return False                      # idempotent: no rewrite
    tmp = path.with_suffix('.tmp')
    tmp.write_text(text, encoding='utf-8')
    os.replace(tmp, path)
    return True


def existing_definitions(ce_file=CE_FILE):
    d = json.loads(Path(ce_file).read_text(encoding='utf-8'))
    rows = d.get('competitions') if isinstance(d, dict) else None
    if not isinstance(rows, list) or any(
            not isinstance(c, dict) or type(c.get('id')) is not int
            or type(c.get('country')) is not int or not isinstance(c.get('name'), str)
            for c in rows):
        raise ValueError('invalid existing CE definitions')
    if len({c['id'] for c in rows}) != len(rows):
        raise ValueError('duplicate existing CE definition id')
    return [(c['id'], c['country'], c['name']) for c in rows]


def planned_updates(led, assigned, accepted):
    """Only accepted definitions may reserve a newly assigned identity."""
    validate_ledger(led)
    result = dict(led, ids=dict(led['ids']))
    for key, value in assigned.items():
        if key not in accepted:
            continue
        if accepted[key] != value or (key in result['ids'] and result['ids'][key] != value):
            raise ValueError('CE ledger differs from accepted definition: ' + key)
        _claim(result['ids'], key, value)
    return validate_ledger(result)


def country_of(confederation, country_index):
    if confederation and confederation != 'NATIONAL':
        return PSEUDO.get(confederation)
    return country_index


def assign(key, name, confederation, country_index, led, defs):
    """Returns (id, how). Mutates led['ids'] on a new assignment. Raises ValueError on collisions."""
    ids = led.setdefault('ids', {})
    if key in ids:
        return ids[key], 'LEDGER'
    c = country_of(confederation, country_index)
    if c is None:
        raise ValueError('no country space for ' + key)
    matches = {did for did, dcountry, dname in defs
               if dcountry == c and norm(name) and norm(dname) == norm(name)}
    if len(matches) > 1:
        raise ValueError('ambiguous existing CE name for ' + key)
    if matches:
        did = next(iter(matches))
        _claim(ids, key, did)
        return did, 'EXISTING_DEFINITION'
    used = {d[0] for d in defs} | set(ids.values())
    for slot in range(1, 256):
        cand = make_id(c, slot)
        if cand not in used:
            _claim(ids, key, cand)
            return cand, 'ASSIGNED'
    raise ValueError('no free slot for country %s' % c)


def _claim(ids, key, value):
    other = [k for k, v in ids.items() if v == value and k != key]
    if other:
        raise ValueError('id %#x already belongs to %s' % (value, other[0]))
    ids[key] = value


def selftest():
    import tempfile
    led = {'schema': 1, 'ids': {}}
    defs = [(0x140102, 20, 'SUPERCOPPA ITALIANA')]
    a = assign('2627:ITA:LEAGUE_CUP:_x', 'COPPA ITALIA SERIE C', 'NATIONAL', 20, led, defs)
    assert a == (0x140202, 'ASSIGNED'), a
    assert assign('2627:ITA:LEAGUE_CUP:_x', 'ANY', 'NATIONAL', 20, led, defs) == (0x140202, 'LEDGER')
    assert assign('2627:ITA:SUPER:_s', 'Supercoppa  Italiana', 'NATIONAL', 20, led, defs) == (0x140102, 'EXISTING_DEFINITION')
    b = assign('2627:ITA:CUP:_y', 'OTHER CUP', 'NATIONAL', 20, led, defs)
    assert b[0] == 0x140302 and b[0] & 0xff == 2
    with tempfile.TemporaryDirectory() as d:
        p = Path(d) / 'l.json'
        assert load_ledger(p) == {'schema': 1, 'ids': {}}
        assert save_ledger(led, p) is True and save_ledger(led, p) is False
        assert load_ledger(p) == led
        for bad in ('{', '{"schema":1,"ids":{"a":1,"b":1}}', '{"schema":1,"ids":{"a":true}}'):
            p.write_text(bad, encoding='utf-8')
            try:
                load_ledger(p)
            except ValueError:
                assert p.read_text(encoding='utf-8') == bad
            else:
                raise AssertionError('corrupt CE ledger accepted')
        p.write_text('{"competitions":[]}', encoding='utf-8')
        assert existing_definitions(p) == []
        p.write_text('{"competitions":[{}]}', encoding='utf-8')
        try:
            existing_definitions(p)
        except ValueError:
            pass
        else:
            raise AssertionError('invalid native CE definitions accepted')
    try:
        _claim(led['ids'], 'k2', 0x140202)
    except ValueError:
        pass
    else:
        raise AssertionError('collision accepted')
    try:
        assign('ambiguous', 'SAME', 'NATIONAL', 20, led,
               [(0x140402, 20, 'SAME'), (0x140502, 20, 'Same')])
    except ValueError:
        assert 'ambiguous' not in led['ids']
    else:
        raise AssertionError('ambiguous CE name accepted')
    selected = planned_updates(led, {'accepted': 0x140402, 'blocked': 0x140502},
                               {'accepted': 0x140402})
    assert selected['ids']['accepted'] == 0x140402
    assert 'blocked' not in selected['ids'] and 'accepted' not in led['ids']
    try:
        planned_updates(led, {'accepted': 0x140402}, {'accepted': 0x140502})
    except ValueError:
        pass
    else:
        raise AssertionError('ledger differs from accepted definition')
    print('PASS ids: deterministic, ledger reuse, existing definitions recognized, collisions refused, idempotent write')


if __name__ == '__main__':
    selftest()
