"""State recipes and a fast check of the competition definitions, both before the engine runs.

A structure file may carry "recipes": short descriptions that become full Competition Engine definitions.
Templates: cup (drawn knockout), supercup (cup winner v league champion), tournament (drawn knockout, field
redrawn from a pool every edition, optionally every N years), league (the divisions of a pyramid with promotions,
relegations, dates; Apertura and Clausura when the Apertura results are there). `check` reports in seconds the mistakes that
otherwise only show after an engine run."""
import copy
import datetime
from pathlib import Path
import json
import re
import unicodedata
import zlib

DAYS = 'MON,TUE,WED,THU,FRI,SAT,SUN'
GAME = Path(__file__).resolve().parents[2]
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
    final = {'kind': 'KNOCKOUT', 'name': 'FINAL', 'pairing': 'LISTED',
             'match': {'legs': 1, 'extra_time': recipe.get('extra_time', 0), 'penalties': 1},
             'window': recipe.get('window') or window(recipe['date'], recipe['date'], 0)}
    if recipe.get('skip_same_club'):
        final['skip_same_club'] = True
    d['phases'] = [final]
    d['first_edition'] = {'year': recipe.get('first_year', year), 'from_sources': True}
    ranks = [{'competition': c, 'from': 1, 'to': 1} for c in recipe['champions']]
    if recipe.get('runner_up'):       # the cup runner-up plays when the cup winner is also the champion
        ranks.append({'competition': recipe['cup'], 'from': 2, 'to': 2})
    second = {'source': 'INTERIM_RANK', 'competition': recipe['annual'], 'season_offset': 0, 'from': 1,
              'to': len(ranks), 'fill_to': 2, 'lone_wins': True, 'only_ranks': ranks}
    back = recipe.get('season_offset', 0)
    second['season_offset'] = back
    d['next_entrants'] = [{'source': 'CUP_WINNER', 'competition': recipe['cup'], 'season_offset': back}, second]
    return d


def league_id(country, comp, division):
    return ((country + 1) << 24) | (comp << 16) | ((division + 1) << 8) | 1


def _after(days, legs, extra, penalties):
    return {'kind': 'KNOCKOUT', 'match': {'legs': legs, 'extra_time': extra, 'penalties': penalties, 'away_goals': 0},
            'after_phase_end': {'phase': 0, 'days': days[:legs]}}


def playoff_finals(division, name):
    """{"from": 3, "to": 6}: the ranks that play for one more promotion place."""
    p = division['playoff']
    clubs = p['to'] - p['from'] + 1
    if clubs not in (2, 4, 6, 8) or p['to'] > division['teams'] or not division.get('up'):
        raise ValueError('%s: playoff con 2, 4, 6 o 8 squadre in una divisione che ha promozioni' % name)
    rounds = {2: 1, 4: 2, 6: 3, 8: 3}[clubs]
    phases = []
    for i in range(rounds):
        last = i == rounds - 1
        ph = dict(_after([7 * (i + 1), 7 * (i + 1) + 4], p.get('legs', 1), int(last), int(last)), pairing='RESEED_TABLE',
                  higher_home=1)
        if clubs == 6 and i == 0:
            ph['byes'] = 2
        ph['match']['rank_tiebreak'] = 0 if last else 1
        phases.append(ph)
    return {'qualify': p['to'], 'qualify_from': p['from'], 'promotion_playoff': True, 'provenance': 'GAME_TEMPLATE',
            'phases': phases}


def playout_block(division, name):
    """{"hi": 16, "lo": 17}: two clubs play for one of the relegation places counted in "down"."""
    p = division['playout']
    if not (0 < p['hi'] < p['lo'] <= division['teams']) or not division.get('down'):
        raise ValueError('%s: playout tra due posizioni di una divisione che ha retrocessioni' % name)
    return dict(_after([7, 14], 2, p.get('extra_time', 1), 1), rank_hi=p['hi'], rank_lo=p['lo'],
                relegated_total=division['down'], pairing='LISTED', higher_home=2, provenance='GAME_TEMPLATE')


def named_by_results(d, halves, results_of):
    """The division with "clubs" and "teams" taken from its results when the recipe does not list them."""
    source = (halves or {}).get('results') or d.get('results')
    if d.get('clubs') or not source:
        return d
    names = (halves or {}).get('names') or d.get('names') or {}
    seen = []
    for r in results_of(source):
        for x in ((r['home'], r['away']) if isinstance(r, dict) else r[1:3]):
            if x not in seen:
                seen.append(x)
    clubs = [names.get(x, x if str(x).startswith('@') else '@%s' % x) for x in sorted(seen)]
    return dict(d, clubs=clubs, teams=len(clubs))


def new_club_names(recipes_list, dossier):
    """Every club name a league recipe needs (from its lists or from its results)."""
    out = []
    for recipe in recipes_list:
        if recipe.get('template') == 'come':
            out += [c[1:] for c in recipe.get('clubs') or [] if str(c).startswith('@') and c[1:] not in out]
            continue
        if recipe.get('template') == 'fasi':
            out += [e['club'][1:] for e in recipe.get('entrants') or []
                    if str(e.get('club')).startswith('@') and e['club'][1:] not in out]
            out += [c[1:] for x in recipe.get('entry') or [] for c in x.get('clubs') or []
                    if str(c).startswith('@') and c[1:] not in out]
            continue
        if recipe.get('template') == 'coppa':
            blocks = collected(dossier or {})
            names = list(recipe.get('clubs') or [])
            if isinstance(recipe.get('groups'), list):
                names += [c for g in recipe['groups'] for c in g]
            names = [c[1:] for c in names if str(c).startswith('@')]
            rows = [r for r in blocks.get(recipe.get('results')) or [] if r['date'] and r['date'] < CUTOFF]
            if rows:
                import state_insert
                found = sorted({r[k] for r in rows for k in ('home', 'away')})
                league = {r[k] for p, block in blocks.items() if not p.startswith('sheets.') for r in block
                          for k in ('home', 'away')}
                same = state_insert.match_top_division(found, league) if league else {}
                names += [same.get(c, c) for c in found]
            names += [c for _, h, a in drawn_lists(dossier).get(recipe.get('results')) or [] for c in (h, a)]
            out += [c for c in dict.fromkeys(names) if c not in out]
            continue
        if recipe.get('template') != 'league':
            continue
        def pick(value):
            if not isinstance(value, str):
                return value
            blocks = collected(dossier or {})
            hits = [p for p in blocks if p == value or p.endswith(value)]
            return [r for r in blocks[hits[0]] if not r['date'] or r['date'] < CUTOFF] if len(hits) == 1 else []
        for i, d in enumerate(recipe.get('divisions') or []):
            d = named_by_results(d, recipe.get('apertura_clausura') if not i else None, pick)
            pool_ce = ((d.get('ce') or {}).get('pool_draw') or {}).get('pool') or []
            for c in (d.get('clubs') or []) + ['@' + str(x).lstrip('@') for x in (d.get('pool') or {}).get('clubs') or []] + list(pool_ce):
                if str(c).startswith('@') and c[1:] not in out:
                    out.append(c[1:])
    return out


def propose_league(names, dossier, finals=None, template=None, hints=None):
    """The league recipe of a pyramid built from what is already there: the collected results block of each
    division and the finals written for it. -> (recipe or None, what is missing). Nothing is invented: a division
    without results, or with groups and no written finals, is reported instead."""
    def key(text):
        return re.sub(r'[^a-z0-9]', '', plain(text))
    blocks = {p: r for p, r in collected(dossier or {}).items() if not p.startswith('sheets.')}
    finals = finals or {}
    by_key = {key(n): n for n in finals}
    divisions, missing, halves = [], [], None
    # Blocks that carry no division name (dossiers name them "ACutoffLedger", "BCutoffLedger"...) are never paired by
    # guess: they are offered in the recipe template of the questions file, with their number of clubs.
    named = {n for n in names for path in blocks if '#' not in path and key(n) in re.sub(r'[^a-z0-9]', '', path.lower())}
    by_entry = {}
    for path, rows in blocks.items():
        rows = [r for r in rows if r['date'] and r['date'] < CUTOFF]
        if '#' in path or not rows:
            continue
        clubs = {r[k] for r in rows for k in ('home', 'away')}
        top = path.split('.')[0]
        if top not in by_entry or (len(clubs), len(rows)) > by_entry[top][0]:
            by_entry[top] = ((len(clubs), len(rows)), path)
    used = {path.split('.')[0] for n in named for path in blocks if '#' not in path and key(n) in re.sub(r'[^a-z0-9]', '', path.lower())}
    # blocks that carry no division name: paired by what is known of the divisions (never by guess of order):
    # 1) the number of clubs the approved scope gives each division, 2) the clubs the game already has at each level
    hints = hints or {}
    pairing = {}
    free = {v[1]: {x for r in blocks[v[1]] for x in (r['home'], r['away'])} for k, v in by_entry.items() if k not in used}
    sizes, levels = hints.get('sizes') or [], hints.get('levels') or []
    for i, name in enumerate(names):
        if name in named or not free:
            continue
        choice = None
        if i < len(sizes) and sizes[i]:
            same = [p for p, cl in free.items() if len(cl) == sizes[i]]
            if len(same) == 1:
                choice = same[0]
        if choice is None and i < len(levels) and levels[i]:
            scored = []
            for p, cl in free.items():
                hit = sum(1 for c in cl if any(plain(c)[:10] == g[:10] for g in levels[i]))
                scored.append((hit / float(len(cl)), p))
            best = max(scored) if scored else None
            if best and best[0] >= 0.7:
                choice = best[1]
        if choice:
            pairing[name] = choice
            free.pop(choice)
    moves = hints.get('moves') or []

    def moved_by(i):
        """promotions / relegations the user decided for this division (scope "movements": [[up, down], ...])"""
        if i < len(moves) and isinstance(moves[i], (list, tuple)) and len(moves[i]) == 2:
            return {'up': moves[i][0], 'down': moves[i][1]}
        return {}
    for i, name in enumerate(names):
        found = [(len(rows), 'apertura' in path.lower(), path) for path, rows in blocks.items()
                 if '#' not in path and key(name) in re.sub(r'[^a-z0-9]', '', path.lower())]
        if not found and name in pairing:
            found = [(len(blocks[pairing[name]]), 'apertura' in pairing[name].lower(), pairing[name])]
        if not found:
            missing.append('risultati di %s' % name)
            if template is not None:        # a division with no results (not started): what the operator must fill in
                # the blocks no division name points at, with their number of clubs: the operator picks the right one
                options = ' | '.join('%s (%d club)' % (p, len(cl)) for p, cl in free.items())
                template.setdefault('divisions', []).append(dict(
                    {'name': name, 'results': ('SCEGLI UNO: ' + options) if options else 'TOGLI se non ha risultati',
                     'first': 'MM-DD', 'last': 'MM-DD', 'days': 'SUN', 'clubs': ['@CLUB']}, **moved_by(i)))
            continue
        _, apertura, path = max(found)
        rows = [r for r in blocks[path] if r['date'] and r['date'] < CUTOFF]
        written = by_key.get(key(name))
        phases = (finals.get(written) or {}).get('phases') or []
        starts = [ph['window']['first'] for ph in phases if ph.get('window')]
        end = '11-30'                                       # the regular season ends before its finals begin
        if starts:
            end = (datetime.date(2026, int(min(starts)[:2]), int(min(starts)[3:])) -
                   datetime.timedelta(days=3)).strftime('%m-%d')
        group = {}
        for r in rows:
            joined = group.get(r['home'], {r['home']}) | group.get(r['away'], {r['away']})
            for c in joined:
                group[c] = joined
        if len({frozenset(g) for g in group.values()}) > 1 and not phases:
            missing.append('fasi finali di %s (ha piu gironi)' % name)
        d = dict({'results': path, 'first': min(r['date'] for r in rows)[5:], 'last': end, 'days': 'SUN'}, **moved_by(i))
        if template is not None:
            template.setdefault('divisions', []).append(dict(d, name=name, **({'then': 'NOME FINALI'} if (
                len({frozenset(g) for g in group.values()}) > 1 and not phases) else {})))
        if not i and apertura:
            last = max(r['date'] for r in rows)[5:]
            halves = {'apertura': [d['first'], max(last, '05-31')], 'clausura': ['07-17', end], 'annual': True,
                      'results': path, 'names': {}}
            if written:
                halves['then'] = written
        elif written:
            d['then'] = written
        divisions.append(d)
    if missing or not divisions:
        return None, missing
    recipe = {'template': 'league', 'name': names[0].upper(), 'replace': True, 'divisions': divisions}
    if halves:
        recipe['apertura_clausura'] = halves
    return recipe, []


def pool_candidates(dossier):
    """Real clubs already collected for the reserve pool: the latest "poolIdentityAudit" rows, with the proposed
    replacements of unverifiable names applied."""
    keys = sorted(k for k in (dossier or {}) if k.startswith('poolIdentityAudit'))
    if not keys:
        return []
    names = [r[0] if isinstance(r, list) else r.get('name') for r in dossier[keys[-1]].get('rows') or []]
    for key in sorted(k for k in dossier if k.startswith('poolReplacementProposal')):
        swap = {x['old']: x['new'] for x in dossier[key].get('replace') or []}
        names = [swap.get(n, n) for n in names]
    return [n for n in names if n]


def engine_keys(root):
    """Every rule name the Competition Engine reads, taken from its sources: the list of its modules."""
    keys = set()
    for name in ('expanded_ce_engine.c', 'expanded_ce_rules.c', 'expanded_ce_definitions.c'):
        source = Path(root) / 'sorgenti/src' / name
        if source.is_file():
            keys.update(re.findall(r'"\$\.([A-Za-z_0-9]+)', source.read_text(encoding='utf-8', errors='replace')))
    return keys


