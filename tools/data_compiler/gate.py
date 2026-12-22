#!/usr/bin/env python3
"""Real Competition Engine gate for candidate data.

Copies the 2627 competition data (and rankings) into a temporary tree,
applies the candidate files, and runs the REAL CE through the multi-year
whole-catalogue harness (sorgenti/tests/run_test_expanded_ce_world_cycle.sh):
monthly SAVE -> reset -> CONTINUE with digest, anti-replay counter, edition
renewal, archive. The OG match is mocked (deterministic): this proves data
and engine, NOT gameplay. Never touches the real data tree or any save.
"""
import hashlib
import json
import os
import shutil
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
WORLD_DIRS = ('competitions', 'rankings', 'teams', 'squad_extras')


def _copy_or_link(src, dst):
    """Temporary gate tree: hardlink when possible (same volume), copy otherwise. Source files are never written."""
    try:
        os.link(src, dst)
    except OSError:
        shutil.copy2(src, dst)
# SAVE/CONTINUE round trips every N months (user 16/12/2026: checks must be fast; set 1 for the full gate).
RESTORE_EVERY = 6
# Test metadata matching the targeted C harness, not a sporting rule.
FORMAT_WITNESS_IDS = frozenset((861733121, 861733377, 861733633, 3328002, 3328258))


def _env():
    env = dict(os.environ)
    for p in (r'C:\msys64\mingw64\bin', r'C:\msys64\usr\bin'):
        if Path(p).is_dir() and p not in env.get('PATH', ''):
            env['PATH'] = p + os.pathsep + env.get('PATH', '')
    tmp = env.get('LOCALAPPDATA')
    if tmp and Path(tmp, 'Temp').is_dir():   # gcc needs a writable TEMP on Windows
        env['TMP'] = env['TEMP'] = str(Path(tmp, 'Temp'))
    # the importer's launcher keeps the state code (URU) in a variable named CC, which the test script takes for the
    # C compiler ("URU: command not found"): a CC that is not a program is dropped
    cc = env.get('CC', '').split()
    if cc and not shutil.which(cc[0], path=env.get('PATH')):
        env.pop('CC')
    return env


def _sources_key():
    """What the compiled test depends on: every C source, header and the test itself (path, size, mtime)."""
    import hashlib
    h = hashlib.sha1()
    base = ROOT / 'sorgenti'
    for folder, pattern in (('src', '*.c'), ('include', '*.h'), ('tests', '*.c')):
        for f in sorted((base / folder).glob(pattern)):
            st = f.stat()
            h.update(('%s|%d|%d\n' % (f.name, st.st_size, st.st_mtime_ns)).encode())
    return h.hexdigest()[:20]


def _data_key(candidate_files, data_root):
    import hashlib
    h = hashlib.sha1()
    for d in WORLD_DIRS:
        src = Path(data_root or ROOT) / 'data_json/worlds/2627' / d
        for f in sorted(src.rglob('*')) if src.is_dir() else []:
            if f.is_file():
                h.update(f.relative_to(src).as_posix().encode())
                h.update(hashlib.sha1(f.read_bytes()).digest())
    for rel in sorted(candidate_files):
        h.update(rel.encode())
        h.update(hashlib.sha1(candidate_files[rel]).digest())
    return h.hexdigest()[:20]


def active_year(root=ROOT):
    import sys
    path=str(Path(__file__).resolve().parents[2]/'SWOS_Roster_Research')
    if path not in sys.path:sys.path.insert(0,path)
    from season_config import installed_year
    return installed_year(root)


# User rule 16/12/2026: imports do not run the engine one by one; one check at the end
# (inserter.py --engine-check). Deferred reports are marked and never claim a PASS of their own.
def deferred():
    return os.environ.get('SWOS_GATE_DEFER') == '1'


