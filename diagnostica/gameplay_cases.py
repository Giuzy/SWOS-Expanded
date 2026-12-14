"""Strict recorded SDL scenario contracts for the existing gameplay QA runner.

Scenarios describe ordinary input, never direct match/result injection.
Actual menu paths must be recorded and checked on the Windows executable.
"""
import json
from datetime import date
from pathlib import Path
import re

PHASES = ('START_EMPLOYED', 'PLAY', 'COACH', 'VIEW_RESULT', 'KNOCKOUT', 'ROLLOVER')


def load_cases(path):
    obj = json.loads(Path(path).read_text(encoding='utf-8-sig'))
    if not isinstance(obj, dict) or set(obj) != {'schema', 'cases'} or obj['schema'] != 'SWOS_GAMEPLAY_CASES_1':
        raise ValueError('invalid gameplay case suite schema')
    cases = obj['cases']
    if not isinstance(cases, list) or not cases or len(cases) > len(PHASES):
        raise ValueError('invalid gameplay case count')
    seen = set()
    for i, case in enumerate(cases):
        if not isinstance(case, dict) or case.get('phase') not in PHASES or case['phase'] in seen:
            raise ValueError('unknown or duplicate gameplay phase')
        phase = case['phase']; seen.add(phase)
        if (phase == 'START_EMPLOYED') != (i == 0):
            raise ValueError('first case must start a fresh employed career')
        edition = phase in ('KNOCKOUT', 'ROLLOVER')
        if set(case) != ({'phase', 'steps', 'competitionId', 'editionYear'} if edition else {'phase', 'steps'}):
            raise ValueError('invalid gameplay case fields')
        if edition and (type(case['competitionId']) is not int or not 1 <= case['competitionId'] <= 0xffffffff or
                        type(case['editionYear']) is not int or not 2026 <= case['editionYear'] <= 2200):
            raise ValueError('explicit CE competition and edition required')
        steps = case['steps']
        if not isinstance(steps, list) or not 4 <= len(steps) <= 512 or steps[-1] != 'quit':
            raise ValueError('invalid SDL scenario length or terminal action')
        if steps.count('shot title') != 1 or steps.count('shot career') != 1 or steps.count('quit') != 1:
            raise ValueError('scenario needs title/career screenshots and one final quit')
        wait = 0
        previous_wait = False
        for line in steps:
            if not isinstance(line, str) or not re.fullmatch(r'(?:wait [0-9]{1,6}|key [A-Za-z0-9 ]{1,32}|shot [A-Za-z0-9_-]{1,32}|quit)', line):
                raise ValueError('unsupported SDL scenario instruction')
            if line.startswith('wait '):
                if previous_wait:raise ValueError('consecutive waits would discard the first delay')
                wait += int(line[5:])
            previous_wait=line.startswith('wait ')
        shots=[line for line in steps if line.startswith('shot ')]
        if len(set(shots))!=len(shots):raise ValueError('duplicate screenshot name')
        if wait > 3600000:
            raise ValueError('scenario wait budget exceeds one hour')
    return cases