def used_modules(root):
    """{rule name: competitions that already use it} across every definition in the game."""
    world = Path(root) / 'data_json/worlds/2627/competitions'
    definitions = []
    for name, field in (('ce_competitions.json', 'competitions'), ('league_calendar.json', 'leagues')):
        if (world / name).is_file():
            for row in json.loads((world / name).read_text(encoding='utf-8-sig')).get(field, []):
                definitions.append(row.get('native_ce_definition') or row)
    used = {}
    for d in definitions:
        owner = str(d.get('name') or d.get('id') or '?')
        for k in _rule_names(d):
            used.setdefault(k, set()).add(owner)
    return used


def _rule_names(definition):
    """The names that switch a module on: of the competition, of each phase, of its tables, match rules and tie
    sides (not the data inside them)."""
    levels = [definition, definition.get('table'), definition.get('annual_table'), definition.get('match')]
    for phase in definition.get('phases') or []:
        levels += [phase, phase.get('table'), phase.get('match'), phase.get('compose'), phase.get('seeding')]
        for tie in phase.get('ties') or []:
            if isinstance(tie, dict):
                levels += [tie.get('home'), tie.get('away')]
    return {k for level in levels if isinstance(level, dict) for k in level}


MODULE_NOTES = {
    'compose': 'gironi successivi composti dalle posizioni di quelli precedenti',
    'split': 'classifica divisa in gironi finali', 'carry': 'punti della prima fase portati avanti',
    'bonus': 'punti bonus per la posizione nella fase precedente', 'annual_table': 'classifica annuale su due meta',
    'skip_same_club': 'turno saltato se e lo stesso club', 'dead_gap': 'spareggio saltato per distacco',
    'title': 'finalisti del titolo dai vincitori di meta stagione e dalla classifica annuale',
    'campaign': 'ordine per rendimento accumulato', 'campaign_seed': 'vantaggio di casa a chi ha fatto meglio',
    'promote': 'promozioni scritte (vincitori di sfide, posti di girone)', 'relegate': 'retrocessioni scritte',
    'qualify_best': 'migliori piazzate oltre le qualificate dirette', 'seeding': 'teste di serie nel tabellone',
    'best_thirds': 'migliori terze', 'parallel': 'fasi giocate insieme', 'youth_minutes': 'minuti minimi dei giovani',
    'table_start_history': 'risultati veri gia giocati', 'pyramid_exchange': 'scambi tra divisioni con spareggi',
    'berth': 'posti nelle coppe continentali', 'next_entrants': 'chi entra nell edizione successiva'}


def module_lines(root, limit=3):
    """The catalogue written into the questions file: what exists, what it does, who already uses it."""
    used = used_modules(root)
    out = []
    for name in sorted(engine_keys(root)):
        who = sorted(used.get(name) or ())
        note = MODULE_NOTES.get(name)
        if not note and not who:
            continue
        out.append('%s%s%s' % (name, ': ' + note if note else '',
                               ' (usato in: %s%s)' % (', '.join(who[:limit]), ', ...' if len(who) > limit else '')
                               if who else ''))
    return out


def unknown_keys(phases, root):
    """Rule names of new phases that neither the engine reads nor any competition already uses: a misspelling or a
    module that does not exist, which would be silently ignored."""
    known = engine_keys(root)
    if not known:
        return []
    known |= set(used_modules(root)) | {'name', 'kind', 'note', 'comment', 'provenance'}
    return sorted(_rule_names({'phases': phases or []}) - known)


def league_modules(division, root=GAME):
    """"like": [state number, level] copies the playing modules of that division; "modules": {...} adds any other
    field of the league calendar (pyramid_exchange, rivalries, semester_exchange ...) as written."""
    out = {}
    if division.get('like'):
        path = Path(root) / 'data_json/worlds/2627/competitions/league_calendar.json'
        rows = json.loads(path.read_text(encoding='utf-8-sig'))['leagues']
        number, level = division['like']
        row = next((r for r in rows if r.get('team_number') == number and r.get('division') == level), None)
        if row is None:
            row = next((r for r in rows if r.get('team_number') == number and r.get('division') is None), None)
        if row is None:
            raise ValueError('like %s: divisione non trovata' % division['like'])
        out.update({k: copy.deepcopy(row[k]) for k in LEAGUE_MODULES if k in row})
    out.update(copy.deepcopy(division.get('modules') or {}))
    interim = out.get('interim')
    if interim is not None and not (isinstance(interim, dict) and interim.get('tiers') and interim.get('cross')):
        # in the CE "interim" is the ranking that seeds the pots of a tiered draw ({"phase","tiers","cross"}), not a
        # mid-season tournament (the Uruguayan Intermedio): without tiers and cross the definition is rejected as missing
        raise ValueError('modules.interim vuole "tiers" e "cross" (classifica che forma le fasce di un sorteggio), non e '
                         'un torneo intermedio: un torneo a meta stagione non ha ancora un modulo nel CE')
    return out


