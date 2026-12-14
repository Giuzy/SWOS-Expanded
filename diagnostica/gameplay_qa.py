"""Opt-in Windows START/CONTINUE/FORWARD smoke via the existing real SDL test driver.

Run after the official build, with the game closed. Never launch from or write
into the installed game directory. No headless or mocked match is a GP PASS.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
WORLDS = ('9697', '2627')
CONTENT = ('data', 'data_json', 'assets', 'grafs', 'sound', 'sounds', 'music', 'fonts')


def digest(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def ordinary(path):
    s = path.lstat()
    if path.is_symlink() or getattr(s, 'st_file_attributes', 0) & 0x400:
        raise ValueError('redirected install path: ' + str(path))
    if not (stat.S_ISDIR(s.st_mode) or stat.S_ISREG(s.st_mode)):
        raise ValueError('unexpected install path: ' + str(path))


def copy_install(root, target):
    # Explicit content allowlist; do not copy existing saves, config or logs.
    for rel in ('SWOS_Expanded.exe', 'SDL2.dll', 'data/TEAM.008',
                'data_json/worlds/2627/WORLD.ini', 'assets'):
        if not (root / rel).exists():
            raise ValueError('missing installed prerequisite: ' + rel)
    files = [root / 'SWOS_Expanded.exe'] + sorted(root.glob('*.dll'))
    for name in CONTENT:
        source = root / name
        if source.exists():
            ordinary(source)
            if not source.is_dir():
                raise ValueError('content directory expected: ' + name)
            for path in source.rglob('*'):
                ordinary(path)
                if path.is_file():
                    files.append(path)
    for path in files:
        ordinary(path)
        dst = target / path.relative_to(root)
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(path, dst)
    return digest(target / 'SWOS_Expanded.exe')


def scenario(phase, boot_ms, settle_ms):
    steps = [f'wait {boot_ms}', 'shot title', 'wait 500', 'key Enter']
    if phase == 'START':
        # NEW CAREER default form focus 0; seven individual DOWNs reach the
        # mode toggle (row 7), one confirmation selects unemployed, then START.
        for _ in range(7):
            steps += ['wait 1200', 'key Down']
        steps += ['wait 1200', 'key Enter', 'wait 1200', 'key Down',
                  'wait 1200', 'key Enter']
    if phase == 'FORWARD':
        # CONTINUE restores an unemployed career with the FORWARD entry selected.
        steps += [f'wait {settle_ms}', 'shot before_forward', 'wait 1200', 'key Enter']
    steps += [f'wait {settle_ms}', 'shot career', 'wait 1200', 'quit']
    return '\n'.join(steps) + '\n'


def forward_witness(log):
    """Read the existing CE/OG diagnostics; never create a match or result."""
    restores = list(re.finditer(r'^\[universal-car\] CONTINUE_RESTORED world=1 scheduled=\d+ claimed=0 completed=(\d+) released=\d+ recovery=0 replay=FORBIDDEN_ON_CLAIMED$', log, re.M))
    forwards = list(re.finditer(r'^\[competition-coordinator\] UNIVERSAL_FORWARD source=UNEMPLOYED status=OK no-old-OG-tick=1$', log, re.M))
    matches = list(re.finditer(r'^\[universal-live\] OG_MATCH event=(\d+) role=(\S+) result=(\d+) CAR_ONE_WITNESS=1$', log, re.M))
    events = [m[1] for m in matches]
    ordered = len(restores) == len(forwards) == 1 and all(restores[0].end() < m.start() < forwards[0].start() for m in matches)
    checks = {
        'forwardCommitted': len(forwards) == 1,
        'forwardOrdered': ordered,
        'actualCpuMatches': bool(matches) and all(m[2] == 'CPU' and m[3] == '0' for m in matches),
        'uniqueCpuEvents': len(events) == len(set(events)),
        'noForwardFault': not re.search(r'\[universal-live\] (?:CPU_FAULT|ROUND_CPU_FAULT|ADVANCE_BLOCKED|WAIT_MANAGER|MANAGER_ACTION|MANAGER_NOT_DUE|CPU_BATCH_COMMIT_FAILED|ASYNC_CAR_FAILED)|\[calendar\] WORLD_ADVANCE_REJECTED|\[competition-coordinator\] UNIVERSAL_FORWARD [^\r\n]*status=BLOCKED', log),
    }
    return checks, int(restores[0][1]) if len(restores) == 1 else None, len(events)


def trace_complete(log, instructions):
    expected=[line for line in instructions.splitlines() if not line.startswith('wait ')]
    observed=[]
    for match in re.finditer(r'^\[test-driver\] (key .+ \(\d+\)|shot .+|quit)$',log,re.M):
        item=match[1]
        if item.startswith('key '):item=item.rsplit(' (',1)[0]
        observed.append(item)
    return expected==observed and not re.search(r'\[test-driver\].*(?:unknown instruction|scenario empty|cannot open scenario)',log)


def witnesses(log, world, phase, version, revision, rc, shots, car, minimum_completed=None):
    # Use exact runtime witnesses rather than "process exit 0" or screenshots
    # alone. A timing/navigation miss is a failed smoke, never a gameplay PASS.
    checks = {
        'exit': rc == 0,
        'build': bool(re.search(r'^\[build\] SWOS Expanded ' + re.escape(version)
                                + r' - [^\r\n]*\b' + re.escape(revision) + r' \(', log, re.M)),
        'world': bool(re.search(r'^\[world\] ' + world + r'\s*$', log, re.M)),
        'driverQuit': '[test-driver] quit' in log,
        'cleanShutdown': '[diagnostic] CLEAN_SHUTDOWN_COMPLETED=1' in log,
        'screenshots': shots,
        'isolatedCar': car,
        'noDriverError': not re.search(r'\[test-driver\].*(?:unknown key|SHOT FAILED|SDL_PushEvent failed)', log),
    }
    if phase in ('START', 'START_EMPLOYED'):
        checks['unemployedStart' if phase == 'START' else 'employedStart'] = bool(re.search(r'\[new-career\] action=8 direction=0 fame=\d+ unemployed='+('1' if phase == 'START' else '0')+r'\b', log))
        checks['coordinatorStart'] = '[competition-coordinator] START_READY world=' + world in log
    elif world == '2627':
        restored = list(re.finditer(r'^\[universal-car\] CONTINUE_RESTORED world=1 scheduled=\d+ claimed=0 completed=(\d+) released=\d+ recovery=0 replay=FORBIDDEN_ON_CLAIMED$', log, re.M))
        checks['restore'] = len(restored) == 1
        if phase == 'VERIFY_FORWARD':
            checks['forwardResultsRestored'] = bool(minimum_completed is not None and len(restored) == 1 and int(restored[0][1]) >= minimum_completed)
    else:
        checks['restore'] = '[og-world-save] RESTORED world=9697' in log
    extra = {}
    if phase == 'FORWARD':
        observed, before, count = forward_witness(log)
        checks.update(observed)
        extra = {'completedBefore': before, 'cpuEventsObserved': count}
    return {'status': 'PASS' if all(checks.values()) else 'FAIL', 'checks': checks, **extra}


def run_phase(install, session, world, phase, version, revision, boot_ms, settle_ms, minimum_completed=None, case=None):
    folder = session / world / phase
    folder.mkdir(parents=True)
    save = session / world / 'save'
    save.mkdir(exist_ok=True)
    shots = folder / 'shots'
    shots.mkdir()
    car = save / ('AUTO' + world + '.CAR')
    before = digest(car) if car.is_file() else None
    plan = folder / 'scenario.txt'
    instructions = '\n'.join(case['steps'])+'\n' if case else scenario(phase, boot_ms, settle_ms)
    plan.write_text(instructions, encoding='ascii')
    wait_ms = sum(int(line[5:]) for line in instructions.splitlines() if line.startswith('wait '))
    log_path = folder / 'SWOS.log'
    env = {k: v for k, v in os.environ.items() if not k.startswith('SWOS_') and k not in ('SDL_VIDEODRIVER', 'SDL_AUDIODRIVER')}
    env.update(SWOS_TEST_DRIVER=str(plan), SWOS_TEST_SAVE_DIR=str(save),
               SWOS_TEST_SHOT_DIR=str(shots), SWOS_TEST_TRACE='1',
               SWOS_DIAGNOSTIC_SESSION='1', SWOS_DIAGNOSTIC_RUN_LOG=str(log_path),
               SWOS_SKIP_INTRO='1', SWOS_MENU_NAV_LOG='1', SWOS_DATA_JSON='0',
               SWOS_MENU_JSON='0', SWOS_TACTICS_JSON='0')
    rc = None
    with (folder / 'launch.log').open('wb') as stream:
        try:
            proc = subprocess.run([str(install / 'SWOS_Expanded.exe'), '--world=' + world,
                                   '--fullscreen=off'], cwd=install, env=env,
                                  stdout=stream, stderr=subprocess.STDOUT,
                                  timeout=wait_ms / 1000 + 90)
            rc = proc.returncode
        except (OSError, subprocess.TimeoutExpired) as exc:
            stream.write(('launch/timeout: ' + str(exc)).encode('utf-8', 'replace'))
    log = log_path.read_text(encoding='utf-8', errors='replace') if log_path.is_file() else ''
    got_shots = all((shots / (name + '.png')).is_file() and
                    (shots / (name + '.png')).read_bytes()[:8] == b'\x89PNG\r\n\x1a\n'
                    for name in (('title', 'before_forward', 'career') if phase == 'FORWARD' else ('title', 'career')))
    after = digest(car) if car.is_file() and car.stat().st_size else None
    report = witnesses(log, world, phase, version, revision, rc, got_shots,
                       bool(after and (before is None if phase in ('START', 'START_EMPLOYED') else before)), minimum_completed)
    report['checks']['completeInputTrace']=trace_complete(log,instructions)
    if not report['checks']['completeInputTrace']:report['status']='FAIL'
    if case:
        from gameplay_cases import case_witness
        # A match or edition advance must happen after the observed restore.
        observed = log if phase == 'START_EMPLOYED' else log[log.rfind('[universal-car] CONTINUE_RESTORED '):]
        report['checks'].update(case_witness(observed, case))
        if phase != 'START_EMPLOYED':
            report['checks']['carChanged'] = bool(before and after and before != after)
        report['status'] = 'PASS' if all(report['checks'].values()) else 'FAIL'
    if phase == 'FORWARD':
        report['checks']['carChanged'] = bool(before and after and before != after)
        if not report['checks']['carChanged']:
            report['status'] = 'FAIL'
    return dict(report, world=world, phase=phase, exitCode=rc,
                carBefore=before, carAfter=after, log=str(log_path))


def run(root, worlds, boot_ms, settle_ms, forward=False, cases=None):
    if os.name != 'nt':
        raise ValueError('Windows real SDL execution required; no headless substitution')
    revision = subprocess.check_output(['git', 'rev-parse', '--short', 'HEAD'], cwd=root, text=True).strip()
    if not re.fullmatch(r'[0-9a-f]{7,40}', revision):
        raise ValueError('missing Git revision')
    if subprocess.run(['git', 'diff', '--quiet', 'HEAD', '--', 'sorgenti/src', 'sorgenti/include',
                       'sorgenti/Makefile', 'sorgenti/scripts', 'data_json'], cwd=root).returncode:
        raise ValueError('tracked runtime/data changes: commit and build the tested revision first')
    header = (root / 'sorgenti/include/build_info.h').read_text(encoding='utf-8')
    version = re.search(r'^#define SWOS_EXPANDED_VERSION "([^"]+)"', header, re.M)[1]
    results = root / 'diagnostica/RISULTATI_DIAGNOSTICI'
    results.mkdir(parents=True, exist_ok=True)
    session = Path(tempfile.mkdtemp(prefix='GAMEPLAY_QA_', dir=results))
    # main() chdirs to the binary: private portable copy, not merely a private cwd.
    install = session / 'install'
    install.mkdir()
    report = {'scope': 'REAL_SDL_RECORDED_CASES_ONLY' if cases else 'REAL_SDL_START_CONTINUE_FORWARD_SMOKE_ONLY' if forward else 'REAL_SDL_START_CONTINUE_SMOKE_ONLY', 'revision': revision,
              'version': version, 'runs': [], 'status': 'INCOMPLETE'}
    try:
        report['exeSha256'] = copy_install(root, install)
        if cases:
            for case in cases:
                if report['runs'] and report['runs'][-1]['status'] != 'PASS':
                    report['runs'].append({'world':'2627','phase':case['phase'],'status':'NOT_TESTED'})
                else:
                    report['runs'].append(run_phase(install, session, '2627', case['phase'], version, revision, boot_ms, settle_ms, case=case))
            if all(r['status']=='PASS' for r in report['runs']):
                report['status']='PASS_RECORDED_CASES_ONLY'
            return report
        for world in worlds:
            start = run_phase(install, session, world, 'START', version, revision, boot_ms, settle_ms)
            report['runs'].append(start)
            if start['status'] == 'PASS':
                report['runs'].append(run_phase(install, session, world, 'CONTINUE', version, revision, boot_ms, settle_ms))
            else:
                report['runs'].append({'world': world, 'phase': 'CONTINUE', 'status': 'NOT_TESTED'})
            if forward and world == '2627':
                if report['runs'][-1]['status'] == 'PASS':
                    advance = run_phase(install, session, world, 'FORWARD', version, revision, boot_ms, settle_ms)
                    report['runs'].append(advance)
                    if advance['status'] == 'PASS':
                        minimum = advance['completedBefore'] + advance['cpuEventsObserved']
                        report['runs'].append(run_phase(install, session, world, 'VERIFY_FORWARD', version, revision, boot_ms, settle_ms, minimum))
                    else:
                        report['runs'].append({'world': world, 'phase': 'VERIFY_FORWARD', 'status': 'NOT_TESTED'})
                else:
                    report['runs'].extend({'world': world, 'phase': phase, 'status': 'NOT_TESTED'} for phase in ('FORWARD', 'VERIFY_FORWARD'))
        expected = 2 * len(worlds) + (2 if forward and '2627' in worlds else 0)
        if len(report['runs']) == expected and all(r['status'] == 'PASS' for r in report['runs']):
            report['status'] = 'PASS_SMOKE_ONLY'
    finally:
        (session / 'report.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
        print('QA_REPORT=' + str(session / 'report.json'))
    return report


def selftest():
    steps='wait 1000\nkey Enter\nshot career\nquit\n'
    trace='[test-driver] key Enter (40)\n[test-driver] shot career\n[test-driver] quit\n'
    assert trace_complete(trace,steps)
    assert not trace_complete(trace.replace('[test-driver] shot career\n',''),steps)
    assert not trace_complete(trace+'[test-driver] unknown instruction: X\n',steps)
    version, revision = '00.13.433', 'abcdef0'
    common = ('[build] SWOS Expanded 00.13.433 - OpenSWOS abcdef0 (date, windows x86-64)\n'
              '[world] 2627\n[test-driver] quit\n[diagnostic] CLEAN_SHUTDOWN_COMPLETED=1\n')
    start = common + '[new-career] action=8 direction=0 fame=0 unemployed=1\n[competition-coordinator] START_READY world=2627 owner=UNIVERSAL_JSON\n'
    assert witnesses(start, '2627', 'START', version, revision, 0, True, True)['status'] == 'PASS'
    assert witnesses(start.replace('unemployed=1','unemployed=0'), '2627', 'START_EMPLOYED', version, revision, 0, True, True)['status'] == 'PASS'
    assert witnesses(start, '2627', 'START_EMPLOYED', version, revision, 0, True, True)['status'] == 'FAIL'
    for missing in ('[world] 2627', '[test-driver] quit', 'CLEAN_SHUTDOWN_COMPLETED=1', 'unemployed=1', 'START_READY'):
        assert witnesses(start.replace(missing, 'missing'), '2627', 'START', version, revision, 0, True, True)['status'] == 'FAIL'
    assert witnesses(start, '2627', 'START', version, '1111111', 0, True, True)['status'] == 'FAIL'
    assert witnesses(start, '2627', 'START', version, revision, 0, False, True)['status'] == 'FAIL'
    assert witnesses(start, '2627', 'START', version, revision, 0, True, False)['status'] == 'FAIL'
    assert witnesses(start, '2627', 'START', version, revision, None, True, True)['status'] == 'FAIL'
    resume = common + '[universal-car] CONTINUE_RESTORED world=1 scheduled=1 claimed=0 completed=3 released=0 recovery=0 replay=FORBIDDEN_ON_CLAIMED\n'
    assert witnesses(resume, '2627', 'CONTINUE', version, revision, 0, True, True)['status'] == 'PASS'
    assert witnesses(resume.replace('recovery=0', 'recovery=1'), '2627', 'CONTINUE', version, revision, 0, True, True)['status'] == 'FAIL'
    assert scenario('START', 1000, 1000).count('key Down') == 8
    assert scenario('CONTINUE', 1000, 1000).count('key Enter') == 1
    assert scenario('FORWARD', 1000, 1000).count('key Enter') == 2
    event = '[universal-live] OG_MATCH event=123 role=CPU result=0 CAR_ONE_WITNESS=1\n'
    commit = '[competition-coordinator] UNIVERSAL_FORWARD source=UNEMPLOYED status=OK no-old-OG-tick=1\n'
    forward_log = resume + event + commit
    r = witnesses(forward_log, '2627', 'FORWARD', version, revision, 0, True, True)
    assert r['status'] == 'PASS' and r['completedBefore'] == 3 and r['cpuEventsObserved'] == 1
    for bad in (resume + commit, resume + event + event + commit, resume + commit + event,
                forward_log.replace('role=CPU', 'role=MANAGER'), forward_log.replace('result=0', 'result=1'),
                forward_log + '[universal-live] CPU_FAULT event=123\n', forward_log.replace('claimed=0', 'claimed=1')):
        assert witnesses(bad, '2627', 'FORWARD', version, revision, 0, True, True)['status'] == 'FAIL'
    assert witnesses(resume, '2627', 'VERIFY_FORWARD', version, revision, 0, True, True, 4)['status'] == 'FAIL'
    assert witnesses(resume.replace('completed=3', 'completed=4'), '2627', 'VERIFY_FORWARD', version, revision, 0, True, True, 4)['status'] == 'PASS'

    with tempfile.TemporaryDirectory() as td:
        root = Path(td) / 'source'; target = Path(td) / 'test'
        for name in ('SWOS_Expanded.exe', 'SDL2.dll', 'data/TEAM.008', 'data_json/worlds/2627/WORLD.ini', 'assets/test.png', 'save/AUTO2627.CAR', 'SWOS.ini'):
            p = root / name; p.parent.mkdir(parents=True, exist_ok=True); p.write_bytes(b'original')
        assert copy_install(root, target) == digest(root / 'SWOS_Expanded.exe')
        assert not (target / 'save').exists() and not (target / 'SWOS.ini').exists()
        assert (root / 'save/AUTO2627.CAR').read_bytes() == b'original'
    from gameplay_cases import selftest as cases_selftest
    cases_selftest()
    print('PASS gameplay QA runner: witness rejection, scenarios and portable isolation; Windows execution NOT TESTED')


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--self-test', action='store_true')
    p.add_argument('--world', choices=WORLDS, action='append')
    p.add_argument('--cases', type=Path, help='recorded ordinary SDL input cases (2627 only)')
    p.add_argument('--forward', action='store_true', help='also attempt real unemployed 2627 FORWARD and a fresh restore')
    p.add_argument('--boot-seconds', type=int, default=20)
    p.add_argument('--settle-seconds', type=int, default=90)
    a = p.parse_args()
    if a.self_test:
        selftest(); return
    if not (2 <= a.boot_seconds <= 300 and 2 <= a.settle_seconds <= 300):
        p.error('waits must be between 2 and 300 seconds')
    worlds = list(dict.fromkeys(a.world or WORLDS))
    if a.cases and (a.forward or (a.world and worlds!=['2627'])):
        p.error('--cases uses its own 2627 career, not --forward or other worlds')
    if a.forward and '2627' not in worlds:
        p.error('--forward requires 2627')
    try:
        from gameplay_cases import load_cases
        cases=load_cases(a.cases) if a.cases else None
        result = run(ROOT, worlds, a.boot_seconds * 1000, a.settle_seconds * 1000, a.forward, cases)
        print(result['status'])
        if result['status'] not in ('PASS_SMOKE_ONLY','PASS_RECORDED_CASES_ONLY'):
            raise SystemExit(2)
    except (OSError, ValueError, subprocess.SubprocessError) as exc:
        print('QA_NOT_TESTED: ' + str(exc)); raise SystemExit(2)


if __name__ == '__main__':
    main()