def engine_check(ref='HEAD', years=2, root=ROOT):
    """One engine run of the current data against the data committed at `ref`.
    -> (regressions, error). Runs the two trees in parallel."""
    import io
    import tarfile
    from concurrent.futures import ThreadPoolExecutor
    saved = os.environ.pop('SWOS_GATE_DEFER', None)
    try:
        with tempfile.TemporaryDirectory(prefix='swos_ce_ref_') as td:
            tar = subprocess.run(['git', 'archive', ref, 'data_json/worlds/2627'], cwd=root,
                                 capture_output=True, check=True).stdout
            with tarfile.open(fileobj=io.BytesIO(tar)) as archive:
                archive.extractall(td, filter='data')
            # the reference report is kept: the same data and engine are never run twice
            key = hashlib.sha256(tar + str(years).encode())
            for folder, pattern in (('src', 'expanded_*.c'), ('include', 'expanded_*.h'),
                                    ('tests', 'test_expanded_ce_world_cycle.c')):
                for p in sorted((Path(root) / 'sorgenti' / folder).glob(pattern)):
                    key.update(p.read_bytes())
            cache = Path(__file__).resolve().parent / '.cache' / ('ref_' + key.hexdigest()[:20] + '.json')
            with ThreadPoolExecutor(2) as pool:
                before = None if cache.is_file() else pool.submit(run, {}, years, data_root=td)
                after = pool.submit(run, {}, years, data_root=root)
                rep = after.result()
                base = json.loads(cache.read_text(encoding='utf-8')) if before is None else before.result()
            if before is not None and base.get('ok'):
                cache.parent.mkdir(exist_ok=True)
                cache.write_text(json.dumps(base), encoding='utf-8')
        for label, report in (('base ' + ref, base), ('attuale', rep)):
            if not report.get('ok'):
                return [], '%s: %s' % (label, str(report.get('error'))[-1500:])
        ids = {c['id'] for c in base['competitions']}
        changed = {c['id'] for c in rep['competitions']} - ids
        # deciders only exist when clubs end level; registers are never played
        ce = json.loads((Path(root) / 'data_json/worlds/2627/competitions/ce_competitions.json').read_bytes())
        unplayed = {c['id'] for c in ce['competitions'] if c.get('on_demand') or c.get('register_only')}
        changed -= unplayed
        base = dict(base, competitions=[c for c in base['competitions'] if c['id'] not in unplayed])
        return regressions(base, rep, changed, years), None
    finally:
        if saved is not None:
            os.environ['SWOS_GATE_DEFER'] = saved


SNAPSHOT_REL = 'data_json/worlds/2627/competitions/ce_definitions.snapshot'
SNAPSHOT_SOURCES = ('leagues.json', 'league_calendar.json', 'ce_competitions.json', 'bottom_pools.json',
                    'league_start_history.json', 'test_clubs.json', 'club_locations.json')


