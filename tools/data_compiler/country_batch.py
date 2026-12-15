"""Offline batch orchestration; reuses existing importer, no native writer."""
import json
import os
import re
import subprocess
import tempfile
import time
import traceback
from pathlib import Path


def countries(raw, valid):
    valid = {c for c in valid if re.fullmatch(r'[A-Z]{3}', c)}
    if raw.strip().upper() == 'T':
        return sorted(valid)
    codes = list(dict.fromkeys(re.split(r'[,\s]+', raw.strip().upper())))
    if not codes or any(c not in valid for c in codes):
        raise ValueError('Sigle non presenti nel catalogo 2627')
    return codes


def run(codes, execute, apply=False, notify=print, clock=time.monotonic):
    """K/R before C; each state is independent. A return is not a gate PASS."""
    results = {}
    batch_start = clock()
    metrics = []
    for country in codes:
        def match(**k):
            return k.get('world') == '2627' and k.get('country') == country
        started_country = clock()
        stages = []
        issues = []
        try:
            for domains in (('K',), ('R',), ('C',)):
                started = clock()
                stage = {'domain': ''.join(domains)}
                stages.append(stage)
                try:
                    outcome = execute('1' if apply else '3', (domains, match, 'paese '+country))
                    rc = outcome.get('rc') if isinstance(outcome, dict) else outcome
                    gaps = outcome.get('issues', []) if isinstance(outcome, dict) else []
                    issues.extend(gaps)
                    stage.update(rc=rc, reportedBlockers=len(gaps))
                    if rc not in (0, None):
                        raise ValueError('esito %s %s' % (''.join(domains), rc))
                except (ValueError, KeyError, TypeError, OSError):
                    stage['failed'] = True
                    raise
                finally:
                    stage['elapsedSeconds'] = round(clock()-started, 6)
                notify('TEMPO %s %s: %.3f s; lacune/blocchi=%d' %
                       (country, stage['domain'], stage['elapsedSeconds'], len(gaps)))
                for gap in gaps:
                    notify('  %s' % gap)
            results[country] = ('PARZIALE_CONTROLLARE_LOG' if apply else 'ANTEPRIMA_CON_LACUNE') if issues else (
                'ELABORATO_CONTROLLARE_LOG' if apply else 'ANTEPRIMA_CONTROLLARE_LOG')
        except (ValueError, KeyError, TypeError, OSError) as exc:
            # Unmarked stdout is retained in the BAT technical log, not the compact UI.
            print(traceback.format_exc(), flush=True)
            results[country] = 'ERRORE_O_LOTTO_PARZIALE: ' + str(exc)
        notify('%s: %s' % (country, results[country]))
        item = {'country':country,'mode':'APPLY' if apply else 'PREVIEW',
                'elapsedSeconds':round(clock()-started_country,6),
                'reportedBlockers':len(issues),'stages':stages,'status':results[country]}
        metrics.append(item)
        notify('IMPORT_COUNTRY_METRICS='+json.dumps(item,ensure_ascii=False,separators=(',',':')))
    summary = {'mode':'APPLY' if apply else 'PREVIEW','countries':len(metrics),
               'elapsedSeconds':round(clock()-batch_start,6),
               'reportedBlockers':sum(m['reportedBlockers'] for m in metrics),
               'errors':sum(m['status'].startswith('ERRORE') for m in metrics),
               'scope':'IMPORTER_ONLY_NOT_OPERATOR_OR_GAMEPLAY'}
    notify('IMPORT_BATCH_METRICS='+json.dumps(summary,ensure_ascii=False,separators=(',',':')))
    return results


def isolated_report(text):
    """Require the actual runner summary, not just a successful process exit."""
    summaries = re.findall(r'^OG_CURRENT_TESTS=(PASS|FAIL) tested=(\d+) failed=(\d+)$', text, re.M)
    exclusions = re.findall(r'^OBSOLETE_EXCLUDED=(\d+) new-unclassified=(\d+)$', text, re.M)
    if len(summaries) != 1 or len(exclusions) != 1:
        return False
    status, tested, failed = summaries[0]
    _, unknown = exclusions[0]
    rows = re.findall(r'^TEST=\S+ scope=\S+ status=(PASS_ISOLATED_ONLY|FAIL)\b', text, re.M)
    return (status == 'PASS' and int(tested) > 0 and int(failed) == 0
            and int(unknown) == 0 and len(rows) == int(tested)
            and all(row == 'PASS_ISOLATED_ONLY' for row in rows)
            and 'OG_GAMEPLAY=NOT_TESTED_BY_ISOLATED_TESTS' in text.splitlines())