def case_witness(log, case):
    phase = case['phase']
    if phase == 'START_EMPLOYED':
        return {'managerBound': '[competition-coordinator] BIND owner=JSON_FIXTURE_REGISTRY manager-only=1 no-reset=1' in log,
                'noStartFailure': '[competition-coordinator] START_BLOCKED' not in log and '[career-load] REJECTED' not in log}
    if phase in ('PLAY', 'COACH', 'VIEW_RESULT'):
        actions = list(re.finditer(r'^\[universal-live\] MANAGER_ACTION mode=(PLAY_50HZ|VIEW_RESULT_QUICK) event=(\d+) result=0 CAR_ONE_FIXTURE=1$', log, re.M))
        if len(actions) != 1:
            return {'oneManagerCompletion': False}
        action = actions[0]; event = action[2]
        claim = list(re.finditer(r'^\[universal-car\] CLAIMED_PERSISTED event='+event+r' replay=FORBIDDEN$', log, re.M))
        complete = list(re.finditer(r'^\[universal-car\] COMPLETED_PERSISTED event='+event+r' score=(\d+:\d+) state=COMPLETED one-atomic-CAR=1$', log, re.M))
        mode = 'VIEW_RESULT_QUICK' if phase == 'VIEW_RESULT' else 'PLAY_50HZ'
        if phase == 'VIEW_RESULT':
            og = list(re.finditer(r'^\[universal-native\] OG_QUICK_RESULT event='+event+r' score=(\d+:\d+) elapsed_ms=\d+ original=CalculateViewResult game-loop=NO CAR_ONE_WITNESS=1$', log, re.M))
            exact = len(og) == len(complete) == 1 and og[0][1] == complete[0][1]
        else:
            controls = '2' if phase == 'PLAY' else '3'
            begin = list(re.finditer(r'^\[universal-native\] OG_50HZ_BEGIN event='+event+r' manager_controls='+controls+r'$', log, re.M))
            og = list(re.finditer(r'^\[universal-perf\] OG_NATIVE_TIMING event='+event+r' cpu=0 og_elapsed_ms=\d+ natural_end=1 valid=1$', log, re.M))
            exact = len(begin) == len(og) == len(claim) == 1 and claim[0].end() < begin[0].start() < og[0].start()
        ordered = len(claim) == len(og) == len(complete) == 1 and claim[0].end() < og[0].start() < complete[0].start() < action.start()
        return {'oneManagerCompletion': True, 'mode': action[1] == mode, 'originalOgWitness': bool(exact),
                'orderedDurableTransaction': ordered, 'notForced': not re.search(r'DEBUG_RESULT_FORCED|HISTORICAL_RESULT event='+event+r'\b|MANAGER_MATCH_FAULT', log)}
    comp, year = str(case['competitionId']), str(case['editionYear'])
    if phase == 'KNOCKOUT':
        generated = list(re.finditer(r'^\[ce-engine\] PHASE_GENERATED world=1 competition='+comp+r' edition=(\d+) year='+year+r' phase=([1-9]\d*) kind=KNOCKOUT fixtures=[1-9]\d* entrants=[1-9]\d* dates=\S+$', log, re.M))
        advanced = list(re.finditer(r'^\[ce-engine\] PHASE_ADVANCED world=1 competition='+comp+r' edition=(\d{4}-\d{2}-\d{2}) year='+year+r' state=ACTIVE phase=([1-9]\d*) block=NONE why=-$', log, re.M))
        return {'nextKnockoutPhase': any(g[2]==a[2] and int(g[1])==(date.fromisoformat(a[1])-date(1900,1,1)).days and g.end()<a.start() for g in generated for a in advanced)}
    old = list(re.finditer(r'^\[ce-engine\] EDITION_COMPLETED world=1 competition='+comp+r' edition=\d{4}-\d{2}-\d{2} year='+year+r' state=COMPLETED phase=\d+ block=NONE why=-$', log, re.M))
    new = list(re.finditer(r'^\[ce-engine\] EDITION_SCHEDULED world=1 competition='+comp+r' edition=\d{4}-\d{2}-\d{2} year='+str(int(year)+1)+r' state=SCHEDULED phase=\d+ block=NONE why=-$', log, re.M))
    archive = list(re.finditer(r'^\[ce-engine\] EDITION_ARCHIVED world=1 competition='+comp+r' edition=\d{4}-\d{2}-\d{2} year='+year+r' state=ARCHIVED phase=\d+ block=NONE why=-$', log, re.M))
    return {'oldEditionCompleted': bool(old), 'successorScheduled': any(a.end()<b.start() for a in old for b in new),
            'oldEditionArchived': any(a.end()<b.start() for a in old for b in archive)}


