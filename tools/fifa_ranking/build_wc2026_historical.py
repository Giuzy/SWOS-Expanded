#!/usr/bin/env python3
"""Build the FIFA World Cup 2026 CE definition as the user-approved HISTORICAL
EXCEPTION (v00.13.360). Source (read-only): research row 528
docs/competition_research/WORLD/INTERNATIONAL/2627/NATIONAL_TEAM_TOURNAMENT.json
  blockHistoricalException2026 (48 participants, 32 knockout results,
  bracket sources, placements) + block64Research.matches (72 group results).
104 real results: 79 before the career START (01/07/2026: already in the
FIFA ranking seed, flag pre_start), 25 after it, each revealed by the CE on
its real date without any OG match (pairing HISTORICAL). The real bracket is
used as played (no generic best-third mapping needed). No national-team
coach appointment until the final (ct_gate). Only this edition (last_year).
Usage: python tools/fifa_ranking/build_wc2026_historical.py [--check]
"""
import json, os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import build_euro_2032 as e32

WC_ID = (0xC8 << 16) | (0x26 << 8) | 0x02     # 13116930
CUTOFF = "2026-06-30"
PHASES = [("GROUP STAGE", None), ("ROUND OF 32", "R32"), ("ROUND OF 16", "R16"), ("QUARTER-FINALS", "QF"),
          ("SEMI-FINALS", "SF"), ("THIRD PLACE", "THIRD"), ("FINAL", "FINAL")]


