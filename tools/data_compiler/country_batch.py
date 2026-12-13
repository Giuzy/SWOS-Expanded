"""Offline batch orchestration; reuses existing importer, no native writer."""
import os
import re
import subprocess
import time
from pathlib import Path


def countries(raw, valid):
    valid = {c for c in valid if re.fullmatch(r'[A-Z]{3}', c)}
    if raw.strip().upper() == 'T':
        return sorted(valid)
    codes = list(dict.fromkeys(re.split(r'[,\s]+', raw.strip().upper())))
    if not codes or any(c not in valid for c in codes):
        raise ValueError('Sigle non presenti nel catalogo 2627')
    return codes


def run(codes, execute, apply=False, notify=print):
    """K/R before C; each state is independent. A return is not a gate PASS."""
    results = {}
    for country in codes:
        def match(**k):
            return k.get('world') == '2627' and k.get('country') == country
        try:
            issues = []
            for domains in (('K',), ('R',), ('C',)):
                started = time.monotonic()
                outcome = execute('1' if apply else '3', (domains, match, 'paese '+country))
                rc = outcome.get('rc') if isinstance(outcome, dict) else outcome
                if rc not in (0, None):
                    raise ValueError('esito %s %s' % (''.join(domains), rc))
                gaps = outcome.get('issues', []) if isinstance(outcome, dict) else []
                issues.extend(gaps)
                notify('TEMPO %s %s: %.3f s; lacune/blocchi=%d' %
                       (country, ''.join(domains), time.monotonic()-started, len(gaps)))
                if gaps:
                    for gap in gaps:
                        notify('  %s' % gap)
            results[country] = ('PARZIALE_CONTROLLARE_LOG' if apply else 'ANTEPRIMA_CON_LACUNE') if issues else (
                'ELABORATO_CONTROLLARE_LOG' if apply else 'ANTEPRIMA_CONTROLLARE_LOG')
        except (ValueError, KeyError, TypeError, OSError) as exc:
            results[country] = 'ERRORE_O_LOTTO_PARZIALE: ' + str(exc)
        notify('%s: %s' % (country, results[country]))
    return results


def windows_qa(root, call=subprocess.call, platform=None):
    """Run the official isolated suite synchronously; never open a game/save."""
    if (os.name if platform is None else platform) != 'nt':
        return 'WINDOWS_NON_DISPONIBILE'
    root = Path(root).resolve()
    bat = root / 'diagnostica/TEST_OG_WORLD.bat'
    if not bat.is_file():
        return 'RUNNER_ASSENTE'
    try:
        rc = call(['cmd.exe', '/d', '/c', str(bat)], cwd=root)
    except OSError as exc:
        return 'QA_NON_ESEGUITA: ' + str(exc)
    return 'PASS_ISOLATED_ONLY' if rc == 0 else 'QA_FAIL_EXIT_%d' % rc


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
    result = run(['ECU', 'ITA'], execute, apply=True, notify=lambda _:None)
    assert seen == [('1','ECU',('K',)),('1','ITA',('K',)),('1','ITA',('R',)),('1','ITA',('C',))]
    assert result['ECU'].startswith('ERRORE') and result['ITA'] == 'ELABORATO_CONTROLLARE_LOG'
    gaps = run(['ITA'], lambda mode,choice: {'rc':0,'issues':['unverified']}, apply=True, notify=lambda _:None)
    assert gaps['ITA'] == 'PARZIALE_CONTROLLARE_LOG'
    with TemporaryDirectory() as d:
        root = Path(d)
        assert windows_qa(root, platform='posix') == 'WINDOWS_NON_DISPONIBILE'
        assert windows_qa(root, platform='nt') == 'RUNNER_ASSENTE'
        (root/'diagnostica').mkdir()
        (root/'diagnostica/TEST_OG_WORLD.bat').touch()
        assert windows_qa(root, lambda cmd,cwd: 0, 'nt') == 'PASS_ISOLATED_ONLY'
        assert windows_qa(root, lambda cmd,cwd: 3, 'nt') == 'QA_FAIL_EXIT_3'
    print('PASS batch scope, sequencing, error isolation, QA status (synthetic)')


if __name__ == '__main__':
    selftest()