def write_definitions_snapshot(root=ROOT):
    """Build the single binary definitions snapshot with the real engine (snapshot-only test run).
    Only called by the importer at the end of an insertion; the game falls back to JSON if stale."""
    root = Path(root)
    out = root / SNAPSHOT_REL
    comp = root / 'data_json/worlds/2627/competitions'
    try:
        src_m = max((comp / name).stat().st_mtime_ns for name in SNAPSHOT_SOURCES if (comp / name).is_file())
        code = [root / 'sorgenti/src/expanded_ce_definitions.c', root / 'sorgenti/src/expanded_ce_engine.c',
                root / 'sorgenti/src/expanded_ce_table.c', root / 'sorgenti/src/expanded_ce_admin.c',
                root / 'sorgenti/src/expanded_ce_geo.c', root / 'sorgenti/src/expanded_universal_json_leagues.c',
                root / 'sorgenti/include/expanded_ce_snapshot.h', root / 'sorgenti/include/expanded_ce_engine.h']
        src_m = max([src_m] + [p.stat().st_mtime_ns for p in code if p.is_file()])
        if out.is_file() and out.stat().st_size > 40 and out.stat().st_mtime_ns >= src_m:
            return True, 'snapshot gia aggiornato'
    except OSError:
        pass
    cache = Path(__file__).resolve().parent / '.cache' / 'gate'
    sources = _sources_key()
    env = _env()
    env['SWOS_CE_BIN'] = str(cache / ('test_' + sources + '.exe')).replace('\\', '/')
    env['SWOS_CE_DATA_ROOT'] = str(root).replace('\\', '/')
    env['SWOS_CE_START_YEAR'] = str(active_year(root))
    env['SWOS_CE_YEARS'] = '1'
    env['SWOS_CE_SNAPSHOT_ONLY'] = '1'
    env['SWOS_CE_DEFINITIONS_SNAPSHOT_OUT'] = str(out).replace('\\', '/')
    env.pop('SWOS_CE_DEFINITIONS_SNAPSHOT_IN', None)
    try:
        cache.mkdir(parents=True, exist_ok=True)
    except OSError:
        pass
    bash = env.get('SWOS_CE_BASH') or shutil.which('bash', path=env['PATH']) or 'bash'
    try:
        proc = subprocess.run([bash, 'sorgenti/tests/run_test_expanded_ce_world_cycle.sh'], cwd=ROOT, env=env,
                              capture_output=True, text=True, timeout=600)
    except (OSError, subprocess.TimeoutExpired) as e:
        return False, 'snapshot non eseguibile: ' + str(e)
    txt = (proc.stdout or '') + (proc.stderr or '')
    if proc.returncode != 0 or not out.is_file() or out.stat().st_size <= 40:
        tail = ' | '.join(txt.strip().splitlines()[-12:])[:1200]
        return False, 'snapshot non scritto (exit %d): %s' % (proc.returncode, tail)
    if 'SNAPSHOT_WRITTEN' not in txt and 'SNAPSHOT_LOADED' not in txt:
        return False, 'snapshot non confermato dal motore: ' + ' | '.join(txt.strip().splitlines()[-8:])[:800]
    return True, 'snapshot scritto (%d bytes)' % out.stat().st_size


