#!/usr/bin/env python3
"""Bottom-division pools of TEST clubs (user decision 01/12/2026).

For every league family of leagues.json, the BOTTOM divisions of the game
pyramid (native `relegated` == 0: nothing below them in the game) get a reserve
pool: exactly as many TEST clubs as the division really relegates, with TEST
players (roster template TEST_ZERO of bottom_pools.json). The real relegation
count R comes only from the research row of that division with movement = V
(operationalFields) and a numeric `relegated` in its reviewed evidence
(ceDefinitionCompilerInput.movement.relegated, or a research rules block);
otherwise NO DATA and no pool.
At each edition change the CE swaps the relegated clubs with the pool clubs
(ExpCe_LoadLeaguePools / ExpCePool_Transition, existing engine capability).

Writes, only when planned and gated:
  * league_calendar.json: "pool": {"direct": R, "playoff": 0, ...} on the
    division's EXPLICIT calendar row (a family-wide row is never split here);
  * bottom_pools.json: R new shared-pool clubs per division (append-only
    pool_id, tail native ordinal after the country's TEAM file, TEST names),
    plus the pool keys in countries[].pyramids.

Limits reported, never worked around:
  * the CE accepts 1..15 direct exchanges per division (v387) -> R > 15 is NOT CONNECTED;
  * a relegation play-out (movement.playout == P pairs, 1..8, each against a pool
    challenger, R + P pool clubs, at most 16) needs the division's `playout`
    config in league_calendar.json with the same number of pairs (v387);
  * the shared pool has a GLOBAL capacity (pool_id <= SAVED_CAPACITY - native
    end - margin): clubs beyond it are NOT CONNECTED, never squeezed in;
  * a full TEAM file (256 ordinals) has no free tail slot -> BLOCKED;
  * no explicit calendar row for the division -> BLOCKED (calendar first).
"""
import copy
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BASE = ROOT / 'data_json/worlds/2627/competitions'
TEAMS = ROOT / 'data_json/worlds/2627/teams'
POOL_CAPACITY_IDS = 2560 - 2313 - 128   # SAVED_CAPACITY - native end - margin; native end 2313 is the TESTS' value:
# the game's real value is not in any log yet (see docs/DATA_COMPILER.md), so this is an assumption, reported as such
ADMIN_RESULTS = True   # owner decision 01/12/2026: TEST pool clubs get the result assigned by the CE policy
POLICY = 'USER_APPROVED_GAME_POLICY 01/12/2026: bottom division reserve pool, TEST clubs = relegations, TEST players'


def levels(divisions):
    """Group division indices into pyramid levels from the native movement counts:
    a level is closed when the promotions of the following divisions add up to
    the relegations of the level above. Returns a list of index lists, or None
    if the counts do not reconcile (then nothing is planned for the family)."""
    out = [[0]] if divisions else []
    need = divisions[0]['relegated'] if divisions else 0
    cur, got = [], 0
    for i in range(1, len(divisions)):
        cur.append(i)
        got += divisions[i]['promoted'] + divisions[i].get('promoted_po', 0)
        if got == need:
            out.append(cur)
            need = sum(divisions[j]['relegated'] for j in cur)
            cur, got = [], 0
        elif got > need:
            return None
    if cur:
        return None
    return out


def team_files(country):
    """[(file number, json name, teams)] that can host raw keys of the country's pool clubs:
    its own TEAM file, then its second file declared in world_data.c (kWorld2627Pools, e.g.
    Italy -> file 194 ITALY_POOL.json). A second file keeps free ordinals after its teams."""
    import re
    out = []
    for p in sorted(TEAMS.glob('*.json')):
        d = json.loads(p.read_text(encoding='utf-8'))
        if d.get('country') == country and d.get('type') == 'team' and not p.name.endswith('_POOL.json'):
            out.append((country, p.name, max((t['team']['team_ordinal'] for t in d['teams']), default=-1) + 1))
    src = (ROOT / 'sorgenti/src/world_data.c').read_text(encoding='utf-8', errors='replace')
    block = src[src.index('kWorld2627Pools[]'):]
    block = block[:block.index('};')]
    for c, f, name, n in re.findall(r'\{\s*(\d+),\s*(\d+),\s*"([A-Z_]+\.json)",\s*(\d+),', block):
        if int(c) == country:
            out.append((int(f), name, int(n)))
    return out


