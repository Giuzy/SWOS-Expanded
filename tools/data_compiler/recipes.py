"""State recipes and a fast check of the competition definitions, both before the engine runs.

A structure file may carry "recipes": short descriptions that become full Competition Engine definitions.
Templates: cup (drawn knockout), supercup (cup winner v league champion), tournament (drawn knockout, field
redrawn from a pool every edition, optionally every N years). `check` reports in seconds the mistakes that
otherwise only show after an engine run."""
import datetime

DAYS = 'MON,TUE,WED,THU,FRI,SAT,SUN'
ROUND_NAMES = {2: 'FINAL', 4: 'SEMIFINAL', 8: 'QUARTERFINAL'}


def window(first, last, rest=2):
    return {'first': first, 'last': last, 'weekdays': DAYS, 'rest': rest}


def match_rules(recipe):
    return dict({'bench': 7, 'subs': 5, 'windows': 3, 'halftime_free': 1, 'discipline': 0,
                 'provenance': 'GAME_TEMPLATE'}, **(recipe.get('match') or {}))


def _knockout(recipe, size):
    """Drawn rounds from `size` clubs down to the final; one date window per round."""
    rounds = []
    n = size
    while n >= 2:
        rounds.append(n)
        n //= 2
    if size < 2 or size & (size - 1):
        raise ValueError('%s: %d clubs, a drawn knockout needs 2, 4, 8, 16, 32 or 64' % (recipe['name'], size))
    dates = recipe.get('rounds') or []
    if len(dates) != len(rounds):
        raise ValueError('%s: %d rounds need %d [first, last] date pairs' % (recipe['name'], len(rounds), len(rounds)))
    legs = recipe.get('legs', 1)
    out = []
    for n, (first, last) in zip(rounds, dates):
        phase = {'kind': 'KNOCKOUT', 'name': ROUND_NAMES.get(n, 'ROUND OF %d' % n), 'pairing': 'DRAW',
                 'higher_home': 1, 'window': window(first, last),
                 'match': {'legs': legs, 'extra_time': recipe.get('extra_time', 0), 'penalties': 1}}
        if legs == 2:
            phase['match']['needs_winner'] = 1
        if n > 16:
            phase['large_round'] = True
        out.append(phase)
    return out


def _base(recipe, country):
    return {'id': recipe['id'], 'name': recipe['name'], 'country': country, 'type': 1, 'viewer_button': True,
            'match': match_rules(recipe), 'source': recipe.get('source', 'state recipe'),
            'expiry': recipe.get('expiry') or {'date': '12-31', 'year_offset': 0}}


def cup(recipe, country, year):
    clubs = recipe['clubs']
    d = _base(recipe, country)
    d['phases'] = _knockout(recipe, len(clubs))
    d['first_edition'] = {'year': year, 'entrants': [{'club': c, 'source': 'VERIFIED'} for c in clubs]}
    d['next_entrants'] = [{'source': 'LISTED', 'competition': 0, 'clubs': clubs, 'count': len(clubs)}]
    return d


def tournament(recipe, country, year):
    """A field of `size` drawn every edition from `pool`; the first edition uses `clubs`."""
    d = cup(recipe, country, year)
    pool, size = recipe['pool'], len(recipe['clubs'])
    d['next_entrants'] = [{'source': 'LISTED', 'competition': 0, 'clubs': pool, 'count': size, 'draw_sample': 1}]
    if recipe.get('every', 1) > 1:
        d['cycle_years'] = recipe['every']
    return d


def supercup(recipe, country, year):
    """Cup winner against the league champion; `champions` = the league competition ids whose winners
    qualify, `annual` the competition that carries the whole-year table."""
    d = _base(recipe, country)
    d['phases'] = [{'kind': 'KNOCKOUT', 'name': 'FINAL', 'pairing': 'LISTED',
                    'match': {'legs': 1, 'extra_time': recipe.get('extra_time', 0), 'penalties': 1},
                    'window': window(recipe['date'], recipe['date'], 0)}]
    d['first_edition'] = {'year': year, 'from_sources': True}
    ranks = [{'competition': c, 'from': 1, 'to': 1} for c in recipe['champions']]
    second = {'source': 'INTERIM_RANK', 'competition': recipe['annual'], 'season_offset': 0, 'from': 1,
              'to': len(ranks), 'fill_to': 2, 'lone_wins': True, 'only_ranks': ranks}
    d['next_entrants'] = [{'source': 'CUP_WINNER', 'competition': recipe['cup'], 'season_offset': 0}, second]
    return d


TEMPLATES = {'cup': cup, 'supercup': supercup, 'tournament': tournament}


def expand(structure, year=2026):
    """The structure with its recipes turned into ce_competitions records (existing ids win)."""
    recipes = structure.get('recipes') or []
    if not recipes:
        return structure
    parts = dict(structure.get('parts') or {})
    rows = list(parts.get('ce_competitions.json') or [])
    have = {r['id'] for r in rows}
    for recipe in recipes:
        kind = recipe.get('template')
        if kind not in TEMPLATES:
            raise ValueError('unknown template %r (use %s)' % (kind, ', '.join(sorted(TEMPLATES))))
        if recipe['id'] not in have:
            rows.append(TEMPLATES[kind](recipe, structure['number'], year))
    parts['ce_competitions.json'] = rows
    return dict(structure, parts=parts)


