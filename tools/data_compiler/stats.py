#!/usr/bin/env python3
"""EA FC26/FC27 statistics -> standard 'stats' packets (NO skill conversion).

Input (read only): SWOS_Roster_Research/ea_local/stats.sqlite3 (AVVIA_RICERCA_STATS_EA.bat),
whose snapshots are verified by hash/row count/digest (completed_snapshots).

Per EA record: identity (playerKey ea:<edition>:<id>, source EA, edition),
normalized attributes (integers), overall, position, and the snapshot digest
as provenance. Then a CONSERVATIVE identity link to SWOS 2627 players:
same normalized full name AND same normalized club name AND a unique
candidate on both sides -> LINK_CANDIDATE (state P: needs review, never
applied). Men's senior football only (EA gender field).

The EA -> SWOS conversion algorithm is SUSPENDED by user decision (01/12/2026):
only the universal-scale principle is approved. This module writes nothing
into teams/EXTRA and never touches SWOS skills.
"""
import json
import re
import sqlite3
import unicodedata
from collections import Counter, defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DB = ROOT / 'SWOS_Roster_Research/ea_local/stats.sqlite3'
TEAMS = ROOT / 'data_json/worlds/2627/teams'
OUT = ROOT / 'SWOS_Roster_Research/ea_local/packets'
ATTRS = ('attacking_crossing', 'attacking_finishing', 'attacking_heading_accuracy', 'attacking_short_passing',
         'attacking_volleys', 'defending_awareness', 'defending_sliding_tackle', 'defending_standing_tackle',
         'goalkeeping_diving', 'goalkeeping_handling', 'goalkeeping_kicking', 'goalkeeping_positioning',
         'goalkeeping_reflexes', 'mentality_aggression', 'mentality_composure', 'mentality_interceptions',
         'mentality_penalties', 'mentality_positioning', 'mentality_vision', 'movement_acceleration',
         'movement_agility', 'movement_balance', 'movement_reactions', 'movement_sprint_speed', 'power_jumping',
         'power_long_shots', 'power_shot_power', 'power_stamina', 'power_strength', 'skill_ball_control',
         'skill_curve', 'skill_dribbling', 'skill_fk_accuracy', 'skill_long_passing', 'pace', 'shooting',
         'passing', 'dribbling', 'defending', 'physicality')


def norm(s):
    s = unicodedata.normalize('NFKD', str(s or '')).casefold()
    return ''.join(c for c in s if c.isalnum())


def to_int(v):
    try:
        n = int(str(v).strip())
    except ValueError:
        return None
    return n if 0 <= n <= 99 else None


def ea_records():
    if not DB.is_file():
        return [], {}
    con = sqlite3.connect('file:' + str(DB) + '?mode=ro', uri=True)
    snaps = {e: {'sourceHash': h, 'rows': n, 'digest': d}
             for e, h, n, d in con.execute('select edition,source_hash,row_count,digest from completed_snapshots')}
    rows = [(e, i, json.loads(p)) for e, i, p in con.execute('select edition,id,payload from players')]
    con.close()
    return rows, snaps


def packet(edition, pid, rec, snap):
    attrs = {k: to_int(rec.get(k)) for k in ATTRS}
    bad = [k for k, v in attrs.items() if v is None]
    src = [{'ref': 'EA %s snapshot digest %s' % (edition, snap['digest'][:16])}]
    return {'schema': 'swos-packet-1', 'domain': 'stats', 'world': '2627', 'season': '2026-27',
            'identity': {'playerKey': 'ea:%s:%s' % (edition, pid), 'source': 'EA', 'edition': edition,
                         'name': rec.get('name'), 'club': rec.get('club'), 'nationality': rec.get('nationality'),
                         'birthDate': rec.get('birthdate')},
            'fields': {'edition': {'state': 'V', 'value': edition, 'sources': src},
                       'attributes': {'state': 'V' if not bad else 'P', 'value': attrs, 'sources': src},
                       'overall': {'state': 'V' if to_int(rec.get('overall_rating')) is not None else '?',
                                   'value': to_int(rec.get('overall_rating')), 'sources': src},
                       'position': {'state': 'V' if rec.get('position') else '?', 'value': rec.get('position'),
                                    'sources': src}},
            'provenance': {'producer': 'tools/data_compiler/stats.py', 'snapshot': snap}}


def swos_index():
    idx = defaultdict(list)
    for path in sorted(TEAMS.glob('*.json')):
        doc = json.loads(path.read_text(encoding='utf-8'))
        for t in doc.get('teams', []):
            club = norm(t['team'].get('team_name'))
            for p in t.get('players', []):
                idx[(norm(p.get('player_name')), club)].append((path.name, t['uuid'], p['uuid']))
    return idx


def report(match):
    rows, snaps = ea_records()
    if not rows:
        return ['RESULT STATS | nessuno snapshot EA locale (lanciare AVVIA_RICERCA_STATS_EA.bat)']
    men = [(e, i, r) for e, i, r in rows if 'women' not in str(r.get('gender', '')).casefold()]
    idx = swos_index()
    ea_keys = Counter((e, norm(r.get('name')), norm(r.get('club'))) for e, i, r in men)
    links, states = Counter(), Counter()
    for e, i, r in men:
        p = packet(e, i, r, snaps.get(e, {'digest': '?' * 16}))
        states[p['fields']['attributes']['state']] += 1
        k = (norm(r.get('name')), norm(r.get('club')))
        hits = idx.get(k, [])
        if len(hits) == 1 and ea_keys[(e, k[0], k[1])] == 1:
            links[e] += 1
    lines = ['STATS snapshot EA: ' + ', '.join('%s=%d righe (digest %s)' % (e, s['rows'], s['digest'][:12]) for e, s in sorted(snaps.items())),
             'STATS pacchetti uomini=%d attributi V=%d P=%d' % (len(men), states['V'], states['P']),
             'STATS collegamenti candidati a giocatori SWOS (nome+club identici, unici): ' +
             ', '.join('%s=%d' % kv for kv in sorted(links.items())) + ' -> stato P, da rivedere',
             'RESULT STATS | conversione EA->SWOS SOSPESA (decisione utente): nessuna abilità scritta']
    return lines


def selftest():
    rec = {'name': 'A B', 'club': 'C', 'gender': "Men's Football", 'overall_rating': '80', 'position': 'ST',
           **{k: '50' for k in ATTRS}}
    p = packet('fc27', 1, rec, {'digest': '0' * 64})
    assert p['fields']['attributes']['state'] == 'V' and p['fields']['attributes']['value']['pace'] == 50
    rec['pace'] = 'x'
    assert packet('fc27', 1, rec, {'digest': '0' * 64})['fields']['attributes']['state'] == 'P'
    print('PASS stats packets (no conversion)')


if __name__ == '__main__':
    selftest()
