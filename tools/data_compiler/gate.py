#!/usr/bin/env python3
"""Real Competition Engine gate for candidate data.

Copies the 2627 competition data (and rankings) into a temporary tree,
applies the candidate files, and runs the REAL CE through the multi-year
whole-catalogue harness (sorgenti/tests/run_test_expanded_ce_world_cycle.sh):
monthly SAVE -> reset -> CONTINUE with digest, anti-replay counter, edition
renewal, archive. The OG match is mocked (deterministic): this proves data
and engine, NOT gameplay. Never touches the real data tree or any save.
"""
import json
import os
import shutil
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
WORLD_DIRS = ('competitions', 'rankings', 'teams', 'squad_extras')


def _env():
    env = dict(os.environ)
    for p in (r'C:\msys64\mingw64\bin', r'C:\msys64\usr\bin'):
        if Path(p).is_dir() and p not in env.get('PATH', ''):
            env['PATH'] = p + os.pathsep + env.get('PATH', '')
    tmp = env.get('LOCALAPPDATA')
    if tmp and Path(tmp, 'Temp').is_dir():   # gcc needs a writable TEMP on Windows
        env['TMP'] = env['TEMP'] = str(Path(tmp, 'Temp'))
    return env


def run(candidate_files, years=2, timeout=3600, log=None, log_chars=20000):
    """candidate_files: {relative path under data_json/worlds/2627/: bytes}.
    Returns the parsed gate report (dict) with 'ok' and 'error' keys added."""
    with tempfile.TemporaryDirectory(prefix='swos_ce_gate_') as td:
        root = Path(td)
        for d in WORLD_DIRS:
            src = ROOT / 'data_json/worlds/2627' / d
            if src.is_dir():
                shutil.copytree(src, root / 'data_json/worlds/2627' / d)
        for rel, data in candidate_files.items():
            dst = (root / 'data_json/worlds/2627' / rel).resolve()
            if not dst.is_relative_to(root.resolve()):
                raise ValueError('candidate path escapes the gate tree: ' + rel)
            dst.parent.mkdir(parents=True, exist_ok=True)
            dst.write_bytes(data)
        report = root / 'gate_report.json'
        env = _env()
        env.update(SWOS_CE_DATA_ROOT=str(root).replace('\\', '/'), SWOS_CE_YEARS=str(years),
                   SWOS_CE_GATE_REPORT=str(report))
        bash = shutil.which('bash', path=env['PATH']) or 'bash'
        try:
            proc = subprocess.run([bash, 'sorgenti/tests/run_test_expanded_ce_world_cycle.sh'], cwd=ROOT, env=env,
                                  capture_output=True, text=True, timeout=timeout)
        except (OSError, subprocess.TimeoutExpired) as e:
            return {'ok': False, 'error': 'gate not runnable: ' + str(e)}
        dbg = os.environ.get("SWOS_GATE_LOG")
        if dbg:
            try:
                Path(dbg).write_text(proc.stdout + proc.stderr, encoding="utf-8", errors="replace")
            except OSError:
                pass
        if log is not None:
            log.write(proc.stdout[-log_chars:])
            log.write(proc.stderr[-log_chars:])
        if proc.returncode != 0 or not report.is_file():
            tail = (proc.stdout + proc.stderr).strip().splitlines()[-220:]
            return {'ok': False, 'error': 'CE gate failed (exit %d): %s' % (proc.returncode, ' | '.join(tail))}
        rep = json.loads(report.read_text(encoding='utf-8', errors='replace'))
        rep['ok'] = (rep.get('dupes') == 0 and type(rep.get('checks')) is int
                     and rep['checks'] > 0 and rep['checks'] == rep.get('restores'))
        rep['error'] = None if rep['ok'] else 'anti-replay or SAVE/CONTINUE mismatch'
        return rep


def verdict(rep, comp_id, horizon_years):
    """Per competition: CE_PASS / CE_BLOCKED:<why> / NOT_EXERCISED / CE_MISSING / GATE_ERROR."""
    if not rep.get('ok'):
        return 'GATE_ERROR:' + str(rep.get('error'))
    for c in rep.get('competitions', []):
        if c['id'] == comp_id:
            if c['blocked']:
                return 'CE_BLOCKED:' + (c.get('why') or 'unknown')
            if c['editions'] == 0:
                return 'NOT_EXERCISED_IN_%d_YEARS' % horizon_years
            if c['completed'] == 0:
                return 'NOT_COMPLETED_IN_%d_YEARS' % horizon_years
            return 'CE_PASS(editions=%d,completed=%d,archived=%d)' % (c['editions'], c['completed'], c['archived'])
    return 'CE_MISSING(definition not loaded by the engine)'


def _rank(v):
    return 0 if v.startswith('CE_PASS') else 1 if v.startswith(('NOT_EXERCISED', 'NOT_COMPLETED')) else 2


