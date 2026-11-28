#!/usr/bin/env python3
"""Build the UEFA EURO 2028 CE definition (qualifying to final) from the
verified research rows (read-only):
  docs/competition_research/WORLD/INTERNATIONAL/2627/NATIONAL_TEAM_QUALIFIER_GROUP.json row 536
  docs/competition_research/WORLD/INTERNATIONAL/2627/NATIONAL_TEAM_TOURNAMENT.json row 529
  docs/competition_research/WORLD/FIFA_RANKING_NATIONAL_ID_MAP_2627.json (code -> OG file:ordinal)
Entrants are NOT listed: they come from the UEFA Nations League 2026/27
interim snapshot (CE source INTERIM_RANK). Rules marked OFFICIAL come from the
rows; SWOS_PROVISIONAL marks user-approved game templates (block11/block12).
Usage: python tools/fifa_ranking/build_euro_2028.py [--check] [--qualifying-test-fixture PATH]
"""
import json, os, sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
NL_ID = (0xC9 << 16) | (0x10 << 8) | 0x02        # 13176834 UEFA Nations League 2026/27
EURO_ID = (0xC9 << 16) | (0x20 << 8) | 0x02      # 13180930 UEFA EURO 2028 (qualifying + final)

# SWOS_PROVISIONAL round orders (user-approved calendar policy, block11): every
# ordered pair once, 3/4 home games, never more than 2 home or 2 away in a row.
T4 = [[[0, 1], [2, 3]], [[0, 2], [1, 3]], [[1, 0], [3, 2]], [[0, 3], [2, 1]], [[2, 0], [3, 1]], [[3, 0], [1, 2]]]
# slot 4 (X) = the team busy in the UNL March window: bye in MD1 and MD2
T5 = [[[0, 3], [1, 2]], [[2, 0], [3, 1]], [[3, 0], [4, 2]], [[1, 3], [0, 4]], [[2, 3], [4, 1]],
      [[1, 0], [3, 4]], [[0, 2], [4, 3]], [[2, 1], [4, 0]], [[2, 4], [0, 1]], [[3, 2], [1, 4]]]


def check_template(t, n, rounds):
    assert len(t) == rounds
    pairs = [tuple(m) for r in t for m in r]
    assert len(pairs) == len(set(pairs)) == n * (n - 1)
    for s in range(n):
        seq = [('H' if any(m[0] == s for m in r) else 'A') for r in t if any(s in m for m in r)]
        run = 1
        for i in range(1, len(seq)):
            run = run + 1 if seq[i] == seq[i - 1] else 1
            assert run <= 2, (n, s, seq)
        assert seq.count('H') == len(seq) // 2


def load():
    def row(fn, r):
        rows = json.load(open(os.path.join(ROOT, 'docs', 'competition_research', 'WORLD', 'INTERNATIONAL', '2627', fn),
                              encoding='utf-8'))
        return [x for x in rows if x.get('row') == r][0]['roundTemplateAudit']
    q, f = row('NATIONAL_TEAM_QUALIFIER_GROUP.json', 536), row('NATIONAL_TEAM_TOURNAMENT.json', 529)
    idm = json.load(open(os.path.join(ROOT, 'docs', 'competition_research', 'WORLD',
                                      'FIFA_RANKING_NATIONAL_ID_MAP_2627.json'), encoding='utf-8'))
    ids = {r['code']: r for r in idm['records']}
    return q, f, ids


