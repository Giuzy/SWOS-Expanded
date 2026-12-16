"""Recipe "copy": the whole competition system of an inserted country (or one of its competitions) as the model
for another country. Whatever the game already plays can be written this way: divisions, averages, group
pyramids, play-offs, cups, supercups.

{"template":"copy","from":"PAR","clubs":[[top division names],[second],...],"extra":[pool/selection names],
 "only":["COPA PARAGUAY"]}

Clubs are replaced position by position. Real results, past points and first-year real pairings of the model are
never copied."""
import json

HISTORY = ('berth', 'table_start_history', 'historical', 'viewer_native_comp_id', 'first_year_pairs', 'first_edition_tie_days', 'youth_minutes',
           'regional_exchange', 'research_calendar_source', 'round_template')


def remap(value, source, target, clubs, missing):
    """One record with the source country's numbers, competition ids and club keys turned into the target's."""
    if isinstance(value, dict):
        out = {}
        for key, item in value.items():
            if key in HISTORY:
                continue
            if key == 'annual_seed':      # past points of the model clubs: the new clubs start from nothing
                out[key] = [dict(remap(r, source, target, clubs, missing), points=0, played=0) for r in item]
            elif key in ('country', 'team_number') and item == source:
                out[key] = target
            else:
                out[key] = remap(item, source, target, clubs, missing)
        return out
    if isinstance(value, list):
        return [remap(v, source, target, clubs, missing) for v in value]
    if isinstance(value, str):
        head, _, tail = value.partition(':')
        if head == str(source) and tail.isdigit():
            if value not in clubs:
                missing.add(value)
                return value
            return clubs[value]
        return value
    if type(value) is int and value >= 65536:
        if value >> 24 == source + 1:
            return ((target + 1) << 24) | (value & 0xFFFFFF)
        if value >> 16 in (source, source + 1):       # both numbering styles exist in the game
            return ((target + (value >> 16) - source) << 16) | (value & 0xFFFF)
    return value


def club_map(recipe, levels):
    """levels: {source key: division} -> {source key: "@target name"} in the same order."""
    order = lambda key: int(key.split(':')[1])
    given, out = recipe['clubs'], {}
    for division, names in enumerate(given):
        own = sorted((k for k, level in levels.items() if level == division), key=order)
        if len(own) != len(names):
            raise ValueError('copy %s: la divisione %d del modello ha %d club, indicati %d'
                             % (recipe['from'], division + 1, len(own), len(names)))
        out.update(zip(own, names))
    rest = sorted((k for k, level in levels.items() if level >= len(given)), key=order)
    out.update(zip(rest, recipe.get('extra') or []))
    return out


def build(recipe, target, model, levels):
    """model: the source definition file; -> ({part: [records]}, {club name: division})"""
    source = model['number']
    clubs = club_map(recipe, levels)
    only = set(recipe.get('only') or ())
    missing, parts = set(), {}
    for name, rows in model['parts'].items():
        if name not in ('leagues.json', 'league_calendar.json', 'ce_competitions.json'):
            continue
        if only:
            rows = [r for r in rows if name == 'ce_competitions.json' and r.get('name') in only]
        if rows:
            parts[name] = [remap(r, source, target, clubs, missing) for r in rows]
    if missing:
        raise ValueError('copy %s: mancano %d club (lista "extra"), per esempio %s'
                         % (recipe['from'], len(missing), ', '.join(sorted(missing)[:5])))
    if 'leagues.json' in parts:
        for row in parts['leagues.json']:
            row['id'] = '_league%d' % target
        for i, row in enumerate(parts.get('league_calendar.json', [])):
            row['id'] = '_league%d_%d' % (target, i)
    if only and only - {r.get('name') for r in parts.get('ce_competitions.json', [])}:
        raise ValueError('copy %s: competizione inesistente nel modello' % recipe['from'])
    divisions = {name: level for level, names in enumerate(recipe['clubs']) for name in names}
    return parts, ({} if only else divisions)


def selftest():
    model = {'number': 7, 'parts': {'ce_competitions.json': [
        {'id': (8 << 16) | 2, 'name': 'CUP', 'country': 7, 'table_start_history': {'x': 1},
         'first_edition': {'entrants': [{'club': '7:1'}, {'club': '7:2'}]},
         'next_entrants': [{'source': 'LEAGUE_MEMBERS', 'competition': (8 << 24) | 513}]}]}}
    recipe = {'from': 'AAA', 'clubs': [['@X', '@Y']]}
    parts, divisions = build(recipe, 9, model, {'7:1': 0, '7:2': 0})
    row = parts['ce_competitions.json'][0]
    assert row['id'] == (10 << 16) | 2 and row['country'] == 9 and 'table_start_history' not in row
    assert [e['club'] for e in row['first_edition']['entrants']] == ['@X', '@Y']
    assert row['next_entrants'][0]['competition'] == (10 << 24) | 513 and divisions == {'@X': 0, '@Y': 0}
    try:
        build({'from': 'AAA', 'clubs': [['@X']]}, 9, model, {'7:1': 0, '7:2': 0})
    except ValueError:
        pass
    else:
        raise AssertionError('wrong club count accepted')
    print('PASS copy format: ids, clubs, history dropped, counts')


if __name__ == '__main__':
    selftest()
