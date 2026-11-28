#!/usr/bin/env python3
"""Build the UEFA EURO 2032+ CE definition (European Qualifiers League 1/2 +
play-offs + final tournament), v00.13.360.

Rule precedence (user decision 28/11/2026, block15FutureEditionPolicy):
  1. OFFICIAL edition rules: UEFA May 2026 concept (row 535 block9FormatConcept):
     League 1 = 3 groups of 12 (UNL A+B after B/C movement), 3 pots of 12, each
     group 4 per pot (2 from each half), 6 different opponents, 1 home + 1 away
     per pot, 108 matches; League 2 = 3 groups of 6 (UNL C), pot partner home
     and away + one game v each other team (3H/3A), 54 matches; EURO 2032 hosts
     ITA/TUR (automatic, they play the qualifiers for their ranking).
  2. Latest compatible previous rules (GAME_TEMPLATE_2028 / GAME_TEMPLATE_2026,
     block12): 24-team final tournament of EURO 2028 (phases, R16 third
     mapping, discipline Art 64, Art 20.02 penalties), play-offs in 4 paths of
     four single-leg ties (P1 v P4, P2 v P3), 2026/27 international windows.
  3. Universal CE templates: draw, calendar solver, round templates.
Approved game-template allocation (user 28/11/2026 "finisci"): hosts + direct
places up to 20 (best non-host EQ ranks), 16 play-off teams = next 12 League 1
+ best 4 League 2 (non-host), 4 winners. Group ranking and cross-group EQ
ranking: UCL 2026/27 art. 18 comparator (block13). 55 entrants (group of 7):
formula not defined -> the edition blocks with an explicit diagnostic.
Editions every 4 years from 2032 (qualifiers the year before).
Usage: python tools/fifa_ranking/build_euro_2032.py [--check]
"""
import json, os, sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
NL28_ID = (0xC9 << 16) | (0x11 << 8) | 0x02     # 13177090 UEFA Nations League 2028/29+
EURO28_ID = (0xC9 << 16) | (0x20 << 8) | 0x02   # 13180930 UEFA EURO 2028
EURO32_ID = (0xC9 << 16) | (0x21 << 8) | 0x02   # 13181186 UEFA EURO 2032+
DST = os.path.join(ROOT, 'data_json', 'worlds', '2627', 'competitions', 'ce_competitions.json')

# League 1 group of 12: slots 0-3 pot 1 (0,1 top half), 4-7 pot 2, 8-11 pot 3.
T12 = [[[10, 11], [4, 5], [9, 0], [8, 3], [6, 1], [7, 2]],
       [[9, 4], [2, 3], [0, 1], [8, 7], [11, 6], [10, 5]],
       [[0, 8], [1, 9], [7, 4], [3, 11], [5, 6], [2, 10]],
       [[4, 3], [8, 9], [10, 1], [5, 0], [11, 2], [6, 7]],
       [[0, 4], [3, 7], [1, 5], [9, 10], [2, 6], [11, 8]],
       [[4, 8], [5, 9], [3, 0], [1, 2], [6, 10], [7, 11]]]
# League 2 group of 6: pot pairs (0,1) (2,3) (4,5) -> same template as UNL 2028/29 groups
T6 = [[[0, 1], [2, 3], [4, 5]], [[5, 0], [1, 2], [3, 4]], [[4, 0], [1, 3], [2, 5]],
      [[0, 3], [5, 1], [2, 4]], [[0, 2], [4, 1], [3, 5]], [[1, 0], [3, 2], [5, 4]]]
UCL = ["POINTS", "GOAL_DIFF", "GOALS_FOR", "AWAY_GOALS_FOR", "WINS", "AWAY_WINS",
       "OPP_POINTS", "OPP_GOAL_DIFF", "OPP_GOALS_FOR", "DISCIPLINE", "FIFA_RANK"]
POTS = lambda: [[x for x in range(1, 13)]]


def check_template(t, n, pots):
    pairs = [tuple(m) for r in t for m in r]
    assert len(pairs) == len(set(pairs))
    for r in t:
        flat = [s for m in r for s in m]
        assert len(flat) == len(set(flat)) == n
    for s in range(n):
        seq, opp = [], []
        for r in t:
            for m in r:
                if s in m:
                    seq.append('H' if m[0] == s else 'A')
                    opp.append(m[1] if m[0] == s else m[0])
        assert seq.count('H') == 3 and seq.count('A') == 3, (n, s, seq)
        run = 1
        for i in range(1, len(seq)):
            run = run + 1 if seq[i] == seq[i - 1] else 1
            assert run <= 2, (n, s, seq)
        if n == 12:   # 2 opponents per pot, one home one away
            assert len(set(opp)) == 6
            for p in pots:
                hs = [m for r in t for m in r if s in m and (m[1] if m[0] == s else m[0]) in p]
                assert len(hs) == 2 and sum(1 for m in hs if m[0] == s) == 1, (s, p)
        else:         # pot partner home and away, every other team once
            partner = s ^ 1
            assert opp.count(partner) == 2 and len(set(opp)) == 5


