"""Automated in-game check of one country: AVVIA_IMPORTATORE.bat, choice 3.

The built game runs hidden on a temporary copy: new career in the country (first division, first club), a week
forward, save on exit, a second start that must continue the same career, first table, squad, transfers, club
business, world map and, in a second copy, the first match through VIEW RESULT. Job offers: one is asked for
with the game's F12+O, then the offers screen is opened. Screens
and the verdict are written under diagnostica/RISULTATI_DIAGNOSTICI/game_check_<CC>/. The player's saves are
never touched."""
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
START = '1200:Return ' + ' '.join('%d:Down' % t for t in range(3000, 3900, 100)) + ' 4200:Return'
# map (region), map (country), division, club, squad accept, welcome
CAREER = START + ' 6000:Return 9000:Return 11500:Return 13500:Return 15500:Return 18000:Return'
# a week forward, then EXIT (two rows below FORWARD TIME) and its confirmation: the menu-exit save
PLAY = CAREER + ' 21000:Return 31000:Down 31500:Down 32000:Return 34000:Return'
# continue the career, then open the competitions screen
AGAIN = '1200:Return 6000:Right 7000:Down 8000:Return 12000:Return'      # competitions, then the first table
# continue, then the squad screen
SQUAD = '1200:Return 6000:Down 7000:Return'


# new career, forward to the first match day, PLAY MATCH, then VIEW RESULT from the competition table
MATCH = CAREER + ' 21000:Return 25000:Return 29000:Return 33000:Return 38000:Return 44000:Right 45500:Return' \
                 ' 50000:Return 54000:Return'
# continue, then one menu of the career screen each
MENUS = (('trasferimenti', '1200:Return 6000:Left 7000:Return'),
         ('conti del club', '1200:Return 6000:Left 7000:Down 8000:Down 9000:Return'),
         ('mondo', '1200:Return 6000:Right 7000:Down 8000:Down 9000:Return'))


# new career, the game's own F12+O "offer in a week", two weeks forward, then the job offers screen
OFFERS = CAREER + ' 20000:F12 20600:O 21200:F12 23000:Return 27000:Return 34000:Left 35000:Down 36000:Return'


# sacking and a new job: the game's own F12+3 "sack after the next match", the first match, weeks as unemployed
# until a club calls, then its offer screen (cursor moves: Down Right Up Up = VIEW CLUB OFFER) and ACCEPT
SACK = CAREER + ' 19200:F12 19800:3 20400:F12 21000:Return 25000:Return 29000:Return 33000:Return 38000:Return' \
                ' 44000:Right 45500:Return 50000:Return 56000:Return ' \
                + ' '.join('%d:Return' % t for t in range(62000, 87000, 4000)) \
                + ' 90000:Down 91000:Right 92000:Up 93000:Up 95000:Return 102000:Up 103000:Left 104000:Down' \
                  ' 105000:Return 112000:Return'


def number_of(code):
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import adopt
    return adopt.definition_number(code, ROOT)


def country_definition_count(n):
    """How many CE competition definitions belong to the country number (both JSON definition files)."""
    ids = set()

    def walk(o):
        if isinstance(o, dict):
            if o.get('country') == n and isinstance(o.get('id'), int) and isinstance(o.get('phases'), list):
                ids.add(o['id'])
            for v in o.values():
                walk(v)
        elif isinstance(o, list):
            for v in o:
                walk(v)
    for name in ('league_calendar.json', 'ce_competitions.json'):
        f = ROOT / 'data_json/worlds/2627/competitions' / name
        if f.is_file():
            try:
                walk(json.loads(f.read_text(encoding='utf-8')))
            except (OSError, ValueError):
                pass
    return len(ids)


def country_name(code):
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import adopt
    number = adopt.definition_number(code, ROOT)
    rows = json.loads((ROOT / 'data_json/competitions/countries.json').read_text(encoding='utf-8-sig'))
    rows = rows.get('countries', rows) if isinstance(rows, dict) else rows
    return next((r['name'] for r in rows if r.get('number') == number), None)


_JOB = None


