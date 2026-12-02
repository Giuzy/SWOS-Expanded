"""How much NEW data a research run really added (read only, never touches the data).

snapshot() counts what the research keeps on disk; report(before, after, counters) writes the lines for the log:
the new items per kind, the totals, and, when nothing new came, the most frequent reasons found in the run's output.
"""
import json
import re
import sqlite3
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def _json(p):
    try:
        return json.loads(Path(p).read_text(encoding='utf-8'))
    except (OSError, ValueError):
        return None


def _sqlite_counts(path, sql):
    try:
        con = sqlite3.connect('file:%s?mode=ro' % Path(path).as_posix(), uri=True, timeout=1)
        try:
            return dict(con.execute(sql).fetchall())
        finally:
            con.close()
    except (sqlite3.Error, OSError):
        return {}


def snapshot():
    s = {}
    obs = parts = files = 0
    for f in (ROOT / 'SWOS_Roster_Research/results_2627/competition_candidates').glob('*.json'):
        d = _json(f) or {}
        files += 1
        for o in d.get('observations', []):
            obs += 1
            parts += len(o.get('participants') or [])
    s['competizioni: osservazioni di campionato/coppa'] = obs
    s['competizioni: partecipanti osservati'] = parts
    for k, v in _sqlite_counts(ROOT / 'SWOS_Roster_Research/results_2627/research.sqlite3',
                               'select kind,count(*) from records group by kind').items():
        s['giocatori/club: record "%s"' % k] = v
    for k, v in _sqlite_counts(ROOT / 'SWOS_Roster_Research/ea_local/stats.sqlite3',
                               'select edition,count(*) from players group by edition').items():
        s['statistiche EA: giocatori %s' % k] = v
    s['club nuovi: bozze (divisa, allenatore, tattica)'] = len(list((ROOT / 'docs/competition_research/packets/2627/clubs').rglob('*.json'))) \
        if (ROOT / 'docs/competition_research/packets/2627/clubs').is_dir() else 0
    for w in ('2627', '9697'):
        d = _json(ROOT / ('data_json/coaches/%s.json' % w))
        s['allenatori %s' % w] = len(d['coaches']) if d else 0
    d = _json(ROOT / 'data_json/worlds/2627/competitions/club_locations.json')
    s['posizioni club verificate'] = len(d.get('clubs', [])) if d else 0
    return s


def report(before, after, counters, mode):
    lines = ['', 'RIEPILOGO RICERCA %s' % mode]
    new_total = 0
    for k in sorted(after):
        n = after[k] - before.get(k, 0)
        if n:
            lines.append('  NUOVI  %+6d  %s (%d -> %d)' % (n, k, before.get(k, 0), after[k]))
            new_total += max(n, 0)
    lines.append('  DATI NUOVI IN QUESTA ESECUZIONE: %d' % new_total)
    lines.append('  esiti: trovati=%d | nessun dato=%d | errori=%d | timeout=%d | limiti 429=%d | fonte saltata=%d | interruzioni=%d' % (
        counters.get('found', 0), counters.get('nodata', 0), counters.get('error', 0), counters.get('timeout', 0),
        counters.get('429', 0), counters.get('skipped', 0), counters.get('interrupted', 0)))
    if not new_total:
        why = counters.get('why', {})
        top = sorted(why.items(), key=lambda kv: -kv[1])[:5]
        lines.append('  nessun dato nuovo: ' + ('; '.join('%s x%d' % kv for kv in top) if top else 'ricerca già completa o interrotta subito'))
        lines.append('  suggerimento: rilancia (riprende dai dati salvati) o controlla la rete se compaiono molti timeout/429')
    return lines


PATTERNS = (('found', re.compile(r'— (?:FOUND|ACQUIRED|COMPLETE)')),
            ('nodata', re.compile(r'— NO DATA')),
            ('error', re.compile(r'— ERROR')),
            ('timeout', re.compile(r'timed out|TIMEOUT|DeadlineExceeded', re.I)),
            ('429', re.compile(r'HTTP Error 429|Too Many Requests')),
            ('skipped', re.compile(r'SKIPPED')))
REASON = re.compile(r'— (?:ERROR|NO DATA) \((.*)\)\s*$')


def count_line(counters, line):
    for key, rx in PATTERNS:
        if rx.search(line):
            counters[key] = counters.get(key, 0) + 1
    m = REASON.search(line)
    if m:
        r = re.sub(r'[0-9a-f]{12,}|\d+', '#', m.group(1))[:70]
        counters.setdefault('why', {})
        counters['why'][r] = counters['why'].get(r, 0) + 1


def selftest():
    c = {}
    for l in ('Transfermarkt clubs PLE — NO DATA (no eligible records from this source)',
              'X — ERROR (The read operation timed out)', 'Y — FOUND (9 eligible club candidates)'):
        count_line(c, l)
    assert c['nodata'] == 1 and c['error'] == 1 and c['found'] == 1 and c['timeout'] == 1
    r = report({'a': 5}, {'a': 8, 'b': 0}, c, 'TEST')
    assert any('+3  ' in l for l in r) and any('DATI NUOVI IN QUESTA ESECUZIONE: 3' in l for l in r)
    r2 = report({'a': 5}, {'a': 5}, c, 'TEST')
    assert any('nessun dato nuovo' in l for l in r2)
    s = snapshot()
    assert 'allenatori 2627' in s and s == snapshot()          # read only, repeatable
    print('PASS research_delta: new data counted per kind, outcome counters, reasons when nothing is new')


if __name__ == '__main__':
    selftest()
