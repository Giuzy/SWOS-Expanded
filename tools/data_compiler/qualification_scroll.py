"""Importer step (23/12/2026): a cup winner that is already qualified through another route gives the place to the next
club of the annual table instead of stopping the competition. Applied to the qualification rows of the CONMEBOL cups
that already have an annual-table rule right after the cup winner (`INTERIM_RANK` with `fill_to`).
Universal: no country code; text-level edit of the `next_entrants` array only, the rest of the file is untouched.

Run: python tools/data_compiler/qualification_scroll.py [--check]"""
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PATH = ROOT / 'data_json' / 'worlds' / '2627' / 'competitions' / 'ce_competitions.json'
CUPS = ('COPA LIBERTADORES', 'COPA SUDAMERICANA', 'Superliga de Colombia')


def scroll_rows(rows):
    """Return (new rows, number of rows changed)."""
    out, changed = [dict(r) for r in rows], 0
    for i in range(len(out) - 1):
        r, nxt = out[i], out[i + 1]
        if r.get('source') == 'CUP_WINNER' and not r.get('skip_qualified') and not r.get('else_next') \
                and nxt.get('source') == 'INTERIM_RANK' and nxt.get('fill_to'):
            r['skip_qualified'] = True      # the annual-table row right after receives the place
            r.pop('reallocate', None)       # a place that "passes on" with nobody to receive it blocked the edition
            changed += 1
    return out, changed


def apply(path=PATH, check=False):
    raw = path.read_bytes().decode('utf-8')
    nl = '\r\n' if '\r\n' in raw else '\n'
    text = raw.replace('\r\n', '\n')
    comps = json.loads(text)['competitions']
    total = 0
    for c in comps:
        if c.get('name') not in CUPS:
            continue
        rows, n = scroll_rows(c.get('next_entrants') or [])
        if not n:
            continue
        total += n
        if check:
            continue
        at = text.index('[', text.index('"next_entrants"', text.index('"id": %d,' % c['id'])))
        stop = json.JSONDecoder().raw_decode(text, at)[1]
        text = text[:at] + json.dumps(rows, indent=2).replace('\n', '\n      ') + text[stop:]
    if total and not check:
        json.loads(text)
        path.write_bytes(text.replace('\n', nl).encode('utf-8'))
    return total


if __name__ == '__main__':
    n = apply(check='--check' in sys.argv)
    print('QUALIFICATION_SCROLL rows %s: %d' % ('to change' if '--check' in sys.argv else 'changed', n))