def definition():
    rows = json.load(open(os.path.join(e32.ROOT, 'docs', 'competition_research', 'WORLD', 'INTERNATIONAL', '2627',
                                       'NATIONAL_TEAM_TOURNAMENT.json'), encoding='utf-8'))
    r = [x for x in rows if x['row'] == 528][0]
    b, m = r['blockHistoricalException2026'], r['block64Research']
    idm = json.load(open(os.path.join(e32.ROOT, 'docs', 'competition_research', 'WORLD',
                                      'FIFA_RANKING_NATIONAL_ID_MAP_2627.json'), encoding='utf-8'))
    ids = {x['code']: x for x in idm['records']}
    nat = lambda c: "%d:%d" % (ids[c]['teamFile'], ids[c]['ordinal'])
    for p in b['participants']:
        assert ids[p['code']]['stableClub'] == p['stableClub'], p['code']
    groups = [x for x in m['matches'] if x['phase'] == 'GROUP']
    letters = sorted({x['group'] for x in groups})
    assert len(groups) == 72 and len(letters) == 12 and len(b['knockoutMatches']) == 32
    gof = {}
    for x in groups:
        for t in (x['home'], x['away']):
            gof.setdefault(t, letters.index(x['group']) + 1)
            assert gof[t] == letters.index(x['group']) + 1
    assert set(gof) == {p['code'] for p in b['participants']}
    hist = []
    for x in sorted(groups, key=lambda x: (x['date'], x['group'])):
        assert x['date'] <= CUTOFF
        hist.append({"year": 2026, "phase": 1, "group": gof[x['home']], "date": x['date'], "home": nat(x['home']),
                     "away": nat(x['away']), "hg": x['homeGoals'], "ag": x['awayGoals'], "pre_start": True})
    days = {}
    for x in sorted(b['knockoutMatches'], key=lambda x: x['match']):
        ph = [i for i, p in enumerate(PHASES) if p[1] == x['phase']][0] + 1
        pre = x['date'] <= CUTOFF
        assert pre == bool(x.get('alreadyInApprovedSeed'))
        h = {"year": 2026, "phase": ph, "date": x['date'], "home": nat(x['home']), "away": nat(x['away']),
             "hg": x['homeGoals'], "ag": x['awayGoals'], "pre_start": pre}
        if x.get('extraTime'):
            h['et'] = True
        if x.get('penalties'):
            h['pens'] = x['penalties']
        hist.append(h)
        days.setdefault(ph, []).append((x['date'], x.get('fifaI')))
    assert sum(1 for h in hist if h['pre_start']) == b['counts']['preCutoff'] == 79
    assert sum(1 for h in hist if not h['pre_start']) == b['counts']['afterCutoff'] == 25
    gdays = sorted({x['date'] for x in groups})
    match = {"bench": 15, "subs": 5, "windows": 3, "halftime_free": 1, "et_extra_subs": 1, "et_extra_windows": 1,
             "discipline": 1, "provenance": "VERIFIED"}
    ko_match = {"legs": 1, "extra_time": 1, "penalties": 1, "away_goals": 0}
    win = lambda a, z: {"first": a[5:], "last": z[5:], "weekdays": "MON,TUE,WED,THU,FRI,SAT,SUN", "rest": 0,
                        "international_breaks": ""}
    phases = [{"name": "GROUP STAGE", "kind": "TABLE", "groups": 12, "meetings": 1, "qualify": 2,
               "group_labels": letters, "pairing": "HISTORICAL", "window": win(gdays[0], gdays[-1]),
               "fifa": {"importance": 50},
               "status": "HISTORICAL (row528 block64Research.matches, 72/72 crosschecked)"}]
    for i in range(1, len(PHASES)):
        dd = sorted(days[i + 1])
        p = {"name": PHASES[i][0], "kind": "KNOCKOUT", "pairing": "HISTORICAL", "higher_home": 1, "match": ko_match,
             "window": win(dd[0][0], dd[-1][0]), "fifa": {"importance": dd[0][1]},
             "status": "HISTORICAL (row528 blockHistoricalException2026.knockoutMatches, real bracket)"}
        if PHASES[i][1] in ("THIRD", "FINAL"):
            p['source_phase'] = 5
        phases.append(p)
    comp = {
        "id": WC_ID, "name": "FIFA WORLD CUP", "country": 200, "type": 2, "participants": "NATIONAL",
        "rules_source": "HISTORICAL_2026 (user-approved exception)",
        "viewer_button": True, "ct_gate": True,
        "source": "NATIONAL_TEAM_TOURNAMENT.json row 528 blockHistoricalException2026 + block64Research + user decision 28/11/2026",
        "missing": "",
        "match": match,
        "table": {"points": [3, 1, 0],
                  "tiebreak": ["POINTS", "H2H_POINTS", "H2H_GOAL_DIFF", "H2H_GOALS_FOR", "GOAL_DIFF", "GOALS_FOR",
                               "FIFA_RANK"], "provenance": "VERIFIED",
                  "note": "row528 rules: head-to-head first; team conduct of the real tournament not in the data (criterion left out, never guessed); the bracket itself is historical (no generated qualification)"},
        "expiry": {"date": "07-31", "year_offset": 0},
        "phases": phases,
        "interim": {"phase": 0, "tiers": [12], "exclude_last_unequal": False,
                    "cross": ["GROUP_POSITION", "POINTS", "GOAL_DIFF", "GOALS_FOR", "DISCIPLINE", "FIFA_RANK"]},
        "final_ranking": [
            {"order": "FIXED", "select": [{"winner": [7, 1]}, {"loser": [7, 1]}, {"winner": [6, 1]}, {"loser": [6, 1]}]},
            {"order": "INTERIM", "select": [{"losers": 4}]},
            {"order": "INTERIM", "select": [{"losers": 3}]},
            {"order": "INTERIM", "select": [{"losers": 2}]},
            {"order": "INTERIM", "select": [{"rest": True}]}],
        "final_ranking_note": "champion, runner-up, third, fourth (historical); then QF, R16, R32 losers and the group stage, each by group-stage overall rank",
        "placements_check": b['placements'],
        "first_edition": {"year": 2026, "entrants": [{"nation": nat(p['code']), "code": p['code'], "group": gof[p['code']],
                                                       "source": "VERIFIED"} for p in b['participants']]},
        "historical": hist,
        "last_year": 2026,
        "note_successor": "World Cup 2030+: final tournament waits for every confederation's qualifiers (UEFA: definition 13185026); no fictitious entrants"
    }
    return comp


if __name__ == '__main__':
    sys.exit(e32.write(definition(), '--check' in sys.argv))
