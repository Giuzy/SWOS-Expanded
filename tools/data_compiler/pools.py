#!/usr/bin/env python3
"""Bind verified real lower-division reserve pools to existing CE exchanges.

User decision 08/12/2026: only real clubs, TEST players only. This planner
must never invent club names, reserve identities or administrative results.
Named, approved real identities are registered through evidence_publish;
this planner can attach already registered real clubs with reviewed movement
evidence. Missing eligible identities => BLOCKED, no partial write.
Preserve existing capacity, explicit row and play-out validations; never
change pool_id, raw keys or national affiliation.
"""
import copy
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BASE = ROOT / 'data_json/worlds/2627/competitions'
TEAMS = ROOT / 'data_json/worlds/2627/teams'
POOL_CAPACITY_IDS = 2560 - 2313 - 128   # SAVED_CAPACITY - native end - margin; native end 2313 is the TESTS' value:
# the game's real value is not in any log yet (see docs/DATA_COMPILER.md), so this is an assumption, reported as such
POLICY = 'USER_APPROVED_GAME_POLICY 08/12/2026: real reserve club identities only, TEST players permitted, normal OG results'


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
    return (((row or {}).get('ceDefinitionCompilerInput') or {}).get('movement') or {}).get('playout', 0)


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


def plan(leagues, calendar, pools, code_of, research_rows=None, docs_root=None, select=None):
    cal, bp = copy.deepcopy(calendar), copy.deepcopy(pools)
    report = []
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
            if select is not None and not select(country, tag):
                continue
            r, why = relegations((research_rows or {}).get((name, d)), docs_root)
            if r is None:
                report.append((tag, '?', 'NO DATA', why))
                continue
            if type(r) is not int or r < 0:
                report.append((tag, r, 'BLOCKED', 'invalid reviewed relegation count'))
                continue
            if r == 0:
                report.append((tag, 0, 'NOT_APPLICABLE', 'no relegation (%s)' % why))
                continue
            pairs = playout_pairs((research_rows or {}).get((name, d)))
            if type(pairs) is not int or pairs < 0:
                report.append((tag, r, 'BLOCKED', 'invalid reviewed play-out count'))
                continue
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
            # Do not generate TEST club identities to fill a deficit. Only the
            # named, reviewed registration path can add real clubs to the pool.
            eligible = [c for c in existing
                        if c.get('identity_status') in ('REAL_NAME_REAL_PLAYERS', 'REAL_NAME_TEST_PLAYERS')
                        and c.get('name') and c.get('native_name')
                        and c.get('administrative_test') is False]
            if len(eligible) != len(existing) or len({c['key'] for c in eligible}) != len(eligible):
                report.append((tag, r, 'BLOCKED', 'pool contains unverified or non-eligible identities'))
                continue
            if len(eligible) < need_clubs:
                report.append((tag, r, 'BLOCKED', 'real eligible pool identities %d/%d; register named real clubs first' % (len(eligible), need_clubs)))
                continue
            keys = [c['key'] for c in eligible]
            ce = [c for c in bp['countries'] if c.get('country') == country]
            pyr = [p for c in ce for p in c['pyramids']
                   if p.get('comp_id') == cid and p.get('division') == d]
            if len(ce) > 1 or len(pyr) > 1:
                report.append((tag, r, 'BLOCKED', 'ambiguous country or pyramid registration'))
                continue
            # Explicit existing lists are decisions, not a cache of all club rows.
            selected = pyr[0].get('pool_keys', []) if pyr else keys
            other = {key for c in bp['countries'] for p in c['pyramids']
                     if not pyr or p is not pyr[0] for key in p.get('pool_keys', [])}
            if (not isinstance(selected, list) or not all(isinstance(k, str) for k in selected)
                    or len(set(selected)) != len(selected)
                    or len(selected) < need_clubs or not set(selected) <= set(keys)
                    or set(selected) & other):
                report.append((tag, r, 'CONFLICT', 'explicit pool binding missing, ineligible or shared with another pyramid'))
                continue
            if row.get('pool'):
                if (pyr and row['pool'].get('direct') == r
                        and row['pool'].get('playoff', 0) == pairs):
                    report.append((tag, r, 'ALREADY_CURRENT', '%d pool clubs' % len(selected)))
                else:
                    report.append((tag, r, 'CONFLICT', 'existing pool config differs or lacks binding, not replaced'))
                continue
            code = code_of.get(country, str(country))
            row['pool'] = {'direct': r, 'playoff': pairs, 'provenance': POLICY}
            if not ce:
                bp['countries'].append({'country': country, 'code': code, 'pyramids': []})
                ce = bp['countries'][-1:]
            if not pyr:
                ce[0]['pyramids'].append({'comp_id': cid, 'division': d, 'pool_keys': selected})
            keys = selected
            report.append((tag, r, 'PLANNED', '%d registered real pool clubs (%s)%s' % (len(keys), ', '.join(keys),
                                                                     ', play-out pair' if pairs else '')))
    return cal, bp, report