def die_with_me():
    """Windows: the games started from here end when this program ends, even if its window is closed by force
    (a job object that kills its processes when the last handle to it goes away)."""
    global _JOB
    if os.name != 'nt':
        return False
    import ctypes
    from ctypes import wintypes

    class Basic(ctypes.Structure):
        _fields_ = [('PerProcessUserTimeLimit', ctypes.c_int64), ('PerJobUserTimeLimit', ctypes.c_int64),
                    ('LimitFlags', wintypes.DWORD), ('MinimumWorkingSetSize', ctypes.c_size_t),
                    ('MaximumWorkingSetSize', ctypes.c_size_t), ('ActiveProcessLimit', wintypes.DWORD),
                    ('Affinity', ctypes.c_size_t), ('PriorityClass', wintypes.DWORD), ('SchedulingClass', wintypes.DWORD)]

    class Io(ctypes.Structure):
        _fields_ = [(n, ctypes.c_uint64) for n in ('r', 'w', 'o', 'rb', 'wb', 'ob')]

    class Extended(ctypes.Structure):
        _fields_ = [('Basic', Basic), ('Io', Io), ('ProcessMemoryLimit', ctypes.c_size_t),
                    ('JobMemoryLimit', ctypes.c_size_t), ('PeakProcessMemoryUsed', ctypes.c_size_t),
                    ('PeakJobMemoryUsed', ctypes.c_size_t)]
    k = ctypes.windll.kernel32
    k.CreateJobObjectW.restype = ctypes.c_void_p
    k.GetCurrentProcess.restype = ctypes.c_void_p
    k.SetInformationJobObject.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD]
    k.AssignProcessToJobObject.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
    job = k.CreateJobObjectW(None, None)
    info = Extended()
    info.Basic.LimitFlags = 0x2000                       # JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
    if not job or not k.SetInformationJobObject(job, 9, ctypes.byref(info), ctypes.sizeof(info)):
        return False
    if not k.AssignProcessToJobObject(job, k.GetCurrentProcess()):
        return False
    _JOB = job                                           # kept open for the life of this program
    return True


def game_tree(target):
    official = ROOT / 'SWOS_Expanded.exe'                 # the file AVVIA_SWOS.bat launches
    built = ROOT / 'sorgenti/bin/SWOS.exe'                # written by BUILD_SWOS.sh and copied to the root
    if official.is_file() and (not built.is_file() or official.stat().st_mtime >= built.stat().st_mtime):
        exe = official
    else:
        exe = built
        if official.is_file():
            print('ATTENZIONE: SWOS_Expanded.exe in root e piu vecchio della compilazione; '
                  'avviare AVVIA_SWOS.bat per aggiornarlo. La prova usa sorgenti/bin/SWOS.exe.', file=sys.stderr)
    if not exe.is_file():
        raise SystemExit('Manca il gioco compilato: avviare prima AVVIA_SWOS.bat una volta.')
    shutil.copy2(exe, target / 'SWOS_Expanded.exe')
    for name in ('data', 'data_json', 'assets'):
        if (ROOT / name).is_dir():
            shutil.copytree(ROOT / name, target / name)
    for dll in list(ROOT.glob('*.dll')) + list((ROOT / 'sorgenti/bin').glob('*.dll')):
        shutil.copy2(dll, target / dll.name)


