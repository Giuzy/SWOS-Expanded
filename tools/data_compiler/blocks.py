#!/usr/bin/env python3
"""Modular tournaments: two core stages plus combinable modules.

Every competition of the game is built from TWO core stage kinds, the
Competition Engine's own TABLE (league table: groups x meetings) and KNOCKOUT
(ties: legs), chained in order. Everything else is a MODULE that attaches to a
stage or to the competition, and modules combine freely:

  PAIRING        how the stage's entrants are matched (LISTED, BRACKET, DRAW, POTS, ...)
  MATCH_RULES    legs, extra time, penalties, away goals, bench, substitutions
  CALENDAR       window, weekdays, rest days, breaks, first-edition dates
  TABLE_STAGE    groups, meetings, qualifiers, best third-placed teams
  LINKS          ties fed by other stages (winner/loser/group source)
  ENTRANTS       first edition, next entrants, allocation, qualification links
  RANKING        final ranking and interim ranking
  EDITIONS       expiry, cycle, family, successor
  MENU           viewer button / region
  MOVEMENT       promotion/relegation: finals, play-out, pool, exchange, parallel level

The catalogue is NOT hand-kept: ce_contract.py regenerates it from the engine
source (`modules` and `vocabulary` in CE_CAPABILITIES.json), so a capability
added to the CE (pairing, rule, field) appears here with no compiler change.

compose(spec) expands
  {"stages": [{"core": "KNOCKOUT", "pairing": "DRAW", "match": {...}, "window": {...}}, ...],
   "modules": {"entrants": {...}, "ranking": {...}, "editions": {...}, "match_rules": {...}}}
into the format value of a competition packet (phases + competition fields) after
validating every key against the module it belongs to and the stage chain
(references to earlier stages exist, a TABLE has groups/meetings, a KNOCKOUT has
legs). It supplies no value of its own: only what the data gives.
"""
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import ce_contract  # noqa: E402

# module of a path (first matching rule wins); stage-level keys are those under $.phases
STAGE_RULES = (
    ('PAIRING', ('pairing', 'pots', 'bands', 'seeding', 'constrained_draw', 'host_rule', 'host_draw', 'one_per_pot',
                 'pot_groups', 'pot_max_per_group', 'pot1_automatic', 'pot1_mandatory', 'pot1_best_of', 'slot1_pot',
                 'fixed', 'early_draw', 'higher_home', 'first_edition_order', 'draw_within_groups', 'host_rule', 'separate_paths', 'interim_pots', 'placeholder_pot', 'cross',
                 'pairs', 'additional_pairs', 'max_pairs_per_group', 'max_per_group', 'variants', 'two_leg_variants')),
    ('MATCH_RULES', ('match', 'legs', 'extra_time', 'penalties', 'away_goals', 'bench', 'subs', 'discipline', 'et',
                     'halftime_free', 'et_extra_subs', 'et_extra_windows', 'draw_penalties')),
    ('CALENDAR', ('window', 'first_edition_days', 'first_edition_tie_days', 'first_edition_group_days',
                  'first_edition_match_days', 'first_edition_draw', 'calendar', 'international_breaks', 'weekdays')),
    ('TABLE_STAGE', ('groups', 'meetings', 'qualify', 'qualify_groups', 'best_thirds', 'third_mapping', 'group_labels',
                     'group_sizes', 'per_group', 'table', 'round_template', 'round_templates', 'win_groups')),
    ('LINKS', ('ties', 'source_phase', 'source_table_phase', 'parallel', 'entry_only', 'qualifier_phases', 'winners', 'losers', 'from_round', 'sources',
               'from_sources', 'join_phase', 'enter_phase', 'entry_seed')),
)
TOP_RULES = (
    ('ENTRANTS', ('first_edition', 'next_entrants', 'allocation', 'participants', 'entrants', 'next_missing',
                  'direct', 'automatic', 'reserved', 'reserved_max', 'direct_total', 'direct_ranks', 'pool',
                  'entry_by_rank', 'fallback_rank', 'reallocate', 'alt_competition', 'champion_competition', 'expected_count', 'only_members_of', 'skip_qualified',
                  'extra_winner_competition', 'qualified', 'committed', 'committed_last')),
    ('LINKS', ('seeded_bracket',)),
    ('RANKING', ('final_ranking', 'interim', 'placements_check', 'rank_from', 'rank_to', 'ranked_playoff',
                 'ranked_playoff_definition', 'rank_tiebreak', 'rank_hi', 'rank_lo')),
    ('EDITIONS', ('expiry', 'cycle_years', 'last_year', 'start_year_offset', 'family', 'year', 'year_offset',
                  'historical', 'pre_start', 'ct_gate')),
    ('MENU', ('viewer_button', 'viewer_region', 'viewer_region_slot', 'viewer_native_comp_id')),
    ('MOVEMENT', ('finals', 'playout', 'exchange', 'parallel_level', 'regional_exchange', 'promotion_playoff',
                  'relegate_rank', 'relegated_total', 'extra_promoted', 'promoted_per_group', 'lower_groups',
                  'upper_groups', 'routing', 'routing_policy')),
    ('MATCH_RULES', ('match', 'match_override')),
    ('TABLE_RULES', ('table', 'table_override', 'points', 'tiebreak', 'thresholds')),
    ('DISCIPLINE', ('player_discipline', 'discipline', 'red_matches', 'clear_yellows', 'clear_yellow_suspensions')),
)


