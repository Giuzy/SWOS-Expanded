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
    serie_a = [{"country": 50, "comp_id": 93, "division": 0}]
    fallback = {"source": "LEAGUE_RANK", "competition": 861733121,
                "season_offset": 1, "from": 4, "to": 6, "fill_to": 29,
                "only_members_of": serie_a, "join_phase": 0}
    for index, row in enumerate(rows):
        if row.get("competition") != 3328002 or row.get("source") != "CUP_WINNER":
            continue
        if row.get("join_phase") != 0:
            raise ValueError("unexpected Ecuador 4 source phase")
        updated = dict(row, else_next=True, to=4, only_members_of=serie_a)
        updated.pop("else_runner_up", None)
        updated.pop("reallocate", None)
        if rows[index + 1:index + 2] == [fallback]:
            rows[index] = updated
            return int(updated != row)
        rows[index:index + 1] = [updated, fallback]
        return 2
    raise ValueError("missing Ecuador 4 source")


def ecuador_cup_ranking(cup):
    phases = cup["phases"]
    if len(phases[-1]["ties"]) != 1 or len(phases[-2]["ties"]) != 2:
        raise ValueError("unexpected Copa Ecuador final rounds")
    final = len(phases)
    return [
        {"select": [{"winner": [final, 1]}, {"loser": [final, 1]}]},
        {"order": "CAMPAIGN", "select": [{"losers": final - 1}]},
        *({"select": [{"losers": phase}]} for phase in range(final - 2, 0, -1)),
    ]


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
    national = dict(championship)
    national.pop("else_runner_up", None)
    # Reserve the ten A-League places before checking for a duplicate cup winner.
    result = [direct, national, *(r for r in rows if r is not league and r is not championship)]
    return result, int(result != rows)


def brazil_libertadores_row(rows):
    for row, receiver in zip(rows, rows[1:]):
        if row.get("source") != "CUP_WINNER" or row.get("competition") != 3031042:
            continue
        if not (row.get("reallocate") and receiver.get("source") == "LEAGUE_RANK"
                and receiver.get("competition") == 794427649 and receiver.get("reallocate")
                and row.get("join_phase") == receiver.get("join_phase") == 3):
            raise ValueError("unexpected Libertadores Brazil replacement source")
        if row.get("unless_blocked"):
            return 0
        row["unless_blocked"] = True
        return 1
    raise ValueError("missing Copa do Brasil source")


def chile_libertadores_rows(rows):
    for index, row in enumerate(rows):
        if row.get("source") != "CUP_WINNER" or row.get("competition") != 3146242:
            continue
        if row.get("join_phase") != 1:
            raise ValueError("unexpected Chile 4 entry phase")
        fallback = {"source": "LEAGUE_RANK", "competition": 828047617,
                    "season_offset": 1, "from": 1, "to": 4,
                    "fill_to": 21, "join_phase": 1}
        if rows[index + 1] == fallback and row.get("skip_qualified"):
            return 0
        row["skip_qualified"] = True
        row.pop("reallocate", None)
        rows.insert(index + 1, fallback)
        return 2
    raise ValueError("missing Copa Chile source")


def recopa_rows(rows):
    expected = [13107714, 13107458]
    if [r.get("competition") for r in rows] != expected or any(
        r.get("source") != "CUP_WINNER" for r in rows
    ):
        raise ValueError("unexpected Recopa Sudamericana finalists")
    result = [dict(row, season_offset=1, unless_blocked=False) for row in rows]
    return result, sum(old != new for old, new in zip(rows, result))


def copa_do_brasil_rows(rows):
    top = {"country": 46, "comp_id": 90, "division": 0}
    serie_a = [i for i, row in enumerate(rows) if row.get("league") == top]
    if len(serie_a) != 1 or rows[serie_a[0]].get("join_phase") != 4:
        raise ValueError("unexpected Copa do Brasil Serie A source")
    result = list(rows)
    result[serie_a[0]] = {"source": "LEAGUE_MEMBERS", "league": top,
                          "expected_count": 20, "join_phase": 4, "successor": "LATER"}
    if rows[-1].get("source") != "PUBLIC_RANK":
        expected = {"country": 46, "comp_id": 90, "division": 1}
        if rows[-1].get("league") != expected or rows[-1].get("fill_to") != 128:
            raise ValueError("unexpected Copa do Brasil reserve source")
        result[-1] = {"source": "PUBLIC_RANK", "fill_to": 128,
                      "join_phase": 0, "successor": "LATER"}
    return result, sum(old != new for old, new in zip(rows, result))