def playout_pairs(row):
    """Play-out pairs declared in the reviewed normalized input (0 when none)."""
    return int((((row or {}).get('ceDefinitionCompilerInput') or {}).get('movement') or {}).get('playout') or 0)


def relegations(row, docs_root):
    """(R, where) from a research row with movement V, or (None, reason)."""
    if not row:
        return None, 'no research row for the division'
    st = (row.get('operationalFields') or {}).get('movement') or (row.get('fields') or {}).get('movement')
    if st != 'V':
        return None, 'movement=%s (not V)' % st
    rev = ((row.get('ceDefinitionCompilerInput') or {}).get('movement') or {}).get('relegated')
    if type(rev) is int:
        return rev, 'ceDefinitionCompilerInput'
    try:
        sheet = json.loads((docs_root / row['inventoryPath']).read_text(encoding='utf-8'))
    except (OSError, KeyError, ValueError):
        return None, 'evidence sheet unreadable'
    recs = [x for x in sheet if isinstance(x, dict) and x.get('row') == row.get('row')] if isinstance(sheet, list) else []
    found = set()
    for rec in recs:
        for k, v in rec.items():
            if k.startswith('block') and k.endswith('Research') and isinstance(v, dict):
                n = (v.get('rules') or {}).get('relegated')
                if type(n) is int:
                    found.add((n, k + '.rules.relegated'))
    if len({n for n, _ in found}) == 1:
        n, where = sorted(found)[0]
        return n, where
    return None, 'no single numeric relegation in the evidence' if not found else 'conflicting relegation values'