def module_of_stage_key(key):
    for m, keys in STAGE_RULES:
        if key in keys:
            return m
    return None


def module_of_top_key(key):
    for m, keys in TOP_RULES:
        if key in keys:
            return m
    return None


def catalogue(contract=None):
    """module -> sorted leaf names, from the regenerated contract; plus uncovered leaves
    (CE reads them, no module claims them: reported, never hidden)."""
    contract = contract or ce_contract.build()
    mods, uncovered = {}, set()
    for path in contract['allPaths']:
        segs = [re.sub(r'\[[0-9]+\]', '', x) for x in path.split('.')[1:]]
        if not segs:
            continue
        m = None
        if segs[0] == 'phases' and len(segs) > 1:
            m = module_of_stage_key(segs[1])
        if m is None:
            m = module_of_top_key(segs[0]) or module_of_stage_key(segs[0])
        (mods.setdefault(m, set()).add('.'.join(segs)) if m else uncovered.add(path))
    return {k: sorted(v) for k, v in mods.items()}, sorted(uncovered)


CORE = {'TABLE': ('groups', 'meetings'), 'KNOCKOUT': ()}


_LEAVES = {}


def _read_keys():
    """Names the CE reads (the contract lists leaf names flat, not by level)."""
    if not _LEAVES:
        names = set(ce_contract.known_leaves(ce_contract.build(), 'ce_competitions.json'))
        _LEAVES.update(stage=names, top=names)
    return _LEAVES