def _day(text):
    datetime.date(2028, int(text[:2]), int(text[3:5]))


def check(definitions, known_clubs=None, country=None):
    """-> list of problems (empty = fine). `known_clubs`: club keys of `country`."""
    bad, seen = [], set()
    for d in definitions:
        tag = '%s (%s)' % (d.get('name', '?'), d.get('id', '?'))

        def fail(text):
            bad.append('%s: %s' % (tag, text))

        if not isinstance(d.get('id'), int) or d['id'] in seen:
            fail('id mancante o ripetuto')
        seen.add(d.get('id'))
        if isinstance(d.get('id'), int) and d['id'] & 0xFF != 2:
            fail('id: il byte basso deve essere 2 (le leghe finiscono per 1)')
        first = d.get('first_edition') or {}
        entrants = first.get('entrants') or []
        if known_clubs is not None:
            for e in entrants:
                key = str(e.get('club', ''))
                head, _, ordinal = key.partition(':')
                top = max((int(k.split(':')[1]) for k in known_clubs), default=0)
                if head == str(country) and ordinal.isdigit() and not 0 < int(ordinal) <= max(top, 256):
                    fail('club inesistente %s' % key)
        phases = d.get('phases') or []
        for index, p in enumerate(phases):
            name = p.get('name') or 'fase %d' % (index + 1)
            win = p.get('window') or {}
            for side in ('first', 'last'):
                if side in win:
                    try:
                        _day(win[side])
                    except (ValueError, IndexError):
                        fail('%s: data %r non valida (MM-GG)' % (name, win[side]))
            if p.get('kind') != 'KNOCKOUT':
                continue
            pairing = p.get('pairing')
            if pairing in ('DRAW', 'SOURCES') and not p.get('higher_home'):
                fail('%s: manca higher_home' % name)
            ties = p.get('ties') or []
            entry = pairing == 'SOURCES' and any('entry_seed' in (t.get(side) or {}) for t in ties
                                                 for side in ('home', 'away'))
            if entry and len(ties) > 8 and not (p.get('large_round') or d.get('seeded_bracket')):
                fail('%s: %d sfide, serve large_round' % (name, len(ties)))
            for t in ties:
                for side in ('home', 'away'):
                    ref = t.get(side) or {}
                    if 'entry_seed' in ref and not (p.get('entry_ties') or d.get('seeded_bracket')):
                        fail('%s: entry_seed senza entry_ties' % name)
                    for kind in ('winner', 'loser'):
                        if kind in ref:
                            source = ref[kind][0]
                            if not 0 <= source < index:
                                fail('%s: %s punta alla fase %d, non precedente' % (name, kind, source))
            days = p.get('first_edition_tie_days')
            if days is not None and pairing == 'SOURCES' and len(days) not in (len(ties), 2 * len(ties)):
                fail('%s: %d date per %d sfide' % (name, len(days), len(ties)))
    return bad


def selftest():
    s = {'number': 9, 'parts': {}, 'recipes': [
        {'template': 'cup', 'id': 258, 'name': 'CUP', 'clubs': ['9:1', '9:2', '9:3', '9:4'],
         'rounds': [['03-01', '03-30'], ['05-01', '05-10']]},
        {'template': 'tournament', 'id': 514, 'name': 'REGIONAL', 'clubs': ['9:%d' % i for i in range(1, 33)],
         'pool': ['9:%d' % i for i in range(1, 49)], 'every': 2,
         'rounds': [['03-01', '03-30']] * 5},
        {'template': 'supercup', 'id': 770, 'name': 'SUPER', 'cup': 258, 'annual': 50, 'champions': [49, 50],
         'date': '12-11'}]}
    rows = expand(s)['parts']['ce_competitions.json']
    assert [r['id'] for r in rows] == [258, 514, 770] and len(rows[1]['phases']) == 5
    assert rows[1]['phases'][0]['large_round'] and rows[1]['cycle_years'] == 2
    assert check(rows) == []
    broken = dict(rows[1], id=258, phases=[dict(rows[1]['phases'][0], large_round=False, higher_home=0)])
    assert len(check([rows[0], broken])) == 2
    assert check([{'id': 1026, 'name': 'X', 'phases': [{'kind': 'KNOCKOUT', 'pairing': 'SOURCES', 'higher_home': 1,
                   'ties': [{'home': {'winner': [1, 1]}, 'away': {}}]}]}])
    try:
        expand({'number': 9, 'recipes': [{'template': 'cup', 'id': 4, 'name': 'X', 'clubs': ['9:1', '9:2', '9:3']}]})
    except ValueError:
        pass
    else:
        raise AssertionError('three clubs accepted')
    print('PASS recipes: cup, tournament, supercup and definition check')


if __name__ == '__main__':
    selftest()