AUSTRALIA_EXCHANGE_CUPS = {2885122, 2885378, 2887938}


def remove_australia_exchange_cups(text):
    for competition in AUSTRALIA_EXCHANGE_CUPS:
        marker = f'   "id": {competition},'
        if marker not in text:
            continue
        start = text.rfind("  {", 0, text.index(marker))
        end = json.JSONDecoder().raw_decode(text, start + 2)[1]
        if text[end:end + 2] != ",\n":
            raise ValueError("unexpected A-League exchange cup location")
        text = text[:start] + text[end + 2:]
    return text


def apply_australia_calendar(path=PATH.with_name("league_calendar.json"), *, check=False):
    raw = path.read_bytes()
    nl = "\r\n" if b"\r\n" in raw else "\n"
    text = raw.decode("utf-8").replace("\r\n", "\n")
    marker = '"playoff_competition": 2887938'
    if marker not in text:
        return False
    start = text.rfind('      "exchange": ', 0, text.index(marker))
    opening = text.index("{", start)
    end = json.JSONDecoder().raw_decode(text, opening)[1]
    deferred = ',\n      "deferred_first_edition": true'
    if start < 0 or not text.startswith(deferred, end) or text[start - 2:start] != ",\n":
        raise ValueError("unexpected A-League exchange configuration")
    updated = text[:start - 2] + text[end + len(deferred):]
    json.loads(updated)
    if not check:
        temporary = None
        try:
            with NamedTemporaryFile(dir=path.parent, delete=False) as out:
                temporary = Path(out.name)
                out.write(updated.replace("\n", nl).encode("utf-8"))
            temporary.replace(path)
        finally:
            if temporary is not None:
                temporary.unlink(missing_ok=True)
    return True


def apply(path=PATH, check=False):
    raw = path.read_bytes().decode('utf-8')
    nl = '\r\n' if '\r\n' in raw else '\n'
    text = raw.replace('\r\n', '\n')
    original = text
    comps = json.loads(text)['competitions']
    total = sum(c.get('id') in AUSTRALIA_EXCHANGE_CUPS for c in comps)
    if total and not check:
        text = remove_australia_exchange_cups(text)
    for c in comps:
        if c.get('id') == 3328002:
            ranking = ecuador_cup_ranking(c)
            if c.get('final_ranking') == ranking:
                continue
            if 'final_ranking' in c:
                raise ValueError("unexpected Copa Ecuador final ranking")
            total += 1
            if not check:
                at = text.index('   "phases":', text.index('"id": 3328002,'))
                value = json.dumps(ranking, indent=1).replace('\n', '\n   ')
                text = text[:at] + '   "final_ranking": ' + value + ',\n' + text[at:]
            continue
        sul_sudeste = c.get('id') == 3031554
        australia = c.get('id') == 2884866
        recopa = c.get('id') == 13107970
        copa_do_brasil = c.get('id') == 3031042
        if copa_do_brasil:
            rows, n = copa_do_brasil_rows(c.get('next_entrants') or [])
        elif recopa:
            rows, n = recopa_rows(c.get('next_entrants') or [])
        elif australia:
            rows, n = australia_cup_rows(c.get('next_entrants') or [])
        elif sul_sudeste:
            rows, n = sul_sudeste_state_rows(c.get('next_entrants') or [])
        elif c.get('name') in CUPS:
            rows, n = scroll_rows(c.get('next_entrants') or [])
            if c.get('id') == 13107458:
                n += ecuador_libertadores_row(rows)
                n += brazil_libertadores_row(rows)
                n += chile_libertadores_rows(rows)
        else:
            continue
        total += n
        if check or (not n and not sul_sudeste):
            continue
        at = text.index('[', text.index('"next_entrants"', text.index('"id": %d,' % c['id'])))
        stop = json.JSONDecoder().raw_decode(text, at)[1]
        indent, prefix = (1, '\n   ') if sul_sudeste or australia or copa_do_brasil else (2, '\n      ')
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
    check = '--check' in sys.argv
    n = apply(check=check) + apply_australia_calendar(check=check)
    print('QUALIFICATION_SCROLL rows %s: %d' % ('to change' if '--check' in sys.argv else 'changed', n))