def league(recipe, country, year, dossier=None, finals=None):
    """-> {file name: [records]} for leagues.json, league_calendar.json and, with "apertura_clausura", the two
    half-season competitions. Clubs of each division go to "clubDivisions" (see expand)."""
    comp, divisions = recipe['comp_id'], recipe['divisions']

    def results_of(value):
        if isinstance(value, list):
            return [r for v in value for r in results_of(v)]
        if not isinstance(value, str):
            return value
        blocks = collected(dossier or {})
        hits = [p for p in blocks if p == value or p.endswith(value)]
        if len(hits) != 1:
            raise ValueError('%s: risultati "%s" %s nel dossier; disponibili: %s' % (
                recipe['name'], value, 'ambigui' if hits else 'non trovati', ', '.join(sorted(blocks)) or 'nessuno'))
        return [r for r in blocks[hits[0]] if not r['date'] or r['date'] < CUTOFF]
    # user 16/12/2026: never start from zero a season already being played on 1 July: its results must be there
    halves = recipe.get('apertura_clausura')
    if halves:
        if halves['clausura'][0] < '07-01':
            raise ValueError('%s: la Clausura deve cominciare dopo il 1 luglio' % recipe['name'])
        if any(d.get('playoff') or d.get('playout') for d in divisions):
            raise ValueError('%s: playoff e playout non si combinano con Apertura e Clausura' % recipe['name'])
        for i, d in enumerate(divisions):
            start = halves['apertura'][0] if not i else d['first']
            if start < '07-01' and not (halves.get('results') if not i else d.get('results')):
                raise ValueError('%s: divisione %d gia iniziata al 1 luglio: servono i risultati veri' % (recipe['name'],
                                                                                                        i + 1))
    elif any(d['first'] < '07-01' and not d.get('results') for d in divisions):
        raise ValueError('%s: campionato gia iniziato al 1 luglio: servono i risultati veri, la ricetta non basta'
                         % recipe['name'])
    # a division fed by collected results needs no club list: its clubs are the ones that played
    divisions = [named_by_results(d, halves if not i else None, results_of) for i, d in enumerate(divisions)]
    def moved(d, key, plain_count):
        more = d.get('then')
        written = d.get(key) or ((finals or {}).get(more, {}).get(key) if isinstance(more, str) else None)
        if key == 'relegate' and not written and d is divisions[0] and halves and halves.get('then'):
            written = (finals or {}).get(halves['then'], {}).get('relegate')
        return len(written) if written else plain_count

    ident = recipe.get('league_id') or '_league%d' % country
    for i, d in enumerate(divisions):
        if d.get('clubs') and 'teams' not in d:      # a division written with its clubs only: its size is their number
            d['teams'] = len(d['clubs'])
        if d.get('clubs') and len(d['clubs']) != d['teams']:
            raise ValueError('%s: divisione %d con %d club, ne servono %d' % (recipe['name'], i + 1,
                                                                            len(d['clubs']), d['teams']))
        if i and d.get('up', 0) != divisions[i - 1].get('down', 0) and not isinstance(d.get('then'), str):
            raise ValueError('%s: le promozioni dalla divisione %d (%d) non pareggiano le retrocessioni sopra (%d)'
                             % (recipe['name'], i + 1, d.get('up', 0), divisions[i - 1].get('down', 0)))
    row = {'id': ident,
           'comp': {'comp_id': comp, 'type': 0, 'team_number': country, 'begin_month': 64, 'end_month': 32,
                    'name_table_offset': recipe.get('name_table_offset', 33), 'reserved': 0, 'team_list_offset': 0,
                    'seed_reorder_flag': 0},
           'divisions_count': len(divisions), 'rounds': recipe.get('meetings', 2),
           'points_for_win': recipe.get('points', 3), 'substitutes': recipe.get('substitutes', 3),
           'max_subs': recipe.get('max_subs', 5),
           'divisions': [{'teams': d['teams'], 'promoted': moved(d, 'promote', d.get('up', 0)), 'promoted_po': 0,
                          # without written rules the reserve pool itself takes the last clubs
                          'relegated': moved(d, 'relegate', 0 if d.get('pool') else d.get('down', 0)),
                          'relegated_po': 0, 'qualifier_link_offset': 0}
                         for d in divisions]}
    calendar = []
    for i, d in enumerate(divisions):
        entry = {'id': '%s%d' % (ident, i), 'team_number': country, 'comp_id': comp, 'first_match': d['first'],
                 'last_match': d['last'], 'last_match_year_offset': int(d['last'] < d['first']),
                 'match_weekdays': d.get('days', 'SUN'), 'extra_weekdays': d.get('extra', 'WED'),
                 'min_rest_days': d.get('rest', 3), 'breaks': [], 'division': i}
        if d.get('playoff'):
            entry['finals'] = playoff_finals(d, recipe['name'])
        if d.get('playout'):
            entry['playout'] = playout_block(d, recipe['name'])
        entry.update(league_modules(d))
        calendar.append(entry)
    out = {'leagues.json': [row], 'league_calendar.json': calendar}
    if not halves and not any(d.get('results') for d in divisions):
        return out
    top, first = divisions[0], league_id(country, comp, 0)
    table = {'points': [recipe.get('points', 3), 1, 0], 'provenance': 'GAME_TEMPLATE',
             'tiebreak': recipe.get('tiebreak') or ['POINTS', 'GOAL_DIFF', 'GOALS_FOR', 'LOT']}

    def entrants(d):
        if d.get('groups'):             # groups written in the recipe (club lists, in group order)
            return [{'club': c, 'source': 'VERIFIED', 'group': gi + 1}
                    for gi, g in enumerate(d['groups']) for c in g]
        if not d.get('clubs'):
            raise ValueError('%s: con Apertura e Clausura servono i club di ogni divisione' % recipe['name'])
        return [{'club': c, 'source': 'VERIFIED', 'group': 1} for c in d['clubs']]

    def half(ident_, name, dates, meetings, d, results=None, names=None):
        more = d.get('then')                            # a name: the finals written in the country structure
        if isinstance(more, str):
            if more not in (finals or {}):
                raise ValueError('%s: fasi finali "%s" non scritte nella struttura' % (name, more))
            bad = unknown_keys(finals[more]['phases'], Path(__file__).resolve().parents[2])
            if bad:
                raise ValueError('%s: regole non presenti nel CE: %s (vedi l elenco dei moduli)' % (name,
                                                                                                  ', '.join(bad)))
            d = dict(d, then=finals[more]['phases'], qualify=finals[more].get('qualify'),
                     promote=finals[more].get('promote'), relegate=finals[more].get('relegate'),
                     first_phase=dict(d.get('first_phase') or {}, **(finals[more].get('first_phase') or {})))
        record = {'id': ident_, 'name': name, 'country': country, 'type': 0,
                  'match': match_rules(dict(recipe, match=dict(recipe.get('match') or {}, **(d.get('match') or {})))),
                  'table': table, 'phases': [{'kind': 'TABLE', 'groups': 1, 'meetings': meetings,
                                              'window': window(*dates)}],
                  'expiry': {'date': dates[1], 'year_offset': 0},
                  'first_edition': {'year': year, 'entrants': entrants(d)}}
        if results:
            record['phases'][0]['pairing'] = 'LISTED'
            block = history(results_of(results), d['clubs'], meetings, name, names)
            record['table_start_history'] = block
            if len(block['groups']) > 1:
                where = {c: i + 1 for i, g in enumerate(block['groups']) for m in g['fixtures']
                         for c in (m['home'], m['away'])}
                record['phases'][0]['groups'] = len(block['groups'])
                record['first_edition']['entrants'] = [dict(e, group=where[e['club']]) for e in
                                                       record['first_edition']['entrants']]
                if not d.get('then'):
                    raise ValueError('%s: campionato a %d gironi: servono in "then" le fasi vere che assegnano il titolo'
                                     % (name, len(block['groups'])))
        record['phases'] += d.get('then') or []          # play-offs, finals: the real rules, written as they are
        if d.get('rank_after_round'):       # the ranking after N matches per club, for other competitions to read
            record['interim'] = {'phase': 0, 'after_round': int(d['rank_after_round']),
                                 'tiers': [record['phases'][0].get('groups', 1)], 'cross': ['GROUP_POSITION']}
        for key in ('promote', 'relegate'):              # places that are not simply top or bottom of a table
            if d.get(key):
                record[key] = d[key]
        places = [t[side]['group'][1] for f in d.get('then') or [] for t in f.get('ties') or []
                  for side in ('home', 'away') if 'group' in (t.get(side) or {})]
        if d.get('qualify') or places or d.get('then'):   # how many of each group go through (2 when the next
            record['phases'][0]['qualify'] = d.get('qualify') or (max(places) if places else 2)   # phase does not ask)
        if d.get('first_phase'):        # rules of the group phase itself (meetings, qualify_best ...), as the CE reads them
            bad = unknown_keys([d['first_phase']], Path(__file__).resolve().parents[2])
            if bad:
                raise ValueError('%s: first_phase: regole non presenti nel CE: %s' % (name, ', '.join(bad)))
            record['phases'][0].update(d['first_phase'])
        extra_hist = []
        for spec in d.get('start_history') or []:      # a later phase already under way at START
            ph = int(spec['phase'])                    # 1-based phase number as written in the answers
            rows = results_of(spec['results'])
            nm = spec.get('names') or {}
            played = sorted({nm.get(r[k], r[k]) for r in rows for k in ('home', 'away') if r.get(k)})
            meetings_ph = spec.get('meetings') or record['phases'][ph - 1].get('meetings', 1)
            h = history(rows, played, meetings_ph, '%s fase %d' % (name, ph), nm)
            h['phase'] = ph - 1
            extra_hist.append(h)
        if extra_hist:
            base = record.get('table_start_history')
            record['table_start_history'] = ([base] if base else []) + extra_hist
        hist_rows = list(record.get('historical') or [])
        for spec in d.get('start_ko') or []:           # a knockout phase already played before START
            ph = int(spec['phase'])
            nm = spec.get('names') or {}
            for tie, r in enumerate(results_of(spec['results']), 1):
                row = {'club_start': True, 'pre_start': True, 'year': year, 'phase': ph, 'tie': tie,
                       'date': r['date'], 'home': nm.get(r['home'], r['home']), 'away': nm.get(r['away'], r['away']),
                       'hg': r['homeGoals'], 'ag': r['awayGoals']}
                if r.get('pens'):
                    row['pens'] = list(r['pens'])
                if r.get('et'):
                    row['et'] = True
                hist_rows.append(row)
        if hist_rows:
            record['historical'] = hist_rows
        for key, val in (d.get('ce') or {}).items():    # CE definition fields of the division (pool draw, exclusions ...)
            record[key] = val
        return record
    def paired_lower(level, d):
        """A lower division played as three paired tournaments that count together (Uruguay Segunda: Competencia in
        2 groups with its final, then the regular double round as two single rounds), sharing one annual table."""
        pr = d['paired']
        name = recipe['name'] + (' %d' % (level + 1))
        fid = league_id(country, comp, level)
        sid = (fid & ~0xFF) + 2
        f = pr['first']
        fd = f['final']
        by_name = {plain(c): c for c in d['clubs']}
        def club_of(x):
            return by_name.get(plain(x)) or (pr.get('names') or {}).get(x) or x
        final = {'kind': 'KNOCKOUT', 'name': 'FINAL', 'pairing': 'SOURCES', 'higher_home': 1, 'source_table_phase': 1,
                 'ties': [{'home': {'group': [1, 1]}, 'away': {'group': [2, 1]}}],
                 'match': {'legs': 1, 'extra_time': 0, 'penalties': 1, 'away_goals': 0},
                 'window': window(fd['window'][0], fd['window'][1], 0)}
        first_rec = half(fid, name + ' Competencia', f['dates'], f.get('meetings', 1), dict(d, then=[final]),
                         f['results'], pr.get('names'))
        first_rec['viewer_button'] = True
        if f.get('constrained_draw'):       # later editions: groups drawn under the written constraints
            bad = unknown_keys([{'constrained_draw': f['constrained_draw']}], Path(__file__).resolve().parents[2])
            if bad:
                raise ValueError('%s: constrained_draw: regole non presenti nel CE: %s' % (name, ', '.join(bad)))
            first_rec['phases'][0]['constrained_draw'] = f['constrained_draw']
        first_rec['historical'] = [{'club_start': True, 'pre_start': True, 'year': year, 'phase': 2, 'tie': 1,
                                    'date': fd['date'], 'home': _ref(club_of(fd['home'])), 'away': _ref(club_of(fd['away'])),
                                    'hg': fd['hg'], 'ag': fd['ag']}]
        fin = (finals or {}).get(pr.get('then'))
        if not fin:
            raise ValueError('%s: fasi finali "%s" non scritte nella struttura' % (name, pr.get('then')))
        for key in ('promote', 'relegate'):
            if fin.get(key):
                first_rec[key] = fin[key]
        first_rec['renew_by_ranks'] = True
        mid = pr['mid']
        mid_rec = half(cup_id(country, name + ' Primera Rueda'), name + ' Primera Rueda', mid['dates'], 1, d,
                       mid['results'], pr.get('names'))
        mid_rec['viewer_button'] = True
        mid_rec['next_entrants'] = [{'source': 'LEAGUE_MEMBERS', 'competition': fid, 'expected_count': d['teams'],
                                     'after_closed': True}]
        sec = pr['second']
        agg = half(sid, name + ' Segunda Rueda', sec['dates'], 1, dict(d, then=pr['then']), None, None)
        agg['viewer_button'] = True
        agg.pop('promote', None)
        agg.pop('relegate', None)
        agg['next_entrants'] = [{'source': 'LEAGUE_MEMBERS', 'competition': fid, 'expected_count': d['teams'],
                                 'after_closed': True}]
        agg['first_edition'] = {'year': year, 'from_sources': True}
        agg['annual_table'] = dict(table, tiebreak=pr.get('annual_tiebreak') or ['POINTS', 'GOAL_DIFF', 'GOALS_FOR', 'LOT'])
        agg['annual_mid'] = mid_rec['id']
        if pr.get('annual_average_years'):
            agg['annual_average_years'] = int(pr['annual_average_years'])
            if pr.get('average_seed'):
                calendar[level]['average_seed'] = {'competition': agg['id'], 'seed': pr['average_seed']}
        calendar[level].update(deferred_first_edition=True, native_ce_definition=first_rec)
        return [agg, mid_rec]

    if not halves:          # one season a year already under way: every division as it stands, then the rest is played
        for level, d in enumerate(divisions):
            record = half(league_id(country, comp, level),
                          recipe['name'] + (' %d' % (level + 1) if level else ''), [d['first'], d['last']],
                          d.get('meetings', recipe.get('meetings', 2)), d, d.get('results'), d.get('names'))
            if not level:
                record['viewer_button'] = True
                record['renew_same_clubs' if len(divisions) == 1 else 'renew_by_ranks'] = True
            calendar[level].update(deferred_first_edition=True, native_ce_definition=record)
        return out
    apertura = half(first, recipe['name'] + ' Apertura', halves['apertura'], halves.get('meetings', 1),
                    dict(top, **{k: halves[k] for k in ('start_history', 'start_ko') if halves.get(k)}),
                    halves.get('results'), halves.get('names'))
    apertura['viewer_button'] = True
    fin_a = (finals or {}).get(halves.get('then')) if isinstance(halves.get('then'), str) else None
    for key in ('promote', 'relegate'):     # who moves is read from the FIRST definition of the family
        if fin_a and fin_a.get(key):
            apertura[key] = fin_a[key]
    # how the family renews: same clubs for a single division, by final ranks with more divisions
    apertura['renew_same_clubs' if len(divisions) == 1 else 'renew_by_ranks'] = True
    calendar[0].update(first_match=halves['apertura'][0], last_match=halves['apertura'][1],
                       last_match_year_offset=0, deferred_first_edition=True, native_ce_definition=apertura)
    extra_records = []
    for level, d in enumerate(divisions[1:], 1):      # the engine wants the whole family described the same way
        if d.get('paired'):
            extra_records += paired_lower(level, d)
            continue
        low = half(league_id(country, comp, level), d.get('name') or '%s %d' % (recipe['name'], level + 1),
                   [d['first'], d['last']], d.get('meetings', recipe.get('meetings', 2)), d, d.get('results'),
                   d.get('names'))
        calendar[level].update(deferred_first_edition=True, native_ce_definition=low)
    second_d = dict(top, then=halves.get('then')) if halves.get('then') else dict(top)
    second_d.pop('rank_after_round', None)      # the interim snapshot belongs to the first half only
    second = half(halves.get('id') or (first & ~0xFF) + 2, recipe['name'] + ' Clausura', halves['clausura'],
                  halves.get('meetings', 1), second_d)
    second['viewer_button'] = True
    second['next_entrants'] = [{'source': 'LEAGUE_MEMBERS', 'competition': first, 'expected_count': top['teams']}]
    if halves.get('annual'):      # title, continental places and relegation on the table of the two halves together
        second['next_entrants'][0]['after_closed'] = True
        second['first_edition'] = {'year': year, 'from_sources': True}
        second['annual_table'] = dict(table, tiebreak=halves.get('annual_tiebreak') or
                                      ['POINTS', 'GOAL_DIFF', 'GOALS_FOR', 'LOT'])
    out['ce_competitions.json'] = [second] + extra_records
    if halves.get('annual_average_years'):    # multi-year average (promedios) over the annual tables
        second['annual_average_years'] = int(halves['annual_average_years'])
        if halves.get('average_seed'):
            calendar[0]['average_seed'] = {'competition': second['id'], 'seed': halves['average_seed']}
    inter = halves.get('intermedio')
    if inter:       # a third paired tournament between the halves (Uruguay): groups by the Apertura order, final, and its
        # points count in the annual table (annual_mid of the Clausura); the final carries no points
        if not halves.get('annual'):
            raise ValueError('%s: Intermedio solo con la tabella annuale (annual)' % recipe['name'])
        dates = inter.get('dates') or []
        if len(dates) != 2 or not (halves['apertura'][1] < dates[0] <= dates[1] < halves['clausura'][0]):
            raise ValueError('%s: Intermedio tra la fine dell Apertura e l inizio della Clausura (dates)' % recipe['name'])
        if not inter.get('results'):
            raise ValueError('%s: Intermedio gia iniziato al 1 luglio: servono i risultati veri (results)' % recipe['name'])
        fd = inter.get('final') or [dates[1], dates[1]]
        final = {'kind': 'KNOCKOUT', 'name': 'FINAL', 'pairing': 'SOURCES', 'higher_home': 1, 'source_table_phase': 1,
                 'ties': [{'home': {'group': [1, 1]}, 'away': {'group': [2, 1]}}],
                 'match': {'legs': 1, 'extra_time': 0, 'penalties': 1, 'away_goals': 0}, 'window': window(fd[0], fd[1], 0)}
        third = half(cup_id(country, recipe['name'] + ' Intermedio'), recipe['name'] + ' Intermedio', dates, inter.get('meetings', 1),
                     dict(top, then=[final]), inter['results'], halves.get('names'))
        third['viewer_button'] = True
        third['next_entrants'] = [{'source': 'LEAGUE_MEMBERS', 'competition': first, 'expected_count': top['teams'],
                                   'after_closed': True, 'rank_groups': True, 'rank_snake': True}]
        second['annual_mid'] = third['id']
        out['ce_competitions.json'] = [second, third] + extra_records
    return out


def plain(name):
    """A club name for matching: no accents, punctuation or legal suffixes."""
    text = unicodedata.normalize('NFKD', str(name).lstrip('@')).encode('ascii', 'ignore').decode().lower()
    return ' '.join(w for w in re.split(r'[^a-z0-9]+', text) if w and w not in ('fc', 'cf', 'sc', 'ac', 'club'))


def _match(item):
    """One collected record in any of the shapes the dossiers use, or None when it has no result."""
    if isinstance(item, list):                       # [date, home, away, home goals, away goals, ...]
        if not (len(item) >= 5 and isinstance(item[0], str) and re.match(r'20\d\d-\d\d-\d\d', item[0])
                and isinstance(item[1], str) and isinstance(item[2], str)):
            return None
        matchday = next((x for x in item[5:] if isinstance(x, str) and re.match(r'(Fecha|Round|Jornada) ?\d', x)), None)
        item = dict(zip(('date', 'home', 'away', 'hg', 'ag'), item[:5]), round=matchday)
    if not isinstance(item, dict):
        return None
    home = item.get('home', item.get('homeTeam'))
    away = item.get('away', item.get('awayTeam'))
    goals = (item.get('homeGoals', item.get('hg')), item.get('awayGoals', item.get('ag')))
    score_pair = item.get('score')
    if isinstance(score_pair, list) and len(score_pair) == 2:
        goals = tuple(score_pair)
    if type(home) is int and type(away) is int:      # clubs given by number: an explicit "names" map is needed
        home, away = '#%d' % home, '#%d' % away
    if not all(isinstance(g, int) for g in goals):
        score = re.match(r'\s*(\d+)\s*[-:–]\s*(\d+)', str(item.get('score') or ''))
        goals = (int(score.group(1)), int(score.group(2))) if score else (None, None)
    pending = str(item.get('status') or '').startswith('PENDING')     # pairing known, result not there yet
    if not (isinstance(home, str) and isinstance(away, str) and (goals[0] is not None or pending)):
        return None
    number = re.search(r'\d+', str(item.get('round') or ''))
    pens = next((item[k] for k in ('penalties', 'pens') if isinstance(item.get(k), list) and len(item[k]) == 2), None)
    extra = {}
    if pens:
        extra['pens'] = list(pens)
    if item.get('extraTime') is True or item.get('et') is True:
        extra['et'] = True
    return {**extra, 'round': int(number.group()) if number else None, 'date': str(item.get('date') or item.get('nominalArchiveDate') or '')[:10],
            'home': home, 'away': away, 'homeGoals': goals[0], 'awayGoals': goals[1],
            'part': str(item.get('group') or item.get('phase') or '')}