def run(candidate_files, years=2, timeout=3600, log=None, log_chars=20000, *, start_year=None, data_root=None):
    """candidate_files: {relative path under data_json/worlds/2627/: bytes}.
    Returns the parsed gate report (dict) with 'ok' and 'error' keys added."""
    start_year=active_year() if start_year is None else start_year
    if deferred():
        return {'ok': True, 'deferred': True, 'error': None, 'competitions': [], 'startYear': start_year}
    if (type(years) is not int or not 1 <= years <= 200 or type(start_year) is not int
            or not 2026 <= start_year <= 2098 or start_year+years>2200):
        return {'ok': False, 'error': 'invalid gate horizon or start year'}
    cache = ROOT / 'tools/data_compiler/.cache/gate'
    sources = _sources_key()
    key = '%s_%s_%d_%d_%s' % (sources, _data_key(candidate_files, data_root), years, start_year,
                             str(os.environ.get('SWOS_CE_RESTORE_EVERY') or RESTORE_EVERY) +
                             ('_q' + str(os.environ.get('SWOS_CE_QUICK_MONTHS') or '6')
                              if os.environ.get('SWOS_CE_QUICK') == '1' else ''))
    if not os.environ.get('SWOS_GATE_NO_CACHE'):          # same sources, same data, same horizon: same answer
        saved = cache / (key + '.json')
        if saved.is_file():
            try:
                rep = json.loads(saved.read_text(encoding='utf-8'))
                rep['cached'] = True
                return rep
            except (ValueError, OSError):
                pass
    with tempfile.TemporaryDirectory(prefix='swos_ce_gate_') as td:
        root = Path(td)
        for d in WORLD_DIRS:
            src = Path(data_root or ROOT) / 'data_json/worlds/2627' / d
            if src.is_dir():
                shutil.copytree(src, root / 'data_json/worlds/2627' / d, copy_function=_copy_or_link)
        for rel, data in candidate_files.items():
            dst = (root / 'data_json/worlds/2627' / rel).resolve()
            if not dst.is_relative_to(root.resolve()):
                raise ValueError('candidate path escapes the gate tree: ' + rel)
            dst.parent.mkdir(parents=True, exist_ok=True)
            if dst.exists():
                dst.unlink()          # never truncate a hardlinked source file
            dst.write_bytes(data)
        report = root / 'gate_report.json'
        env = _env()
        env.setdefault('SWOS_CE_RESTORE_EVERY', str(RESTORE_EVERY))
        env.setdefault('SWOS_CE_BIN', str(cache / ('test_' + sources + '.exe')).replace('\\', '/'))
        env.update(SWOS_CE_DATA_ROOT=str(root).replace('\\', '/'), SWOS_CE_YEARS=str(years),
                   SWOS_CE_GATE_REPORT=str(report), SWOS_CE_START_YEAR=str(start_year))
        # CI supplies the actual MSYS2 bash, not Git-for-Windows bash.
        # Its mounted /mingw64 and sdl2-config must match the official compiler.
        bash = env.get('SWOS_CE_BASH') or shutil.which('bash', path=env['PATH']) or 'bash'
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
        try:
            rep = json.loads(report.read_text(encoding='utf-8', errors='replace'))
        except (ValueError, OSError) as exc:
            return {'ok': False, 'error': 'invalid gate report: ' + str(exc)}
        if not isinstance(rep, dict) or not isinstance(rep.get('competitions'), list) or not rep['competitions']:
            return {'ok': False, 'error': 'missing competition evidence'}
        seen = set()
        for c in rep['competitions']:
            if not isinstance(c, dict) or type(c.get('id')) is not int or c['id'] in seen or edition_evidence(c) is None:
                return {'ok': False, 'error': 'missing/inconsistent per-edition gate evidence'}
            seen.add(c['id'])
        # a rollover that waits for a rule the engine does not have (e.g. a tie on a relegation line with no decider) does
        # not make a competition fail: the engine only logs it, so the report carries those lines (user 18/12/2026)
        rep['waits'] = sorted({x.strip() for x in (proc.stderr or '').splitlines() if 'rollover waits' in x})[:40]
        rep['ok'] = report_cycle_ok(rep, years) and rep.get('startYear') == start_year
        rep['error'] = None if rep['ok'] else 'incomplete horizon, anti-replay or SAVE/CONTINUE mismatch'
        if rep['ok']:
            try:
                cache.mkdir(parents=True, exist_ok=True)
                (cache / (key + '.json')).write_text(json.dumps(rep), encoding='utf-8')
                for old in sorted(cache.glob('test_*.exe*')):          # one compiled test is enough
                    if sources not in old.name:
                        old.unlink()
            except OSError:
                pass
        return rep


def restores_expected(checks):
    return checks // max(1, int(os.environ.get('SWOS_CE_RESTORE_EVERY') or RESTORE_EVERY))


def report_cycle_ok(rep, years):
    """The harness must actually traverse every requested month."""
    quick_checks = None
    if os.environ.get('SWOS_CE_QUICK') == '1':
        try:
            quick_checks = int(os.environ.get('SWOS_CE_QUICK_MONTHS') or '6')
        except ValueError:
            quick_checks = 6
    expected_checks = quick_checks if quick_checks is not None else 12 * years
    return (type(years) is int and 1 <= years <= 200
            and type(rep.get('seasons')) is int and rep['seasons'] == years
            and type(rep.get('checks')) is int and rep['checks'] == expected_checks
            and type(rep.get('restores')) is int and rep['restores'] in (rep['checks'], restores_expected(rep['checks']))
            and type(rep.get('dupes')) is int and rep['dupes'] == 0
            and type(rep.get('definitions')) is int and rep['definitions'] > 0
            and rep['definitions'] == len(rep.get('competitions', [])))


def edition_evidence(c):
    """Report witness, not a reconstruction from aggregate counts."""
    rows = c.get('edition_details')
    if not isinstance(rows, list) or type(c.get('editions')) is not int or len(rows) != c['editions']:
        return None
    keys = set()
    for r in rows:
        fields = ('year', 'start_day', 'sequence', 'state', 'blocked', 'partial', 'entrants', 'final')
        if not isinstance(r, dict) or any(type(r.get(k)) is not int for k in fields):
            return None
        key = (r['year'], r['start_day'], r['sequence'])
        if (key in keys or not 1 <= r['state'] <= 6 or r['blocked'] < 0 or r['partial'] not in (0, 1)
                or min(r['sequence'], r['entrants'], r['final']) < 0):
            return None
        keys.add(key)
    if (sum(r['state'] >= 5 for r in rows) != c.get('completed')
            or sum(r['state'] == 6 for r in rows) != c.get('archived')
            or sum(bool(r['blocked']) for r in rows) != c.get('blocked')):
        return None
    return rows