def qualifying_phase(q, ids):
    nat = lambda c: "%d:%d" % (ids[c]['teamFile'], ids[c]['ordinal'])
    for m in q['participantCandidates']['members']:
        assert ids[m['code']]['stableClub'] == m['stableClub'], m['code']
    dr = q['block4DrawAndCalendar']['draw']
    assert dr['potSizes'] == [12, 12, 12, 12, 6] and q['format']['groupMatches'] == 192
    check_template(T4, 4, 6)
    check_template(T5, 5, 10)
    days = q['block11ApprovedPrecedents']['calendar']['test']['referenceDays']
    assert len(days) == 10
    return {
        "name": "QUALIFYING GROUPS", "kind": "TABLE", "groups": 12, "meetings": 2,
        "group_labels": list("ABCDEFGHIJKL"),
        "pairing": "CONSTRAINED_POTS",
        "constrained_draw": {
            "group_sizes": [4] * 6 + [5] * 6,
            "pots": dr['potSizes'],
            "pot_groups": [[], [], [], [], list(range(7, 13))],
            "one_per_pot": True,
            "separate": [[nat(c) for c in dr['hostSeparate']]],
            "prohibited": [[nat(a), nat(b)] for a, b in dr['prohibited']],
            "max_per_group": [{"teams": [nat(c) for c in dr['winter']['teams']], "max": dr['winter']['maxPerGroup']}],
            "max_pairs_per_group": {"pairs": [[nat(a), nat(b)] for a, b in dr['travel']['pairs']],
                                    "max": dr['travel']['maxPerGroup']},
            "placeholders": [{"competition": NL_ID, "phase": 2, "tie": t} for t in (1, 2, 3, 4)],
            "win_groups": list(range(1, 7)),
            "committed": [{"competition": NL_ID, "phase": 3}, {"competition": NL_ID, "phase": 4}],
            "committed_max_in_size": {"size": 5, "max": 1},
            "committed_last": True,
            "first_edition_draw": q['calendar']['drawReference'],
            "round_templates": [{"size": 4, "from_round": 5, "rounds": T4},
                                {"size": 5, "from_round": 1, "rounds": T5}],
            "status": "OFFICIAL: pots 12/12/12/12/6 from UNL interim, groups A-F of 4 (MD5-10) and G-L of 5 (MD1-10), QF WIN/LOSE placeholders, WIN in distinct A-F, max one March-committed team per 5-team group, host separation, prohibited pairs, winter max 2, travel max 1 pair, first feasible group with look-ahead (block4); SWOS_PROVISIONAL: CE deterministic ball order, round orders T4/T5 (block11 policy)"
        },
        "window": {"first": "03-26", "last": "11-16", "weekdays": "MON,TUE,WED,THU,FRI,SAT,SUN", "rest": 2,
                   "international_breaks": ""},
        "first_edition_days": days,
        "fifa": {"importance": 25},
        "qualify": 2, "qualify_groups": 12,
        "status_days": "SWOS_PROVISIONAL: 2027 matchdays = approved reference days (block11 test.referenceDays)"
    }


ALLW = "MON,TUE,WED,THU,FRI,SAT,SUN"
KO1 = {"legs": 1, "extra_time": 1, "penalties": 1, "away_goals": 0}
KO2 = {"legs": 2, "extra_time": 1, "penalties": 1, "away_goals": 0}
FINAL_MATCH = {"legs": 1, "extra_time": 1, "penalties": 1, "away_goals": 0, "bench": 15}


def win(first, last, rest=2):
    return {"first": first, "last": last, "weekdays": ALLW, "rest": rest, "international_breaks": ""}