def baseline(years, timeout=3600):
    """Gate report of the CURRENT data (cached by content hash + engine source)."""
    import hashlib
    h = hashlib.sha256(str(years).encode())
    for d in WORLD_DIRS:
        for p in sorted((ROOT / 'data_json/worlds/2627' / d).rglob('*.json')):
            if '.compiler_backups' not in p.parts:
                h.update(p.name.encode() + p.read_bytes())
    for p in sorted((ROOT / 'sorgenti/src').glob('expanded_*.c')):
        h.update(p.read_bytes())
    for rel in ('tools/data_compiler/gate.py',
                'sorgenti/tests/test_expanded_ce_world_cycle.c',
                'sorgenti/tests/run_test_expanded_ce_world_cycle.sh',
                'sorgenti/src/world_manifest.c',
                'sorgenti/include/world_manifest.h',
                'sorgenti/include/expanded_ce_viewer.h'):
        h.update((ROOT / rel).read_bytes())
    cache = Path(__file__).resolve().parent / '.cache' / ('baseline_' + h.hexdigest()[:20] + '.json')
    if cache.is_file():
        return json.loads(cache.read_text(encoding='utf-8'))
    rep = run({}, years=years, timeout=timeout)
    if rep.get('ok'):
        cache.parent.mkdir(exist_ok=True)
        cache.write_text(json.dumps(rep), encoding='utf-8')
    return rep


def league_changed_ids(root, files):
    """IDs of every division whose native family/calendar changed.
    Same formula as ExpCe_LeagueCompetitionId; shared calendar selectors
    affect all family divisions. No success inferred from an unchanged baseline.
    """
    base = root / 'data_json/worlds/2627'
    def read(rel, data=False):
        if data and rel in files:
            return json.loads(files[rel])
        return json.loads((base / rel).read_text(encoding='utf-8-sig'))
    native = 'competitions/leagues.json'
    cal = 'competitions/league_calendar.json'
    def family(x):
        return (x['comp']['team_number'], x['comp']['comp_id'])
    def selector(x):
        return (x['team_number'], x['comp_id'], x.get('division'))
    def by(doc, key):
        result = {}
        for x in doc['leagues']:
            k=key(x)
            if k in result:
                raise ValueError('duplicate league selector ' + str(k))
            result[k]=x
        return result
    old, new = by(read(native), family), by(read(native, True), family)
    before, after = by(read(cal), selector), by(read(cal, True), selector)
    changed = set()
    def add(k, d=None):
        rows = [x[k] for x in (old,new) if k in x]
        if not rows:
            raise ValueError('calendar family missing ' + str(k))
        divisions = range(max(len(r['divisions']) for r in rows)) if d is None else (d,)
        for i in divisions:
            if not (0 <= k[0] <= 255 and 0 <= k[1] <= 255 and 0 <= i < 16):
                raise ValueError('invalid native league selector ' + str((k,i)))
            changed.add(((k[0]+1)<<24) | (k[1]<<16) | ((i+1)<<8) | 1)
    for k in old.keys() | new.keys():
        if old.get(k)!=new.get(k):
            add(k)
    for k in before.keys() | after.keys():
        if before.get(k)!=after.get(k):
            add(k[:2],k[2])
            for row in (before.get(k),after.get(k)):
                sub = (row or {}).get('ranked_playoff_definition')
                if isinstance(sub,dict) and type(sub.get('id')) is int:
                    changed.add(sub['id'])
    return changed


def viewer_failures(rep, ids):
    """Proof of shared native resolver and content builder, not SDL callbacks."""
    v = rep.get('viewer')
    if not isinstance(v, dict) or type(v.get('definitions')) is not int or v['definitions'] <= 0 or (
            v['definitions'] != rep.get('definitions')) or type(v.get('built')) is not int or (
            not 0 <= v['built'] <= v['definitions']) or type(v.get('routes')) is not int or (
            v['routes'] <= 0) or type(v.get('routeFailed')) is not int or (
            not 0 <= v['routeFailed'] <= v['routes']):
        return [(0, 'MENU_ROUTE_REPORT_MISSING_OR_INCOMPLETE')]
    try:
        failed = {int(x) for x in str(v.get('failed', '')).split(',') if x}
    except ValueError:
        return [(0, 'MENU_ROUTE_REPORT_INVALID')]
    if len(failed) != v['definitions'] - v['built']:
        return [(0, 'MENU_ROUTE_REPORT_COUNT_MISMATCH')]
    return [(i, 'MENU_NOT_CONNECTED(shared route or viewer content failed)')
            for i in sorted(failed & set(ids))]