def win(first, last, rest=2, play_in=None):
    w = {"first": first, "last": last, "weekdays": "MON,TUE,WED,THU,FRI,SAT,SUN", "rest": rest,
         "international_breaks": ""}
    if play_in:
        w["play_in"] = play_in
    return w


def definition():
    data = json.load(open(DST, encoding='utf-8'))
    e28 = [c for c in data['competitions'] if c['id'] == EURO28_ID][0]
    idm = json.load(open(os.path.join(ROOT, 'docs', 'competition_research', 'WORLD',
                                      'FIFA_RANKING_NATIONAL_ID_MAP_2627.json'), encoding='utf-8'))
    ids = {r['code']: "%d:%d" % (r['teamFile'], r['ordinal']) for r in idm['records']}
    check_template(T12, 12, [[0, 1, 2, 3], [4, 5, 6, 7], [8, 9, 10, 11]])
    check_template(T6, 6, None)
    q28 = e28['phases'][0]['constrained_draw']
    groups = {
        "name": "QUALIFYING GROUPS", "kind": "TABLE", "groups": 6, "meetings": 1, "qualify": 2,
        "group_labels": ["L1 A", "L1 B", "L1 C", "L2 A", "L2 B", "L2 C"],
        "pairing": "CONSTRAINED_POTS",
        "constrained_draw": {
            "group_sizes": [12, 12, 12, 6, 6, 6],
            "pots": [6, 6, 6, 6, 6, 6, 6, 6, 6],
            "pot_groups": [[1, 2, 3]] * 6 + [[4, 5, 6]] * 3,
            "pot_max_per_group": 2,
            "prohibited": q28['prohibited'],
            "round_templates": [{"size": 12, "from_round": 1, "rounds": T12},
                                {"size": 6, "from_round": 1, "rounds": T6}],
            "status": "OFFICIAL concept (row535 block9): L1 3x12 from UNL ranks 1-36, pots of 12 split in halves of 6 (2 per group each), L2 3x6 from ranks 37-54, pots of 6 (2 per group); GAME_TEMPLATE_2028: prohibited pairs; winter/travel limits of the 2028 4/5-team groups not applicable to the new format (not reused); SWOS_PROVISIONAL: CE draw order and round orders (3H/3A, max 2 in a row)"},
        "window": win("09-01", "11-21", 2, "FIFA"),
        "fifa": {"importance": 25},
        "table": {"points": [3, 1, 0], "tiebreak": UCL, "provenance": "GAME_TEMPLATE",
                  "note": "user-approved block13: UCL 2026/27 art. 18 comparator for unequal schedules (not official 2030/32)"},
        "status": "OFFICIAL concept + GAME_TEMPLATE_2026 windows: 6 matchdays in the September/October and November FIFA windows of the year before the final tournament"}
    po_semis = {"name": "PLAY-OFF SEMI-FINALS", "kind": "KNOCKOUT", "pairing": "ALLOCATION", "higher_home": 1,
                "variants": [0], "match": {"legs": 1, "extra_time": 1, "penalties": 1, "away_goals": 0},
                "window": win("03-19", "03-31", 2, "FIFA"), "fifa": {"importance": 25},
                "status": "GAME_TEMPLATE_2026/2028 (block12): 16 teams in 4 paths, pots P1..P4 by EQ rank (League 1 before League 2), P1 v P4, P2 v P3, P1/P2 host"}
    po_finals = {"name": "PLAY-OFF FINALS", "kind": "KNOCKOUT", "pairing": "BRACKET", "higher_home": 1,
                 "variants": [0], "match": {"legs": 1, "extra_time": 1, "penalties": 1, "away_goals": 0},
                 "window": win("03-19", "03-31", 2, "FIFA"), "fifa": {"importance": 25},
                 "status": "GAME_TEMPLATE_2028: the winner of the semi-final involving P1 hosts the path final"}
    fg = json.loads(json.dumps(e28['phases'][4]))
    cd = fg['constrained_draw']
    for k in ('pot1_mandatory', 'pot1_best_of', 'fixed', 'first_edition_match_days', 'early_draw_status'):
        cd.pop(k, None)
    cd['pot1_automatic'] = True
    cd['early_draw'] = "2031-12-06"
    cd['status'] = ("GAME_TEMPLATE_2028 (Art18 + block11/12): 4 pots of 6 by EQ overall rank, hosts (automatic) in pot 1 at "
                    "position 1, other positions CE draw; early draw first Saturday of December (GAME_TEMPLATE date) "
                    "with the 4 play-off path placeholders in pot 4; later editions draw after the play-offs")
    fg.pop('first_edition_days', None)
    fg['window'] = win("06-11", "06-24", 2)
    ko = []
    for i, (wf, wl) in zip(range(5, 9), [("06-27", "06-30"), ("07-03", "07-04"), ("07-07", "07-08"), ("07-12", "07-12")]):
        p = json.loads(json.dumps(e28['phases'][i]))
        p.pop('first_edition_tie_days', None)
        p.pop('first_edition_days', None)
        p['window'] = win(wf, wl, 2 if wf != wl else 0)
        if 'source_table_phase' in p:
            p['source_table_phase'] = 4
        ko.append(p)
    comp = {
        "id": EURO32_ID, "name": "UEFA EURO", "country": 201, "type": 2, "participants": "NATIONAL",
        "family": EURO28_ID, "rules_source": "OFFICIAL_CONCEPT_2026+GAME_TEMPLATE_2028+GAME_TEMPLATE_2026",
        "cycle_years": 4, "start_year_offset": 1,
        "viewer_button": True, "viewer_region": 80, "viewer_region_slot": 1,
        "source": "NATIONAL_TEAM_QUALIFIER_GROUP.json row 535 block9/block12/block13/block15 + EURO 2028 definition + user decisions 28/11/2026",
        "missing": "",
        "player_discipline": {
            "red_matches": 1,
            "rules": [{"phases": [1, 3], "thresholds": [3, 5], "each_after": 5},
                      {"phases": [4, 8], "thresholds": [2, 4]}],
            "resets": [{"enter_phase": 2, "clear_yellows": True},
                       {"enter_phase": 4, "clear_yellows": True, "clear_yellow_suspensions": True},
                       {"enter_phase": 7, "clear_yellows": True}],
            "status": "GAME_TEMPLATE_2028 Art 64 (same phase roles: qualifying, play-offs, final tournament, after the quarter-finals)"},
        "match": e28['match'],
        "table": {"points": [3, 1, 0], "tiebreak": UCL, "provenance": "GAME_TEMPLATE"},
        "expiry": {"date": "07-31", "year_offset": 0},
        "phases": [groups, po_semis, po_finals, fg] + ko,
        "interim": {"phase": 0, "tiers": [3, 3], "exclude_last_unequal": False,
                    "cross": ["GROUP_POSITION"] + UCL,
                    "note": "EQ overall ranking: League 1 (ranks 1-36) then League 2 (37-54), each by group position then the UCL comparator (block13)"},
        "allocation": {
            "direct_ranks": [1, 20], "direct_total": 20,
            "automatic": [{"year": 2032, "teams": [ids['ITA'], ids['TUR']]}],
            "reserved_max": 0,
            "pool": [{"ranks": [[1, 36]], "max": 12, "note": "next League 1 teams (non-host, not direct)"},
                     {"ranks": [[37, 54]], "max": 4, "note": "best League 2 teams (group winners, then best runner-up)"}],
            "size_by_reserved": [16], "ties_phase": 2, "paths_final_phase": 3,
            "status": "USER-APPROVED GAME_TEMPLATE 28/11/2026: hosts automatic (2032 ITA/TUR, later hosts unknown: none), direct = best non-host EQ ranks up to 20 qualified, 16 play-off teams, 4 winners"},
        "final_ranking": [
            {"order": "FIXED", "select": [{"winner": [8, 1]}, {"loser": [8, 1]}]},
            {"order": "INTERIM", "select": [{"losers": 7}]},
            {"order": "INTERIM", "select": [{"losers": 6}]},
            {"order": "INTERIM", "select": [{"losers": 5}]},
            {"order": "INTERIM", "select": [{"rest": True}]}],
        "final_ranking_note": "GAME_TEMPLATE_2028",
        "first_edition": {"year": 2032, "from_sources": True},
        "next_entrants": [{"source": "LEAGUE_RANK", "competition": NL28_ID, "from": 1, "to": 54,
                           "note": "UNL final ranking (A+B after B/C movement = 1-36, C = 37-54) of the edition before the qualifiers"}]
    }
    return comp


def write(comp, check):
    text = open(DST, encoding='utf-8').read()
    data = json.loads(text)
    block = '    ' + json.dumps(comp, ensure_ascii=False)
    marker = '{"id": %d,' % comp['id']
    if marker in text:
        start = text.index(marker) - 4
        end = text.index('\n', start)
        if text[end - 1] == ',':
            block += ','
        out = text[:start] + block + text[end:]
    else:
        body = text.rstrip()
        assert body.endswith('}')
        body = body[:-1].rstrip()
        assert body.endswith(']')
        body = body[:-1].rstrip()
        out = body + ',\n' + block + '\n  ]\n}\n'
    others = [c for c in data['competitions'] if c.get('id') != comp['id']]
    assert len(json.loads(out)['competitions']) == len(others) + 1
    if check:
        print('ce_competitions.json', 'UP TO DATE' if out == text else 'STALE')
        return 0 if out == text else 1
    open(DST, 'w', encoding='utf-8', newline='\n').write(out)
    print('%s id=%d phases=%d' % (comp['name'], comp['id'], len(comp['phases'])))
    return 0


if __name__ == '__main__':
    sys.exit(write(definition(), '--check' in sys.argv))