def load(countries=None):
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
        if countries is not None and c not in countries:
            continue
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
    def mv(n, po=0):
        return {'operationalFields': {'movement': 'V'}, 'ceDefinitionCompilerInput': {'movement': {'relegated': n, 'playout': po}}}
    rows = {('_x', 2): mv(3), ('_x', 3): mv(2)}
    c2, b2, rep = plan(leagues, cal, bp, {99: 'XXX'}, research_rows=rows)
    assert c2 == cal and b2 == bp and all(r[2] == 'BLOCKED' for r in rep)
    # Test-only fixtures represent pre-registered named real club records;
    # the planner itself must not create even one new record or slot.
    bp['clubs'] = [{'country': 99, 'home_pyramid_division': 2, 'key': '99:%d' % (k+11),
                   'name': 'Named club %d' % k, 'native_name': 'NAMED %d' % k,
                   'pool_id': k+40, 'identity_status': 'REAL_NAME_TEST_PLAYERS',
                   'administrative_test': False} for k in range(3)]
    before = copy.deepcopy(bp)
    c3, b3, rep3 = plan(leagues, cal, bp, {99: 'XXX'}, research_rows=rows)
    assert rep3[0][2] == 'PLANNED' and rep3[1][2] == 'BLOCKED'
    assert c3['leagues'][0]['pool']['direct'] == 3
    assert b3['clubs'] == before['clubs'] and b3['storage'] == before['storage'] and bp == before
    assert b3['countries'][0]['pyramids'][0]['pool_keys'] == ['99:11','99:12','99:13']
    cs, bs, rs = plan(leagues, cal, bp, {99:'XXX'}, research_rows=rows, select=lambda cc,tag: False)
    assert cs == cal and bs == bp and rs == []
    cs, bs, rs = plan(leagues, cal, bp, {99:'XXX'}, research_rows=rows, select=lambda cc,tag: tag.endswith('div3'))
    assert cs == c3 and bs == b3 and rs == rep3[:1]
    c4, b4, rep4 = plan(leagues, c3, b3, {99: 'XXX'}, research_rows=rows)
    assert c4 == c3 and b4 == b3 and rep4[0][2] == 'ALREADY_CURRENT'
    for field, value in (('administrative_test', True), ('identity_status', 'TEST_POOL_CLUB')):
        bad = copy.deepcopy(before)
        bad['clubs'][0][field] = value
        c, b, rep = plan(leagues, cal, bad, {99: 'XXX'}, research_rows=rows)
        assert c == cal and b == bad and rep[0][2] == 'BLOCKED'
        c, b, rep = plan(leagues, c3, bad, {99: 'XXX'}, research_rows=rows)
        assert c == c3 and b == bad and rep[0][2] == 'BLOCKED'
    c, b, rep = plan(leagues, cal, before, {99: 'XXX'}, research_rows={('_x',2):mv(16)})
    assert c == cal and b == before and rep[0][2] == 'NOT_CONNECTED'
    c, b, rep = plan(leagues, cal, before, {99: 'XXX'}, research_rows={('_x',2):mv(2,1)})
    assert c == cal and b == before and rep[0][2] == 'NOT_CONNECTED'
    explicit = copy.deepcopy(before)
    explicit['countries'] = [{'country':99,'pyramids':[{'comp_id':7,'division':2,'pool_keys':['99:12','99:13']}]}]
    c, b, rep = plan(leagues, cal, explicit, {99:'XXX'}, research_rows={('_x',2):mv(2)})
    assert rep[0][2]=='PLANNED' and b==explicit
    explicit['countries'][0]['pyramids'].append({'comp_id':8,'division':2,'pool_keys':['99:12']})
    c, b, rep = plan(leagues, cal, explicit, {99:'XXX'}, research_rows={('_x',2):mv(2)})
    assert c==cal and b==explicit and rep[0][2]=='CONFLICT'
    c,b,rep=plan(leagues,cal,before,{99:'XXX'},research_rows={('_x',2):mv(-1)})
    assert c==cal and b==before and rep[0][2]=='BLOCKED'
    print('PASS pools real identities only / no invented clubs / no admin flags / idempotent binding / existing limits')


if __name__ == '__main__':
    selftest()
    lg, cal, bp, codes, rows = load()
    _, _, rep = plan(lg, cal, bp, codes, rows, ROOT / 'docs/competition_research')
    from collections import Counter
    print('POOLS', dict(Counter(r[2] for r in rep)))
    for r in rep[:60]:
        print('  %-40s R=%s %s %s' % r)