def run(folder, country, keys, seconds, capture_from, every, until=None, grace=3):
    """Run the game with a key script. `seconds` is the limit; `until` is what the game's own log must say before the
    run is closed `grace` seconds later: a text, or a list of (text, times) that must ALL be there. The run no longer
    waits for its full time once its proofs are in the log."""
    import time
    env = dict(os.environ, SDL_VIDEODRIVER='dummy', SDL_RENDER_DRIVER='software', SDL_AUDIODRIVER='dummy',
               SWOS_HARNESS_TURBO='1', SWOS_HARNESS_SEED='1', SWOS_HARNESS_COUNTRY=country, SWOS_HARNESS_OFFER_AUDIT='1',
               SWOS_KEY_SCRIPT=keys,
               SWOS_PRESENT_CAPTURE=str(every), SWOS_PRESENT_CAPTURE_FROM=str(capture_from))
    log = folder / 'diagnostica/log/SWOS.log'
    proc = subprocess.Popen([str(folder / 'SWOS_Expanded.exe'), '--fullscreen=off'], cwd=folder, env=env,
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    needles = [(x.encode('utf-8'), 1) if isinstance(x, str) else (x[0].encode('utf-8'), x[1])
               for x in ([until] if isinstance(until, str) else (until or []))]
    start, found_at, offset, seen, code = time.time(), None, 0, b'', 'chiuso'
    while proc.poll() is None:
        now = time.time()
        if now - start > seconds:
            code = 'fermato a tempo'
            break
        if needles and found_at is None and log.is_file():
            try:
                with open(log, 'rb') as stream:
                    stream.seek(offset)
                    chunk = stream.read()
                offset += len(chunk)
                seen += chunk
                if all(seen.count(n) >= times for n, times in needles):
                    found_at = now
            except OSError:
                pass
        if found_at is not None and now - found_at >= grace:
            code = 'chiuso a prova trovata'
            break
        time.sleep(0.5)
    if proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(15)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(15)
    return code, log.read_text(encoding='utf-8', errors='replace') if log.is_file() else ''


FORWARD_STEPS = 4              # the weeks forward that the MATCH and SACK scripts below are written for (Paraguay)


def forwards_needed(log):
    """How many FORWARD TIME the manager needs before his first match is due, read from the game's own log
    ("FORWARD_OK target=2026-07-05 next-manager=2026-07-17": first stop, then one week at a time, the last one shorter).
    The first match falls on a different date in every country, so the keys cannot assume it. -> int or None"""
    import datetime
    import re
    m = re.search(r'FORWARD_OK target=(\d{4}-\d\d-\d\d) next-manager=(\d{4}-\d\d-\d\d)', log)
    if not m:
        return None
    first, due = (datetime.date.fromisoformat(x) for x in m.groups())
    return 1 + max(0, -(-(due - first).days // 7))


def fit_forwards(script, steps):
    """The same key script for a country whose first match is due after `steps` FORWARD TIME instead of
    FORWARD_STEPS: the forward presses (21000, 25000, ...) are as many as needed and everything after them moves by the
    difference."""
    items = [(int(t), key) for t, key in (x.split(':') for x in script.split())]
    base, gap = 21000, 4000
    head = [i for i in items if i[0] < base]
    tail = [i for i in items if i[0] >= base + FORWARD_STEPS * gap]
    shift = (steps - FORWARD_STEPS) * gap
    forwards = [(base + gap * n, 'Return') for n in range(steps)]
    return ' '.join('%d:%s' % i for i in head + forwards + [(t + shift, key) for t, key in tail])


WEEKLY_AT = 24000              # the weekly FORWARD presses of an unemployed manager start this long after the match menu opens


def sack_script(steps, weeks, nav=True):
    """The sacking scenario written out for a country whose first match is due after `steps` FORWARD TIME and whose
    first offer arrives after `weeks` weeks of unemployment (both differ from country to country). With steps=4 and
    weeks=7 it is the script written for Paraguay."""
    board = 21000 + 4000 * steps + 1000
    keys = [CAREER + ' 19200:F12 19800:3 20400:F12']
    keys += ['%d:Return' % (21000 + 4000 * i) for i in range(steps)]
    keys += ['%d:Return %d:Right %d:Return %d:Return %d:Return' % (board, board + 6000, board + 7500, board + 12000,
                                                                    board + 18000)]
    first = board + WEEKLY_AT
    keys += ['%d:Return' % (first + 4000 * j) for j in range(weeks)]
    last = first + 4000 * (weeks - 1)
    if nav:
        keys += ['%d:Down %d:Right %d:Up %d:Up %d:Return %d:Up %d:Left %d:Down %d:Return %d:Return' % tuple(
            last + d for d in (4000, 5000, 6000, 7000, 9000, 16000, 17000, 18000, 19000, 26000))]
    return ' '.join(keys)


def weeks_until_offer(log, steps, probe_weeks=12):
    """How many weekly Return keys the sack script must press so its navigation starts right after the week that
    produced the offer. The first weekly key is consumed by the dismissal/rehire menu; each following weekly key
    performs one FORWARD, logged as FORWARD_TOTAL target=...; the offer is selected during the last FORWARD before
    the "eligible offer" line. Counting those FORWARDs after REHIRE_RESUME is robust to log line interleaving.
    None if no offer came."""
    import re
    seen_rehire = False
    targets = []
    for line in log.splitlines():
        if 'REHIRE_RESUME' in line:
            seen_rehire = True
            targets = []
        elif seen_rehire and 'FORWARD_TOTAL target=' in line:
            m = re.search(r'FORWARD_TOTAL target=(\S+)', line)
            if m:
                targets.append(m.group(1))
        elif 'eligible offer' in line:
            if not targets:
                return None
            return len(targets) + 1
    return None

MAX_KEYS = 126                 # the game reads at most 128 keys per run (kKeyScriptMax); a build with a larger list can take more


def with_shots(script, gap=900):
    """One screenshot (key F9) a little after each Return that opens a screen, so every menu the run passes has its own
    picture: swos_debugNNN.png in the game folder. Added only while the whole script stays under MAX_KEYS."""
    items = [(int(t), key) for t, key in (x.split(':') for x in script.split())]
    free = MAX_KEYS - len(items)
    out = list(items)
    for i, (t, key) in enumerate(items):
        if key != 'Return' or free <= 0:
            continue
        nxt = items[i + 1][0] if i + 1 < len(items) else t + gap + 300
        when = min(t + gap, nxt - 150)
        if when > t + 200:
            out.append((when, 'F9'))
            free -= 1
    out.sort(key=lambda x: x[0])
    return ' '.join('%d:%s' % i for i in out)


KEEP_SHOTS = 10                # screenshots kept for each scenario: first, last and evenly spaced ones; a run replaces the last one


def trim_shots(out, keep=KEEP_SHOTS):
    """Few screenshots per scenario instead of hundreds: the first two, the last two and evenly spaced ones."""
    groups = {}
    for f in out.glob('*_*.png'):
        head = f.name.split('_', 1)[0]
        if head.isdigit():
            groups.setdefault(head, []).append(f)
    removed = 0
    for files in groups.values():
        files.sort()
        if len(files) <= keep:
            continue
        step = (len(files) - 1) / float(keep - 1)
        wanted = {round(i * step) for i in range(keep)} | {0, 1, len(files) - 2, len(files) - 1}
        for i, f in enumerate(files):
            if i not in wanted:
                f.unlink(missing_ok=True)
                removed += 1
    return removed


def screens(log, when='first-contract'):
    """the game's own list of competition screens: {field: text} per competition"""
    rows = []
    for line in log.splitlines():
        if line.startswith('[viewer-audit] when=' + when):
            head, _, name = line.partition(' name=')
            rows.append(dict(item.split('=', 1) for item in head.split()[1:]) | {'name': name})
    return rows


def screen_report(first, sacked):
    later = {r['def']: r for r in screens(sacked, 'new-contract')}
    for r in screens(first):
        l = later.get(r['def'], r)
        print('    %-28.28s giocate %4s  nuove %4s  con marcatori %4s  play-off %s (ko %s, playout %s)  pool %s/%s  '
              'stats %s  fasi %s  gare %s  future %s'
              % (r['name'], r['played'], l['new'], l['scorers'], 'si' if r['playoff'] == '1' else 'no',
                 r.get('ko', '?'), r.get('playout', '?'), r['pool'], r.get('pool_ok', '?'),
                 r.get('stats', '?'), r.get('phases', '?'), r.get('fixtures', '?'), r.get('unplayed', '?')))


def check(code):
    country = country_name(code)
    if not country:
        print('STATO SCONOSCIUTO: ' + code)
        return 2
    os.environ['SWOS_HARNESS_VIEWER_AUDIT'] = str(number_of(code))   # the game lists its competition screens
    out = ROOT / 'diagnostica/RISULTATI_DIAGNOSTICI' / ('game_check_' + code)
    for old in out.glob('*.*'):
        old.unlink(missing_ok=True)
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='swos_game_check_', ignore_cleanup_errors=True) as temp:
        folder = Path(temp)
        print('Preparo una copia del gioco...', flush=True)
        game_tree(folder)
        import threading
        n = number_of(code)
        os.environ['SWOS_HARNESS_OFFER_COUNTRY'] = str(n)   # piloted unemployment offer from the State being checked
        res = {}

        def tree(name):
            d = folder / name
            d.mkdir()
            game_tree(d)
            return d

        def grab(d, prefix):
            for i, shot in enumerate(sorted(d.glob('swos_present*.*'))):
                shutil.copy2(shot, out / ('%s_%02d%s' % (prefix, i, shot.suffix)))
                shot.unlink()
            for i, shot in enumerate(sorted(d.glob('swos_debug*.png'))):     # one per menu passed (key F9)
                shutil.copy2(shot, out / ('%sm_%02d%s' % (prefix, i, shot.suffix)))
                shot.unlink()

        def career():
            # new career, save, close, open again and continue; then the squad and the three menus, each on its own copy
            # of the saved career, side by side
            print('Nuova carriera in %s...' % country, flush=True)
            _, first = run(folder, country, with_shots(PLAY), 110, 17000, 3000, grace=8,
                           until=['boot-diag', '[region-map] READY', 'at first-contract', ('[autosave] saved', 2),
                                  '[viewer-audit] when=first-contract', '[offers-audit] country=%d ' % n])
            grab(folder, '1')
            (out / 'avvio.log').write_text(first, encoding='utf-8', errors='replace')
            print('Riapro il gioco e continuo la carriera...', flush=True)
            _, second = run(folder, country, with_shots(AGAIN), 60, 4000, 2500, until='[autosave] restored career', grace=3)
            grab(folder, '2')
            (out / 'continua.log').write_text(second, encoding='utf-8', errors='replace')
            jobs = [('rosa', with_shots(SQUAD), 40, 5000, 2500, '3')] + [
                (label, with_shots(keys), 30, 8000, 3000, str(4 + i)) for i, (label, keys) in enumerate(MENUS)]
            texts = {}

            def one(job, d):
                label, keys, seconds, start, every, prefix = job
                try:
                    shutil.copytree(folder / 'save', d / 'save')
                    texts[label] = run(d, country, keys, seconds, start, every)[1]
                    grab(d, prefix)
                except Exception as exc:        # keep the other parallel screens and report the fault
                    print('    errore schermata %s: %r' % (label, exc), flush=True)
                    texts.setdefault(label, '')
            print('Apro la rosa e i menu...', flush=True)
            prepared = [(job, tree('seq_' + job[-1])) for job in jobs]   # copies one at a time (no Windows FS races)
            threads = [threading.Thread(target=one, args=(j, d)) for j, d in prepared]
            [t.start() for t in threads]
            [t.join() for t in threads]
            (out / 'rosa.log').write_text(texts.get('rosa', ''), encoding='utf-8', errors='replace')
            res.update(first=first, second=second, third=texts.get('rosa', ''),
                       others=[(label, texts.get(label, '')) for label, _ in MENUS])

        def offers():
            # F12+O arms an offer for a week from now; it is served at the first career menu on or after that day. The
            # first match of a country can fall inside that week (FORWARD stops before it), so the run goes through the
            # first match as the match test does, and the offer is read from the game's own log (user 18/12/2026:
            # Uruguay's first match is due before the week is over, the old script only pressed FORWARD twice)
            print('Aspetto un\'offerta di lavoro...', flush=True)
            probe = tree('sonda_offerte')
            probe_log = run(probe, country, CAREER + ' 21000:Return', 75, 99999999, 99999999, until='FORWARD_OK', grace=1)[1]
            steps = forwards_needed(probe_log) or FORWARD_STEPS
            import datetime
            import re as _re
            m_start = _re.search(r'now=(\d{4}-\d\d-\d\d)', probe_log)
            m_due = _re.search(r'FORWARD_OK target=\S+ next-manager=(\d{4}-\d\d-\d\d)', probe_log)
            gap_days = None
            if m_start and m_due:
                gap_days = (datetime.date.fromisoformat(m_due.group(1)) -
                            datetime.date.fromisoformat(m_start.group(1))).days
            if gap_days is not None and gap_days > 7:
                # no manager match inside the offer week: arm at the career start and step one week to the due day
                script = CAREER + ' 20000:F12 20600:O 21200:F12 23000:Return 27000:Return 31000:Return'
            else:
                script = fit_forwards(MATCH, steps)             # the first match, as the match test plays it
                last = max(int(x.split(':')[0]) for x in script.split())
                # then arm the offer (a week from the day after the match) and go forward two weeks: the first career menu on or
                # after the due day serves it
                script += ' %d:F12 %d:O %d:F12 %d:Return %d:Return %d:Return' % (
                    last + 4000, last + 4600, last + 5200, last + 9000, last + 13000, last + 17000)
            # the native generator offers only clubs inside the reputation window of the manager's own league position, which
            # follows the first match: a manager who lost it can be told OFFER_UNAVAILABLE (genuine OG behaviour, not a
            # fault). Up to three runs, the offer must come in one of them.
            for attempt in range(3):
                d = tree('offerte')
                offered = run(d, country, with_shots(script), 170 + max(0, steps - FORWARD_STEPS) * 6, 33000, 2000,
                              until='OFFER_READY', grace=2)[1]
                if 'OFFER_READY' in offered or 'OFFER_UNAVAILABLE' not in offered:
                    break
                print('    nessuna offerta nella finestra di reputazione (partita persa?), riprovo', flush=True)
            grab(d, '8')
            (out / 'offerte.log').write_text(offered, encoding='utf-8', errors='replace')
            res['offered'] = offered

        def title_screen():
            # the real title is the modern overlay drawn by the renderer: only the PRESENTED frames show it, and only from
            # the first frames (the other runs start capturing when the career is already open). A short run that
            # does not touch a key: swos_present pictures from the start, kept as 0_NN.png (user 18/12/2026)
            print('Schermata del titolo...', flush=True)
            d = tree('titolo')
            if (ROOT / 'SWOS.ini').is_file():       # the modern title is drawn only with the game's own video settings
                shutil.copy2(ROOT / 'SWOS.ini', d / 'SWOS.ini')
            run(d, country, '', 12, 1, 250)
            grab(d, '0')

        def first_match_and_sack():
            # the first match falls on a different date in every country: a short run reads it from the game's own log
            print('Cerco la data della prima partita...', flush=True)
            probe = tree('sonda')
            probe_log = run(probe, country, CAREER + ' 21000:Return', 75, 99999999, 99999999, until='FORWARD_OK', grace=1)[1]
            steps = forwards_needed(probe_log)
            if steps is None:
                print('    data non letta: uso %d settimane avanti come per il Paraguay' % FORWARD_STEPS)
                steps = FORWARD_STEPS
            else:
                print('    la prima partita del manager e dopo %d FORWARD TIME' % steps)
            extra = max(0, steps - FORWARD_STEPS) * 6

            def played():
                d = tree('partita')
                res['run'] = run(d, country, with_shots(fit_forwards(MATCH, steps)), 110 + extra, 36000, 3000,
                                 until='at universal-fixture-complete', grace=4)
                grab(d, '7')

            def sack():
                # the weeks until a club calls differ from country to country: a first run counts them, the second one
                # presses the offer screen at the right moment
                found = run(tree('sonda_offerta'), country, sack_script(steps, 12, nav=False), 175 + extra, 99999999,
                            99999999, until='eligible offer', grace=2)[1]
                weeks = weeks_until_offer(found, steps)
                res['weeks'] = weeks
                # the key script and the game can disagree by one weekly key (an offer pending one FORWARD too long
                # expires; the probe run counted one too many here): one week less first, then the counted one, then two less
                for w in ([weeks - 1, weeks, weeks - 2] if weeks and weeks > 2 else [weeks or 7]):
                    d = tree('esonero%d' % w)
                    res['sack'] = run(d, country, with_shots(sack_script(steps, w)), 185 + extra + 4 * w, 60000, 5000,
                                      until='at new-contract', grace=6)
                    grab(d, '9')
                    if 'at new-contract' in res['sack'][1]:
                        break
            threads = [threading.Thread(target=played), threading.Thread(target=sack)]
            [t.start() for t in threads]
            [t.join() for t in threads]

        everything = [threading.Thread(target=f) for f in (career, offers, first_match_and_sack, title_screen)]
        [t.start() for t in everything]
        [t.join() for t in everything]
        print('    la prima offerta arriva dopo %s settimane da disoccupato' % res.get('weeks'))
        first, second, third = res.get('first', ''), res.get('second', ''), res.get('third', '')
        others = res.get('others') or [(label, '') for label, _ in MENUS]
        offered = res.get('offered', '')
        match = res.get('run', ('', ''))[1]
        sacked = res.get('sack', ('', ''))[1]
        (out / 'esonero.log').write_text(sacked, encoding='utf-8', errors='replace')
        (out / 'partita.log').write_text(match, encoding='utf-8', errors='replace')
    trim_shots(out)
    steps = [('gioco avviato', 'boot-diag' in first),
             ('mappa del paese', '[region-map] READY' in first),
             ('carriera iniziata e salvata', 'at first-contract' in first),
             ('salvataggio successivo', first.count('[autosave] saved') >= 2),
             ('carriera continuata dopo il riavvio', '[autosave] restored career' in second),
             ('rosa aperta dopo il continua', '[autosave] restored career' in third),
             ('menu aperti dopo il continua', all('[autosave] restored career' in t for _, t in others)),
             ('partita giocata e registrata', 'at universal-fixture-complete' in match),
             ('offerta di lavoro ricevuta da allenatore', 'OFFER_READY' in offered),
             ('esonero dopo la partita', 'REHIRE_RESUME' in sacked),
             ('offerta ricevuta da disoccupato', 'eligible offer team' in sacked),
             ('offerta accettata: nuovo club', 'at new-contract' in sacked),
             ('schede competizioni presenti', bool(screens(first))),
             ('tutte le competizioni inserite presenti nelle schede',
              country_definition_count(number_of(code)) > 0 and
              len(screens(first)) >= country_definition_count(number_of(code))),
             ('campionati gia iniziati: partite vere presenti',
              not [r for r in screens(first) if r['begun'] == '1' and r['played'] == '0' and r['state'] not in ('-1', '3')]),
             ('marcatori di tutte le partite giocate',
              any(int(r['new']) for r in screens(sacked, 'new-contract')) and
              all(int(r['scorers']) >= int(r['new']) for r in screens(sacked, 'new-contract'))),
             ('Stats/Pool/Play-off/tabellone collegati',
              bool(screens(first)) and
              all(all(k in r for k in ('phases', 'ko', 'playout', 'pool', 'playoff', 'qualifiers', 'pool_ok',
                                        'stats', 'entrants', 'fixtures', 'unplayed', 'next_day', 'start_day')) and
                  int(r['playoff']) == (1 if (int(r['ko']) > 0 or int(r['playout']) == 1 or
                                               int(r['qualifiers']) == 1) else 0) and
                  int(r['pool_ok']) == 1 and
                  int(r['stats']) == (1 if (1 <= int(r['state']) <= 5 and int(r['entrants']) > 0) else 0) and
                  (int(r['state']) not in (3, 4) or int(r['fixtures']) > 0) and
                  (int(r['state']) in (6, -1) or int(r['start_day']) > 0)   # -1: tie-break / repechage made only when needed
                  for r in screens(first)) and
              any(int(r['playoff']) == 1 for r in screens(first))),
             ('nessun arresto anomalo', not any(w in text for text in [first, second, third, match, offered, sacked]
                                                + [t for _, t in others]
                                                for w in ('Assertion failed', 'FATAL', 'PANIC')))]
    offers = dict.fromkeys(line.split('country=')[1].split()[0] for line in first.splitlines()
                           if line.startswith('[offers-audit] country=') and not line.endswith('candidates=0'))
    steps.append(('offerte da disoccupato: il paese ha club che possono chiamare', str(number_of(code)) in offers))
    pilot_files = []                 # a State can have several team files (Brazil: Serie A-D and the state leagues)
    for line in first.splitlines():
        if line.startswith('[offers-audit] country=%d file=' % number_of(code)) and not line.endswith('candidates=0'):
            pilot_files.append(line.split(' file=')[1].split()[0])
    pilot_file = pilot_files[0] if pilot_files else None
    offered_country = None
    for line in sacked.splitlines():
        if '[expanded11] eligible offer ' in line and ' country=' in line:
            offered_country = line.split(' country=')[1].split()[0]
            break
    steps.append(('offerta da disoccupato pilotata nello Stato inserito',
                  bool(pilot_files) and offered_country in pilot_files))
    for name, ok in steps:
        print('%s  %s' % ('OK' if ok else 'NO', name))
    bad = sum(not ok for _, ok in steps)
    screen_report(first, sacked)
    verdict = 'CONTROLLO GIOCO %s: %s. Schermate in %s' % (code, 'superato' if not bad else '%d problemi' % bad, out)
    print(verdict)
    (out / 'ESITO.txt').write_text('\n'.join('%s %s' % ('OK' if ok else 'NO', n) for n, ok in steps) + '\n' + verdict
                                   + '\n', encoding='utf-8')
    return 2 if bad else 0


if __name__ == '__main__':
    die_with_me()
    code = (sys.argv[1] if len(sys.argv) > 1 else input('Sigla dello Stato (es. PAR): ')).strip().upper()
    sys.exit(check(code))