def euro_definition(q, f, ids):
    nat = lambda c: "%d:%d" % (ids[c]['teamFile'], ids[c]['ordinal'])
    p0 = qualifying_phase(q, ids)
    ql, reg, fr = q['qualification'], q['regulation'], f['format']
    assert ql['direct'] == 20 and ql['reservedMax'] == 2 and ql['hosts'] == ["ENG", "IRL", "SCO", "WAL"]
    assert [c['entrants'] for c in sorted(ql['playoffCases'], key=lambda c: c['reservedUsed'])] == [8, 12, 8]
    assert q['block7Qualification']['order'][0] == '20_DIRECT' and len(q['block7Qualification']['scenarios']) == 12
    # final tournament (row 529): 6 groups of 4, 36 + 15 games, no third-place match
    assert fr['groups'] == 6 and fr['groupMatches'] == 36 and fr['koMatches'] == 15 and fr['thirdPlace'] is False
    assert fr['thirdRanking'] == ["POINTS", "GD", "GF", "WINS", "DISCIPLINE_ASC", "EURO_QUALIFIER_RANK_ASC"]
    cal = f['block4PreStartCalendar']
    assert cal['visualVerified'] and cal['matchCount'] == 51
    # one date per group match from the visually verified slot calendar
    slots = {}
    for day, games in cal['groupSlotDates'].items():
        for g in games:
            a_, b_ = g.split('-')
            slots[(a_[0], int(a_[1]), int(b_[1]))] = "2028-06-%02d" % int(day)
    T = [[[0, 1], [2, 3]], [[0, 2], [1, 3]], [[3, 0], [1, 2]]]        # A1-A2,A3-A4 / A1-A3,A2-A4 / A4-A1,A2-A3
    match_days = [[[slots[(G, h + 1, a + 1)] for h, a in rnd] for rnd in T] for G in "ABCDEF"]
    assert sum(len(m) for G in match_days for m in G) == 36
    kd = {}
    for st, n, md in cal['knockoutDates']:
        kd[(st, n)] = "2028-" + md
    br = fr['bracket']
    assert br == ["WB:3ADEF", "WA:RC", "WF:3ABC", "RD:RE", "WE:3ABCD", "WD:RF", "WC:3DEF", "RA:RB"]
    cols = fr['thirdMapping']['columns']
    assert cols == ["WB", "WC", "WE", "WF"]

    def side(tok):
        if tok[0] == '3':
            return None
        return {"group": ["ABCDEF".index(tok[1]) + 1, 1 if tok[0] == 'W' else 2]}
    ties = []
    for t in br:
        h, a_ = t.split(':')
        ha = side(h)
        aa = side(a_) if a_[0] != '3' else {"third": cols.index(h)}
        ties.append({"home": ha, "away": aa})
    pos = f['entry']['hostPositions']
    fixed = [{"team": nat(c), "group": "ABCDEF".index(v[0]) + 1, "slot": int(v[1])}
             for c, v in pos.items() if c != 'NIR'] + [{"team": nat('NIR'), "group": 4, "slot": 1}]
    final_groups = {
        "name": "FINAL TOURNAMENT GROUPS", "kind": "TABLE", "groups": 6, "meetings": 1,
        "group_labels": list("ABCDEF"), "pairing": "CONSTRAINED_POTS", "entrants": "QUALIFIED",
        "constrained_draw": {
            "group_sizes": [4] * 6, "pots": [6, 6, 6, 6], "one_per_pot": True,
            "pot1_mandatory": [nat('ENG')], "pot1_best_of": [nat('IRL'), nat('SCO'), nat('WAL')],
            "fixed": fixed, "slot1_pot": 1,
            "early_draw": "2027-12-04", "placeholder_pot": 4,
            "early_draw_status": "GAME_TEMPLATE date (UEFA: December 2027, day not published; EURO 2024 precedent 02/12/2023). Art18 + block11/block12 (user approved): known qualified drawn, play-off placeholders in pot 4 never position 1, designated (host/NIR) groups reserved when all outcomes fit (conditional), otherwise one supplementary draw after the play-offs",
            "round_templates": [{"size": 4, "from_round": 1, "rounds": T}],
            "first_edition_match_days": match_days,
            "status": "OFFICIAL: 4 pots of 6 by EQ overall rank, host positions WAL A1 ENG B1 IRL E1 SCO F1 NIR D1, pot-1 team at position 1 otherwise, slot calendar 12/11/2025 (visual); SWOS_PROVISIONAL (block11): ENG pot 1 if qualified, best of IRL/SCO/WAL in pot 1 if none there, other positions CE draw; early draw 2027-12-04 with play-off placeholders (conditional/supplementary)"
        },
        "window": win("06-09", "06-21", 2),
        "first_edition_days": ["2028-06-09", "2028-06-14", "2028-06-18"],
        "table": {"points": [3, 1, 0],
                  "tiebreak": ["POINTS", "H2H_POINTS", "H2H_GOAL_DIFF", "H2H_GOALS_FOR", "H2H_REAPPLY",
                               "GOAL_DIFF", "GOALS_FOR", "MATCH_PENALTIES", "DISCIPLINE", "INTERIM_RANK"], "provenance": "VERIFIED",
                  "note": "row529 format.groupTie; MATCH_PENALTIES = Art 20.02 ranking shoot-out (two clubs level on points and goals, last group match against each other drawn, no other club on those points; OG penalty routine, result/points/goals unchanged); INTERIM_RANK = EURO qualifying overall rank"},
        "match": {"legs": 1, "bench": 15},
        "fifa": {"importance": 35},
        "qualify": 2, "qualify_groups": 6
    }
    r16 = {"name": "ROUND OF 16", "kind": "KNOCKOUT", "pairing": "SOURCES", "higher_home": 1,
           "source_table_phase": 5, "ties": ties,
           "best_thirds": {"count": 4, "cross": ["POINTS", "GOAL_DIFF", "GOALS_FOR", "WINS", "DISCIPLINE", "INTERIM_RANK"]},
           "third_mapping": fr['thirdMapping']['rows'],
           "match": FINAL_MATCH, "window": win("06-24", "06-27", 2),
           "first_edition_tie_days": [kd[("R16", i)] for i in range(1, 9)],
           "first_edition_days": [min(kd[("R16", i)] for i in range(1, 9))],
           "fifa": {"importance": 35}}

    def bracket(name, st, n, w, imp):
        return {"name": name, "kind": "KNOCKOUT", "pairing": "BRACKET", "higher_home": 1, "match": FINAL_MATCH,
                "window": w, "first_edition_tie_days": [kd[(st, i)] for i in range(1, n + 1)],
                "first_edition_days": [min(kd[(st, i)] for i in range(1, n + 1))], "fifa": {"importance": imp}}
    po_ties = {"name": "PLAY-OFFS", "kind": "KNOCKOUT", "pairing": "ALLOCATION", "higher_home": 2, "variants": [0],
               "match": KO2, "window": win("03-23", "03-28", 2), "fifa": {"importance": 25},
               "status": "OFFICIAL Art16/17: no reserved place used -> 8 teams, 4 two-legged ties, 4 seeds (runners-up first, then UNL interim) host the return leg"}
    po_semis = {"name": "PLAY-OFF SEMI-FINALS", "kind": "KNOCKOUT", "pairing": "ALLOCATION", "higher_home": 1,
                "variants": [1, 2], "match": KO1, "window": win("03-23", "03-28", 2), "fifa": {"importance": 25},
                "status": "OFFICIAL Art16/17: 1 reserved -> 12 teams in 3 paths, 2 reserved -> 8 in 2 paths; pots P1..P4 (runners-up first, then UNL interim), P1 v P4, P2 v P3, P1/P2 host; hosts in distinct paths, NIR apart if possible"}
    po_finals = {"name": "PLAY-OFF FINALS", "kind": "KNOCKOUT", "pairing": "BRACKET", "higher_home": 1,
                 "variants": [1, 2], "match": KO1, "window": win("03-23", "03-28", 2), "fifa": {"importance": 25},
                 "status": "OFFICIAL: the winner of the semi-final involving P1 hosts the path final"}
    comp = {
        "id": EURO_ID, "name": "UEFA EURO", "country": 201, "type": 2, "participants": "NATIONAL",
        "rules_source": "OFFICIAL_2026_28+GAME_TEMPLATE_2020_2024",
        "player_discipline": {
            "red_matches": 1,
            "rules": [{"phases": [1, 4], "thresholds": [3, 5], "each_after": 5},
                      {"phases": [5, 9], "thresholds": [2, 4]}],
            "resets": [{"enter_phase": 2, "clear_yellows": True},
                       {"enter_phase": 5, "clear_yellows": True, "clear_yellow_suspensions": True},
                       {"enter_phase": 8, "clear_yellows": True}],
            "status": "OFFICIAL Art 64 (row536 regulation.discipline): qualifying 3rd, 5th and every further yellow; final tournament 2nd and 4th; dismissal at least one match (further sanctions are authority decisions, not simulated); unused yellows cleared after the qualifying groups, after the play-offs and after the quarter-finals; pending yellow suspensions cleared at the end of the qualifying competition; a red suspension is never cleared by a yellow reset; team officials not produced by OG"},
        "viewer_button": True, "viewer_region": 80, "viewer_region_slot": 1,
        "source": "NATIONAL_TEAM_QUALIFIER_GROUP.json row 536 + NATIONAL_TEAM_TOURNAMENT.json row 529 (roundTemplateAudit, block4..block12) + user decisions 28/11/2026",
        "missing": "",
        "match": {"bench": reg['bench'], "subs": reg['substitutions'], "windows": reg['windows'], "halftime_free": 1,
                  "et_extra_subs": reg['extraTimeAdditionalSub'], "et_extra_windows": reg['extraTimeAdditionalWindow'],
                  "discipline": 1, "provenance": "VERIFIED"},
        "table": {"points": q['format']['points'],
                  "tiebreak": ["POINTS", "H2H_POINTS", "H2H_GOAL_DIFF", "H2H_GOALS_FOR", "H2H_REAPPLY",
                               "GOAL_DIFF", "GOALS_FOR", "AWAY_GOALS_FOR", "WINS", "AWAY_WINS",
                               "DISCIPLINE", "ACCESS_LIST"], "provenance": "VERIFIED",
                  "note": "row536 regulation.tieBreak; ACCESS_LIST = UNL 2026/27 interim rank (entrant seed)"},
        "expiry": {"date": "07-31", "year_offset": 0},
        "phases": [p0, po_ties, po_semis, po_finals, final_groups, r16,
                   bracket("QUARTER-FINALS", "QF", 4, win("06-30", "07-01", 2), 40),
                   bracket("SEMI-FINALS", "SF", 2, win("07-04", "07-05", 2), 40),
                   bracket("FINAL", "FINAL", 1, win("07-09", "07-09", 0), 40)],
        "interim": {"phase": 0, "tiers": [12], "exclude_last_unequal": True,
                    "cross": ["GROUP_POSITION", "POINTS", "GOAL_DIFF", "GOALS_FOR", "AWAY_GOALS_FOR",
                              "WINS", "AWAY_WINS", "DISCIPLINE", "ACCESS_LIST"],
                    "note": "row536 regulation.overallRanking (Art23): results v the fifth left out for ranks 1-4 of five-team groups"},
        "allocation": {
            "direct_ranks": [1, 20], "reserved": [nat(c) for c in ql['hosts']], "reserved_max": 2,
            "pool": [{"ranks": [[21, 24]], "note": "remaining lowest runners-up"},
                     {"competition": NL_ID, "ranks": [1, 2, 3, 4, 17, 18, 19, 20, 33, 34, 35, 36],
                      "note": "UNL A/B/C group winners by interim rank"},
                     {"competition": NL_ID, "ranks": [49, 50], "max": 1, "note": "best UNL D group winner"},
                     {"competition": NL_ID, "ranks": [[1, 54]], "note": "UNL interim overall"}],
            "size_by_reserved": [8, 12, 8], "two_leg_variants": [0],
            "separate_paths": [nat(c) for c in ql['hosts']],
            "separate_paths_if_possible": [nat(c) for c in ql['hosts']] + [nat('NIR')],
            "ties_phase": 2, "paths_final_phase": 4,
            "status": "OFFICIAL row536 block7Qualification.order and playoffCases"
        },
        "final_ranking": [
            {"order": "FIXED", "select": [{"winner": [9, 1]}, {"loser": [9, 1]}]},
            {"order": "INTERIM", "select": [{"losers": 8}]},
            {"order": "INTERIM", "select": [{"losers": 7}]},
            {"order": "INTERIM", "select": [{"losers": 6}]},
            {"order": "INTERIM", "select": [{"rest": True}]}],
        "final_ranking_note": "SWOS_PROVISIONAL: winner, runner-up, then semi-final, quarter-final and round-of-16 losers, then every other entrant, each by EURO qualifying overall rank (no official full ranking)",
        "first_edition": {"year": 2028, "from_sources": True},
        "next_entrants": [{"source": "INTERIM_RANK", "competition": NL_ID, "from": 1, "to": 54}],
        "last_year": 2028,
        "note_successor": "EURO 2032+ = definition 13181186 (tools/fifa_ranking/build_euro_2032.py, v00.13.360)"
    }
    return comp