def selftest():
    e='123'
    claim=f'[universal-car] CLAIMED_PERSISTED event={e} replay=FORBIDDEN\n'
    complete=f'[universal-car] COMPLETED_PERSISTED event={e} score=1:0 state=COMPLETED one-atomic-CAR=1\n'
    action=f'[universal-live] MANAGER_ACTION mode=PLAY_50HZ event={e} result=0 CAR_ONE_FIXTURE=1\n'
    begin=f'[universal-native] OG_50HZ_BEGIN event={e} manager_controls=2\n'
    timing=f'[universal-perf] OG_NATIVE_TIMING event={e} cpu=0 og_elapsed_ms=100 natural_end=1 valid=1\n'
    play=claim+begin+timing+complete+action
    assert all(case_witness(play,{'phase':'PLAY'}).values())
    assert not all(case_witness(play,{'phase':'COACH'}).values())
    assert all(case_witness(play.replace('manager_controls=2','manager_controls=3'),{'phase':'COACH'}).values())
    assert not all(case_witness(play.replace('natural_end=1','natural_end=0'),{'phase':'PLAY'}).values())
    assert not all(case_witness(play+action,{'phase':'PLAY'}).values())
    assert not all(case_witness(play.replace('event=123 score=1:0','event=124 score=1:0'),{'phase':'PLAY'}).values())
    quick=claim+f'[universal-native] OG_QUICK_RESULT event={e} score=1:0 elapsed_ms=1 original=CalculateViewResult game-loop=NO CAR_ONE_WITNESS=1\n'+complete+action.replace('PLAY_50HZ','VIEW_RESULT_QUICK')
    assert all(case_witness(quick,{'phase':'VIEW_RESULT'}).values())
    assert not all(case_witness(quick.replace('score=1:0 elapsed','score=0:1 elapsed'),{'phase':'VIEW_RESULT'}).values())
    ko={'phase':'KNOCKOUT','competitionId':7,'editionYear':2026}
    log='[ce-engine] PHASE_GENERATED world=1 competition=7 edition=46202 year=2026 phase=1 kind=KNOCKOUT fixtures=2 entrants=4 dates=GAME_TEMPLATE\n[ce-engine] PHASE_ADVANCED world=1 competition=7 edition=2026-07-01 year=2026 state=ACTIVE phase=1 block=NONE why=-\n'
    assert all(case_witness(log,ko).values()) and not all(case_witness(log,dict(ko,competitionId=8)).values())
    rollover={'phase':'ROLLOVER','competitionId':7,'editionYear':2026}
    log='[ce-engine] EDITION_COMPLETED world=1 competition=7 edition=2026-07-01 year=2026 state=COMPLETED phase=0 block=NONE why=-\n[ce-engine] EDITION_ARCHIVED world=1 competition=7 edition=2026-07-01 year=2026 state=ARCHIVED phase=0 block=NONE why=-\n[ce-engine] EDITION_SCHEDULED world=1 competition=7 edition=2027-07-01 year=2027 state=SCHEDULED phase=0 block=NONE why=-\n'
    assert all(case_witness(log,rollover).values()) and not all(case_witness(log.replace('year=2027','year=2028'),rollover).values())
    from tempfile import TemporaryDirectory
    with TemporaryDirectory() as td:
        path=Path(td)/'cases.json'; c={'phase':'START_EMPLOYED','steps':['shot title','key Enter','shot career','quit']}
        path.write_text(json.dumps({'schema':'SWOS_GAMEPLAY_CASES_1','cases':[c]}))
        assert load_cases(path)==[c]
        for bad in (dict(c,steps=['shot ../x','key Enter','shot career','quit']),dict(c,phase='PLAY')):
            path.write_text(json.dumps({'schema':'SWOS_GAMEPLAY_CASES_1','cases':[bad]}))
            try:load_cases(path)
            except ValueError:pass
            else:raise AssertionError('unsafe scenario accepted')
    print('PASS gameplay case contracts: actual-mode/transaction witness, phase/edition and input negatives; Windows NOT TESTED')


if __name__ == '__main__':
    selftest()