def compose(spec, vocab=None):
    """Expand a modular spec into {'phases': [...], <competition-level fields>}. Raises ValueError."""
    stages = spec.get('stages')
    if not isinstance(stages, list) or not stages:
        raise ValueError('a tournament needs at least one stage')
    pairings = set(vocab.get('pairings', [])) if vocab else None
    out_phases = []
    for i, st in enumerate(stages):
        core = st.get('core')
        if core not in CORE:
            raise ValueError('stage %d: core must be TABLE or KNOCKOUT' % i)
        ph = {'kind': core}
        for k, v in st.items():
            if k == 'core':
                continue
            if module_of_stage_key(k) is None and k not in _read_keys()['stage'] and k not in ('name', 'status', 'note', 'missing', 'fifa'):
                raise ValueError('stage %d: key %r belongs to no module' % (i, k))
            ph[k] = v
        for need in CORE[core]:
            if need not in ph:
                raise ValueError('stage %d: a %s stage needs %r' % (i, core, need))
        if core == 'KNOCKOUT' and not (isinstance(ph.get('match'), dict) and 'legs' in ph['match']) and ph.get('pairing') != 'HISTORICAL':
            raise ValueError('stage %d: a KNOCKOUT stage needs match.legs' % i)
        if core == 'TABLE' and 'pairing' not in ph:
            raise ValueError('stage %d: a TABLE stage needs a pairing' % i)
        if 'pairing' in ph and pairings and ph['pairing'] not in pairings:
            raise ValueError('stage %d: pairing %r is not in the CE vocabulary' % (i, ph['pairing']))
        for ref in re.findall(r'"(?:winner|loser)":\s*\[(\d+)', repr(ph).replace("'", '"')):
            if not 1 <= int(ref) <= i:
                raise ValueError('stage %d: refers to stage %s, which is not an earlier stage' % (i, ref))
        sp = ph.get('source_phase')
        if sp is not None and not (isinstance(sp, int) and 1 <= sp <= i):   # 1-based, like the engine
            raise ValueError('stage %d: source_phase %r is not an earlier stage' % (i, sp))
        branches=ph.get('qualifier_phases')
        if 'entry_only' in ph and type(ph['entry_only']) is not bool:
            raise ValueError('entry_only must be boolean')
        if ph.get('entry_only') and (not i or ph.get('parallel') is not True or 'qualifier_phases' in ph or sp is not None):
            raise ValueError('independent entry requires a parallel branch')
        if 'qualifier_phases' in ph and (not isinstance(branches,list) or not branches or
                any(type(x) is not int or not 1<=x<=i for x in branches) or
                branches!=sorted(set(branches)) or sp is not None or ph.get('parallel') or ph.get('entry_only')):
            raise ValueError('qualifier_phases requires distinct completed earlier branches in order')
        out_phases.append(ph)
    out = {'phases': out_phases}
    for mod, vals in (spec.get('modules') or {}).items():
        if not isinstance(vals, dict):
            raise ValueError('module %s must be an object' % mod)
        for k, v in vals.items():
            if module_of_top_key(k) is None and k not in _read_keys()['top'] and k not in ('note', 'source', 'missing'):
                raise ValueError('module %s: key %r belongs to no module' % (mod, k))
            if k in out and out[k] != v:
                raise ValueError('module %s: %r given twice with different values' % (mod, k))
            out[k] = v
    return out


def engine_vocab():
    """What the engine accepts, read from its source (never a copy kept here): stage pairings,
    participant source kinds and host rule types. A capability added to the CE appears here by itself."""
    src = (HERE.parents[1] / 'sorgenti/src/expanded_ce_engine.c').read_text(encoding='utf-8', errors='replace')
    i = src.index('k_pairings[]')
    return {'pairings': re.findall(r'\{"([A-Z_]+)",EXP_CE_PAIR', src[i:i + 1500]),
            'sources': re.findall(r'strcmp\(t,"([A-Z_]+)"\)==0\)sp->source=', src),
            'host_rules': re.findall(r'strcmp\(ht,"([A-Z_]+)"\)==0', src)}


def parity(values):
    """CE <-> scripts parity for a normalized definition: every pairing, participant source and host
    rule the scripts emit must be accepted by the engine. Returns the list of violations."""
    v, bad = engine_vocab(), []
    for i, ph in enumerate((values.get('format') or {}).get('phases', [])):
        if ph.get('pairing') not in v['pairings']:
            bad.append('phase %d pairing %r' % (i, ph.get('pairing')))
        hr = (ph.get('host_rule') or {}).get('type')
        if hr and hr not in v['host_rules']:
            bad.append('phase %d host_rule %r' % (i, hr))
    for sp in (values.get('participants') or {}).get('next_entrants', []):
        if sp.get('source') not in v['sources']:
            bad.append('next_entrants source %r' % sp.get('source'))
    return bad


def decompose(fmt):
    """Inverse of compose for a format value {'phases': [...]}: stages with a core."""
    return {'stages': [dict({'core': p['kind']}, **{k: v for k, v in p.items() if k != 'kind'}) for p in fmt['phases']]}