def regressions(base, cand, changed_ids, years):
    """Ids whose verdict got worse than the baseline, plus changed/new ids that
    are blocked or missing. The harness itself has known limits (synthetic
    clubs, first editions), so an id already blocked in the baseline does not
    stop an unrelated publication."""
    bad = []
    ids = {c['id'] for c in base.get('competitions', [])} | set(changed_ids)
    for i in ids:
        vb = verdict(base, i, years) if any(c['id'] == i for c in base.get('competitions', [])) else None
        vc = verdict(cand, i, years)
        if i in changed_ids:
            if not vc.startswith('CE_PASS'):
                bad.append((i, vc))
        elif vb is not None and _rank(vc) > _rank(vb):
            bad.append((i, '%s -> %s' % (vb, vc)))
    # menu connection (VIEW COMPETITIONS): the viewer page must build for every changed
    # definition, and region button conflicts must not grow
    vb, vc = base.get('viewer') or {}, cand.get('viewer') or {}
    failed = {int(x) for x in str(vc.get('failed', '')).split(',') if x}
    for i in sorted(failed & set(changed_ids)):
        bad.append((i, 'MENU_NOT_CONNECTED(viewer page does not build)'))
    if vc.get('regionConflicts', 0) > vb.get('regionConflicts', 0):
        bad.append((0, 'MENU_REGION_BUTTON_CONFLICT'))
    return bad


def selftest():
    rep = {'ok': True, 'competitions': [{'id': 1, 'editions': 2, 'completed': 1, 'archived': 1, 'blocked': 0, 'why': ''},
                                        {'id': 2, 'editions': 1, 'completed': 0, 'archived': 0, 'blocked': 1, 'why': 'x'}]}
    assert verdict(rep, 1, 2).startswith('CE_PASS') and verdict(rep, 2, 2) == 'CE_BLOCKED:x'
    assert verdict(rep, 3, 2).startswith('CE_MISSING') and verdict({'ok': False, 'error': 'e'}, 1, 2) == 'GATE_ERROR:e'
    base = {'ok': True, 'competitions': [{'id': 1, 'editions': 2, 'completed': 1, 'archived': 1, 'blocked': 0, 'why': ''},
                                         {'id': 2, 'editions': 1, 'completed': 0, 'archived': 0, 'blocked': 1, 'why': 'x'}]}
    cand = {'ok': True, 'competitions': [{'id': 1, 'editions': 1, 'completed': 0, 'archived': 0, 'blocked': 1, 'why': 'y'},
                                         {'id': 2, 'editions': 1, 'completed': 0, 'archived': 0, 'blocked': 1, 'why': 'x'},
                                         {'id': 3, 'editions': 2, 'completed': 1, 'archived': 1, 'blocked': 0, 'why': ''}]}
    r = regressions(base, cand, {3}, 2)
    assert [x[0] for x in r] == [1], r
    cand['viewer'] = {'failed': '3', 'regionConflicts': 1}
    base['viewer'] = {'failed': '', 'regionConflicts': 0}
    r = regressions(base, cand, {3}, 2)
    assert (3, 'MENU_NOT_CONNECTED(viewer page does not build)') in r and (0, 'MENU_REGION_BUTTON_CONFLICT') in r
    empty = {'ok':True,'competitions':[dict(cand['competitions'][2],completed=0)]}
    assert (3,'NOT_COMPLETED_IN_2_YEARS') in regressions({'ok':True,'competitions':[]},empty,{3},2)
    with tempfile.TemporaryDirectory() as td:
        root=Path(td); p=root/'data_json/worlds/2627/competitions'; p.mkdir(parents=True)
        l={'leagues':[{'comp':{'team_number':4,'comp_id':7},'divisions':[{},{}]}]}
        a={'leagues':[{'team_number':4,'comp_id':7,'division':1,'first_match':'08-01'}]}
        (p/'leagues.json').write_text(json.dumps(l),encoding='utf-8')
        (p/'league_calendar.json').write_text(json.dumps(a),encoding='utf-8')
        assert not league_changed_ids(root,{})
        b={'leagues':[dict(a['leagues'][0],first_match='08-08')]}
        assert league_changed_ids(root,{'competitions/league_calendar.json':json.dumps(b)})=={(5<<24)|(7<<16)|(2<<8)|1}
        b={'leagues':[{'team_number':4,'comp_id':7,'first_match':'08-08'}]}
        assert league_changed_ids(root,{'competitions/league_calendar.json':json.dumps(b)})=={(5<<24)|(7<<16)|(i<<8)|1 for i in (1,2)}
    route = {'definitions': 2, 'viewer': {'definitions': 2, 'built': 1,
             'routes': 2, 'routeFailed': 1, 'failed': '3'}}
    assert viewer_failures(route, {3}) and not viewer_failures(route, {2})
    assert viewer_failures({}, {3})
    assert viewer_failures(dict(route, viewer=dict(route['viewer'], failed='')), {3})
    assert viewer_failures(dict(route, viewer=dict(route['viewer'], routes=0)), {3})
    print('PASS gate verdicts / changed league IDs / complete changed editions / baseline regressions / shared route report')


if __name__ == '__main__':
    selftest()