def write(comp, check):
    dst = os.path.join(ROOT, 'data_json', 'worlds', '2627', 'competitions', 'ce_competitions.json')
    text = open(dst, encoding='utf-8').read()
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
    open(dst, 'w', encoding='utf-8', newline='\n').write(out)
    print('UEFA EURO 2028 id=%d phases=%d' % (comp['id'], len(comp['phases'])))
    return 0


def main():
    q, f, ids = load()
    p0 = qualifying_phase(q, ids)
    if '--qualifying-test-fixture' in sys.argv:
        path = sys.argv[sys.argv.index('--qualifying-test-fixture') + 1]
        reg = q['regulation']
        comp = {"id": EURO_ID, "name": "UEFA EURO", "country": 201, "type": 2, "participants": "NATIONAL",
                "match": {"bench": 12, "subs": 5, "windows": 3, "halftime_free": 1, "et_extra_subs": 1,
                          "et_extra_windows": 1, "discipline": 1, "provenance": "VERIFIED"},
                "table": {"points": [3, 1, 0],
                          "tiebreak": ["POINTS", "H2H_POINTS", "H2H_GOAL_DIFF", "H2H_GOALS_FOR", "H2H_REAPPLY",
                                       "GOAL_DIFF", "GOALS_FOR", "AWAY_GOALS_FOR", "WINS", "AWAY_WINS",
                                       "DISCIPLINE", "ACCESS_LIST"], "provenance": "VERIFIED"},
                "expiry": {"date": "07-31", "year_offset": 0},
                "phases": [p0, {"name": "TEST ONLY", "kind": "KNOCKOUT", "pairing": "DRAW", "higher_home": 1,
                                "match": {"legs": 1, "extra_time": 1, "penalties": 1},
                                "window": {"first": "03-23", "last": "03-28", "weekdays": "MON,TUE,WED,THU,FRI,SAT,SUN",
                                           "rest": 2, "international_breaks": ""}}],
                "interim": {"phase": 0, "tiers": [12], "exclude_last_unequal": True,
                            "cross": ["GROUP_POSITION", "POINTS", "GOAL_DIFF", "GOALS_FOR", "AWAY_GOALS_FOR",
                                      "WINS", "AWAY_WINS", "DISCIPLINE", "ACCESS_LIST"]},
                "first_edition": {"year": 2028, "from_sources": True},
                "next_entrants": [{"source": "INTERIM_RANK", "competition": NL_ID, "from": 1, "to": 54}]}
        assert reg['tieBreak'][-1] == 'UNL_INTERIM_RANK_ASC'
        os.makedirs(os.path.dirname(path), exist_ok=True)
        json.dump({"schema": 1, "competitions": [comp]}, open(path, 'w', encoding='utf-8', newline='\n'), ensure_ascii=False, indent=1)
        print('qualifying test fixture', path)
        return 0
    return write(euro_definition(q, f, ids), '--check' in sys.argv)


if __name__ == '__main__':
    sys.exit(main())