def windows_qa(root, call=subprocess.call, platform=None):
    """Run the official isolated suite synchronously; never open a game/save."""
    if (os.name if platform is None else platform) != 'nt':
        return 'WINDOWS_NON_DISPONIBILE'
    root = Path(root).resolve()
    bat = root / 'diagnostica/TEST_OG_WORLD.bat'
    if not bat.is_file():
        return 'RUNNER_ASSENTE'
    try:
        base = root / 'diagnostica/RISULTATI_DIAGNOSTICI'
        base.mkdir(parents=True, exist_ok=True)
        run_dir = Path(tempfile.mkdtemp(prefix='IMPORT_QA_', dir=base))
        env = dict(os.environ, SWOS_DIAGNOSTIC_DIR=str(run_dir))
        rc = call(['cmd.exe', '/d', '/c', str(bat)], cwd=root, env=env)
        if rc != 0:
            return 'QA_FAIL_EXIT_%d | %s' % (rc, run_dir)
        report = run_dir / 'TEST_ESEGUITI/RIEPILOGO_TEST.txt'
        if not report.is_file() or not isolated_report(report.read_text(encoding='utf-8', errors='replace')):
            return 'QA_REPORT_NON_VALIDO | %s' % run_dir
        return 'PASS_ISOLATED_ONLY | GAMEPLAY_NON_TESTATO | %s' % run_dir
    except OSError as exc:
        return 'QA_NON_ESEGUITA: ' + str(exc)


def applicable_countries(results):
    """A completed partial preview may apply its verified independent units.
    Hard input/transaction errors remain excluded, not confused with gaps.
    This is permission to PLAN again, not a bypass of a writer or CE gate.
    """
    return [cc for cc,status in results.items()
            if status in ('ANTEPRIMA_CONTROLLARE_LOG','ANTEPRIMA_CON_LACUNE')]


def preview_ok(results):
    return bool(results) and all(v == 'ANTEPRIMA_CONTROLLARE_LOG' for v in results.values())


def batch_ok(results, qa):
    """Report orchestration success only with the verified isolated QA status."""
    prefix = 'PASS_ISOLATED_ONLY | GAMEPLAY_NON_TESTATO | '
    return (isinstance(qa, str) and qa.startswith(prefix) and bool(qa[len(prefix):].strip())
            and bool(results) and all(v == 'ELABORATO_CONTROLLARE_LOG' for v in results.values()))


