"""Importer step (23/12/2026): a cup winner that is already qualified through another route gives the place to the next
club of the annual table instead of stopping the competition. Applied to the qualification rows of the CONMEBOL cups
that already have an annual-table rule right after the cup winner (`INTERIM_RANK` with `fill_to`).
The Copa Sul-Sudeste state tables fill their own quotas only. Only each affected next_entrants array is rewritten.

Run: python tools/data_compiler/qualification_scroll.py [--check]"""
import json
import sys
from pathlib import Path
from tempfile import NamedTemporaryFile

ROOT = Path(__file__).resolve().parents[2]
PATH = ROOT / 'data_json' / 'worlds' / '2627' / 'competitions' / 'ce_competitions.json'
CUPS = ('COPA LIBERTADORES', 'COPA SUDAMERICANA', 'Superliga de Colombia')


def scroll_rows(rows):
    """Return (new rows, number of rows changed)."""
    out, changed = [dict(r) for r in rows], 0
    for i in range(len(out) - 1):
        r, nxt = out[i], out[i + 1]
        if r.get('source') == 'CUP_WINNER' and not r.get('skip_qualified') and not r.get('else_next') and not r.get('else_runner_up') \
                and nxt.get('source') == 'INTERIM_RANK' and nxt.get('fill_to'):
            r['skip_qualified'] = True      # the annual-table row right after receives the place
            r.pop('reallocate', None)       # a place that "passes on" with nobody to receive it blocked the edition
            changed += 1
    return out, changed


def ecuador_libertadores_row(rows):
    matches = [r for r in rows if r.get("source") == "CUP_WINNER" and r.get("competition") == 3328002]
    if len(matches) != 1 or matches[0].get("join_phase") != 0:
        raise ValueError("unexpected Ecuador 4 source")
    row = matches[0]
    updated = dict(row, else_runner_up=True,
                   only_members_of=[{"country": 50, "comp_id": 93, "division": 0}])
    updated.pop("reallocate", None)
    if updated == row:
        return 0
    row.clear()
    row.update(updated)
    return 1


def sul_sudeste_state_rows(rows):
    """Keep the replacement inside each state's own final ranking."""
    states = {3022850, 3024386, 3023618, 3024130, 3023874, 3024642}
    state_rows = [r for r in rows if r.get("source") == "LEAGUE_RANK"]
    if len(state_rows) != len(states) or {r.get("competition") for r in state_rows} != states:
        raise ValueError("unexpected Copa Sul-Sudeste state sources")
    changed = 0
    result = []
    for row in rows:
        if row.get("competition") == 3034626:
            if row.get("source") != "CUP_RUNNER_UP":
                raise ValueError("unexpected Copa FGF qualification source")
            changed += 1
            continue
        updated = dict(row)
        if row.get("competition") == 3024130:
            updated["to"] = 2
        if updated.get("source") == "LEAGUE_RANK":
            # Continental exclusions still scan further down this same table.
            # A shortage cannot be passed to another state's quota.
            updated.pop("reallocate", None)
            updated.pop("skip_qualified", None)
        changed += updated != row
        result.append(updated)
    return result, changed


def australia_cup_rows(rows):
    a_league = {"country": 44, "comp_id": 88, "division": 0}
    league_rows = [r for r in rows if r.get("source") == "LEAGUE_RANK" and r.get("league") == a_league]
    championship_rows = [r for r in rows if r.get("source") == "CUP_WINNER" and r.get("competition") == 2884098]
    if len(league_rows) != 1 or len(championship_rows) != 1:
        raise ValueError("unexpected Australia Cup national qualification sources")
    league, championship = league_rows[0], championship_rows[0]
    direct = dict(league)
    direct.pop("reallocate", None)
    national = dict(championship, else_runner_up=True)
    # Reserve the ten A-League places before checking for a duplicate cup winner.
    result = [direct, national, *(r for r in rows if r is not league and r is not championship)]
    return result, int(result != rows)


def apply(path=PATH, check=False):
    raw = path.read_bytes().decode('utf-8')
    nl = '\r\n' if '\r\n' in raw else '\n'
    text = raw.replace('\r\n', '\n')
    original = text
    comps = json.loads(text)['competitions']
    total = 0
    for c in comps:
        sul_sudeste = c.get('id') == 3031554
        australia = c.get('id') == 2884866
        if australia:
            rows, n = australia_cup_rows(c.get('next_entrants') or [])
        elif sul_sudeste:
            rows, n = sul_sudeste_state_rows(c.get('next_entrants') or [])
        elif c.get('name') in CUPS:
            rows, n = scroll_rows(c.get('next_entrants') or [])
            if c.get('id') == 13107458:
                n += ecuador_libertadores_row(rows)
        else:
            continue
        total += n
        if check or (not n and not sul_sudeste):
            continue
        at = text.index('[', text.index('"next_entrants"', text.index('"id": %d,' % c['id'])))
        stop = json.JSONDecoder().raw_decode(text, at)[1]
        indent, prefix = (1, '\n   ') if sul_sudeste or australia else (2, '\n      ')
        text = text[:at] + json.dumps(rows, indent=indent).replace('\n', prefix) + text[stop:]
    if text != original and not check:
        json.loads(text)
        temporary = None
        try:
            with NamedTemporaryFile(dir=path.parent, delete=False) as out:
                temporary = Path(out.name)
                out.write(text.replace('\n', nl).encode('utf-8'))
            temporary.replace(path)
        finally:
            if temporary is not None:
                temporary.unlink(missing_ok=True)
    return total


if __name__ == '__main__':
    n = apply(check='--check' in sys.argv)
    print('QUALIFICATION_SCROLL rows %s: %d' % ('to change' if '--check' in sys.argv else 'changed', n))