def plan(leagues, calendar, pools, code_of, research_rows=None, docs_root=None):
    cal, bp = copy.deepcopy(calendar), copy.deepcopy(pools)
    report = []
    used = {(c['proposed_native_file'], c['proposed_native_ordinal']) for c in bp['clubs']}
    next_id = bp['storage']['next_pool_id']
    for lg in leagues['leagues']:
        comp = lg['comp']
        if comp.get('type') != 0:
            continue
        country, cid, divs = comp['team_number'], comp['comp_id'], lg['divisions']
        name = lg['id']
        for d, dv in enumerate(divs):
            if dv['relegated'] or dv.get('relegated_po', 0):
                continue          # something below it in the game: not a bottom division
            tag = '%s div%d' % (name, d + 1)
            r, why = relegations((research_rows or {}).get((name, d)), docs_root)
            if r is None:
                report.append((tag, '?', 'NO DATA', why))
                continue
            if r == 0:
                report.append((tag, 0, 'NOT_APPLICABLE', 'no relegation (%s)' % why))
                continue
            pairs = playout_pairs((research_rows or {}).get((name, d)))
            if pairs > 8:
                report.append((tag, r, 'NOT_CONNECTED', 'CE supports up to 8 play-out pairs per division (%d declared)' % pairs))
                continue
            if r + pairs > 16 or r > 15:
                report.append((tag, r, 'NOT_CONNECTED', 'CE pool holds up to 16 clubs (direct 1..15 + play-out pairs)'))
                continue
            need_clubs = r + pairs
            rows = [x for x in cal['leagues'] if x.get('team_number') == country and x.get('comp_id') == cid
                    and x.get('division') == d]
            if len(rows) != 1:
                report.append((tag, r, 'BLOCKED', 'no explicit calendar row for the division'))
                continue
            row = rows[0]
            existing = [c for c in bp['clubs'] if c['country'] == country and c['home_pyramid_division'] == d]
            if pairs and 'playout' not in row:
                report.append((tag, r, 'NOT_CONNECTED', 'play-out declared but the division has no `playout` config'))
                continue
            if pairs and 1 + len(row['playout'].get('additional_pairs') or []) != pairs:
                report.append((tag, r, 'NOT_CONNECTED', 'the `playout` config declares %d pair(s), the movement %d'
                               % (1 + len(row['playout'].get('additional_pairs') or []), pairs)))
                continue
            if row.get('pool'):
                if row['pool'].get('direct') == r and row['pool'].get('playoff', 0) == pairs and len(existing) >= need_clubs:
                    report.append((tag, r, 'ALREADY_CURRENT', '%d pool clubs' % len(existing)))
                else:
                    report.append((tag, r, 'CONFLICT', 'existing pool config differs (hand-written), not replaced'))
                continue
            files = team_files(country)
            if not files:
                report.append((tag, r, 'BLOCKED', 'country TEAM file not found'))
                continue
            if next_id + (need_clubs - len(existing)) - 1 > POOL_CAPACITY_IDS:
                report.append((tag, r, 'NOT_CONNECTED', 'global shared-pool capacity reached (pool_id max %d)' % POOL_CAPACITY_IDS))
                continue
            free = [(f, o) for f, _, end in files for o in range(end, 256) if (f, o) not in used]
            if len(free) < need_clubs - len(existing):
                report.append((tag, r, 'BLOCKED', 'no free raw key in %s' % ', '.join(n for _, n, _ in files)))
                continue
            code = code_of.get(country, str(country))
            for k in range(len(existing), need_clubs):
                f, o = free.pop(0)
                used.add((f, o))
                slot = o if f == country else 256 + o     # World_Slot: a second file continues after 256
                nm = ('TEST %s %d-%d' % (code, d + 1, k + 1))[:17]
                bp['clubs'].append({'key': '%d:%d' % (country, slot + 1), 'proposed_native_file': f,
                                    'proposed_native_ordinal': o, 'name': nm, 'native_name': nm,
                                    'home_pyramid_division': d, 'identity_status': 'TEST_POOL_CLUB',
                                    'administrative_test': ADMIN_RESULTS,
                                    'roster': {'template': 'TEST_ZERO', 'base_slots': 16},
                                    'pool_id': next_id, 'country': country, 'storage': 'SHARED_WORLD_POOL',
                                    'native_mapping_status': 'TAIL_SLOT_FROM_POOL_ID_PREPARED',
                                    'provenance': POLICY})
                next_id += 1
            row['pool'] = {'direct': r, 'playoff': pairs, 'provenance': POLICY}
            keys = [c['key'] for c in bp['clubs'] if c['country'] == country and c['home_pyramid_division'] == d]
            ce = [c for c in bp['countries'] if c.get('country') == country]
            if not ce:
                bp['countries'].append({'country': country, 'code': code, 'pyramids': []})
                ce = bp['countries'][-1:]
            pyr = [p for p in ce[0]['pyramids'] if p.get('comp_id') == cid and p.get('division') == d]
            if pyr:
                pyr[0]['pool_keys'] = keys
            else:
                ce[0]['pyramids'].append({'comp_id': cid, 'division': d, 'pool_keys': keys})
            report.append((tag, r, 'PLANNED', '%d TEST clubs (%s)%s' % (need_clubs - len(existing), ', '.join(keys),
                                                                     ', play-out pair' if pairs else '')))
    bp['storage']['next_pool_id'] = next_id
    return cal, bp, report


def load():
    """leagues, calendar, pools, {team_number: FIFA code}, {(league id, division): matrix row}."""
    import sys
    sys.path.insert(0, str(ROOT / 'tools/competition_research'))
    from matrix_storage import raw, read_country
    rd = lambda n: json.loads((BASE / n).read_text(encoding='utf-8'))
    matrix = ROOT / 'docs/competition_research/closure/AUTOMATIC_INSERTION.json'
    rows, code_of = {}, {}
    leagues = rd('leagues.json')
    by_id = {l['id']: l['comp']['team_number'] for l in leagues['leagues']}
    for c in raw(matrix)['rowShards']:
        for r in read_country(matrix, c):
            t = r.get('technicalIdentity', {})
            if r['world'] == '2627' and t.get('category') == 'LEAGUE_DIVISION' and str(t.get('detail', '')).startswith('div'):
                rows[(t.get('id'), int(t['detail'][3:]) - 1)] = r
                if t.get('id') in by_id:
                    code_of[by_id[t['id']]] = t.get('country') or c
    return leagues, rd('league_calendar.json'), rd('bottom_pools.json'), code_of, rows