def roundtrip_adopted():
    """Every adopted real definition must decompose into modules and compose back identically."""
    import json
    n = 0
    for f in sorted((HERE.parents[1] / 'docs/competition_research/packets/2627/adopted').glob('*.json')):
        fmt = json.loads(f.read_text(encoding='utf-8'))['fields']['format']['value']
        again = compose(decompose(fmt), engine_vocab())
        assert again == fmt, 'round trip differs: ' + f.name
        n += 1
    return n


def selftest():
    contract = ce_contract.build()
    mods, uncovered = catalogue(contract)
    for m in ('PAIRING', 'MATCH_RULES', 'CALENDAR', 'TABLE_STAGE', 'ENTRANTS', 'RANKING', 'EDITIONS', 'MENU', 'MOVEMENT'):
        assert mods.get(m), 'module without any CE field: ' + m
    ko = {'core': 'KNOCKOUT', 'pairing': 'BRACKET', 'match': {'legs': 1, 'penalties': 1},
          'window': {'first': '01-01', 'last': '01-10', 'weekdays': 'WED', 'rest': 3}}
    grp = {'core': 'TABLE', 'groups': 4, 'meetings': 2, 'qualify': 2, 'pairing': 'POTS'}
    spec = {'stages': [grp, ko, dict(ko, match={'legs': 2, 'penalties': 1})],
            'modules': {'entrants': {'first_edition': {'year': 2027, 'entrants': []}},
                        'editions': {'expiry': {'date': '07-01', 'year_offset': 0}}}}
    got = compose(spec, {'pairings': ['POTS', 'BRACKET']})
    assert [p['kind'] for p in got['phases']] == ['TABLE', 'KNOCKOUT', 'KNOCKOUT'] and 'expiry' in got
    for bad, msg in (({'stages': []}, 'at least one'), ({'stages': [{'core': 'RACE'}]}, 'core'),
                     ({'stages': [{'core': 'KNOCKOUT', 'pairing': 'BRACKET'}]}, 'match.legs'),
                     ({'stages': [{'core': 'TABLE', 'groups': 1, 'meetings': 1}]}, 'pairing'),
                     ({'stages': [dict(ko, pairing='TELEPORT')]}, 'vocabulary'),
                     ({'stages': [dict(ko, wormhole=1)]}, 'no module'),
                     ({'stages': [dict(ko, source_phase=3)]}, 'earlier stage')):
        try:
            compose(bad, {'pairings': ['BRACKET']})
        except ValueError as e:
            assert msg in str(e), (msg, str(e))
        else:
            raise AssertionError('invalid spec accepted: ' + msg)
    gk = {'core': 'KNOCKOUT', 'pairing': 'DRAW', 'higher_home': 1, 'draw_within_groups': True,
          'host_rule': {'type': 'LATE_ENTRANT_HOSTS'}, 'match': {'legs': 1, 'penalties': 1}}
    assert compose({'stages': [gk]}, engine_vocab())['phases'][0]['draw_within_groups'] is True
    ev = engine_vocab()
    assert {'LEAGUE_MEMBERS', 'CUP_WINNER', 'LEAGUE_RANK'} <= set(ev['sources']) and {'SECOND_DRAWN_HOSTS', 'LATE_ENTRANT_HOSTS'} <= set(ev['host_rules'])
    assert parity({'format': {'phases': [{'pairing': 'TELEPORT'}]}}) and not parity({'format': {'phases': [{'pairing': 'DRAW', 'host_rule': {'type': 'SECOND_DRAWN_HOSTS'}}]}})
    assert 'DRAW' in engine_vocab()['pairings'] and len(engine_vocab()['pairings']) == 15
    n = roundtrip_adopted()
    print('PASS blocks: %d adopted real definitions rebuilt identically from modules;' % n)
    print('PASS blocks: %d modules cover %d CE paths; %d uncovered; compose validates the stage chain'
          % (len(mods), sum(len(v) for v in mods.values()), len(uncovered)))
    return mods, uncovered


if __name__ == '__main__':
    mods, unc = selftest()
    for m, v in sorted(mods.items()):
        print('  %-12s %3d fields' % (m, len(v)))
    for u in unc[:40]:
        print('  UNCOVERED', u)
