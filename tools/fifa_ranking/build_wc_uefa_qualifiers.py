#!/usr/bin/env python3
"""Build the FIFA World Cup European Qualifiers CE definition (2030 and
later), v00.13.360. Same European Qualifiers format as EURO 2032+ (UEFA May
2026 concept, row 535 block9): League 1 3x12 + League 2 3x6 = 162 matches,
entrants = UNL final ranking (1-36 League 1, 37-54 League 2).
User-approved game template (row 535 block12/block13/block14, user 28/11/2026):
16 UEFA places including the European hosts (2030: ESP, POR; they play the
qualifiers and are skipped at slot assignment; later editions: no European
host known -> none), 10 direct qualifiers (12 places before the play-offs
including the hosts), 16 play-off teams (next 12 League 1 + best 4 League 2,
non-hosts) in 4 single-leg paths of four (P1 v P4, P2 v P3, seeded home,
final host drawn), 4 winners; UCL 2026/27 art. 18 comparator with the FIFA
ranking in place of the coefficient; FIFA 2026 preliminary discipline
(suspension after every second caution, red = next match).
The edition ends after the play-offs: its final ranking starts with the 16
places won (the World Cup final tournament reads them when it exists; no
fictitious entrants are generated). Editions every 4 years from 2030
(qualifiers the year before).
Usage: python tools/fifa_ranking/build_wc_uefa_qualifiers.py [--check]
"""
import json, os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import build_euro_2032 as e32

WCQ_ID = (0xC9 << 16) | (0x30 << 8) | 0x02     # 13185026


def definition():
    data = json.load(open(e32.DST, encoding='utf-8'))
    eu = [c for c in data['competitions'] if c['id'] == e32.EURO32_ID][0]
    idm = json.load(open(os.path.join(e32.ROOT, 'docs', 'competition_research', 'WORLD',
                                      'FIFA_RANKING_NATIONAL_ID_MAP_2627.json'), encoding='utf-8'))
    ids = {r['code']: "%d:%d" % (r['teamFile'], r['ordinal']) for r in idm['records']}
    groups, semis, finals = (json.loads(json.dumps(p)) for p in eu['phases'][:3])
    groups['status'] = groups['status'].replace('the year before the final tournament', 'the year before the World Cup')
    semis['status'] = "GAME_TEMPLATE_2026 (block12): 16 teams in 4 paths, pots P1..P4 by EQ rank (League 1 before League 2), P1 v P4, P2 v P3, seeded team hosts"
    finals['host_draw'] = True
    finals['status'] = "GAME_TEMPLATE_2026 (block12): path final host drawn before the semi-finals (CE deterministic draw)"
    comp = {
        "id": WCQ_ID, "name": "WORLD CUP QUALIFYING UEFA", "country": 201, "type": 2, "participants": "NATIONAL",
        "rules_source": "OFFICIAL_CONCEPT_2026+GAME_TEMPLATE_2026",
        "cycle_years": 4, "start_year_offset": 1,
        "viewer_button": True,
        "source": "NATIONAL_TEAM_QUALIFIER_GROUP.json row 535 block9/block12/block13/block14/block15 + user decision 28/11/2026",
        "missing": "",
        "player_discipline": {
            "red_matches": 1,
            "rules": [{"phases": [1, 3], "thresholds": [2, 4, 6, 8, 10, 12]}],
            "resets": [],
            "status": "GAME_TEMPLATE_2026 FIFA preliminary competition: two cautions in different matches -> next match, dismissal -> next match (further sanctions are authority decisions, not simulated); yellows and pending yellow suspensions do not pass to the final tournament (separate competition)"},
        "match": eu['match'],
        "table": eu['table'],
        "expiry": {"date": "04-30", "year_offset": 0},
        "phases": [groups, semis, finals],
        "interim": eu['interim'],
        "allocation": {
            "direct_ranks": [1, 12], "direct_total": 12,
            "automatic": [{"year": 2030, "teams": [ids['ESP'], ids['POR']]}],
            "reserved_max": 0,
            "pool": [{"ranks": [[1, 36]], "max": 12, "note": "next League 1 teams (non-host, not direct)"},
                     {"ranks": [[37, 54]], "max": 4, "note": "best League 2 teams (group winners, then best runner-up)"}],
            "size_by_reserved": [16], "ties_phase": 2, "paths_final_phase": 3,
            "status": "USER-APPROVED GAME_TEMPLATE (block12/block14, user 28/11/2026): 16 UEFA places incl. hosts = hosts + direct up to 12 + 4 play-off winners; exact 2030 regulations override"},
        "final_ranking": [
            {"order": "FIXED", "select": [{"qualified": True}]},
            {"order": "INTERIM", "select": [{"losers": 3}]},
            {"order": "INTERIM", "select": [{"losers": 2}]},
            {"order": "INTERIM", "select": [{"rest": True}]}],
        "final_ranking_note": "ranks 1-16 = the places won for the World Cup final tournament (direct, hosts, play-off winners); then path-final and semi-final losers, then the others by EQ rank",
        "first_edition": {"year": 2030, "from_sources": True},
        "next_entrants": [{"source": "LEAGUE_RANK", "competition": e32.NL28_ID, "from": 1, "to": 54,
                           "note": "UNL final ranking of the edition before the qualifiers"}],
        "note_final_tournament": "World Cup 2030 final tournament not generated: AFC/CAF/CONMEBOL/OFC/CONCACAF outputs and the 48-team third-place mapping are not available (no fictitious entrants)"
    }
    return comp


if __name__ == '__main__':
    sys.exit(e32.write(definition(), '--check' in sys.argv))