def collected(dossier):
    """Every list of results held in a country dossier: {path: [records]}."""
    found = {}

    def walk(o, path):
        if isinstance(o, dict):
            for k, v in o.items():
                if 'excluded' not in k.lower():
                    walk(v, path + '.' + k if path else k)
        elif isinstance(o, list) and o:
            rows = [m for m in map(_match, o) if m]
            if len(rows) >= max(4, len(o) // 2):
                found[path] = rows
                return
            for i, v in enumerate(o):
                walk(v, '%s[%d]' % (path, i))
    walk(dossier, '')
    for path, rows in list(found.items()):     # groups or phases kept in one list are offered one by one too
        parts = {r['part'] for r in rows}
        if len(parts) > 1:
            for part in sorted(parts - {''}):
                found['%s#%s' % (path, part)] = [r for r in rows if r['part'] == part]
    return found


def shape(rows):
    """What a block of results is: (clubs, matches, meetings of a complete round robin or 0, rounds numbered)."""
    clubs = {r[k] for r in rows for k in ('home', 'away')}
    pairs = {}
    for r in rows:
        key = frozenset((r['home'], r['away']))
        pairs[key] = pairs.get(key, 0) + 1
    full = len(pairs) == len(clubs) * (len(clubs) - 1) // 2 and len(set(pairs.values())) == 1
    return len(clubs), len(rows), set(pairs.values()).pop() if full else 0, all(r['round'] for r in rows)


def describe(dossier, cutoff='2026-07-01'):
    """One line per collected block, for the questions file and the operator."""
    out = []
    for path, rows in sorted(collected(dossier).items()):
        rows = [r for r in rows if not r['date'] or r['date'] < cutoff]
        if not rows:
            continue
        clubs, matches, meetings, numbered = shape(rows)
        what = ('girone completo (%d volta/e)' % meetings if meetings else 'gironi, fasi o stagione incompleta')
        out.append('%s: %d gare, %d club, %s%s' % (path, matches, clubs, what,
                                                    '' if numbered else ', giornate non numerate'))
    return out


def history(results, clubs, meetings, label, names=None, cutoff=None, groups=None):
    """The results collected up to the cutoff as the engine's "table_start_history". `results`: records
    {round, date, home, away, homeGoals, awayGoals} or [round, home, away, date, hg, ag]; `names` maps the source
    names to club keys. Only real results are written as played: the matches still to play get their pairings here
    (the engine plays them), matches of an already started round still to play are marked postponed. Clubs that only
    meet among themselves form separate groups."""
    cutoff = cutoff or CUTOFF
    by_name = {plain(c): c for c in clubs}
    # a name of the results that is no club of the division as written ("Wanderers" for "Montevideo Wanderers"):
    # paired one to one with the clubs, the same way the first division is paired (equal names first, then the only
    # look-alike, then the only one left); what is still uncertain stays unresolved and the error below names it
    written = {x for r in results for x in ((r.get('home'), r.get('away')) if isinstance(r, dict) else r[1:3])}
    loose = sorted(n for n in written if n and n not in clubs and plain(n) not in by_name and n not in (names or {}))
    if loose and clubs:
        import state_insert
        paired = state_insert.match_top_division(sorted(written), list(clubs))
        names = dict(names or {}, **{n: paired[n] for n in loose if n in paired})
    rows, round_date = [], {}
    for r in results:
        if isinstance(r, dict) and r.get('date') and r.get('round'):
            round_date[r['round']] = min(round_date.get(r['round'], r['date']), r['date'])
    for r in results:
        if isinstance(r, dict):
            r = [r.get('round'), r.get('home'), r.get('away'), r.get('date'),
                 r.get('homeGoals', r.get('hg')), r.get('awayGoals', r.get('ag'))]
        home, away = ((names or {}).get(x) or (x if x in clubs else by_name.get(plain(x), x)) for x in r[1:3])
        missing = [x for x in (home, away) if x not in clubs]
        if missing:
            raise ValueError('%s: club senza abbinamento nei risultati: %s' % (label, ', '.join(map(str, missing))))
        if r[0] and r[4] is None and r[5] is None:     # not played: the known pairing stays in its round
            rows.append({'round': int(r[0]), 'home': home, 'away': away})
            continue
        r[3] = r[3] or round_date.get(r[0])            # an awarded result has no day of its own
        if not r[0] or not r[3] or r[3] >= cutoff or r[4] is None or r[5] is None:
            raise ValueError('%s: gara senza giornata, data o risultato prima del %s: %s %s-%s'
                             % (label, cutoff, r[3], r[1], r[2]))
        rows.append({'round': int(r[0]), 'home': home, 'away': away, 'date': r[3], 'hg': int(r[4]), 'ag': int(r[5])})
    if not any('hg' in row for row in rows):
        raise ValueError('%s: nessun risultato prima del %s' % (label, cutoff))
    if groups is not None:          # groups already written (e.g. a cup group stage under way)
        parts = [list(g) for g in groups]
    else:
        group = {c: {c} for c in clubs}
        for row in rows:
            joined = group[row['home']] | group[row['away']]
            for c in joined:
                group[c] = joined
        parts = []
        for c in clubs:
            if not any(c in p for p in parts):
                parts.append([x for x in clubs if x in group[c]])
    # postponed matches: Fridays after the cutoff (two days from both the Sunday and the Wednesday of a league)
    later = [datetime.date.fromisoformat(cutoff) + datetime.timedelta(days=14), set()]
    return {'cutoff': cutoff, 'groups': [_schedule([r for r in rows if r['home'] in p], p, meetings,
                                                   '%s, girone %d' % (label, i + 1), later)
                                         for i, p in enumerate(parts)]}


def _schedule(played, clubs, meetings, label, later):
    """One group: the played rounds as they were, completed to a full round robin of `meetings` turns."""
    n = len(clubs)
    if n < 2:
        raise ValueError('%s: un solo club' % label)
    per, cycle = n // 2, (n if n % 2 else n - 1)
    rounds = [[] for _ in range(cycle * meetings)]
    for row in played:
        if not 1 <= row['round'] <= len(rounds):
            raise ValueError('%s: giornata %d oltre le %d previste' % (label, row['round'], len(rounds)))
        rounds[row['round'] - 1].append(row)
    seen = {}
    for i, done in enumerate(rounds):
        busy = [c for row in done for c in (row['home'], row['away'])]
        if len(busy) != len(set(busy)):
            raise ValueError('%s: un club due volte nella giornata %d' % (label, i + 1))
        for row in done:
            key = (i // cycle, frozenset((row['home'], row['away'])))
            if key in seen:
                raise ValueError('%s: coppia ripetuta nello stesso turno: %s - %s' % (label, row['home'], row['away']))
            seen[key] = row
    prefix = max(row['round'] for row in played if 'hg' in row)

    def orient(pair, turn):
        a, b = sorted(pair, key=clubs.index)
        for other in range(meetings):
            row = seen.get((other, pair))
            if row and other != turn:                    # reverse the known leg on alternate turns
                first = (row['home'], row['away'])
                return first if (other - turn) % 2 == 0 else (first[1], first[0])
        flip = (clubs.index(a) + clubs.index(b)) % 2
        return (b, a) if (flip + turn) % 2 else (a, b)

    for turn in range(meetings):
        block = list(range(turn * cycle, (turn + 1) * cycle))
        known = {k[1] for k in seen if k[0] == turn}
        open_rounds = [i for i in block if len(rounds[i]) < per]
        if turn and not known and all(len(rounds[i]) == per for i in range(cycle)):
            for i in block:                              # nothing played yet: the first turn, home and away swapped
                rounds[i] = [{'round': i + 1, 'home': m['away'], 'away': m['home']} for m in rounds[i - turn * cycle]]
            continue
        all_clubs = clubs + [None] if n % 2 else clubs      # an odd group: the bye is one more opponent
        size = len(all_clubs) // 2
        free = {frozenset((a, b)) for k, a in enumerate(all_clubs) for b in all_clubs[k + 1:]} - known
        if n % 2:                                           # a complete round already tells who rested
            for i in block:
                if len(rounds[i]) == per:
                    free -= {frozenset((c, None)) for c in clubs
                             if not any(c in (m['home'], m['away']) for m in rounds[i])}
        open_rounds = [i for i in block if len(rounds[i]) < per]
        busy = {i: {c for m in rounds[i] for c in (m['home'], m['away'])} for i in open_rounds}
        picked = {i: [] for i in open_rounds}
        steps = [0]

        def fill(at):
            if at == len(open_rounds):
                return True
            i = open_rounds[at]
            left = [c for c in all_clubs if c not in busy[i]]
            if not left or len(rounds[i]) + sum(None not in x for x in picked[i]) == per and n % 2 == 0:
                return fill(at + 1)
            steps[0] += 1
            if steps[0] > 400000:
                return False
            left.sort(key=lambda c: sum(1 for d in left if frozenset((c, d)) in free))
            for first in left[:1]:
                for other in left:
                    pair = frozenset((first, other))
                    if other == first or pair not in free:
                        continue
                    free.remove(pair)
                    busy[i] |= pair
                    picked[i].append(pair)
                    if fill(at):
                        return True
                    picked[i].pop()
                    busy[i] -= pair
                    free.add(pair)
            return False

        if not fill(0):
            raise ValueError('%s: le giornate giocate non si completano in un calendario regolare' % label)
        for i in open_rounds:
            for pair in picked[i]:
                if None in pair:                             # the bye: no match
                    continue
                home, away = orient(pair, turn)
                rounds[i].append({'round': i + 1, 'home': home, 'away': away})
    fixtures = []
    for i, matches in enumerate(rounds):
        for m in matches:
            if i < prefix and 'hg' not in m:
                day = later[0] + datetime.timedelta(days=(4 - later[0].weekday()) % 7)     # a Friday
                while (m['home'], day) in later[1] or (m['away'], day) in later[1]:
                    day += datetime.timedelta(days=7)
                later[1].update({(m['home'], day), (m['away'], day)})
                m = dict(m, postponed=True, date=day.isoformat())
            fixtures.append(m)
    return {'prefix_rounds': prefix, 'fixtures': fixtures, 'deductions': []}


CUTOFF = '2026-07-01'
CUTOFF_DAY_BEFORE = '06-30'
def _split_year(first, last, parts):
    """The season window of a cup shared out among its stages: `parts` = how much each stage weighs.
    -> [[first, last] MM-DD]; the CE calendar then picks the match days inside each."""
    day = lambda x: datetime.date(2026, int(x[:2]), int(x[3:]))
    a, z = day(first), day(last)
    if z <= a:
        z = z.replace(year=2027)
    total, done, out = sum(parts), 0, []
    for part in parts:
        start = a + datetime.timedelta(days=(z - a).days * done // total)
        done += part
        end = a + datetime.timedelta(days=(z - a).days * done // total - 1)
        out.append([start.strftime('%m-%d'), max(start, end).strftime('%m-%d')])
    return out


def _next_power(n):
    p = 1
    while p < n:
        p *= 2
    return p


def _cup_match(rule, size):
    legs = rule.get('legs', 1)
    if size == 2:
        legs = rule.get('final_legs', 1)
    elif size == 4:
        legs = rule.get('semifinal_legs', legs)
    out = {'legs': legs, 'extra_time': rule.get('extra_time', 0), 'penalties': 1,
           'away_goals': rule.get('away_goals', 0)}
    return out


def cup_bonus_rule(entry, points, root=GAME):
    """The cup's "league_bonus": league points the next season for its winner and finalist, given on the table of every
    division the cup takes its clubs from (on the whole-year table when the season is played in two halves).
    The league records are not touched, so it works for championships the game already has."""
    world = Path(root) / 'data_json/worlds/2627/competitions/ce_competitions.json'
    annual = set()
    if world.is_file():
        annual = {d['id'] for d in json.loads(world.read_text(encoding='utf-8-sig')).get('competitions', [])
                  if d.get('annual_table')}
    return {'points': list(points), 'table': [i for i in entry if i + 1 not in annual and i not in annual],
            'annual': [i for i in entry if i + 1 in annual]}


def cup_id(country, name):
    """The engine wants cup ids ending in 2; the same country and name always give the same one."""
    key = zlib.crc32(('%d %s' % (country, name.upper())).encode())
    if country < 127:
        return ((country + 1) << 16 | key % 0xFF00) * 256 + 2
    return (key % 0x7FFFFF) * 256 + 2


def _node(dossier, path):
    """The object holding the list at a collected path ("a.b[0].c.matches" -> a.b[0].c)."""
    node = dossier
    for part in re.findall(r'[^.\[\]]+', path.split('#')[0])[:-1]:
        node = node[int(part)] if isinstance(node, list) else node[part]
    return node if isinstance(node, dict) else {}


def propose_cup(name, dossier, leagues=()):
    """The description of a national cup from what is already collected: a sheet of the matrix holding its group
    matches, who went through in each group and the format written next to them. -> (recipe or None, missing).
    `leagues` = [(competition id, club names)] of the divisions, to know who enters the later editions."""
    blocks = collected(dossier or {})
    words = {w for w in plain(name).split() if len(w) > 3 and w not in ('copa', 'coppa', 'liga', 'cup')}

    def names_it(path):             # does the sheet call itself like the wanted cup?
        sheet = (dossier or {}).get('sheets', {}).get(path.split('.')[1].split('[')[0])
        return bool(words & set(plain(json.dumps(sheet, ensure_ascii=False)[:20000]).split()))
    found = []
    for path, rows in blocks.items():
        sheet = path.split('[')[0].upper()
        if not path.startswith('sheets.') or '#' in path or 'CUP' not in sheet or 'SUPER' in sheet:
            continue
        played = [r for r in rows if r['date'] and r['date'] < CUTOFF]
        if played:
            found.append((len(played), path, played))
    if not found:
        drawn = [p for p in drawn_lists(dossier) if p.startswith('sheets.') and 'CUP' in p.split('[')[0].upper()
                 and 'SUPER' not in p.split('[')[0].upper()]
        if len(drawn) == 1:                          # nothing played, but the first round is already drawn
            return {'template': 'coppa', 'name': name.upper(), 'results': drawn[0], 'season': ['07-01', '11-30']}, []
        return None, ['partite dei gironi di %s: scrivi la riga RICETTA coppa' % name]
    named = [f for f in found if names_it(f[1])]
    if len({f[1].split('[')[0] for f in found}) > 1 and words:
        found = named or []
        if not found:
            return None, ['quale scheda descrive %s' % name]
    _, path, rows = max(found)
    node = _node(dossier, path)
    size = {}
    for r in rows:
        size.setdefault(r['part'], set()).update((r['home'], r['away']))
    played_count = {}
    for r in rows:
        played_count[r['part']] = played_count.get(r['part'], 0) + 1
    if not all(p and played_count[p] >= len(size[p]) for p in size):          # knockout ties, not groups
        recipe = {'template': 'coppa', 'name': name.upper(), 'results': path, 'played': 'knockout',
                  'season': [min(r['date'] for r in rows)[5:], '11-30']}
        try:
            coppa(dict(recipe), 1, 2026, dossier)
        except ValueError as exc:
            return None, [str(exc)]
        # the big clubs often enter a cup after July: without all of the first division the field is not complete
        playing = {c for teams in size.values() for c in teams}
        if leagues and leagues[0][1]:
            import state_insert
            top = leagues[0][1]
            seen = set(state_insert.match_top_division(list(playing), top).values())
            if len(seen) < len(top):
                return None, ['mancano %d club della prima divisione: servono tutti i partecipanti di %s' %
                              (len(top) - len(seen), name)]
        return recipe, []
    through = {g.get('group'): len(g.get('qualified') or []) for g in node.get('groups') or []
               if isinstance(g, dict)}
    if set(through) != set(size) or not all(through.values()):
        return None, ['chi passa da ogni girone di %s' % name]
    biggest = max(map(len, size.values()))
    small = [through[g] for g in size if len(size[g]) < biggest]
    qualify = min(through.values())
    recipe = {'template': 'coppa', 'name': name.upper(), 'results': path, 'qualify': qualify,
              'season': [min(r['date'] for r in rows)[5:], '11-30']}
    if small and all(through[g] == qualify + 1 for g in size if len(size[g]) == biggest):
        recipe.update(big_extra=1, best=sum(n - qualify for n in small))
    else:
        recipe['best'] = sum(through.values()) - qualify * len(through)
    shape = node.get('format') or {}
    if shape.get('semifinalLegs'):
        recipe['semifinal_legs'] = shape['semifinalLegs']
    bonus = shape.get('bonusNextYear') or {}
    if bonus.get('winner') or bonus.get('runnerUp'):
        recipe['next_bonus'] = [bonus.get('winner') or 0, bonus.get('runnerUp') or 0]
    playing = {c for teams in size.values() for c in teams}
    import state_insert
    every = {c for _, clubs in leagues for c in clubs}
    same = set(state_insert.match_top_division(list(playing), every).values()) if every else set()
    entry = []
    for ident, clubs in leagues:
        first_teams = [c for c in clubs if not c.endswith(' B')]
        if first_teams and len(same & set(first_teams)) >= 0.8 * len(first_teams):
            out = sorted('@' + c for c in clubs if c.endswith(' B'))
            entry.append(dict({'source': 'LEAGUE_MEMBERS', 'competition': ident}, **({'exclude': out} if out else {})))
    if entry:
        recipe['entry'] = entry
    return recipe, []


def _ref(name):
    """A club written by name is resolved later (@); a club key stays as it is."""
    return name if re.match(r'\d+:\d+$', name) else '@' + name


def knockout_levels(name, rows):
    """Rounds of the knockout matches already played: -> (levels, joins). levels[n] = ties (lists of legs) of round
    n, joins = {club: the round where it first plays}."""
    ties = {}
    for r in sorted(rows, key=lambda r: r['date']):
        ties.setdefault(frozenset((r['home'], r['away'])), []).append(r)
    ordered = sorted(ties, key=lambda pair: ties[pair][0]['date'])
    level, starts = {}, {0: ties[ordered[0]][0]['date']} if ordered else {}
    for pair in ordered:            # a tie after another tie of one of its clubs is one round later
        before = [level[q] + 1 for q in level if q & pair]
        level[pair] = max(before) if before else 0
        if before:
            starts.setdefault(level[pair], ties[pair][0]['date'])
    fed = {q for q in ordered for pair in ordered if q != pair and q & pair and level[q] < level[pair]}
    week = datetime.timedelta(days=7)
    for pair in ordered:            # two clubs both entering late: the round being played on those days
        if level[pair] == 0 and pair not in fed:
            day = datetime.date.fromisoformat(ties[pair][0]['date']) + week
            level[pair] = max((n for n, first in starts.items() if datetime.date.fromisoformat(first) <= day),
                              default=0)
    levels, joins = {}, {}
    for pair in ordered:
        n = level[pair]
        levels.setdefault(n, []).append(ties[pair])
        for club in pair:
            joins[club] = min(n, joins.get(club, n))
    if sorted(levels) != list(range(len(levels))):
        raise ValueError('%s: turni gia giocati non ricostruibili dalle partite' % name)
    return levels, joins


def _played_knockout(d, recipe, rows, field):
    """Knockout rounds already played before 1 July: the real pairs become the fixed ties of those rounds and the
    results go in as history; clubs that enter later join at their round."""
    name = recipe['name']
    levels, joins = knockout_levels(name, rows)
    field = [c.lstrip('@') for c in field]
    unknown = [c for c in joins if c not in field]
    if unknown:
        raise ValueError('%s: %s non e tra i partecipanti' % (name, ', '.join(sorted(unknown)[:5])))
    for club in field:                       # listed but not seen yet: they enter after the played rounds
        joins.setdefault(club, len(levels))
    order = sorted(field, key=lambda c: (joins[c], field.index(c)))
    seed = {c: i + 1 for i, c in enumerate(order)}
    history, winners, alive, level = [], {}, 0, 0
    while level <= max(joins.values()) or level < len(levels):
        entering = [c for c in order if joins[c] == level]
        size = alive + len(entering)
        if size < 2 or size % 2:
            raise ValueError('%s: turno %d con %d squadre: mancano i club che entrano' % (name, level + 1, size))
        if level >= len(d['phases']):
            raise ValueError('%s: piu turni di quanti il tabellone ne preveda' % name)
        phase = d['phases'][level]
        legs = phase['match']['legs']
        if any(m.get('et') for ms in levels.get(level, []) for m in ms):    # this round was played with extra time
            phase['match']['extra_time'] = 1
        ties, used, placed, passed = [], set(), set(), {}

        def side(club):
            if joins[club] == level:
                placed.add(club)
                return {'entry_seed': seed[club]}
            if club not in winners:
                raise ValueError('%s: manca il turno precedente di %s' % (name, club))
            used.add(winners[club])
            return {'winner': [level - 1, winners[club]]}
        for number, matches in enumerate(levels.get(level, []), 1):
            a, b = matches[0]['home'], matches[0]['away']
            ties.append({'home': side(a), 'away': side(b)})
            total = {a: 0, b: 0}
            for leg, m in enumerate(matches, 1):
                total[m['home']] += m['homeGoals']
                total[m['away']] += m['awayGoals']
                row = {'club_start': True, 'pre_start': True, 'year': d['first_edition']['year'],
                       'phase': level + 1, 'tie': number, 'date': m['date'], 'home': _ref(m['home']),
                       'away': _ref(m['away']), 'hg': m['homeGoals'], 'ag': m['awayGoals']}
                if legs == 2:
                    row['leg'] = leg
                level_score = total[a] == total[b] if leg == legs else False
                if m.get('pens') and leg == legs:
                    row['pens'] = m['pens']
                if phase['match']['extra_time'] and leg == legs and (m.get('et') or m.get('pens')):
                    row['et'] = True
                history.append(row)
            if len(matches) == legs:
                last = matches[-1]
                if total[a] != total[b]:
                    passed[a if total[a] > total[b] else b] = number
                elif last.get('pens'):
                    passed[last['home'] if last['pens'][0] > last['pens'][1] else last['away']] = number
                else:
                    raise ValueError('%s: %s - %s in parita, manca chi e passato ai rigori' % (name, a, b))
        rest = [{'entry_seed': seed[c]} for c in entering if c not in placed]
        rest += [{'winner': [level - 1, k]} for k in range(1, alive + 1 - 0) if level and k not in used
                 and k <= prev_ties]
        ties += [{'home': rest[i], 'away': rest[i + 1]} for i in range(0, len(rest) - 1, 2)]
        phase.update(pairing='SOURCES', ties=ties)
        phase.pop('byes', None)
        done = sum(1 for h in history if h['phase'] == level + 1)
        if done and done != len(ties) * legs:  # a round cut in half by 1 July: the engine wants a date for every tie
            days = []
            for number in range(1, len(ties) + 1):
                for leg in range(1, legs + 1):
                    found = [h['date'] for h in history
                             if h['phase'] == level + 1 and h['tie'] == number and h.get('leg', 1) == leg]
                    days.append(found[0] if found else
                                (datetime.date(2026, 7, 8) + datetime.timedelta(days=7 * (leg - 1))).isoformat())
            phase['first_edition_tie_days'] = days
        winners, alive, prev_ties = passed, len(ties), len(ties)
        level += 1
    d['historical'] = history
    d['seeded_bracket'] = True             # the pairs are written ties: the engine keeps them
    d['seeded_phases'] = level             # only these rounds are fixed; the later ones are drawn
    d['first_edition']['entrants'] = [dict({'club': _ref(c), 'source': 'VERIFIED'},
                                           **({'join_phase': joins[c]} if joins[c] else {})) for c in order]
    if not recipe.get('entry'):
        d['next_entrants'] = [dict({'source': 'LISTED', 'competition': 0,
                                    'clubs': [_ref(c) for c in order if joins[c] == n],
                                    'count': sum(1 for c in order if joins[c] == n)},
                                   **({'join_phase': n} if n else {})) for n in sorted(set(joins.values()))]


def drawn_lists(dossier):
    """Pairings already drawn and not played yet: {path: [(date, home, away)]} for every list of the data whose
    matches are after the cutoff, have no result and use every club once (a whole round, power of two)."""
    found = {}

    def walk(o, path):
        if isinstance(o, dict):
            for k, v in o.items():
                walk(v, path + '.' + k if path else k)
        elif isinstance(o, list) and o:
            rows = []
            for m in o:
                if not isinstance(m, dict):
                    break
                home, away = m.get('home', m.get('homeTeam')), m.get('away', m.get('awayTeam'))
                day = str(m.get('date') or '')[:10]
                if not (isinstance(home, str) and isinstance(away, str) and day >= CUTOFF and
                        m.get('homeGoals', m.get('hg')) is None and not m.get('score')):
                    break
                rows.append((day, home, away))
            else:
                clubs = [c for r in rows for c in r[1:]]
                if len(clubs) >= 4 and len(set(clubs)) == len(clubs) and len(clubs) == _next_power(len(clubs)):
                    found[path] = rows
                    return
            for i, v in enumerate(o):
                walk(v, '%s[%d]' % (path, i))
    walk(dossier or {}, '')
    return found


def propose_supercup(name, dossier, league_competition, cup):
    """A supercup whose written rule is "cup winner against league champion". -> (recipe or None, missing)"""
    texts = []

    def walk(o, path):
        if isinstance(o, dict):
            for k, v in o.items():
                walk(v, path + '.' + k)
        elif isinstance(o, list):
            for v in o:
                walk(v, path)
        elif isinstance(o, str):
            texts.append((path, o))
    walk(dossier or {}, '')
    words = [w for w in plain(name).split() if len(w) > 4 and w != 'liga']
    mine = [(p, t) for p, t in texts if any(w in (p + ' ' + t).lower() for w in words)]
    if isinstance(cup, list):               # several cups: the one the rule names, else the national one
        said = ' '.join(t for _, t in mine).lower()
        hit = [c for c in cup if all(w in said for w in plain(c).split() if len(w) > 3)]
        cup = hit[0] if len(hit) >= 1 else (cup[0] if cup else None)
    cup_word = r'\b(cup|copa|coppa|coupe|pokal|taca|kupa)\b'
    league_word = r'\b(league|liga|campionato|championnat|campeonato|ligue|liga1|serie)\b'
    winner_word = r'(winner|champion|campe|vencedor|ganador|vincitor|titular|holder)'
    rules = [t for p, t in mine if re.search(cup_word, t, re.I) and re.search(winner_word, t, re.I) and
             re.search(league_word, t, re.I) and len(t) < 700]
    rule = ' '.join(rules) or None
    if not rule or cup is None:
        return None, ['chi gioca %s (regola scritta)' % name]
    first = 2026

    def year_of(o):
        nonlocal first
        if isinstance(o, dict):
            for k, v in o.items():
                if k == 'firstEdition' and isinstance(v, int) and v > first and any(w in json.dumps(o).lower()
                                                                                     for w in words):
                    first = v
                year_of(v)
        elif isinstance(o, list):
            for v in o:
                year_of(v)
    year_of(dossier or {})
    recipe = {'template': 'supercup', 'name': name.upper(), 'cup': cup, 'champions': [league_competition],
              'annual': league_competition, 'runner_up': bool(re.search(r'runner-?up|finalist|subcampe|finalista|perdente|losing finalist', rule, re.I))}
    if first > 2026:                  # the first one is played at the start of that year, on last year's winners
        recipe.update(first_year=first, season_offset=1, window=window('01-03', '02-28', 0))
    else:
        recipe.update(window=window('12-01', '12-31', 0))
    return recipe, []


def coppa(recipe, country, year, dossier=None):
    """One description for every cup: of a country, of clubs of a continent or of national teams.

    name, id            required
    clubs / nations     who plays the first edition (names with @, or keys); or `results`: block of matches already
                        played, from which clubs, groups and match days are taken
    entry               who enters the later editions: entrant sources; default = the same field
    groups              number of groups, or the club lists; qualify = places per group (2), best = extra places
                        for the next rank; meetings (1)
    legs, semifinal_legs, final_legs, extra_time, away_goals, neutral_final
    season              [first, last] MM-DD of the cup; group_dates / round_dates override single stages
    every, first_year   cycle (4 = World Cup, EURO ...)
    pool_draw           {"league": name of the league recipe, "count": places drawn every edition from its reserve pool,
                        "join_phase": 0}: added to `entry` (see pool_draw_entry)
    The bracket is never written: the CE draws it (group winners against runners-up when two go through)."""
    if not recipe.get('id'):
        recipe = dict(recipe, id=cup_id(country, recipe['name']))
    d = _base(recipe, country)
    national = 'nations' in recipe
    if national:
        d['participants'] = 'NATIONAL'
    blocks = collected(dossier or {})
    rows = [r for r in blocks.get(recipe.get('results')) or [] if r['date'] and r['date'] < CUTOFF]
    drawn = drawn_lists(dossier).get(recipe.get('results'))
    if drawn and not rows:                          # nothing played yet: the drawn pairs are the first round
        recipe = dict(recipe, results=None, first_year_pairs=[[h, a] for _, h, a in drawn],
                      first_year_days=sorted({d for d, _, _ in drawn}))
        if not (recipe.get('nations') or recipe.get('clubs')):
            recipe['clubs'] = ['@' + c for _, h, a in drawn for c in (h, a)]
    if recipe.get('results') and not rows:
        raise ValueError('%s: nessuna partita in %s' % (recipe['name'], recipe['results']))
    field = list(recipe.get('nations') if national else recipe.get('clubs') or [])
    groups = recipe.get('groups') or 0
    ko_played = rows if recipe.get('played') == 'knockout' else []
    if ko_played:
        rows = []
    if rows:                    # groups and clubs from the matches themselves, bigger groups first
        found = {}
        for r in rows:
            found.setdefault(r['part'], set()).update((r['home'], r['away']))
        if list(found) == [''] and not recipe.get('no_split'):
            # results with no group names: clubs that only meet among themselves are the groups (as for a league)
            parent = {}
            def root_of(x):
                while parent.setdefault(x, x) != x:
                    parent[x] = parent[parent[x]]
                    x = parent[x]
                return x
            for r in rows:
                parent[root_of(r['home'])] = root_of(r['away'])
            parts_ = {}
            for club in found['']:
                parts_.setdefault(root_of(club), set()).add(club)
            if len(parts_) > 1:
                ordered = sorted(parts_.values(), key=lambda g: (-len(g), sorted(g)[0]))
                names_ = ['GROUP %s' % chr(65 + i) for i in range(len(ordered))]
                where = {c: names_[i] for i, g in enumerate(ordered) for c in g}
                rows = [dict(r, part=where[r['home']]) for r in rows]
                found = {n: set(g) for n, g in zip(names_, ordered)}
        if '' in found:
            raise ValueError('%s: risultati senza gironi' % recipe['name'])
        order = sorted(found, key=lambda g: (-len(found[g]), g))
        recipe = dict(recipe, group_names=recipe.get('group_names') or order)
        groups = [sorted(found[g]) for g in order]
        # the same club may be written differently here and in the championships: use the championship name
        import state_insert
        league = {r[k] for p, block in blocks.items() if not p.startswith('sheets.') for r in block
                  for k in ('home', 'away')}
        same = state_insert.match_top_division([c for g in groups for c in g], league) if league else {}
        groups = [['@' + same.get(c, c) for c in g] for g in groups]
        rows = [dict(r, home=same.get(r['home'], r['home']), away=same.get(r['away'], r['away'])) for r in rows]
        field = [c for g in groups for c in g]
    elif isinstance(groups, list):
        field = [c for g in groups for c in g]
    sizes_of_rounds = None
    if ko_played:
        levels, joins = knockout_levels(recipe['name'], ko_played)
        if not field:
            field = [_ref(c) for c in sorted(joins, key=lambda c: (joins[c], c))]
        later = [c.lstrip('@') for c in field if c.lstrip('@') not in joins]
        alive, n, sizes_of_rounds = 0, 0, []
        while n < len(levels) or n <= max(joins.values()) or alive > 1:
            entering = sum(1 for c in joins if joins[c] == n) + (len(later) if n == len(levels) else 0)
            size = alive + entering
            if size < 2 or size % 2:
                raise ValueError('%s: turno %d con %d squadre: mancano i club che entrano'
                                 % (recipe['name'], n + 1, size))
            sizes_of_rounds.append(size)
            alive, n = size // 2, n + 1
    ng = len(groups) if isinstance(groups, list) else groups
    if ng and not recipe.get('entry') and len(field) < 2 * ng:
        raise ValueError('%s: %d club non bastano per %d gironi' % (recipe['name'], len(field), ng))
    count = recipe.get('size') or len(field)
    if count < 2:
        raise ValueError('%s: servono i partecipanti (clubs, nations, groups, results o size)' % recipe['name'])
    qualify = recipe.get('qualify', 2) if ng else 0
    best = recipe.get('best', 0) if ng else 0
    through = ng * qualify + best if ng else count
    # "big_extra": the bigger groups send that many more; "best" is then taken among the smaller groups only
    extra = recipe.get('big_extra', 0) if isinstance(groups, list) else 0
    big = [i + 1 for i, g in enumerate(groups) if len(g) == max(map(len, groups))] if extra else []
    through += extra * len(big)
    sizes, n = sizes_of_rounds or [], through      # clubs at the start of every knockout round
    while n > 1 and not sizes_of_rounds:
        sizes.append(n)
        n = _next_power(n) // 2
    legs = [_cup_match(recipe, _next_power(x))['legs'] for x in sizes]
    season = recipe.get('season') or ['08-01', '05-31']
    group_games = ((count + ng - 1) // ng - 1) * recipe.get('meetings', 1) if ng else 0
    slots = _split_year(season[0], season[1], ([max(group_games, 1)] if ng else []) + legs)
    # an edition whose whole window lies before the 1 July cutoff (e.g. a Supercup played in February) is already
    # history: the first edition to play is the next year's, and its entrants come from `entry` (the results of
    # the season that ends after the cutoff), never from the clubs that played the past edition
    shifted = (not rows and not ko_played and not recipe.get('results') and recipe.get('first_year') is None
               and season[0] < '07-01' and season[0] <= season[1] < '07-01')
    if shifted:
        if not recipe.get('entry') and not recipe.get('pool_draw'):
            raise ValueError('%s: edizione gia giocata prima del 1 luglio (%s-%s): la prima da giocare e la %d e i club '
                             'scritti sono quelli del %d. Scrivi "entry" con chi entra (fonti), non i club'
                             % (recipe['name'], season[0], season[1], year + 1, year))
        recipe = dict(recipe, first_year=year + 1)
    # never from zero a cup already being played on 1 July: its matches must be there
    if not rows and not ko_played and recipe.get('first_year', year) == 2026 and season[0] < '07-01':
        raise ValueError('%s: gia iniziata al 1 luglio: servono le partite vere' % recipe['name'])
    group_dates = recipe.get('group_dates') or (slots[0] if ng else None)
    round_dates = recipe.get('round_dates') or slots[1 if ng else 0:]
    if rows and not recipe.get('group_dates'):      # already under way: the groups keep their real period
        group_dates = [min(r['date'] for r in rows)[5:], CUTOFF_DAY_BEFORE]
    if len(round_dates) != len(sizes):
        raise ValueError('%s: %d turni, %d periodi' % (recipe['name'], len(sizes), len(round_dates)))
    phases = []
    if ng:
        group_phase = {'name': 'FIRST PHASE', 'kind': 'TABLE', 'groups': ng, 'meetings': recipe.get('meetings', 1),
                       'pairing': 'POTS', 'window': window(group_dates[0], group_dates[1], 0),
                       'qualify': qualify,
                       'table': recipe.get('table') or {'points': [3, 1, 0], 'provenance': 'VERIFIED',
                                                        'tiebreak': ['POINTS', 'GOAL_DIFF', 'GOALS_FOR',
                                                                     'H2H_POINTS', 'H2H_GOAL_DIFF', 'DISCIPLINE',
                                                                     'NAME']}}
        if ng > 1 and count % ng:
            group_phase['uneven_groups'] = True
        if best and not big:
            group_phase['qualify_best'] = best
        phases.append(group_phase)
    for i, (size, (first, last)) in enumerate(zip(sizes, round_dates)):
        full = _next_power(size)
        phase = {'kind': 'KNOCKOUT', 'name': ROUND_NAMES.get(full, 'ROUND OF %d' % full), 'higher_home': 1,
                 'window': window(first, last), 'match': _cup_match(recipe, full)}
        if i == 0 and ng > 1 and qualify == 2 and not best and size == full:
            phase['pairing'] = 'WINNERS_RUNNERS_DRAW'
        else:
            phase['pairing'] = 'DRAW'
        if i == 0 and big:                          # who goes through by group, then the CE draws the ties
            places = [{'group': g + 1, 'rank': r + 1} for r in range(qualify) for g in range(ng)]
            places += [{'group': g, 'rank': qualify + r + 1} for r in range(extra) for g in big]
            places += [{'best': True}] * best
            if size != full or len(places) != size:
                raise ValueError('%s: %d qualificati, un tabellone ne vuole %d' % (recipe['name'], len(places), full))
            compose = {'table_phase': 1, 'draw': True, 'groups': [places[k:k + 2] for k in range(0, size, 2)]}
            if best:
                compose['best'] = {'rank': qualify + 1, 'groups': [g + 1 for g in range(ng) if g + 1 not in big]}
            phase['compose'] = compose
            phase['pairing'] = 'LISTED'
        if size != full and not ko_played:
            phase['byes'] = full - size             # the best placed go straight to the next round
        if full > 16:
            phase['large_round'] = True
        if size == 2 and recipe.get('neutral_final', True) and phase['match']['legs'] == 1:
            phase['neutral'] = True
        phases.append(phase)
    first_ko = 1 if ng else 0
    if recipe.get('crossings'):        # fixed by the regulation: ties of the first round by group places
        names = list(recipe.get('group_names') or [])
        number = lambda g: names.index(g) + 1
        side = lambda x: {'best': True} if x == 'best' else {'group': number(x[:-1]), 'rank': int(x[-1])}
        rule = phases[first_ko]
        rule['pairing'] = 'LISTED'
        rule['compose'] = {'table_phase': 1, 'groups': [[side(a), side(b)] for a, b in recipe['crossings']]}
        if not recipe.get('every_edition'):             # real for the first edition, then drawn
            rule['compose']['later_draw'] = True
        if best:
            small = big and [g + 1 for g in range(ng) if g + 1 not in big]
            rule['compose']['best'] = {'rank': qualify + 1, 'groups': small or list(range(1, ng + 1))}
    for i, ties in enumerate(recipe.get('later_crossings') or []):   # [[winner of tie a, winner of tie b], ...]
        phase = phases[first_ko + 1 + i]
        phase.update(pairing='SOURCES', ties=[{'home': {'winner': [first_ko + i, a]},
                                              'away': {'winner': [first_ko + i, b]}} for a, b in ties])
    pairs = recipe.get('first_year_pairs')
    if not pairs and not ng:                     # listed in the data with no result: the real first round
        later = [r for r in blocks.get(recipe.get('results')) or [] if r['date'] >= CUTOFF]
        seen = [c for r in later for c in (r['home'], r['away'])]
        names = [c.lstrip('@') for c in field]
        if later and sorted(seen) == sorted(names) and not ko_played:
            pairs = [[r['home'], r['away']] for r in later]
            phases[0]['first_edition_days'] = sorted({r['date'] for r in later})
    if pairs:
        if ng or phases[0].get('byes'):
            raise ValueError('%s: accoppiamenti del primo anno solo per il primo turno di un tabellone pieno'
                             % recipe['name'])
        names = [c.lstrip('@') for c in field]
        phases[0]['first_year_pairs'] = [[names.index(a.lstrip('@')) + 1, names.index(b.lstrip('@')) + 1]
                                         for a, b in pairs]
        if recipe.get('first_year_days'):
            phases[0]['first_edition_days'] = recipe['first_year_days']
    d['phases'] = phases
    year = recipe.get('first_year', year)
    if national:
        entrants = [{'nation': x, 'source': 'VERIFIED'} for x in field]
    else:
        entrants = [{'club': c, 'source': 'VERIFIED'} for c in field]
    if isinstance(groups, list):
        of = {c: g + 1 for g, clubs in enumerate(groups) for c in clubs}
        for e in entrants:
            e['group'] = of[e.get('club') or e.get('nation')]
    d['first_edition'] = ({'year': year, 'entrants': entrants} if field and not shifted
                          else {'year': year, 'from_sources': True})
    d['next_entrants'] = recipe.get('entry') or [
        {'source': 'LISTED', 'competition': 0, 'clubs': field, 'count': len(field)}]
    if recipe.get('every', 1) > 1:
        d['cycle_years'] = recipe['every']
    if ko_played:
        _played_knockout(d, recipe, ko_played, field)
    if rows:
        d['type'] = 2                               # a cup whose group matches are already under way
        history = []
        for clubs in groups:
            names = {c.lstrip('@') for c in clubs}
            seen, fixtures = {}, []
            for r in sorted((r for r in rows if r['home'] in names and r['away'] in names),
                            key=lambda r: r['date']):
                m = r.get('round') or 1 + max(seen.get(r['home'], 0), seen.get(r['away'], 0))
                seen[r['home']] = seen[r['away']] = m
                fixtures.append({'round': m, 'home': '@' + r['home'], 'away': '@' + r['away'], 'date': r['date'],
                                 'hg': r['homeGoals'], 'ag': r['awayGoals']})
            history.append({'prefix_rounds': max((f['round'] for f in fixtures), default=0), 'deductions': [],
                            'fixtures': fixtures})
        d['table_start_history'] = {'cutoff': CUTOFF, 'groups': history}
    return d


# ----------------------------------------------------------- every competition of the game is a model
# league modules that say how a division is played without naming clubs of their country
LEAGUE_MODULES = ('match_override', 'table_override', 'calendar_rules', 'playout', 'finals', 'extra_rounds',
                  'squad_limits', 'player_discipline')
# what belongs to the season already under way or to the menus of the model, never to a copy
NOT_COPIED = ('packet_key', 'table_start_history', 'historical', 'first_edition_phase', 'viewer_parent',
              'viewer_group', 'viewer_short', 'viewer_order', 'viewer_region', 'viewer_region_slot',
              'viewer_native_comp_id', 'og_reference', 'authentic_regulation', 'missing')
PHASE_NOT_COPIED = ('first_edition_days', 'first_edition_tie_days', 'first_edition_group_days', 'first_year_pairs',
                    'first_year_days', 'alt_days', 'status_days')


def models(root=GAME):
    """{id: competition record} of every cup, supercup, tournament and qualification the game already has."""
    path = Path(root) / 'data_json/worlds/2627/competitions/ce_competitions.json'
    if not path.is_file():
        return {}
    return {d['id']: d for d in json.loads(path.read_text(encoding='utf-8-sig')).get('competitions', [])}


def find_model(wanted, root=GAME):
    """A model by id, or by name (with "country:NAME" when two states use the same name)."""
    every = models(root)
    if isinstance(wanted, int) and wanted in every:
        return every[wanted]
    country, _, name = str(wanted).rpartition(':')
    hits = [d for d in every.values() if d.get('name', '').upper() == name.upper() and
            (not country or str(d.get('country')) == country)]
    if len(hits) != 1:
        raise ValueError('modello "%s": %d competizioni con questo nome' % (wanted, len(hits)))
    return hits[0]


def come(recipe, country, year, root=GAME):
    """A copy of a competition the game already has, with all its modules (phases, tables, draws, rules, calendar),
    for other clubs. {"template":"come","model":"COPPA ITALIA","name":...,"clubs":[as many, same places],
    "map":{"old competition id": new}, "entry":[sources]} - without "clubs" the model's own field is kept."""
    model = find_model(recipe['model'], root)
    d = copy.deepcopy({k: v for k, v in model.items() if k not in NOT_COPIED})
    for phase in d.get('phases') or []:
        for k in PHASE_NOT_COPIED:
            phase.pop(k, None)
    d['name'] = recipe['name']
    d['country'] = country
    d['id'] = recipe.get('id') or cup_id(country, recipe['name'])
    d['source'] = 'copia del modello %s' % model.get('name')
    moved = {int(k): v for k, v in (recipe.get('map') or {}).items()}
    first = d.get('first_edition') or {}
    old = [e.get('club') or e.get('nation') for e in first.get('entrants') or []]
    new = recipe.get('clubs') or recipe.get('nations')
    same = {}
    if new:
        if old and len(new) != len(old):
            raise ValueError('%s: il modello %s vuole %d squadre, ne sono date %d (per un altro numero usa "coppa")'
                             % (recipe['name'], model.get('name'), len(old), len(new)))
        same = dict(zip(old, new))
        key = 'nation' if first.get('entrants') and 'nation' in first['entrants'][0] else 'club'
        d['first_edition'] = {'year': recipe.get('first_year', first.get('year', year)),
                              'entrants': [dict(e, **{key: same[e[key]], 'source': 'VERIFIED'})
                                           for e in first.get('entrants') or []]} if old else \
            {'year': recipe.get('first_year', year), 'entrants': [{key: c, 'source': 'VERIFIED'} for c in new]}
    if recipe.get('entry'):
        d['next_entrants'] = recipe['entry']
        return d
    sources = []
    for source in d.get('next_entrants') or []:
        source = dict(source)
        for k in ('competition', 'alt_competition'):
            if source.get(k) in moved:
                source[k] = moved[source[k]]
        for k in ('clubs', 'exclude'):
            if source.get(k) and same:
                missing = [c for c in source[k] if c not in same]
                if missing and k == 'clubs':
                    raise ValueError('%s: il modello ammette club che non sono nella prima edizione: scrivi "entry"'
                                     % recipe['name'])
                source[k] = [same[c] for c in source[k] if c in same]
        sources.append(source)
    if sources:
        d['next_entrants'] = sources
    return d


def model_lines(root=GAME):
    """The models listed in the questions file: name, state and how they are played."""
    out = []
    for d in sorted(models(root).values(), key=lambda d: (d.get('country', 0), d.get('name', ''))):
        shape = ' + '.join('%s%s' % ('gironi ' if p.get('kind') == 'TABLE' else '', p.get('pairing', 'eliminazione'))
                           for p in (d.get('phases') or [])[:4])
        out.append('%s:%s (%d squadre, %s)' % (d.get('country'), d.get('name'),
                                             len((d.get('first_edition') or {}).get('entrants') or []), shape))
    return out


def fasi(recipe, country, year, dossier=None):
    """A cup described phase by phase, for formats that mix many things together (parallel branches, entries by
    phase, groups with best thirds, mixed host rules): the phases are written as the CE reads them, the compiler
    only adds dates, ids and the entrants.
    {"template": "fasi", "name", "first_year", "entrants": [{"club": "@Name", "join_phase": 0, "group": 1}, ...],
     "phases": [{"kind": "TABLE"|"KNOCKOUT", ..., "dates": ["MM-DD", "MM-DD"]}, ...],
     "entry": [sources] (and/or entry_leagues / pool_draw as for "coppa")}"""
    if not recipe.get('id'):
        recipe = dict(recipe, id=cup_id(country, recipe['name']))
    d = _base(recipe, country)
    phases = []
    for i, phase in enumerate(recipe.get('phases') or []):
        phase = dict(phase)
        if phase.get('kind') not in ('TABLE', 'KNOCKOUT'):
            raise ValueError('%s: fase %d senza kind TABLE o KNOCKOUT' % (recipe['name'], i + 1))
        dates = phase.pop('dates', None)
        if dates:
            phase['window'] = window(dates[0], dates[1], phase.pop('rest', 2))
        if 'window' not in phase:
            raise ValueError('%s: fase %d "%s" senza dates' % (recipe['name'], i + 1, phase.get('name')))
        if phase['kind'] == 'TABLE' and 'table' not in phase:    # points and tie-break rules of a group phase
            phase['table'] = recipe.get('table') or {'points': [3, 1, 0], 'provenance': 'VERIFIED',
                                                     'tiebreak': ['POINTS', 'GOAL_DIFF', 'GOALS_FOR', 'H2H_POINTS',
                                                                  'H2H_GOAL_DIFF', 'DISCIPLINE', 'NAME']}
        if phase['kind'] == 'KNOCKOUT' and 'match' not in phase:
            phase['match'] = {'legs': 1, 'extra_time': 0, 'penalties': 1}
        phases.append(phase)
    if not phases:
        raise ValueError('%s: nessuna fase' % recipe['name'])
    d['phases'] = phases
    if recipe.get('results'):           # matches already played before START (group stage under way)
        def rows_of(value):
            if isinstance(value, list):
                return [r for v in value for r in rows_of(v)]
            blocks = collected(dossier or {})
            hits = [p for p in blocks if p == value or p.endswith(value)]
            if len(hits) == 1:
                return [r for r in blocks[hits[0]] if not r['date'] or r['date'] < CUTOFF]
            cur = dossier or {}                  # a sparse list of fixtures (only some played): dotted path in the dossier
            for part in value.split('.'):
                cur = cur.get(part) if isinstance(cur, dict) else None
            if isinstance(cur, list):
                played = [m for m in map(_match, cur)
                          if m and m.get('date') and m['date'] < CUTOFF and m['homeGoals'] is not None]
                if played:
                    return played
            raise ValueError('%s: risultati "%s" non trovati nel dossier' % (recipe['name'], value))
        groups = recipe.get('groups')
        clubs = [c for g in groups for c in g] if groups else list(recipe.get('clubs') or [])
        d['table_start_history'] = history(rows_of(recipe['results']), clubs, phases[0].get('meetings', 1),
                                           recipe['name'], recipe.get('names'), groups=groups)
        if phases[0].get('kind') == 'TABLE':
            d['type'] = 2                       # a cup whose group matches are already played before START
    ents = recipe.get('entrants') or []
    if recipe.get('from_sources'):      # the first edition waits for the rankings it depends on (positional entrants)
        if ents or not recipe.get('entry'):
            raise ValueError('%s: from_sources vuole "entry" e nessun partecipante scritto' % recipe['name'])
        d['first_edition'] = {'year': recipe.get('first_year', year), 'from_sources': True}
        d['next_entrants'] = recipe['entry']
        return d
    if not ents:
        raise ValueError('%s: nessun partecipante della prima edizione' % recipe['name'])
    d['first_edition'] = {'year': recipe.get('first_year', year),
                          'entrants': [dict({'source': 'VERIFIED'}, **e) for e in ents]}
    d['next_entrants'] = recipe.get('entry') or [{'source': 'LISTED', 'competition': 0, 'count': len(ents),
                                                   'clubs': [e['club'] for e in ents]}]
    return d


TEMPLATES = {'cup': cup, 'supercup': supercup, 'tournament': tournament, 'coppa': coppa, 'come': come,
             'fasi': fasi}


def league_entry(spec, country, leagues_done, cup):
    """Entrants of a cup taken from the divisions of a league recipe: {"league": name, "division": 0, "members": true}
    (all clubs of that division) or {"league": name, "division": 1, "interim_rank": [1, 8]} (places 1..8 of the ranking
    that division's definition takes after `rank_after_round` matches, or at the end of its season)."""
    name = spec.get('league')
    if name not in leagues_done:
        raise ValueError('%s: entry cita il campionato %r che non e tra le ricette' % (cup, name))
    comp, divisions = leagues_done[name][:2]
    level = spec.get('division', 0)
    if not isinstance(level, int) or not 0 <= level < len(divisions):
        raise ValueError('%s: entry: divisione %r inesistente in %s' % (cup, level, name))
    ident = league_id(country, comp, level)
    if spec.get('members'):
        entry = {'source': 'LEAGUE_MEMBERS', 'competition': ident}
    elif isinstance(spec.get('interim_rank'), list) and len(spec['interim_rank']) == 2:
        first, last = spec['interim_rank']
        if not (isinstance(first, int) and isinstance(last, int) and 1 <= first <= last <= 64):
            raise ValueError('%s: entry: interim_rank [da, a] interi' % cup)
        if not divisions[level].get('rank_after_round') and not spec.get('end_of_season'):
            raise ValueError('%s: entry: la divisione %d non ha rank_after_round (classifica dopo N giornate); '
                             'senza, scrivi end_of_season: true per la classifica finale' % (cup, level + 1))
        entry = {'source': 'INTERIM_RANK', 'competition': ident, 'from': first, 'to': last}
    else:
        raise ValueError('%s: entry: serve members o interim_rank' % cup)
    if spec.get('join_phase'):
        entry['join_phase'] = spec['join_phase']
    return entry


def pool_draw_entry(spec, country, leagues_done, cup):
    """Entrants of a cup drawn every edition from the reserve pool of a league (a module the CE already has:
    LISTED + draw_sample + not_members_of). spec = {"league": name of the league recipe, "count": places,
    "join_phase": 0, "clubs": optional names}. The field to draw from is the pool clubs and the clubs of the bottom
    division (a club relegated into the pool becomes eligible, one promoted out of it is a member and is left out);
    `not_members_of` lists every division of the league, so the draw never takes a club that plays in it."""
    name = spec.get('league')
    if name not in leagues_done:
        raise ValueError('%s: pool_draw cita il campionato %r che non e tra le ricette' % (cup, name))
    comp, divisions = leagues_done[name][:2]
    count = spec.get('count')
    if not isinstance(count, int) or count < 1:
        raise ValueError('%s: pool_draw senza count' % cup)
    last = divisions[-1]
    pool = [c.lstrip('@') for c in (last.get('pool') or {}).get('clubs') or []]
    bottom = [c.lstrip('@') for c in last.get('clubs') or []]
    field = [_ref(c) for c in (spec.get('clubs') or (pool + bottom))]
    if len(field) < count + len(bottom):
        raise ValueError('%s: pool_draw: %d club da cui estrarne %d (la divisione piu bassa ne ha %d)'
                         % (cup, len(field), count, len(bottom)))
    entry = {'source': 'LISTED', 'competition': 0, 'clubs': field, 'count': count, 'draw_sample': 1,
             'not_members_of': [league_id(country, comp, level) for level in range(len(divisions))]}
    if spec.get('join_phase'):
        entry['join_phase'] = spec['join_phase']
    return entry


def expand(structure, year=2026, existing=None, dossier=None):
    """The structure with its recipes turned into ce_competitions records (existing ids win)."""
    recipes = structure.get('recipes') or []
    finals = structure.get('finals')
    if not recipes:
        return structure
    parts = dict(structure.get('parts') or {})
    rows = list(parts.get('ce_competitions.json') or [])
    have = {r['id'] for r in rows}
    divisions = dict(structure.get('clubDivisions') or {})
    leagues_done = {}                       # league recipe name -> (comp_id, its divisions), for cups that draw from its pool
    for recipe in recipes:
        kind = recipe.get('template')
        if kind == 'league':
            if existing:        # the country already has a league record: keep its identity and header
                recipe = dict({'league_id': existing['id'], 'comp_id': existing['comp']['comp_id']}, **recipe)
            built = league(recipe, structure['number'], year, dossier, structure.get('finals'))
            leagues_done[recipe['name']] = (recipe['comp_id'], recipe['divisions'], recipe.get('apertura_clausura'))
            if existing:
                row = built['leagues.json'][0]
                row['comp'] = dict(existing['comp'])
                built['leagues.json'] = [dict(existing, **row)]
            for name, records in built.items():
                if name == 'ce_competitions.json':
                    rows += [r for r in records if r['id'] not in have]
                else:
                    parts[name] = list(parts.get(name) or []) + [r for r in records if r not in (parts.get(name) or [])]
            def pick(value):
                if not isinstance(value, str):
                    return value
                blocks = collected(dossier or {})
                hits = [p for p in blocks if p == value or p.endswith(value)]
                return blocks[hits[0]] if len(hits) == 1 else []
            for level, d in enumerate(recipe['divisions']):
                d = named_by_results(d, recipe.get('apertura_clausura') if not level else None, pick)
                divisions.update({c: level for c in d.get('clubs') or []})
                if d.get('pool'):       # reserve clubs under this division: the POOL button and the yearly swaps
                    written = (finals or {}).get(d.get('then') if isinstance(d.get('then'), str) else None, {})
                    leaving = len(written.get('relegate') or []) or d.get('down', 0)
                    names = d['pool']['clubs']
                    rule = {'country': structure['number'], 'compId': built['leagues.json'][0]['comp']['comp_id'],
                            'division': level, 'direct': max(1, min(d['pool'].get('direct', leaving), 15)),
                            'clubs': [], 'nativeClubs': ['@' + c for c in names],
                            'provenance': d['pool'].get('provenance', 'state recipe')}
                    if not 1 <= rule['direct'] <= len(names):
                        raise ValueError('%s: pool con meno club di quelli che scendono' % recipe['name'])
                    divisions.update({c: 4 for c in names})         # outside every league
                    structure = dict(structure, recipePools=list(structure.get('recipePools') or []) + [rule])
            if recipe.get('replace'):       # the country's existing league records give way to the recipe
                country, comp = structure['number'], recipe['comp_id']
                gone = {k: list(v) for k, v in (structure.get('replaces') or {}).items()}
                gone['leagues.json'] = gone.get('leagues.json', []) + [built['leagues.json'][0]['id']]
                gone['league_calendar.json'] = gone.get('league_calendar.json', []) + [
                    str((country, comp, level)) for level in [None] + list(range(len(recipe['divisions'])))]
                if built.get('ce_competitions.json'):       # the half-season tournaments of the league (Intermedio ...)
                    gone['ce_competitions.json'] = gone.get('ce_competitions.json', []) + [
                        str(r['id']) for r in built['ce_competitions.json']]
                structure = dict(structure, replaces=gone)
                # the definition file may still carry the records being replaced: the recipe's ones win
                for name, records in built.items():
                    if name == 'leagues.json':
                        parts[name] = [r for r in parts.get(name) or [] if r['id'] != records[0]['id'] or r in records]
                    elif name == 'league_calendar.json':
                        parts[name] = [r for r in parts.get(name) or []
                                       if (r.get('team_number'), r.get('comp_id')) != (country, comp) or r in records]
            continue
        if kind not in TEMPLATES:
            raise ValueError('unknown template %r (use %s, league)' % (kind, ', '.join(sorted(TEMPLATES))))
        if kind in ('coppa', 'supercup', 'come', 'fasi') and not recipe.get('id'):
            recipe = dict(recipe, id=cup_id(structure['number'], recipe['name']))
        if recipe['id'] not in have:
            if kind == 'supercup' and isinstance(recipe.get('cup'), str):     # the cup by its name
                lname, _sep, tail = recipe['cup'].partition(':')
                if tail.lower() == 'intermedio' and lname in leagues_done:     # "LEAGUE:intermedio": its third half
                    recipe = dict(recipe, cup=cup_id(structure['number'], lname + ' Intermedio'))
                else:
                    recipe = dict(recipe, cup=cup_id(structure['number'], recipe['cup']))
            if kind == 'supercup':          # leagues by the name of their recipe: their top division
                def top(x):
                    if not isinstance(x, str):
                        return x
                    if x not in leagues_done:
                        raise ValueError('%s: campionato %r non tra le ricette' % (recipe['name'], x))
                    top_id = league_id(structure['number'], leagues_done[x][0], 0)
                    # a league of two paired halves is won in the Clausura (id of the first + 2)
                    return (top_id & ~0xFF) + 2 if leagues_done[x][2] else top_id
                recipe = dict(recipe, champions=[top(c) for c in recipe.get('champions') or []],
                              annual=top(recipe.get('annual')))
            row = (TEMPLATES[kind](recipe, structure['number'], year, dossier) if kind in ('coppa', 'fasi') else
                   TEMPLATES[kind](recipe, structure['number'], year))
            if kind == 'fasi':          # entrant sources: leagues by the name of their recipe ("league", "division")
                for x in row['next_entrants']:
                    if x.get('league'):
                        if x['league'] not in leagues_done:
                            raise ValueError('%s: entry cita il campionato %r che non e tra le ricette'
                                             % (recipe['name'], x['league']))
                        comp, divisions, halves = leagues_done[x.pop('league')]
                        level = x.pop('division', 0)
                        ident = league_id(structure['number'], comp, level)
                        if x.get('source') == 'ANNUAL_AFTER_MID' and ((halves and not level) or
                                                                       (level and divisions[level].get('paired'))):
                            ident = (ident & ~0xFF) + 2            # the league with annual_mid is the second half
                        x['competition'] = ident
                    if x.get('not_members_of_leagues'):
                        x['not_members_of'] = [league_id(structure['number'], leagues_done[n][0], lv)
                                               for n, lv in x.pop('not_members_of_leagues')]
            if kind == 'fasi':          # host rule by league: leagues written by the name of their recipe
                for phase in row['phases']:
                    rule = phase.get('host_rule') or {}
                    if rule.get('leagues_by_name'):
                        listed = []
                        for x in rule.pop('leagues_by_name'):
                            if x.get('league') not in leagues_done:
                                raise ValueError('%s: host_rule cita il campionato %r che non e tra le ricette'
                                                 % (recipe['name'], x.get('league')))
                            comp = leagues_done[x['league']][0]
                            listed.append({'country': structure['number'], 'comp_id': comp,
                                           'division': x.get('division', 0), 'priority': x['priority']})
                        rule['leagues'] = listed
                bad = unknown_keys(row['phases'], GAME)
                if bad:
                    raise ValueError('%s: regole che il motore non legge: %s' % (recipe['name'], ', '.join(bad)))
            if kind in ('coppa', 'fasi') and recipe.get('entry_leagues'):     # the places that come from the league divisions
                row['next_entrants'] = [league_entry(x, structure['number'], leagues_done, recipe['name'])
                                        for x in recipe['entry_leagues']]
            if kind in ('coppa', 'fasi') and recipe.get('pool_draw') and (recipe.get('entry') or recipe.get('entry_leagues')):
                # only on top of written entrant sources: added to the default field it would count its clubs twice
                row['next_entrants'] = list(row.get('next_entrants') or []) + [
                    pool_draw_entry(recipe['pool_draw'], structure['number'], leagues_done, recipe['name'])]
            if recipe.get('replace'):       # a cup written again by the recipe takes the place of the one the game has
                gone = {k: list(v) for k, v in (structure.get('replaces') or {}).items()}
                gone['ce_competitions.json'] = gone.get('ce_competitions.json', []) + [str(row['id'])]
                structure = dict(structure, replaces=gone)
            rows.append(row)
    if rows:
        parts['ce_competitions.json'] = rows
    for recipe in recipes:                        # league points a cup gives for the next season
        if recipe.get('template') != 'coppa' or not recipe.get('next_bonus'):
            continue
        cup = next((r for r in rows if r.get('name') == recipe['name']), None)
        entry = [x['competition'] for x in (cup or {}).get('next_entrants') or [] if x['source'] == 'LEAGUE_MEMBERS']
        if entry:
            halves = {r['id'] for r in rows if r.get('annual_table')}
            for r in (parts.get('league_calendar.json') or []):
                d = r.get('native_ce_definition') or {}
                if d.get('annual_table'):
                    halves.add(d['id'])
            rule = cup_bonus_rule(entry, recipe['next_bonus'])
            rule['annual'] = [i for i in entry if i + 1 in halves] or rule['annual']
            rule['table'] = [i for i in entry if i not in rule['annual']]
            cup['league_bonus'] = rule
    out = dict(structure, parts=parts)
    if divisions:
        out['clubDivisions'] = divisions
    if structure.get('recipePools'):
        out['recipePools'] = structure['recipePools']
    return out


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
    two = {'template': 'league', 'comp_id': 99, 'name': 'LIGA', 'divisions': [
        {'teams': 4, 'down': 1, 'first': '08-01', 'last': '05-01', 'clubs': ['9:1', '9:2', '9:3', '9:4']},
        {'teams': 4, 'up': 1, 'first': '08-01', 'last': '11-30', 'clubs': ['9:5', '9:6', '9:7', '9:8']}]}
    built = expand({'number': 9, 'recipes': [two]})
    pooled = dict(two, divisions=[two['divisions'][0], dict(two['divisions'][1], down=1, pool={'clubs': ['X', 'Y']})])
    assert expand({'number': 9, 'recipes': [pooled]})['recipePools'][0]['nativeClubs'] == ['@X', '@Y']
    assert built['parts']['leagues.json'][0]['divisions'][1]['promoted'] == 1
    named = expand({'number': 9, 'recipes': [pooled, {'template': 'coppa', 'name': 'COPA', 'clubs': ['9:1', '9:2'], 'size': 2},
                                              {'template': 'supercup', 'name': 'SUPER', 'cup': 'COPA', 'champions': ['LIGA'],
                                               'annual': 'LIGA', 'first_year': 2027, 'season_offset': 1,
                                               'window': window('01-03', '02-28', 0)}]})
    sup = [r for r in named['parts']['ce_competitions.json'] if r['name'] == 'SUPER'][0]
    assert sup['next_entrants'][1]['only_ranks'][0]['competition'] == league_id(9, 99, 0) and sup['first_edition']['year'] == 2027
    drawn = expand({'number': 9, 'recipes': [pooled, {'template': 'coppa', 'name': 'COPA', 'clubs': ['9:1', '9:2'],
                                                      'size': 2, 'pool_draw': {'league': 'LIGA', 'count': 1},
                                                      'entry': [{'source': 'LISTED', 'competition': 0,
                                                                 'clubs': ['9:1', '9:2'], 'count': 2}]}]})
    src = [r for r in drawn['parts']['ce_competitions.json'] if r['name'] == 'COPA'][0]['next_entrants'][-1]
    assert src['draw_sample'] == 1 and src['count'] == 1 and len(src['not_members_of']) == 2
    assert src['not_members_of'][0] == league_id(9, 99, 0) and len(src['clubs']) == 6      # pool X, Y + the bottom four
    try:
        expand({'number': 9, 'recipes': [pooled, {'template': 'coppa', 'name': 'COPA', 'clubs': ['9:1', '9:2'], 'size': 2,
                                                  'pool_draw': {'league': 'ALTRA', 'count': 1},
                                                  'entry': [{'source': 'LISTED', 'competition': 0,
                                                             'clubs': ['9:1', '9:2'], 'count': 2}]}]})
    except ValueError:
        pass
    else:
        raise AssertionError('pool_draw on a league that is not there')
    assert built['clubDivisions']['9:3'] == 0
    res = [[1, 'a', 'b', '2026-02-01', 1, 0], [1, 'c', 'd', '2026-02-01', 2, 2], [2, 'a', 'c', '2026-02-08', 0, 0],
           [2, 'b', 'd', '2026-02-08', 1, 3], [3, 'd', 'a', '2026-02-15', 0, 1], [3, 'c', 'b', '2026-02-15', 1, 1]]
    assert history(res, ['a', 'b', 'c', 'd'], 1, 't')['groups'][0]['prefix_rounds'] == 3
    doss = {'x': {'matches': [{'round': 'Fecha %d' % r[0], 'date': r[3], 'home': r[1].upper() + ' FC', 'away': r[2].upper() + ' FC',
                               'score': [r[4], r[5]]} for r in res]}}
    rows = collected(doss)['x.matches']
    assert shape(rows)[2:] == (1, True) and len(history(rows, ['@a', '@b', '@c', '@d'], 1, 't')['groups']) == 1
    half = history(res[:3], ['a', 'b', 'c', 'd'], 2, 't')['groups'][0]
    assert half['prefix_rounds'] == 2 and len(half['fixtures']) == 12
    assert sum('hg' in m for m in half['fixtures']) == 3 and sum(bool(m.get('postponed')) for m in half['fixtures']) == 1
    ordered = [(m['home'], m['away']) for m in half['fixtures']]
    assert len(set(ordered)) == 12                                           # every home and away leg once
    pairs = history([[1, 'a', 'b', '2026-02-01', 1, 0], [1, 'c', 'd', '2026-02-01', 0, 0]], ['a', 'b', 'c', 'd'], 2, 't')
    assert [len(g['fixtures']) for g in pairs['groups']] == [2, 2]
    try:
        expand({'number': 9, 'recipes': [dict(two, divisions=[dict(two['divisions'][0], first='02-01'),
                                                             two['divisions'][1]])]})
    except ValueError:
        pass
    else:
        raise AssertionError('a season already under way accepted')
    assert new_club_names([{'template': 'league', 'divisions': [{'results': 'x.matches'}]}],
                          {'x': {'matches': [{'round': 1, 'date': '2026-05-01', 'home': 'Uno', 'away': 'Due',
                                              'score': [1, 0]}] * 4}}) == ['Due', 'Uno']
    blocks = {'x': {'liga1': {'aperturaLedger': [{'round': 1, 'date': '2026-02-01', 'home': 'A', 'away': 'B',
                                                  'score': [1, 0]}] * 4}}}
    made, lacking = propose_league(['Liga1'], blocks)
    assert not lacking and made['apertura_clausura']['clausura'] == ['07-17', '11-30']
    assert propose_league(['Liga9'], blocks) == (None, ['risultati di Liga9'])
    note = {'recopaFollowup': {'name': 'Recopa X', 'rule': 'Campeón de la Liga contra vencedor de la Copa, el finalista de la Copa si coincide'}}
    got, _ = propose_supercup('Recopa X', note, 7, 'COPA X')
    assert got and got['runner_up'] and got['champions'] == [7]
    assert propose_supercup('Recopa X', {'a': {'name': 'Recopa X', 'rule': 'a single match in January'}}, 7, 'C')[0] is None
    root = Path(__file__).resolve().parents[2]
    if engine_keys(root):
        assert unknown_keys([{'kind': 'KNOCKOUT', 'skip_same_clubs': True}], root) == ['skip_same_clubs']
        assert unknown_keys([{'kind': 'KNOCKOUT', 'skip_same_club': True, 'ties': [{'home': {'title': [1, 1]},
                                                                                'away': {'campaign': 2}}]}], root) == []
    cups = dict(two, divisions=[dict(two['divisions'][0], playout={'hi': 2, 'lo': 3}),
                                                       dict(two['divisions'][1], playoff={'from': 2, 'to': 3})])
    rows = expand({'number': 9, 'recipes': [cups]})['parts']['league_calendar.json']
    assert rows[0]['playout']['rank_lo'] == 3 and len(rows[1]['finals']['phases']) == 1
    try:
        expand({'number': 9, 'recipes': [dict(two, divisions=[two['divisions'][0], dict(two['divisions'][1], up=2)])]})
    except ValueError:
        pass
    else:
        raise AssertionError('unbalanced promotion accepted')
    print('PASS recipes: cup, tournament, supercup and definition check')


if __name__ == '__main__':
    selftest()