def completed_year_requirements(approval):
    """Explicit test expectations from the approved competition's calendar/cycle.
    Never assume every competition is annual or finishes by 30 June.
    """
    raw = approval.get('gateCompletedYears', {})
    if not isinstance(raw, dict):
        raise ValueError('gateCompletedYears: expected an object')
    out = {}
    for key, years in raw.items():
        if (not isinstance(key, str) or not key.isascii() or not key.isdecimal()
                or not 0 < int(key) <= 0xffffffff or int(key) in out
                or not isinstance(years, list) or not years
                or any(type(y) is not int or not 1900 <= y <= 9999 for y in years)
                or len(years) != len(set(years))):
            raise ValueError('gateCompletedYears: invalid competition ID or years')
        out[int(key)] = tuple(sorted(years))
    return out


def verdict(rep, comp_id, horizon_years, required_years=(), min_started=0):
    """Per competition: CE_PASS / CE_BLOCKED:<why> / NOT_EXERCISED / CE_MISSING / GATE_ERROR."""
    if not rep.get('ok'):
        return 'GATE_ERROR:' + str(rep.get('error'))
    if rep.get('deferred'):
        return 'CE_PASS (controllo motore rinviato a --engine-check)'
    for c in rep.get('competitions', []):
        if c['id'] == comp_id:
            if c['blocked']:
                return 'CE_BLOCKED:' + (c.get('why') or 'unknown')
            if c['editions'] == 0:
                return 'NOT_EXERCISED_IN_%d_YEARS' % horizon_years
            if c['completed'] == 0:
                return 'NOT_COMPLETED_IN_%d_YEARS' % horizon_years
            if rep.get('startYear',2026)==2026 and horizon_years >= 2 and comp_id in FORMAT_WITNESS_IDS:
                witness = c.get('format_witness_2027')
                if type(witness) is not int or witness not in (0, 1):
                    return 'GATE_ERROR:missing/invalid format witness 2027'
                if witness != 1:
                    return 'NOT_COMPLETED_FORMAT_WITNESS_2027'
            if rep.get('startYear',2026)==2026 and horizon_years >= 2 and comp_id in (861733377, 861733633):
                witness = c.get('rules_witness_2026_2027')
                if type(witness) is not int or witness not in (0, 1):
                    return 'GATE_ERROR:missing/invalid Ecuador rules witness'
                if witness != 1:
                    return 'NOT_COMPLETED_RULES_WITNESS_2026_2027'
            if required_years or min_started:
                rows = edition_evidence(c)
                if rows is None:
                    return 'GATE_ERROR:missing per-edition witness'
                for year in required_years:
                    matches = [r for r in rows if r['year'] == year]
                    if (len(matches) != 1 or matches[0]['state'] < 5 or matches[0]['blocked']
                            or matches[0]['partial'] or matches[0]['entrants'] <= 0
                            or matches[0]['final'] != matches[0]['entrants']):
                        return 'NOT_COMPLETED_REQUIRED_EDITION_%d' % year
                started = sum(r['state'] >= 3 and not r['blocked'] and r['entrants'] > 0 for r in rows)
                if started < min_started:
                    return 'NOT_EXERCISED_SUCCESSOR_IN_%d_YEARS' % horizon_years
            return 'CE_PASS(editions=%d,completed=%d,archived=%d)' % (c['editions'], c['completed'], c['archived'])
    return 'CE_MISSING(definition not loaded by the engine)'


def _rank(v):
    return 0 if v.startswith('CE_PASS') else 1 if v.startswith(('NOT_EXERCISED', 'NOT_COMPLETED')) else 2