def selftest():
    from tempfile import TemporaryDirectory
    assert countries('ecu, ita ECU', ['ECU', 'ITA', 'GLOBAL_2627']) == ['ECU', 'ITA']
    assert countries('T', ['ITA', 'GLOBAL_2627', 'ECU']) == ['ECU', 'ITA']
    try:
        countries('ECU, XYZ', ['ECU'])
    except ValueError:
        pass
    else:
        raise AssertionError('unknown country accepted')
    seen = []
    def execute(mode, choice):
        domains, match, label = choice
        cc = label.split()[-1]
        assert match(world='2627', country=cc)
        assert not match(world='9697', country=cc)
        assert not match(world='2627', country='OTHER')
        seen.append((mode, cc, domains))
        if cc == 'ECU' and domains == ('K',):
            raise ValueError('synthetic blocked input')
        return 0
    from contextlib import redirect_stdout
    from io import StringIO
    error_log = StringIO()
    with redirect_stdout(error_log):
        result = run(['ECU', 'ITA'], execute, apply=True, notify=lambda _:None)
    assert 'Traceback (most recent call last)' in error_log.getvalue()
    assert 'ValueError: synthetic blocked input' in error_log.getvalue()
    assert seen == [('1','ECU',('K',)),('1','ITA',('K',)),('1','ITA',('R',)),('1','ITA',('C',))]
    assert result['ECU'].startswith('ERRORE') and result['ITA'] == 'ELABORATO_CONTROLLARE_LOG'
    gaps = run(['ITA'], lambda mode,choice: {'rc':0,'issues':['unverified']}, apply=True, notify=lambda _:None)
    assert gaps['ITA'] == 'PARZIALE_CONTROLLARE_LOG'
    assert preview_ok(run(['ITA'], lambda mode,choice: 0, notify=lambda _:None))
    assert not preview_ok(run(['ITA'], lambda mode,choice: {'rc':0,'issues':['unverified']}, notify=lambda _:None))
    assert not preview_ok({})
    mixed = {'PAR':'ANTEPRIMA_CON_LACUNE','ECU':'ANTEPRIMA_CONTROLLARE_LOG',
             'AAA':'ERRORE_O_LOTTO_PARZIALE: invalid source',
             'BBB':'ERRORE_ACQUISIZIONE_ARCHIVI'}
    assert applicable_countries(mixed)==['PAR','ECU']
    assert applicable_countries({'AAA':mixed['AAA']})==[]
    seen_apply=[]
    def partial_apply(mode,choice):
        domains,match,label=choice
        seen_apply.append((label,domains))
        return {'rc':0,'issues':['optional field pending']} if domains==('K',) else 0
    partial=run(applicable_countries(mixed),partial_apply,apply=True,notify=lambda _:None)
    assert len(seen_apply)==6 and set(partial)=={'PAR','ECU'}
    assert all(v=='PARZIALE_CONTROLLARE_LOG' for v in partial.values())
    assert not preview_ok(mixed)
    messages = []
    ticks = iter(range(100))
    with redirect_stdout(StringIO()):
        run(['ECU','ITA'], execute, apply=True, notify=messages.append, clock=lambda:next(ticks))
    rows = [json.loads(x.split('=',1)[1]) for x in messages if x.startswith('IMPORT_COUNTRY_METRICS=')]
    total = json.loads(next(x for x in messages if x.startswith('IMPORT_BATCH_METRICS=')).split('=',1)[1])
    assert len(rows)==2 and len(rows[0]['stages'])==1 and rows[0]['stages'][0]['failed']
    assert [s['domain'] for s in rows[1]['stages']]==['K','R','C']
    assert all(s['elapsedSeconds']==1 for row in rows for s in row['stages'])
    assert total['errors']==1 and total['countries']==2 and total['scope']=='IMPORTER_ONLY_NOT_OPERATOR_OR_GAMEPLAY'
    with TemporaryDirectory() as d:
        root = Path(d)
        assert windows_qa(root, platform='posix') == 'WINDOWS_NON_DISPONIBILE'
        assert windows_qa(root, platform='nt') == 'RUNNER_ASSENTE'
        (root/'diagnostica').mkdir()
        (root/'diagnostica/TEST_OG_WORLD.bat').touch()
        assert windows_qa(root, lambda cmd,cwd,env: 0, 'nt').startswith('QA_REPORT_NON_VALIDO')
        assert windows_qa(root, lambda cmd,cwd,env: 3, 'nt').startswith('QA_FAIL_EXIT_3')
        valid = ('TEST=one scope=OG_CURRENT status=PASS_ISOLATED_ONLY log=one.log\n'
                 'OG_CURRENT_TESTS=PASS tested=1 failed=0\n'
                 'OBSOLETE_EXCLUDED=2 new-unclassified=0\n'
                 'OG_GAMEPLAY=NOT_TESTED_BY_ISOLATED_TESTS\n')
        assert isolated_report(valid)
        assert not isolated_report(valid.replace('new-unclassified=0', 'new-unclassified=1'))
        assert not isolated_report(valid.replace('tested=1', 'tested=2'))
        def fake(cmd, cwd, env):
            report = Path(env['SWOS_DIAGNOSTIC_DIR']) / 'TEST_ESEGUITI/RIEPILOGO_TEST.txt'
            report.parent.mkdir()
            report.write_text(valid, encoding='utf-8')
            return 0
        qa = windows_qa(root, fake, 'nt')
        assert batch_ok({'ITA':'ELABORATO_CONTROLLARE_LOG'},qa)
        assert not batch_ok(gaps,qa)
        assert not batch_ok({},qa)
        assert not batch_ok({'ITA':'ELABORATO_CONTROLLARE_LOG'},'PASS_ISOLATED_ONLY')
        assert not batch_ok({'ITA':'ELABORATO_CONTROLLARE_LOG'},'PASS_ISOLATED_ONLY | GAMEPLAY_NON_TESTATO | ')
    print('PASS batch scope, sequencing, error isolation, QA status (synthetic)')


if __name__ == '__main__':
    selftest()