def selftest():
    divs = [{'teams': 20, 'promoted': 0, 'relegated': 3}, {'teams': 20, 'promoted': 3, 'relegated': 2},
            {'teams': 18, 'promoted': 1, 'relegated': 0}, {'teams': 18, 'promoted': 1, 'relegated': 0}]
    leagues = {'leagues': [{'id': '_x', 'comp': {'type': 0, 'team_number': 99, 'comp_id': 7}, 'divisions': divs}]}
    cal = {'leagues': [{'id': '_x', 'team_number': 99, 'comp_id': 7, 'division': 2}]}
    bp = {'clubs': [], 'countries': [], 'storage': {'next_pool_id': 50}}
    global team_files
    real = team_files
    team_files = lambda c: [(c, 'X.json', 10)]
    try:
        mv = lambda n: {'operationalFields': {'movement': 'V'}, 'ceDefinitionCompilerInput': {'movement': {'relegated': n}}}
        c2, b2, rep = plan(leagues, cal, bp, {99: 'XXX'}, research_rows={('_x', 2): mv(3), ('_x', 3): mv(2)})
    finally:
        team_files = real
    st = {r[0]: r[2] for r in rep}
    assert st['_x div3'] == 'PLANNED' and st['_x div4'] == 'BLOCKED'
    assert c2['leagues'][0]['pool']['direct'] == 3 and len(b2['clubs']) == 3 and b2['storage']['next_pool_id'] == 53
    assert {c['proposed_native_ordinal'] for c in b2['clubs']} == {10, 11, 12}
    assert all(c['roster']['template'] == 'TEST_ZERO' for c in b2['clubs'])
    # 5 direct (was limited to 3), play-out pair, play-out without config, too many, capacity
    def mv2(n, po=0):
        return {'operationalFields': {'movement': 'V'}, 'ceDefinitionCompilerInput': {'movement': {'relegated': n, 'playout': po}}}
    leagues['leagues'][0]['divisions'].append({'teams': 18, 'promoted': 1, 'relegated': 0})
    cal['leagues'].append({'id': '_x', 'team_number': 99, 'comp_id': 7, 'division': 4, 'playout': {'x': 1}})
    cal['leagues'].append({'id': '_x', 'team_number': 99, 'comp_id': 7, 'division': 3})
    team_files = lambda c: [(c, 'X.json', 10)]
    try:
        _, b5, rep5 = plan(leagues, cal, {'clubs': [], 'countries': [], 'storage': {'next_pool_id': 1}}, {99: 'XXX'},
                           research_rows={('_x', 2): mv2(5), ('_x', 3): mv2(16), ('_x', 4): mv2(2, 1)})
        st5 = {r[0]: r[2] for r in rep5}
        assert st5['_x div3'] == 'PLANNED' and st5['_x div4'] == 'NOT_CONNECTED' and st5['_x div5'] == 'PLANNED', st5
        assert len([c for c in b5['clubs']]) == 5 + 3          # 5 direct + (2 direct + 1 play-out challenger)
        _, _, rep6 = plan(leagues, cal, {'clubs': [], 'countries': [], 'storage': {'next_pool_id': POOL_CAPACITY_IDS}},
                          {99: 'XXX'}, research_rows={('_x', 2): mv2(5)})
        assert rep6[0][2] == 'NOT_CONNECTED' and 'capacity' in rep6[0][3]
    finally:
        team_files = real
    print('PASS pools levels / plan / explicit row required / append-only ids / 5 direct / play-out pair / capacity')


if __name__ == '__main__':
    selftest()
    lg, cal, bp, codes, rows = load()
    _, _, rep = plan(lg, cal, bp, codes, rows, ROOT / 'docs/competition_research')
    from collections import Counter
    print('POOLS', dict(Counter(r[2] for r in rep)))
    for r in rep[:60]:
        print('  %-40s R=%s %s %s' % r)