def baseline(years, timeout=3600):
    """Gate report of the CURRENT data (cached by content hash + engine source)."""
    if deferred():
        return run({}, years=years)
    import hashlib
    h = hashlib.sha256(str(years).encode())
    for d in WORLD_DIRS:
        for p in sorted((ROOT / 'data_json/worlds/2627' / d).rglob('*.json')):
            if '.compiler_backups' not in p.parts:
                h.update(p.name.encode() + p.read_bytes())
    for folder, pattern in (('src', 'expanded_*.c'), ('include', 'expanded_*.h')):
        for p in sorted((ROOT / 'sorgenti' / folder).glob(pattern)):
            h.update(str(p.relative_to(ROOT)).encode() + p.read_bytes())
    for rel in ('tools/data_compiler/gate.py', 'sorgenti/src/world.c', 'SWOS_Roster_Research/season_config.py',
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
                if (before.get(k) or {}).get('squad_limits')!=(after.get(k) or {}).get('squad_limits'):
                    changed.update((row or {}).get('squad_limits',{}).get('also',[]))
    return changed


def viewer_failures(rep, ids):
    """Proof of shared native resolver and content builder, not SDL callbacks."""
    if rep.get('deferred'):
        return []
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
    if cand.get('deferred'):
        return bad
    ids = {c['id'] for c in base.get('competitions', [])} | set(changed_ids)
    for i in ids:
        vb = verdict(base, i, years) if any(c['id'] == i for c in base.get('competitions', [])) else None
        vc = verdict(cand, i, years)
        if i in changed_ids:
            if not vc.startswith('CE_PASS'):
                bad.append((i, vc))
        elif vb is not None and _rank(vc) > _rank(vb):
            bad.append((i, '%s -> %s' % (vb, vc)))
        elif vb is not None and vb.startswith('CE_PASS') and vc.startswith('CE_PASS'):
            # A green aggregate cannot hide a lost completed edition in an unchanged competition.
            from collections import Counter
            b = next(c for c in base['competitions'] if c['id'] == i)
            c = next(c for c in cand['competitions'] if c['id'] == i)
            br, cr = edition_evidence(b), edition_evidence(c)
            if br is not None and cr is not None:
                was = Counter(r['year'] for r in br if r['state'] >= 5 and not r['partial'])
                now = Counter(r['year'] for r in cr if r['state'] >= 5 and not r['partial'])
                if was - now:
                    bad.append((i, 'COMPLETED_EDITION_LOST:' + str(dict(was - now))))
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
        b={'leagues':[dict(a['leagues'][0],squad_limits={'also':[123,456]})]}
        assert league_changed_ids(root,{'competitions/league_calendar.json':json.dumps(b)})=={(5<<24)|(7<<16)|(2<<8)|1,123,456}
        b={'leagues':[{'team_number':4,'comp_id':7,'first_match':'08-08'}]}
        assert league_changed_ids(root,{'competitions/league_calendar.json':json.dumps(b)})=={(5<<24)|(7<<16)|(i<<8)|1 for i in (1,2)}
    route = {'definitions': 2, 'viewer': {'definitions': 2, 'built': 1,
             'routes': 2, 'routeFailed': 1, 'failed': '3'}}
    assert viewer_failures(route, {3}) and not viewer_failures(route, {2})
    assert viewer_failures({}, {3})
    assert viewer_failures(dict(route, viewer=dict(route['viewer'], failed='')), {3})
    assert viewer_failures(dict(route, viewer=dict(route['viewer'], routes=0)), {3})
    row = lambda year, state, final=0, partial=0: {
        'year': year, 'start_day': year * 365, 'sequence': 0, 'state': state,
        'blocked': 0, 'partial': partial, 'entrants': 3, 'final': final}
    def report(rows):
        return {'ok': True, 'competitions': [{'id': 42, 'editions': len(rows),
                'completed': sum(x['state'] >= 5 for x in rows),
                'archived': sum(x['state'] == 6 for x in rows), 'blocked': 0,
                'why': '', 'edition_details': rows}]}
    first = row(2026, 6, 3)
    created = report([first, row(2027, 1)])
    scheduled = report([first, row(2027, 3)])
    complete = report([first, row(2027, 6, 3)])
    assert verdict(created, 42, 2, required_years=(2026, 2027)) == 'NOT_COMPLETED_REQUIRED_EDITION_2027'
    assert verdict(created, 42, 2, min_started=2) == 'NOT_EXERCISED_SUCCESSOR_IN_2_YEARS'
    assert verdict(scheduled, 42, 2, min_started=2).startswith('CE_PASS')
    assert verdict(scheduled, 42, 2, required_years=(2026, 2027)) == 'NOT_COMPLETED_REQUIRED_EDITION_2027'
    assert verdict(report([first]), 42, 2, required_years=(2026, 2027)) == 'NOT_COMPLETED_REQUIRED_EDITION_2027'
    assert verdict(complete, 42, 2, required_years=(2026, 2027)).startswith('CE_PASS')
    assert verdict(report([first, row(2027, 6, 2)]), 42, 2, required_years=(2026, 2027)).startswith('NOT_COMPLETED')
    assert verdict(report([first, row(2027, 6, 3, 1)]), 42, 2, required_years=(2026, 2027)).startswith('NOT_COMPLETED')
    assert verdict(report([first, first]), 42, 2, required_years=(2026, 2027)).startswith('GATE_ERROR')
    assert regressions(complete, created, set(), 2) == [(42, 'COMPLETED_EDITION_LOST:{2027: 1}')]
    assert completed_year_requirements({'gateCompletedYears': {'42': [2027, 2026]}}) == {42: (2026, 2027)}
    # A missing Ecuador witness cannot pass even when aggregate and edition counts are green.
    ecu_id = min(FORMAT_WITNESS_IDS)
    def ecu_report(witness=None):
        doc = report([first, row(2027, 6, 3)])
        c = doc['competitions'][0]
        c['id'] = ecu_id
        if witness is not None:
            c['format_witness_2027'] = witness
        return doc
    assert verdict(ecu_report(), ecu_id, 2).startswith('GATE_ERROR')
    assert verdict(ecu_report(0), ecu_id, 2) == 'NOT_COMPLETED_FORMAT_WITNESS_2027'
    assert verdict(ecu_report(True), ecu_id, 2).startswith('GATE_ERROR')
    assert verdict(ecu_report(1), ecu_id, 2, required_years=(2026, 2027)).startswith('CE_PASS')
    assert regressions(ecu_report(0), ecu_report(1), {ecu_id}, 2) == []
    assert regressions(ecu_report(1), ecu_report(0), set(), 2)
    cycle = dict(ecu_report(1), seasons=2, checks=24, restores=24, dupes=0, definitions=1)
    assert report_cycle_ok(cycle, 2)
    assert not report_cycle_ok(dict(cycle, checks=1, restores=1), 2)
    assert not report_cycle_ok(dict(cycle, seasons=1), 2)
    assert not report_cycle_ok(dict(cycle, definitions=2), 2)
    assert not report_cycle_ok(dict(cycle, dupes=False), 2)
    for cid in (861733377, 861733633):
        record = {'id': cid, 'editions': 2, 'completed': 2, 'archived': 2,
                  'blocked': 0, 'format_witness_2027': 1}
        doc = {'ok': True, 'competitions': [record]}
        assert verdict(doc, cid, 2).startswith('GATE_ERROR')
        record['rules_witness_2026_2027'] = 0
        assert verdict(doc, cid, 2) == 'NOT_COMPLETED_RULES_WITNESS_2026_2027'
        record['rules_witness_2026_2027'] = True
        assert verdict(doc, cid, 2).startswith('GATE_ERROR')
        record['rules_witness_2026_2027'] = 1
        assert verdict(doc, cid, 2).startswith('CE_PASS')
    print('PASS gate verdicts / changed league IDs / per-edition witnesses / negative successor / baseline regressions / shared route report / format witness / full horizon')


if __name__ == '__main__':
    selftest()
