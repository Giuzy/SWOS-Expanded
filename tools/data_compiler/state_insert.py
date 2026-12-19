"""One country from start to end (AVVIA_IMPORTATORE.bat, choice 1), and the two files that close the gaps.

SWOS_DOMANDE_<CC>.txt (in docs/swos rose/scambio): only the missing sporting data, one ready line per question, to paste into any
agent. The filled file, saved back in the same folder, is picked up by the next run.
SWOS_GIA_FATTI_<CC>.json (in docs/swos rose/scambio): what the favourites can skip (complete squads, clubs already collected)."""
import difflib
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
for folder in (HERE, ROOT / 'tools/competition_research', ROOT / 'SWOS_Roster_Research'):
    if str(folder) not in sys.path:
        sys.path.insert(0, str(folder))
import adopt  # noqa: E402,F401  (installs the safe file writes used by the whole importer)

ANSWERS = 'docs/competition_research/gap_answers/2627'
HEADER = 'SWOS_GAP_ANSWERS_V1\t2627\t'
NEEDED = ('participants', 'format', 'regulation', 'movement', 'qualification', 'july1', 'roundDates',
          'competitionDays')
ASK = {'participants': 'elenco delle squadre partecipanti', 'format': 'formula: squadre, turni, andata e ritorno',
       'regulation': 'punti, spareggi in caso di parita, panchina e sostituzioni',
       'movement': 'promozioni e retrocessioni', 'qualification': 'chi si qualifica e a cosa',
       'july1': 'situazione al 1 luglio 2026 (classifica e risultati)', 'roundDates': 'date dei turni',
       'competitionDays': 'giorni della settimana in cui si gioca'}


EXCHANGE = 'docs/swos rose/scambio'


def answer_files(country, folder=None, root=None):
    """SWOS_DOMANDE_<CC>*.txt files from the exchange folder and from the state's LACUNE folder (plus its
    regenerated LACUNE_REGOLE.txt), oldest first."""
    if folder is not None:
        dirs = [Path(folder)]
    else:
        dirs = [Path(root or ROOT) / 'diagnostica/LOG/LACUNE' / country]   # text files live with LACUNE_CLUB/GIOCATORI
    out = []
    for d in dirs:
        if d.is_dir():
            out += list(d.glob('SWOS_DOMANDE_%s*.txt' % country))
            if (d / 'LACUNE_REGOLE.txt').is_file():
                out.append(d / 'LACUNE_REGOLE.txt')
    return sorted(set(out), key=lambda x: x.stat().st_mtime)


def downloads_folder():
    """Where the question and answer files live: a folder of the project (user 17/12/2026: everything stays in the
    repository so it can be pushed), no longer the Downloads folder."""
    folder = ROOT / EXCHANGE
    folder.mkdir(parents=True, exist_ok=True)
    return folder


# --------------------------------------------------------------- small gaps: questions for an agent, answers back
def question_rows(gap_text):
    """Missing data lines of LACUNE_COMPETIZIONI.txt -> [(target, name, field)]"""
    names, out = {}, []
    for line in gap_text.splitlines():
        parts = [p.strip() for p in line.lstrip('# ').split('|')]
        if len(parts) >= 2 and any(x.startswith('edizione') for x in parts):
            names[parts[0]] = parts[1]
        elif len(parts) >= 3 and parts[0].startswith('row:'):
            names.setdefault(parts[0], parts[0])
        if len(parts) == 4 and parts[1] in NEEDED and (parts[3] == 'DATA_MISSING_OR_UNKNOWN'
                                                       or parts[3] == 'SCOPE_OR_BINDING_REVIEW' and parts[2] == '?'):
            out.append((parts[0], names.get(parts[0], parts[0]), parts[1]))
    return out


def row_names(root, country):
    from matrix_storage import read_country
    import country_data
    rows = read_country(Path(root) / country_data.MATRIX, country)
    return {'row:%s' % r['row']: r.get('name') or r.get('competition') or 'row:%s' % r['row'] for r in rows}


def matrix_first_lines(root, country):
    """RULE (user, 18/12/2026): the matrix is ALWAYS the first source. Before any recipe, the questions file lists every
    2627 matrix row of the state with the state of each of its fields (V verified, P provisional, I incomplete) and
    where its evidence lives. A recipe element with no source in the matrix or the dossier is not written: it is asked."""
    from matrix_storage import read_country
    import country_data
    out = ['# --- MATRICE = PRIMA FONTE (regola utente 18/12): ogni elemento di una ricetta (partecipanti, tornei, parita,',
           '# promozioni, retrocessioni, qualificazioni, campo, date) deve venire dalla matrice o dal dossier che la',
           '# matrice indica. Cio che non vi compare NON si scrive: si chiede all utente. Mai assumere posizioni, campo o date.']
    try:
        rows = [r for r in read_country(Path(root) / country_data.MATRIX, country) if r.get('world') == '2627' and r.get('name')]
    except Exception:
        return out + ['#   (matrice non leggibile: chiedere all utente prima di scrivere ricette)']
    for r in rows:
        f = r.get('fields') or {}
        out.append('#   riga %s %s: %s | lacune: %s' % (r['row'], r['name'], ' '.join('%s=%s' % kv for kv in f.items()),
                                                         ', '.join(r.get('gaps') or []) or '-'))
        ev = r.get('evidenceByField') or {}
        sheets = sorted({v.get('sheet') for v in ev.values() if isinstance(v, dict) and v.get('sheet')})
        if sheets:
            out.append('#       schede: ' + '; '.join(sheets))
    return out


def collected_lines(root, country):
    """The results already collected for the state, so a recipe can point at them instead of copying them."""
    import recipes
    source = Path(root) / 'SWOS_Roster_Research/results_2627/competition_candidates' / (country + '.json')
    if not source.is_file():
        return []
    found = recipes.describe(json.loads(source.read_text(encoding='utf-8-sig')))
    if not found:
        return []
    return ['# Risultati gia raccolti (in "apertura_clausura" o in una divisione scrivi "results":"NOME BLOCCO";',
            '# le gare ancora da giocare le genera l importatore; con piu gironi aggiungi in "then" le fasi finali vere;',
            '# se i nomi non combaciano con i club aggiungi "names":{"nome fonte":"@CLUB"}):'] + \
        ['#   ' + line for line in found]


EVIDENCE_SKIP = {'cup', 'copa', 'liga', 'division', 'divisional', 'primera', 'segunda', 'campeonato', 'torneo'}


def country_files(root, country):
    """Every JSON of the project that belongs to a country: the dossier, the matrix rows, sheets, lifecycle, history,
    approvals, the state's definition and closure."""
    import os
    root = Path(root)
    out = []
    dossier = root / 'SWOS_Roster_Research/results_2627/competition_candidates' / (country + '.json')
    if dossier.is_file():
        out.append(dossier)
    base = root / 'docs/competition_research'
    for folder, dirs, files in os.walk(base):
        parts = Path(folder).relative_to(base).parts
        if parts and parts[0] in ('bulk',):
            dirs[:] = []
            continue
        for name in files:
            if name.endswith('.json') and (country in parts or name == country + '.json' or name.startswith(country + '_')
                                           or name.startswith(country + '.')):
                out.append(Path(folder) / name)
    return out


def evidence_hits(root, country, name, per=5):
    """What the project already holds about a competition, found in EVERY file of the country (not only where a
    reader expects it): [(file, path, text)] of the strings that name it, longest rule-like ones first."""
    import re
    import recipes
    words = [w for w in recipes.plain(name).split() if len(w) > 3 and w not in EVIDENCE_SKIP] or recipes.plain(name).split()
    hits, seen = [], set()

    def walk(o, path, file):
        if isinstance(o, dict):
            for k, v in o.items():
                walk(v, path + '.' + k if path else k, file)
        elif isinstance(o, list):
            for v in o:
                walk(v, path, file)
        elif isinstance(o, str) and 25 <= len(o) <= 500 and not o.startswith('http') and not any(
                x in path for x in ('cupMissing', 'leagueMissing', 'leagueTemplate')):       # not the importer's own notes
            plain_text = recipes.plain(o)
            # the competition is named in the text, or by a key of the path ("cups.Supercopa.format"): a sentence about
            # it need not repeat its full name
            keys = {recipes.plain(k) for k in re.split(r'[.\[\]]', path) if k}
            by_path = any(len(w) > 4 and w in keys for w in words)
            if (all(w in plain_text for w in words) or by_path) and o not in seen:
                seen.add(o)
                hits.append((len(o) + 40 * sum(plain_text.count(w) for w in words) - (60 if re.search(r'^\W*$', o) else 0),
                             file, path, o))
    for f in country_files(root, country):
        try:
            walk(json.loads(f.read_text(encoding='utf-8-sig')), '', f)
        except (OSError, ValueError):
            continue
    hits.sort(key=lambda h: -h[0])
    return [('%s/%s' % (h[1].parent.name, h[1].name), h[2][-60:], h[3]) for h in hits[:per]], len(country_files(root, country))


def tested_fingerprint(root):
    """The game data of the world and the game program as they are: if both are the same as at the last test that passed,
    the test has nothing new to prove."""
    import hashlib
    root = Path(root)
    h = hashlib.sha1()
    for f in sorted((root / 'data_json/worlds/2627').rglob('*')):
        if f.is_file():
            h.update(f.relative_to(root).as_posix().encode())
            h.update(f.read_bytes())
    exe = root / 'sorgenti/bin/SWOS.exe'
    if exe.is_file():
        h.update(('%d' % exe.stat().st_size).encode())
        h.update(exe.read_bytes()[:4096])
    return h.hexdigest()


def previous_league_recipe(path, saved):
    """The league RICETTA line already written in the previous questions file (the work of the agent, not accepted yet
    because something is still missing) stays, active, instead of an empty template: it is not lost when the file is
    rewritten. Otherwise the template of what is known, commented."""
    if Path(path).is_file():
        for line in Path(path).read_text(encoding='utf-8-sig').splitlines():
            if line.startswith('RICETTA '):
                try:
                    recipe = json.loads(line[len('RICETTA '):])
                except ValueError:
                    continue
                if isinstance(recipe, dict) and recipe.get('template') == 'league':
                    return ['# (la ricetta del file precedente e rimasta qui sotto, attiva: completa quello che manca)', line]
    return ['# RICETTA ' + json.dumps(saved['leagueTemplate'], ensure_ascii=False)]


def apply_pool_draws(recipes_list, structure):
    """The places a cup draws from the pool, decided by the user (scope poolDraws), are written in the cup recipe whatever
    an answer says: the league is the first league recipe, `count` the decided number. A cup that names its own
    pool_draw keeps its league and join_phase; only the count is the user's."""
    decided = (structure.get('scope') or {}).get('poolDraws') or {}
    if not decided:
        return recipes_list
    leagues = [r['name'] for r in recipes_list if r.get('template') == 'league']
    out = []
    for r in recipes_list:
        if r.get('template') == 'coppa' and r.get('name') in decided and leagues:
            r = dict(r, pool_draw=dict({'league': leagues[0], 'join_phase': 0}, **dict(r.get('pool_draw') or {},
                                                                                        count=decided[r['name']])))
        out.append(r)
    return out


def side_tournament_lines(dossier, saved):
    """A tournament in the middle of a league season found in the dossier as a block of results (name ending in
    "intermedio" / "interim", e.g. the Uruguayan Torneo Intermedio) is a third paired half of the league, like Apertura and
    Clausura: `apertura_clausura.intermedio` of the league recipe (groups from the Apertura order, final, points in the
    annual table), and the supercup of the state takes its winner (`cup` = "<LEAGUE>:intermedio"). Commented templates
    for the agent: the rule (who plays the supercup, dates) comes from a regulation."""
    import recipes
    league = (saved.get('leagueTemplate') or {}).get('name')
    supers = (saved.get('scope') or {}).get('supercoppe') or []
    out = []
    for path, rows in sorted(recipes.collected(dossier or {}).items()):
        if path.startswith('sheets.') or not re.search(r'(intermedio|interim)$', path, re.I):
            continue
        played = [r for r in rows if r.get('date') and r['date'] < recipes.CUTOFF]
        if not played:
            continue
        first = min(r['date'] for r in played)[5:]
        out.append('# nella RICETTA del campionato, dentro "apertura_clausura" (con "annual":true, "apertura", "clausura", '
                   '"results" dell Apertura e "then"): "intermedio": ' + json.dumps(
                       {'dates': [first, 'MM-DD'], 'results': path, 'final': ['MM-DD', 'MM-DD']}, ensure_ascii=False))
        for sup in supers:
            out.append('# RICETTA ' + json.dumps(
                {'template': 'supercup', 'name': sup.upper(), 'cup': '%s:intermedio' % (league or 'CAMPIONATO'),
                 'champions': [league or 'CAMPIONATO'], 'annual': league or 'CAMPIONATO', 'runner_up': True,
                 'first_year': 2027, 'season_offset': 1,
                 'window': {'first': 'MM-DD', 'last': 'MM-DD', 'weekdays': 'SUN', 'rest': 0}}, ensure_ascii=False))
    if out:
        out = ['# --- TORNEO A META STAGIONE (INTERMEDIO) E SUPERCOPPA: nel dossier c e un blocco di risultati "intermedio".',
               '# Il CE lo tratta come terza meta del campionato (come Apertura e Clausura): niente "interim" nel campionato,',
               '# e il titolo si scrive con sorgenti {"half":1|2} e {"annual":N} nelle fasi finali (riga FINALI).',
               '# Controlla nel regolamento chi gioca la supercoppa, poi togli # e completa le date MM-GG.'] + out
    return out


THEMES = {
    'formato': r'format|group|round|rueda|girone|turno|fase|phase|legs|andata|ida y vuelta|single|final',
    'promozioni/retrocessioni': r'promot|relegat|ascens|descens|promoci|retrocess|promedio',
    'qualificazioni': r'qualif|libertadores|sudamericana|access|clasific|cupo|berth',
    'spareggi/classifica': r'tiebreak|desempate|tabla|table|points|punti|criteri|h2h|goal diff',
    'calendario': r'calend|date|window|start|inicio|fecha|day|giorn|season',
    'partecipanti': r'participants|entrants|clubs|equipos|teams|squadre|partecipanti',
    'pool': r'pool|ofi|reserve',
    'panchina/regole partita': r'bench|subs|sustitu|extra time|penalt|neutral|panchina',
}
USED = {   # what the importer turns into game data, by theme, read from the definition file
    'formato': lambda r, s: bool(r),
    'promozioni/retrocessioni': lambda r, s: 'up' in r or 'down' in r or 'movements' in s,
    'qualificazioni': lambda r, s: 'next_entrants' in r or 'entry' in r or 'pool_draw' in r or 'champions' in r,
    'spareggi/classifica': lambda r, s: 'table' in r or 'annual' in r or 'finals' in s,
    'calendario': lambda r, s: 'first' in r or 'season' in r or 'window' in r,
    'partecipanti': lambda r, s: bool(r.get('clubs') or r.get('entry') or r.get('results') or r.get('pool_draw')),
    'pool': lambda r, s: 'pool' in r or 'pool_draw' in r or 'poolDraw' in s,
    'panchina/regole partita': lambda r, s: 'modules' in r,
}


def dossier_coverage(root, country):
    """For every competition of the state's scope: how many dossier sentences speak about each theme, and whether the
    state's definition (recipes, finals, scope) carries something for that theme. A theme with sentences and nothing in
    the definition is a candidate loss. -> lines. No search outside the state's own files."""
    import adopt
    path = adopt.structure_path(country, Path(root))
    structure = adopt._load(path) if path.is_file() else {}
    scope = structure.get('scope') or {}
    flat = {}
    for rec in structure.get('recipes') or []:
        flat[rec.get('name', '').lower()] = rec
        for d in rec.get('divisions') or []:
            flat[(d.get('name') or '').lower()] = dict(d, **{k: v for k, v in rec.items() if k != 'divisions'})
    lines = []
    names = list(scope.get('campionati') or []) + list(scope.get('coppe') or []) + list(scope.get('supercoppe') or [])
    for name in names:
        hits, _ = evidence_hits(root, country, name, per=400)
        rec = flat.get(name.lower()) or flat.get(name.upper().lower()) or {}
        row = []
        for theme, rx in THEMES.items():
            n = sum(1 for _f, _p, t in hits if re.search(rx, t, re.I))
            if n:
                used = USED[theme](rec, structure)
                row.append('%s %d%s' % (theme, n, '' if used else ' (NON nella definizione)'))
        lines.append('%s: %d frasi; %s' % (name, len(hits), '; '.join(row) or 'nessun tema'))
    return lines


MATRIX_FIELD_OF = {'formato': 'format', 'promozioni/retrocessioni': 'movement', 'qualificazioni': 'qualification',
                   'spareggi/classifica': 'regulation', 'calendario': 'calendar', 'partecipanti': 'participants'}


def inserted_names(root, country):
    """Competitions of the state's scope that are in the game now: a cup or supercup not reported missing, and the first
    championships as many as the game has divisions of the state."""
    import adopt
    path = adopt.structure_path(country, Path(root))
    structure = adopt._load(path) if path.is_file() else {}
    scope = structure.get('scope') or {}
    missing = ' '.join(scope_gaps(root, country, scope)) if scope else ''
    number = structure.get('number')
    levels = len(game_divisions(root, number)) if number is not None else 0
    done = list((scope.get('campionati') or [])[:levels])
    done += [n for n in (scope.get('coppe') or []) + (scope.get('supercoppe') or []) if 'manca ' + n not in missing]
    return done, structure


def mark_matrix_inserted(root, country, apply=True):
    """After the competitions are in the game, the matrix rows of those competitions record it (`gameInsertion`: date,
    definition file, matrix fields the definition carries), so the next run knows what was inserted. The V/P/I status of
    a field is research knowledge and is left as it is. Written with the official matrix storage and the journaled
    publisher of the research tools. -> (rows marked, files changed)"""
    import recipes
    import country_data
    from matrix_storage import read_matrix, plan_matrix
    from research_checkpoint import writer_lock, recover, publish
    root = Path(root)
    done, structure = inserted_names(root, country)
    if not done:
        return 0, 0
    flat = {}
    for rec in structure.get('recipes') or []:
        flat[rec.get('name', '').lower()] = rec
        for d in rec.get('divisions') or []:
            flat[(d.get('name') or '').lower()] = dict(d, **{k: v for k, v in rec.items() if k != 'divisions'})
    matrix_path = root / country_data.MATRIX
    cache = root / 'tools/competition_research/cache/strict_online'
    journal = cache / 'publication_pending.json'

    def process():
        matrix = read_matrix(matrix_path)
        marked = 0
        for row in matrix['rows']:
            ident = row.get('technicalIdentity') or {}
            if row.get('world') != '2627' or ident.get('country') != country:
                continue
            name = recipes.plain(row.get('name') or '')
            hit = next((n for n in done if all(w in name.split() for w in recipes.plain(n).split())), None)
            if not hit:
                continue
            rec = flat.get(hit.lower()) or {}
            fields = sorted(MATRIX_FIELD_OF[t] for t in MATRIX_FIELD_OF if USED[t](rec, structure))
            mark = {'importer': 'state_insert', 'competition': hit,
                    'definition': 'docs/competition_research/structures/2627/%s.json' % country, 'fieldsInGame': fields}
            if {k: v for k, v in (row.get('gameInsertion') or {}).items() if k != 'date'} == mark:
                continue
            row['gameInsertion'] = dict(mark, date=time.strftime('%Y-%m-%d'))
            marked += 1
        if not marked:
            return 0, 0
        pending = {}
        for path, data in plan_matrix(matrix_path, matrix).items():
            pending[path] = (path.read_bytes() if path.exists() else None, data)
        return marked, (publish(root, journal, pending) if apply else len(pending))
    if not apply:
        return process()
    with writer_lock(cache / 'publication.lock'):
        recover(root, journal)
        return process()


def cup_entry_issues(built, recipes_list=()):
    """For every cup of the expanded recipes: the participants of the later editions (what its entrant sources give)
    against the participants of the first edition. A cup whose later editions would not have the same number of clubs
    cannot be formed: the answer file is asked for the entrant sources. -> [text]"""
    import recipes
    parts = built.get('parts') or {}
    size = {}
    for row in parts.get('leagues.json') or []:
        comp, number = row['comp']['comp_id'], row['comp']['team_number']
        for level, d in enumerate(row.get('divisions') or []):
            ident = recipes.league_id(number, comp, level)
            size[ident] = d['teams']
            if not level:
                size[(ident & ~0xFF) + 2] = d['teams']        # the second half of a paired league: same clubs
    issues = []
    for row in parts.get('ce_competitions.json') or []:
        if row.get('type') not in (1, 2) or not row.get('first_edition') or 'phases' not in row:
            continue
        first = len((row['first_edition'] or {}).get('entrants') or [])
        sources = row.get('next_entrants') or []
        if not first or not sources:
            continue
        total, known = 0, True
        for x in sources:
            kind = x.get('source')
            if kind == 'LISTED':
                total += x.get('count') or len(x.get('clubs') or [])
            elif kind == 'LEAGUE_MEMBERS':
                n = x.get('expected_count') or size.get(x.get('competition'))
                known = known and bool(n)
                total += n or 0
            elif kind in ('INTERIM_RANK', 'LEAGUE_RANK') and x.get('from') and x.get('to'):
                total += x['to'] - x['from'] + 1
            else:
                known = False
        if known and total != first:
            issues.append('%s: la prima edizione ha %d partecipanti, le fonti d ingresso delle edizioni successive ne danno %d'
                          % (row.get('name'), first, total))
    for r in recipes_list:
        if r.get('template') == 'coppa' and r.get('pool_draw') and not (r.get('entry') or r.get('entry_leagues')):
            issues.append('%s: ha pool_draw ma nessuna fonte d ingresso scritta (entry / entry_leagues): i posti da campionato e '
                          'dal pool delle edizioni successive non sono definiti, valgono i club della prima edizione' % r.get('name'))
    return issues


def kept_recipes(path):
    """RICETTA lines (not leagues) already written in the previous questions file: they would be lost when it is rewritten."""
    if not Path(path).is_file():
        return []
    out = []
    for line in Path(path).read_text(encoding='utf-8-sig').splitlines():
        if not line.startswith('RICETTA '):
            continue
        try:
            recipe = json.loads(line[len('RICETTA '):])
        except ValueError:
            continue
        if isinstance(recipe, dict) and recipe.get('name') and recipe.get('template') not in (None, 'league'):
            out.append(line)
    return out


def dossier_dates(root, country, limit=30):
    """Dates the dossier holds under a "calendar" entry: one line per list or group (path, first, last, how many)."""
    import re
    source = Path(root) / 'SWOS_Roster_Research/results_2627/competition_candidates' / (country + '.json')
    if not source.is_file():
        return []
    doc = json.loads(source.read_text(encoding='utf-8-sig'))
    found = []

    def walk(o, path):
        if isinstance(o, dict):
            for k, v in o.items():
                walk(v, path + '.' + k if path else k)
        elif isinstance(o, list):
            dates = [x for x in o if isinstance(x, str) and re.fullmatch(r'\d{4}-\d\d-\d\d', x)]
            if len(dates) >= 2 and 'calendar' in path.lower():
                found.append('%s: %s .. %s (%d date)' % (path[-70:], min(dates), max(dates), len(dates)))
            for v in o:
                if isinstance(v, (dict, list)):
                    walk(v, path)
        elif isinstance(o, str) and re.fullmatch(r'\d{4}-\d\d-\d\d', o) and 'calendar' in path.lower():
            found.append('%s: %s' % (path[-70:], o))
    walk(doc, '')
    return found[:limit]


def read_domanda_answers(text):
    """Filled DOMANDA lines of a questions file -> {id: record}."""
    out = {}
    for line in text.splitlines():
        line = line.strip()
        if not line.startswith('DOMANDA '):
            continue
        try:
            rec = json.loads(line[len('DOMANDA '):])
        except ValueError:
            continue
        if not isinstance(rec, dict) or not rec.get('id'):
            continue
        if rec.get('value') in (None, '', []) or not any(isinstance(s, dict) and (s.get('url') or s.get('ref'))
                                                        for s in rec.get('sources') or []):
            continue
        out[rec['id']] = rec
    return out


def all_domanda_answers(root, country):
    """DOMANDA lines answered by the user/agent, read straight from the questions files."""
    out = {}
    for source in answer_files(country, None, root):
        out.update(read_domanda_answers(source.read_text(encoding='utf-8-sig')))
    return out


def open_question_lines(root, country):
    """RULE (user, 18/12/2026): open questions (provisional or missing real data) go in the questions file.
    Each line is one DOMANDA with value/state/sources to fill in place. Derived from the approval definitions
    (template provenance, windows, deductions, exclusions) and the dossier open issues. Answers already applied
    by the importer are kept in the approval JSON (openAnswers), so only what is still missing is asked again."""
    import re
    import evidence_publish
    import country_data
    root = Path(root)
    approval = evidence_publish.load_approval(country, root=root) or {}
    if not approval:
        return []
    existing = approval.get('openAnswers') or {}
    dossier = {}
    try:
        dp = root / country_data.section_path(country, '2627', 'dossier')
        if dp.is_file():
            dossier = json.loads(dp.read_text(encoding='utf-8-sig'))
    except Exception:
        dossier = {}
    out = []

    def add(comp, topic, question):
        slug = re.sub(r'[^a-z0-9]+', '-', ('%s %s %s' % (country, comp, topic)).lower()).strip('-')[:80]
        slug += '-' + hashlib.sha1(question.encode('utf-8')).hexdigest()[:6]
        rec = {'id': slug, 'competition': comp, 'topic': topic, 'question': question, 'value': None,
               'state': '?', 'sources': [{'url': ''}]}
        prev = existing.get(slug)
        if not prev and topic not in ('open issue', 'scorers'):
            prev = next((r for r in existing.values()
                         if r.get('competition') == comp and r.get('topic') == topic), None)
        if prev:
            return          # answered: only what is still missing is asked again
        out.append('DOMANDA ' + json.dumps(rec, ensure_ascii=False))

    template = ('GAME_TEMPLATE', 'P', 'PROVISIONAL', 'TEMPLATE')
    for nl in approval.get('nativeLeagues') or []:
        d = nl.get('definition') or {}
        name = d.get('name') or nl.get('row')
        m = d.get('match') or {}
        if m and str(m.get('provenance', '')).upper() in template:
            add(name, 'match rules', 'Regole partita reali 2026 di %s: panchina, sostituzioni, finestre (ora %s/%s/%s, provvisorie).'
                % (name, m.get('bench'), m.get('subs'), m.get('windows')))
        t = d.get('table') or {}
        if t and str(t.get('provenance', '')).upper() in template:
            add(name, 'tiebreak', 'Criteri di parita reali 2026 di %s (ora ordine %s, provvisorio).' % (name, t.get('tiebreak')))
        wins = ['%s %s..%s' % (p.get('name'), (p.get('window') or {}).get('first'), (p.get('window') or {}).get('last'))
                for p in d.get('phases') or [] if p.get('window')]
        if wins:
            add(name, 'dates', 'Date reali 2026 di %s per fasi/gironi (ora %s).' % (name, '; '.join(wins)))
        ded = (nl.get('start') or {}).get('deductions') or []
        if ded:
            add(name, 'penalties', 'Confermare in via definitiva le penalita 2026 di %s: %s.'
                % (name, ', '.join('%s -%s' % (x.get('club'), x.get('points')) for x in ded)))
        excl = d.get('promotion_excludeNames') or []
        if excl:
            add(name, 'affiliates', 'Club esclusi da promozioni di %s: %s; regola/aggiornamento per il 2027.'
                % (name, ', '.join(excl)))
    for c in (approval.get('bracketCups') or {}).values():
        name = c.get('name')
        m = c.get('match') or {}
        if m and str(m.get('provenance', '')).upper() in template:
            add(name, 'match rules', 'Regole partita reali 2026 di %s: panchina, sostituzioni, finestre (ora %s/%s/%s, provvisorie).'
                % (name, m.get('bench'), m.get('subs'), m.get('windows')))
        rounds = c.get('rounds') or []
        if rounds:
            add(name, 'dates', 'Confermare le date reali 2026 dei turni di %s (ora %s).'
                % (name, '; '.join('%s..%s' % (r.get('first'), r.get('last')) for r in rounds)))
        if c.get('next'):
            add(name, 'future format', 'Regola di composizione/sorteggio delle edizioni future di %s (accoppiamenti, teste di serie, date sorteggi).' % name)
    for key, val in (dossier or {}).items():
        if 'openissue' in key.lower() and isinstance(val, list):
            for item in val:
                if not isinstance(item, str) or not item.strip():
                    continue
                low = item.lower()
                if any(x in low for x in ('approvato', 'approval ', 'plan_matrix', 'penalit')):
                    continue        # already approved, already placed or asked above as a specific question
                add(country, 'open issue', item.strip())
    text = json.dumps(approval, ensure_ascii=False).lower() + json.dumps(dossier, ensure_ascii=False).lower()
    has_results = bool(approval.get('nativeLeagues') or approval.get('bracketCups'))
    if has_results and 'scorer' not in text and 'marcator' not in text:
        add(country, 'scorers', 'Marcatori delle gare reali 2026 (campionati e coppa) se disponibili: squadra, giocatore, minuti.')
    if has_results and 'foreign' not in text and 'stranier' not in text and 'maxage' not in text:
        add(country, 'squad limits', 'Limiti rosa reali (stranieri, eta minima/massima, tesseramenti) per i campionati.')
    return out


def apply_open_answers(root, country):
    """RULE (user 18/12/2026): the importer itself inserts the answers into the state's JSON (approval file).
    Reads filled DOMANDA lines from the questions files and applies match rules, dates, penalties and tiebreak
    (DRAW -> CE LOT, the real draw). Free-text answers are kept in openAnswers and reported as pending notes."""
    import country_operational
    root = Path(root)
    stored = all_domanda_answers(root, country)
    if not stored:
        return [], []
    current = country_operational.approval(root, country, '2627')
    if not current:
        return [], []
    a = json.loads(json.dumps(current))
    done = a.get('openAnswers') or {}
    applied, pending, changed = [], [], False

    def find(name):
        for nl in a.get('nativeLeagues') or []:
            d = nl.get('definition') or {}
            if (d.get('name') or '').strip().lower() == (name or '').strip().lower():
                yield 'league', nl, d
        for c in (a.get('bracketCups') or {}).values():
            if (c.get('name') or '').strip().lower() == (name or '').strip().lower():
                yield 'cup', c, c

    tokens = {'DRAW': 'LOT'}
    for rid, rec in stored.items():
        if done.get(rid) == rec:
            continue
        done[rid] = rec
        changed = True
        topic, val, comp, state = rec.get('topic'), rec.get('value'), rec.get('competition'), rec.get('state')
        if topic == 'match rules' and isinstance(val, dict):
            ok = False
            for _kind, _obj, d in find(comp):
                m = d.get('match')
                if not isinstance(m, dict):
                    continue
                for k in ('bench', 'subs', 'windows', 'halftime_free'):
                    if k in val:
                        m[k] = (1 if val[k] else 0) if k == 'halftime_free' else val[k]
                if state == 'V':
                    m['provenance'] = 'VERIFIED'
                ok = True
            (applied if ok else pending).append('match rules %s' % comp)
        elif topic == 'dates' and val:
            ok = False
            for kind, obj, d in find(comp):
                if kind == 'league' and isinstance(val, dict):
                    phases = d.get('phases') or []
                    if len(val) == len(phases):
                        for p, (_nm, span) in zip(phases, val.items()):
                            p.setdefault('window', {})['first'] = span[0]
                            p['window']['last'] = span[1]
                        cal = obj.get('calendar')
                        if isinstance(cal, dict) and phases:
                            cal['first_match'] = min(p['window']['first'] for p in phases if p.get('window'))
                            cal['last_match'] = max(p['window']['last'] for p in phases if p.get('window'))
                        ok = True
                elif kind == 'cup' and isinstance(val, list):
                    rounds = d.get('rounds') or []
                    if len(val) == len(rounds) and all(isinstance(s, list) and len(s) == 2 for s in val):
                        for r, span in zip(rounds, val):
                            r['first'], r['last'] = span[0], span[1]
                        ok = True
            (applied if ok else pending).append('dates %s' % comp)
        elif topic == 'penalties' and isinstance(val, dict):
            ok = False
            for kind, obj, _d in find(comp):
                st = obj.get('start') if kind == 'league' else None
                if not isinstance(st, dict):
                    continue
                ded = {x.get('club'): abs(x.get('points', 0)) for x in st.get('deductions') or []}
                new = {k: abs(int(v)) for k, v in val.items()}
                if ded != new:
                    if new:
                        st['deductions'] = [{'club': k, 'points': v} for k, v in new.items()]
                    else:
                        st.pop('deductions', None)
                ok = True
            (applied if ok else pending).append('penalties %s' % comp)
        elif topic == 'tiebreak' and isinstance(val, list):
            ok = False
            seq = [tokens.get(str(x).upper(), str(x).upper()) for x in val]
            if seq and seq[-1] in ('NAME', 'LOT', 'ACCESS_LIST'):
                for _kind, _obj, d in find(comp):
                    t = d.get('table')
                    if isinstance(t, dict):
                        t['tiebreak'] = seq
                        if state == 'V':
                            t['provenance'] = 'VERIFIED'
                        ok = True
            (applied if ok else pending).append('tiebreak %s %s' % (comp, seq))
        elif topic in ('future format', 'open issue', 'scorers'):
            pending.append('%s %s: risposta informativa' % (topic, comp))
    if done != (a.get('openAnswers') or {}):
        a['openAnswers'] = done
        changed = True
    if changed:
        country_operational.refresh(root, country, '2627', new_approval=a, expected_approval=current)
    return applied, pending


def write_questions(root, country, rows, folder=None, names=None, extra_lines=None):
    if folder is None:
        folder = Path(root) / 'diagnostica/LOG/LACUNE' / country
        folder.mkdir(parents=True, exist_ok=True)
        path = folder / 'LACUNE_REGOLE.txt'
    else:
        folder = Path(folder)
        path = folder / ('SWOS_DOMANDE_%s.txt' % country)
    lines = [HEADER + country,
             '# ISTRUZIONI PER L\'AGENTE (incolla tutto il file): cerca i dati reali della stagione 2026 o 2026/27.',
             '# Per ogni riga che comincia con { compila "value" (testo o elenco), "state" ("V" se la fonte e sicura,',
             '# "P" se e probabile) e "url" con la fonte. Non inventare: la riga che non trovi lasciala vuota.',
             '# Restituisci il file intero come allegato con lo stesso nome; va salvato nella cartella del progetto diagnostica/LOG/LACUNE/<Stato>.']
    import adopt
    definition = adopt.structure_path(country, Path(root))
    saved = adopt._load(definition) if definition.is_file() else {}
    wanted = [n for key in ('campionati', 'coppe', 'supercoppe') for n in (saved.get('scope') or {}).get(key) or []]
    if not wanted:                  # state already placed or not yet approved: use approval or the matrix rows
        import evidence_publish
        approval = evidence_publish.load_approval(country, root=Path(root)) or {}
        wanted = [n.get('definition', {}).get('name') for n in approval.get('nativeLeagues') or []]
        wanted += [c.get('name') for c in (approval.get('bracketCups') or {}).values()]
        wanted += [c.get('name') for c in (approval.get('competitions') or {}).values() if isinstance(c, dict)]
        wanted = [n for n in wanted if n]
    if not wanted:
        try:
            from matrix_storage import read_country
            import country_data
            seen = []
            for r in read_country(Path(root) / country_data.MATRIX, country):
                n = r.get('name') if r.get('world') == '2627' else None
                if n and n not in seen:
                    seen.append(n)
            wanted = seen
        except Exception:
            wanted = []
    if wanted:
        import gap_exchange
        for c in gap_exchange.load_conflicts(root, country).values():
            if not c.get('decision'):
                lines += ['# CONFLITTO: la risposta cambia un valore gia presente (target %s, campo %s). ATTUALE: %s | NUOVO: %s.' % (
                    c['target'], c['field'], json.dumps(c['held'], ensure_ascii=False)[:160], json.dumps(c['new'], ensure_ascii=False)[:160]),
                    '# Se hai una fonte che decide, rispondi con una riga {...} stato V per lo stesso target e campo; altrimenti decide l utente.']
        have = saved.get('honoursRoll') or {}
        albo_missing = [n for n in wanted if not ((have.get(n) or {}).get('records'))]
        if albo_missing:
            lines += ['# --- ALBO D ORO MANCANTE: competizioni senza vincitori salvati; compila "records" nella riga.',
                      '# Chi ha gia l albo salvato in strutture non compare qui.']
            lines += ['ALBO ' + json.dumps({'competition': n, 'records': [], 'sources': [{'url': ''}]}, ensure_ascii=False)
                      for n in albo_missing]
    doubts = saved.get('clubDoubts') or {}
    if saved.get('scope'):
        now = dict(saved['scope'])
        lines += ['# PIRAMIDE ATTUALE di questo Stato (valori veri: se scrivi la riga PIRAMIDE copia questi, non l esempio): '
                  + json.dumps({'campionati': now.get('campionati'), 'coppe': now.get('coppe'),
                                'supercoppe': now.get('supercoppe'), 'pool': now.get('pool'),
                                **({'movements': now['movements']} if now.get('movements') else {})}, ensure_ascii=False)]
    if saved.get('leagueTemplate'):
        lines += ['# --- CAMPIONATI CHE MANCANO: ' + '; '.join(saved.get('leagueMissing') or []),
                  '# Completa la riga RICETTA qui sotto, senza # davanti, e togli "name" da ogni divisione: una divisione',
                  '# senza risultati (non ancora iniziata) vuole "first" e "last" (MM-DD), "days" e "clubs" (@NOME CLUB);',
                  '# se ha piu gironi scrivi in "then" il nome delle fasi finali, o toglilo se si decidono altrove.',
                  ] + previous_league_recipe(path, saved)
    lines += side_tournament_lines(adopt.country_dossier(root, country), saved)
    if saved.get('cupChecks'):
        lines += ['# --- COPPE: CONTROLLO DEI PARTECIPANTI (la ricetta della coppa va completata)'] + ['# ! ' + x for x in saved['cupChecks']] + [
            '# Per le edizioni successive alla prima scrivi nella RICETTA coppa da dove entra ogni club, secondo il regolamento:',
            '#   "entry_leagues": [{"league":"NOME CAMPIONATO","division":0,"members":true},',
            '#                     {"league":"NOME CAMPIONATO","division":1,"interim_rank":[1,8]}]   (divisione con "rank_after_round": N',
            '#                     o "end_of_season": true nella voce), e "pool_draw": {"league":"NOME CAMPIONATO","count":N} per i posti dal pool;',
            '# per altre regole scrivi "entry" con le fonti del CE (LEAGUE_RANK con "not_members_of" e "skip_qualified", LISTED con',
            '# "draw_sample", ...). Il totale deve tornare con la prima edizione.']
    wanted_finals = [m[len('fasi finali di '):].split(' (')[0] for m in saved.get('leagueMissing') or []
                     if m.startswith('fasi finali di ')]
    if wanted_finals:
        lines += ['# --- FASI FINALI DA SCRIVERE (la prossima corsa le richiede): ' + '; '.join(wanted_finals),
                  '# Per ogni divisione con piu gironi cerca nel regolamento come si assegna il titolo dopo i gironi',
                  '# (spareggi, finali, gironi finali) e scrivi, senza # davanti, UNA riga FINALI con le fasi del CE;',
                  '# poi metti lo stesso nome in "then" della divisione nella RICETTA. Non inventare: senza fonte lascia vuoto.',
                  '# FINALI {"name":"Fasi finali ' + wanted_finals[0] + '","qualify":1,"source":"URL del regolamento",'
                  '"phases":[{"kind":"KNOCKOUT","name":"FINAL","window":{"first":"MM-DD","last":"MM-DD"},'
                  '"match":{"legs":2,"extra_time":false,"penalties":true,"away_goals":0}}]}']
    pool_sizes = (saved.get('scope') or {}).get('pool')
    if pool_sizes and saved.get('leagueTemplate') and (saved.get('scope') or {}).get('coppe'):
        lines += ['# --- COPPE CHE PRENDONO CLUB DAL POOL: se una coppa ogni anno ammette club estratti dal pool',
                  '# (regolamento), nella sua RICETTA coppa scrivi "pool_draw": {"league": "%s", "count": N, "join_phase": 0}'
                  % saved['leagueTemplate'].get('name', 'NOME DEL CAMPIONATO'),
                  '# con N = posti estratti ogni edizione; i club estraibili sono il pool piu quelli della divisione piu bassa.',
                  '# Coppe del perimetro: ' + '; '.join((saved.get('scope') or {}).get('coppe') or [])]
    if saved.get('leagueTemplate'):
        facts = dossier_dates(root, country)
        if facts:
            lines += ['# Date trovate nel dossier (calendari): usale per "first" e "last" delle divisioni:'] + ['#   ' + f for f in facts]
    open_q = open_question_lines(root, country)
    if open_q:
        lines += ['# --- DOMANDE APERTE (dati provvisori o mancanti): compila "value", "state" e "url" nella stessa riga',
                  '# DOMANDA; se il dato non esiste lasciala vuota. Non inventare. Albo d oro: righe ALBO qui sopra.',
                  '# Campi club mancanti: diagnostica/LOG/LACUNE/%s/LACUNE_CLUB.txt. Giocatori reali mancanti: LACUNE_GIOCATORI.txt.' % country]
        lines += open_q
    asked = [n for n in (saved.get('cupMissing') or {})] + [d['name'] for d in
                                                              (saved.get('leagueTemplate') or {}).get('divisions') or [] if d.get('name')]
    if asked:
        lines += ['# --- DOVE HO CERCATO: in tutti i file JSON dello Stato (dossier, matrice, schede, calendari, storia, approvazioni)']
        for name in asked:
            hits, scanned = evidence_hits(root, country, name)
            lines.append('#   %s (%d file letti): %s' % (name, scanned, '%d frasi' % len(hits) if hits else 'NESSUNA FRASE CHE LA NOMINI'))
            lines += ['#       [%s %s] %s' % (f, p, t.replace('\n', ' ')[:240]) for f, p, t in hits]
    kept = kept_recipes(path)
    if kept:
        lines += ['# --- RICETTE GIA SCRITTE nel file precedente (coppe e altro, non campionati): erano valide, sono qui',
                  '# per non rifarle; controllale e lasciale se vanno bene.'] + kept
    if saved.get('cupMissing'):
        lines += ['# --- COPPE CHE MANCANO: per ognuna scrivi la riga RICETTA coppa con quello che serve.',
                  '# Se si gioca gia: "results" = blocco delle partite, "played":"knockout", "clubs" = TUTTI i',
                  '# partecipanti, anche quelli che entrano dopo. Rigori: "penalties":[casa,trasferta] sulla partita.']
        lines += ['# %s: %s' % kv for kv in sorted(saved['cupMissing'].items())]
    if doubts:
        lines += ['# --- NOMI DI CLUB DA CONTROLLARE: per ognuno scrivi, senza # davanti, una riga',
                  '# CLUB <nome> = <club del gioco>     oppure     CLUB <nome> = NUOVO']
        lines += ['# %s: forse %s' % (n, ' o '.join(c)) for n, c in sorted(doubts.items())]
    NATURAL = {
        'participants': "l'elenco delle squadre che partecipano",
        'format': 'il formato del torneo (numero di squadre, gironi, turni, andata e ritorno)',
        'regulation': 'le regole (punti, criteri di parita, panchina, sostituzioni)',
        'movement': 'promozioni e retrocessioni',
        'qualification': 'chi si qualifica e a cosa',
        'july1': 'la situazione al 1 luglio 2026 (classifica e risultati gia giocati)',
        'roundDates': 'le date dei turni',
        'competitionDays': 'i giorni della settimana in cui si gioca',
        'matchLimits': 'panchina, sostituzioni e finestre',
        'evolution': 'come cambia il formato nel tempo',
        'seasonChange': 'quando cambia la stagione'}
    previous = None
    by_target = {}
    for target, name, field in rows:
        by_target.setdefault(target, []).append((name, field))
    for target, items in by_target.items():
        name = (names or {}).get(target, items[0][0])
        missing = [NATURAL.get(f, ASK.get(f, f)) for _n, f in items]
        lines.append('# --- %s' % name)
        lines.append('# COSA MANCA per %s (%d): %s.' % (name, len(items), '; '.join(missing)))
        for _n, field in items:
            lines.append('#   Mancante: ' + NATURAL.get(field, ASK.get(field, field)))
            lines.append(json.dumps({'target': target, 'edition': '2026', 'field': field, 'state': '?', 'value': None,
                                     'sources': [{'url': ''}]}, ensure_ascii=False))
    path.write_text('\n'.join(lines) + '\n', encoding='utf-8')
    return path


def answered_keys(root, country):
    """{(target, field)} of the accepted answers that carry a value."""
    store = Path(root) / ANSWERS / (country + '.txt')
    out = set()
    if store.is_file():
        for line in store.read_text(encoding='utf-8-sig').splitlines()[1:]:
            try:
                x = json.loads(line)
            except ValueError:
                continue
            if x.get('value') not in (None, '', []):
                out.add((x['target'], x['field']))
    return out


def pick_answers(root, country, folder=None):
    """Filled lines of the downloaded answer files go to the importer's answer file. -> (accepted, rejected)"""
    raw_folder = folder
    folder = Path(folder or downloads_folder())
    target = Path(root) / ANSWERS / (country + '.txt')
    have = {}
    if target.is_file():
        for line in target.read_text(encoding='utf-8-sig').splitlines()[1:]:
            if line.startswith('{'):
                a = json.loads(line)
                have[(a['target'], a['field'])] = line
    accepted, rejected = 0, []
    for source in answer_files(country, raw_folder, root):
        for line in source.read_text(encoding='utf-8-sig').splitlines():
            line = line.strip()
            if not line.startswith('{'):
                continue
            try:
                a = json.loads(line)
                urls = [s.get('url') or s.get('ref') for s in a['sources']]
                if a['value'] in (None, '') or not any(urls):
                    continue          # question left open
                if 'target' not in a and a.get('competition'):
                    # favourite generated without a questions file: resolve the competition to its matrix row
                    from matrix_storage import read_country
                    import country_data
                    rows = [r for r in read_country(Path(root) / country_data.MATRIX, country)
                            if r.get('world') == '2627']
                    def nm(x):
                        import unicodedata
                        return ''.join(c for c in unicodedata.normalize('NFKD', str(x or '')).encode('ascii', 'ignore').decode().lower()
                                       if c.isalnum())
                    hits = [r for r in rows if nm(r.get('name')) == nm(a['competition'])]
                    if len(hits) != 1:
                        raise ValueError('competizione non trovata o ambigua nella matrice: ' + str(a.get('competition')))
                    a['target'] = 'row:%s' % hits[0]['row']
                if a['field'] not in NEEDED + ('matchLimits', 'evolution', 'seasonChange') \
                        or a['state'] not in ('V', 'P') or a['edition'] not in ('2026', '2026/27'):
                    raise ValueError('campo, stato o edizione non ammessi')
                have[(a['target'], a['field'])] = json.dumps(
                    {k: a[k] for k in ('target', 'edition', 'field', 'state', 'value', 'sources')}, ensure_ascii=False)
                accepted += 1
            except (ValueError, KeyError, TypeError, AttributeError) as exc:
                rejected.append('%s: %s' % (line[:80], exc))
    if accepted:
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text('\n'.join([HEADER + country] + list(have.values())) + '\n', encoding='utf-8')
    return accepted, rejected


# --------------------------------------------------------------- competitions described by an agent
RECIPE = 'RICETTA '
PYRAMID = 'PIRAMIDE '
RECIPE_HELP = [
    '# --- PIRAMIDE approvata (facoltativo): una riga sola, senza # davanti.',
    '# PIRAMIDE {"campionati":["Liga1","Liga2"],"coppe":["Copa"],"supercoppe":[],"pool":0,"movements":[[0,2],[2,0]]}',
    '# ATTENZIONE: i numeri qui sopra sono SOLO un esempio. Se usi la riga, copia i valori veri del perimetro (qui sotto o nel dossier).',
    '# movements (facoltativo): [su, giu] per ogni campionato dall alto, quello che ha deciso l utente; entra nella ricetta del campionato.',
    '# --- ALBO D ORO (facoltativo): una riga per competizione, senza # davanti, anni dal piu recente.',
    '# ALBO {"competition":"Liga1","records":[{"year":2025,"winner":"Club","runnerUp":"Club"}],"sources":[{"url":"..."}]}',
    '# --- COMPETIZIONI (facoltativo): una riga RICETTA per competizione, senza # davanti. Nomi dei club con @.',
    '# Campionato che inizia dopo il 1 luglio (divisioni dall alto; up = salgono, down = scendono; date MM-GG):',
    '# RICETTA {"template":"league","name":"NOME","replace":true,"divisions":[{"teams":18,"up":0,"down":2,'
    '"first":"08-01","last":"05-20","clubs":["@CLUB"]}]}',
    '# Apertura gia giocata al 1 luglio: aggiungi "apertura_clausura":{"apertura":["02-01","05-30"],'
    '"clausura":["07-20","11-30"],"results":"NOME BLOCCO"} (elenco sotto) con TUTTI i risultati veri',
    '# Coppa a sorteggio (2,4,8,16,32,64 club; una coppia di date per turno; id con resto 2 diviso 256):',
    '# RICETTA {"template":"cup","id":0,"name":"NOME","clubs":["@CLUB"],"rounds":[["MM-GG","MM-GG"]]}']


def recipe_lines(text):
    # an example of the help ("..." placeholders), left without its # by a copy through an agent, is not a recipe
    return [json.loads(line.strip()[len(RECIPE):]) for line in text.splitlines()
            if line.strip().startswith(RECIPE) and '...' not in line]


def ask(prompt=''):
    """Prompt reader of the importer: characters typed by mistake that mean nothing here ("#") are dropped, so a
    keyboard that adds one when Invio is pressed still gives an empty answer."""
    return input(prompt).replace('#', '').strip()


def decide_conflicts(root, country, read=None, write=print):
    """Conflicts left by the previous run (a sourced answer that changes a value the project has): still not healed
    by a verified answer -> the user is asked, one by one. Invio = keep the value held, n = take the new one."""
    read = read or ask
    import gap_exchange
    found = gap_exchange.load_conflicts(root, country)
    pending = {k: v for k, v in found.items() if not v.get('decision')}
    if not pending:
        return 0
    healed = set()
    store = Path(root) / ANSWERS / (country + '.txt')
    if store.is_file():
        for line in store.read_text(encoding='utf-8-sig').splitlines()[1:]:
            try:
                x = json.loads(line)
            except ValueError:
                continue
            if x.get('state') == 'V':
                healed.add((x['target'], x['field']))
    asked = 0
    for key, c in pending.items():
        if (c['target'], c['field']) in healed:
            found.pop(key)
            continue
        short = lambda v: json.dumps(v, ensure_ascii=False)[:300]
        write('\nCONFLITTO %s, campo %s\n  ATTUALE: %s\n  NUOVO:   %s\n  FONTI:   %s' % (
            c['target'], c['field'], short(c['held']), short(c['new']), ', '.join(u for u in c['sources'] if u)))
        answer = read('Invio = tengo l attuale, n = prendo il nuovo\n> ').strip().lower()
        c['decision'] = 'nuovo' if answer.startswith('n') else 'tieni'
        asked += 1
    gap_exchange.save_conflicts(root, country, found)
    return asked


HONOURS = 'ALBO '


def honours_lines(text):
    """-> ({competition: honours}, problems) from the ALBO lines of an answer file."""
    found, problems = {}, []
    for line in text.splitlines():
        line = line.strip()
        if not line.startswith(HONOURS):
            continue
        try:
            row = json.loads(line[len(HONOURS):])
            records = row['records']
            if not records:
                continue                                  # asked, not answered yet
            if not row['competition'] or not isinstance(records, list):
                raise ValueError('servono competition e, per ogni anno, year e winner')
            import re as _re
            bad = _re.compile(r'^[\(\s]*(no champion|no hubo|not held|no |cancel|abandon|sin |no se)|^[—–-]$', _re.I)
            records = [r for r in records if isinstance(r, dict) and r.get('year') is not None and r.get('winner')
                       and not bad.search(str(r['winner']).strip())]
            if not records:
                continue
            if not all(isinstance(r.get('year'), (int, str)) and r.get('winner') for r in records):
                raise ValueError('servono competition e, per ogni anno, year e winner')
            found[row['competition']] = {k: (records if k == 'records' else row[k]) for k in ('competition', 'records', 'sources') if k in row}
        except (ValueError, KeyError, TypeError, AttributeError) as exc:
            problems.append('%s: %s' % (line[:70], exc))
    return found, problems


def check_honours(root, country, found):
    """A page of another country or another competition must not become an honours roll: the latest winners of a
    competition have to include a club of the state (ours in the game or in the matrix), and two competitions must not
    carry the same list. -> (kept, problems)"""
    import recipes
    try:
        number = adopt_number(root, country)
        names = {recipes.plain(c)[:9] for _i, clubs in game_divisions(root, number) for c in clubs}
    except Exception:
        return found, []
    if not names:
        return found, []
    dossier_text = ''
    try:
        import json as _json
        import country_data
        dp = Path(root) / country_data.section_path(country, '2627', 'dossier')
        if dp.is_file():
            dossier_text = recipes.plain(_json.dumps(_json.loads(dp.read_text(encoding='utf-8-sig')), ensure_ascii=False))
    except Exception:
        dossier_text = ''
    kept, problems, lists = {}, [], {}
    for name, rec in found.items():
        records = rec.get('records') if isinstance(rec, dict) else None
        if not records:
            kept[name] = rec
            continue
        latest = [recipes.plain(r.get('winner') or '')[:9] for r in records[:6] if r.get('winner')]
        key = tuple(r.get('winner') for r in records[:5])
        conflicts = sum(1 for r in records if r.get('alt'))
        if conflicts * 2 > len(records):
            problems.append('albo d oro di %s scartato: le due fonti non concordano su %d edizioni su %d (una delle pagine e di un altro paese?)'
                            % (name, conflicts, len(records)))
        elif latest and not any(w in names for w in latest) and not any(
                len(w) >= 5 and w in dossier_text for w in latest):
            problems.append('albo d oro di %s scartato: gli ultimi vincitori (%s) non sono club dello Stato, pagina di un altro paese?'
                            % (name, ', '.join(str(r.get('winner')) for r in records[:3])))
        elif key in lists:
            problems.append('albo d oro di %s scartato: stesso elenco di %s (pagina della competizione sbagliata?)' % (name, lists[key]))
        else:
            lists[key] = name
            kept[name] = rec
    return kept, problems


def adopt_number(root, country):
    import adopt
    return adopt.definition_number(country, Path(root))


def pick_honours(root, country, folder=None):
    """Lines "ALBO {...}" of the answer files: the honours roll (winners of past editions) of a competition. It is
    kept in the state's definition file as it is; nothing is put in the game yet. -> (competitions, problems)"""
    import adopt
    raw_folder = folder
    folder = Path(folder or downloads_folder())
    found, problems = {}, []
    for source in answer_files(country, raw_folder, root):
        got, wrong = honours_lines(source.read_text(encoding='utf-8-sig'))
        found.update(got)
        problems += wrong
    found, wrong_pages = check_honours(root, country, found)
    problems += wrong_pages
    if found:
        path = adopt.structure_path(country, Path(root))
        structure = adopt._load(path) if path.is_file() else {
            'schema': adopt.STRUCTURE_SCHEMA, 'world': '2627', 'country': country,
            'number': adopt.definition_number(country, Path(root)), 'parts': {}}
        roll = dict(structure.get('honoursRoll') or {}, **found)
        if roll != structure.get('honoursRoll'):
            structure['honoursRoll'] = roll
            adopt._write(path, structure)
    return len(found), problems


def pick_pyramid(root, country, folder=None):
    """The approved pyramid written as a PIRAMIDE line in the answer file becomes the country's scope.
    -> (taken, problems)"""
    import adopt
    raw_folder = folder
    folder = Path(folder or downloads_folder())
    scope, problems = None, []
    for source in answer_files(country, raw_folder, root):
        for line in source.read_text(encoding='utf-8-sig').splitlines():
            if not line.strip().startswith(PYRAMID):
                continue
            try:
                value = json.loads(line.strip()[len(PYRAMID):])
                scope = {k: [str(n) for n in value.get(k, [])] for k, _ in KINDS}
                scope['pool'] = int(value.get('pool', 0))
                moves = value.get('movements')
                if moves is not None:        # [[up, down], ...] one per championship, from the top: decided by the user
                    if not (isinstance(moves, list) and len(moves) == len(scope['campionati']) and all(
                            isinstance(m, list) and len(m) == 2 and all(isinstance(n, int) and 0 <= n <= 20 for n in m)
                            for m in moves)):
                        raise ValueError('movements: una coppia [su, giu] per ogni campionato')
                    scope['movements'] = moves
                draws = value.get('poolDraws')
                if draws is not None:         # {"cup name": places drawn from the pool every edition}: decided by the user
                    if not (isinstance(draws, dict) and all(isinstance(k, str) and isinstance(n, int) and 1 <= n <= 64
                                                            for k, n in draws.items())):
                        raise ValueError('poolDraws: {"nome coppa": posti} con interi 1-64')
                    scope['poolDraws'] = draws
            except (ValueError, TypeError, AttributeError) as exc:
                problems.append('%s: piramide non leggibile: %s' % (source.name, exc))
    if scope:
        path = adopt.structure_path(country, Path(root))
        structure = adopt._load(path)
        for kept in ('movements', 'poolDraws'):
            if kept not in scope and (structure.get('scope') or {}).get(kept):
                scope[kept] = structure['scope'][kept]        # decided earlier: kept
        if structure.get('scope') != scope:
            structure['scope'] = scope
            adopt._write(path, structure)
    return bool(scope), problems


FINALS = 'FINALI '


def pick_finals(root, country, folder=None):
    """FINALI lines of the answer files: the finals a league with several groups decides its title with, written in the
    state's definition (`finals`) under their name; the division's recipe then names them in "then". A line is
    {"name", "qualify", "phases": [CE phases], "source", optional "promote"/"relegate"}; the rule names of the phases
    must exist in the CE. -> (taken, problems)"""
    import adopt
    import recipes
    raw_folder = folder
    folder = Path(folder or downloads_folder())
    found, problems = {}, []
    for source in answer_files(country, raw_folder, root):
        for line in source.read_text(encoding='utf-8-sig').splitlines():
            if not line.strip().startswith(FINALS):
                continue
            try:
                value = json.loads(line.strip()[len(FINALS):])
                name, phases = value['name'], value['phases']
                if not isinstance(name, str) or not name or not isinstance(phases, list) or not phases:
                    raise ValueError('servono "name" e "phases"')
                bad = recipes.unknown_keys(phases, Path(root))
                if bad:
                    raise ValueError('regole non presenti nel CE: ' + ', '.join(bad))
                found[name] = {k: v for k, v in value.items() if k != 'name'}
            except (ValueError, KeyError, TypeError) as exc:
                problems.append('%s: fasi finali non leggibili: %s' % (source.name, exc))
    if found:
        path = adopt.structure_path(country, Path(root))
        structure = adopt._load(path)
        finals = dict(structure.get('finals') or {}, **found)
        if finals != structure.get('finals'):
            structure['finals'] = finals
            adopt._write(path, structure)
    return len(found), problems


def pick_recipes(root, country, folder=None):
    """RICETTA lines of the answer files go to the country's definition file, only if every one is sound.
    -> (accepted, problems)"""
    import adopt
    import recipes
    raw_folder = folder
    folder = Path(folder or downloads_folder())
    found, problems = {}, []
    # LACUNE_REGOLE.txt is regenerated by the importer and may still carry the previous recipes: read it first so
    # the operator's SWOS_DOMANDE file always wins for the recipes it writes.
    files = sorted(answer_files(country, raw_folder, root),
                   key=lambda x: (x.name != 'LACUNE_REGOLE.txt', x.stat().st_mtime))
    for source in files:
        try:
            for recipe in recipe_lines(source.read_text(encoding='utf-8-sig')):
                found[recipe['name']] = recipe
        except (ValueError, KeyError, TypeError) as exc:
            problems.append('%s: %s' % (source.name, exc))
    if not found:
        return 0, problems
    path = adopt.structure_path(country, Path(root))
    structure = adopt._load(path)
    merged = [r for r in structure.get('recipes') or [] if r['name'] not in found] + list(found.values())
    merged = apply_pool_draws(merged, structure)
    try:
        source = Path(root) / 'SWOS_Roster_Research/results_2627/competition_candidates' / (country + '.json')
        own = adopt.competitions_dir(Path(root)) / 'leagues.json'
        rows = adopt._load(own).get('leagues', []) if own.is_file() else []
        built = recipes.expand(dict(structure, recipes=merged),
                       existing=next((r for r in rows if r['comp']['team_number'] == structure.get('number')), None),
                       dossier=adopt.country_dossier(root, country))
    except (ValueError, KeyError, TypeError) as exc:
        return 0, problems + ['ricetta non valida: %s' % exc]
    issues = cup_entry_issues(built, merged)
    if merged != structure.get('recipes') or issues != structure.get('cupChecks', []):
        structure['recipes'] = merged
        if issues:
            structure['cupChecks'] = issues
        else:
            structure.pop('cupChecks', None)
        adopt._write(path, structure)
    return len(found), problems


# --------------------------------------------------------------- big gaps: what the favourites may skip
def wanted(root, country, folder=None):
    import adopt
    import bookmark_players
    from efem_bookmark import read_archive
    from bookmark_discovery import archive_paths
    root = Path(root)
    number = adopt.definition_number(country, root)
    clubs = adopt.country_clubs(root, number)
    manifest = adopt._load(root / 'data_json/worlds/2627/competitions/team_files.json')
    segment = {e['number']: e['country'] for e in manifest.get('files', []) if 'country' in e}
    open_keys = set()
    for path in (root / 'data_json/worlds/2627/teams').glob('*.json'):
        doc = adopt._load(path)
        file_number = doc.get('country')
        if segment.get(file_number, file_number) != number:
            continue
        extra = root / 'data_json/worlds/2627/squad_extras' / path.name
        extras = {t['uuid']: t['extra_players'] for t in (adopt._load(extra)['teams'] if extra.is_file() else [])}
        for team in doc.get('teams', []):
            ordinal = team['team']['team_ordinal'] + (256 if file_number in segment else 0)
            if any(p['player_name'] == 'TEST' for p in team['players'] + extras.get(team['uuid'], [])):
                open_keys.add('%d:%d' % (number, ordinal + 1))
    collected = {'EFEM': set(), 'FM': set()}
    for path in archive_paths(root):
        try:
            obj, _ = read_archive(path)
        except (OSError, ValueError, KeyError, TypeError, EOFError):
            continue
        provider = 'EFEM' if str(obj.get('schema', '')).startswith('EFEM') else 'FM'
        if obj.get('schema') == 'SWOS_IMPORT_V1':
            provider = obj.get('provider')
        rows = list(obj['clubs']) if isinstance(obj.get('clubs'), list) else []
        for comp in obj.get('competitions', []) if isinstance(obj.get('competitions'), list) else []:
            rows += [c for c in comp.get('clubs', []) if c.get('profile')]
        for club in rows:
            ident = club.get('id') or club.get('uid') or str(club.get('source', '')).rsplit('/', 1)[-1].split('-')[0]
            if ident and provider in collected:
                collected[provider].add(str(ident))
    doc = {'schema': 'SWOS_WANTED_V1', 'country': country,
           'players': {'done': sorted(n for n, k in clubs.items() if k not in open_keys),
                       'todo': sorted(n for n, k in clubs.items() if k in open_keys)},
           'collected': {k: sorted(v) for k, v in collected.items()}}
    if folder is None:                  # with the other gap files of the state (user 19/12/2026)
        folder = root / 'diagnostica/LOG/LACUNE' / country
    folder = Path(folder)
    folder.mkdir(parents=True, exist_ok=True)
    path = folder / ('SWOS_GIA_FATTI_%s.json' % country)
    path.write_text(json.dumps(doc, ensure_ascii=False), encoding='utf-8')
    return path, doc


# --------------------------------------------------------------- which competitions: asked before inserting
CUP_WORDS = ('CUP', 'COPA', 'COUPE', 'COPPA', 'POKAL', 'BEKER', 'TACA', 'KUPA', 'CUPEN', 'TROPHY', 'SHIELD', 'PUCHAR')
SUPER_WORDS = ('SUPER', 'RECOPA', 'SHIELD')
KINDS = (('campionati', 'Campionati giocabili'), ('coppe', 'Coppe'), ('supercoppe', 'Supercoppe'))


def plain(name):
    import unicodedata
    text = unicodedata.normalize('NFKD', name or '').encode('ascii', 'ignore').decode().upper()
    return ' '.join(''.join(c if c.isalnum() else ' ' for c in text).split())


def kind_of(name):
    words = plain(name)
    if any(w in words for w in SUPER_WORDS):
        return 'supercoppe'
    return 'coppe' if any(w in words.split() for w in CUP_WORDS) else 'campionati'


def proposal(root, country):
    """What the game, the definitions, the matrix and the approved scope already say for this country."""
    import adopt
    import country_data
    from matrix_storage import read_country
    root = Path(root)
    number = adopt.definition_number(country, root)
    comp = root / 'data_json/worlds/2627/competitions'
    structure = adopt.structure_path(country, root)
    saved = adopt._load(structure).get('scope') if structure.is_file() else None
    if saved:
        return {k: ([n for n in v if any(ch.isalnum() for ch in str(n))] if isinstance(v, list) else v)
                for k, v in saved.items()}
    out = {'campionati': [], 'coppe': [], 'supercoppe': [], 'pool': 0}
    def add(name, cup=False):
        if not name or any(plain(name) == plain(n) for rows in out.values() if isinstance(rows, list) for n in rows):
            return
        kind = kind_of(name)
        out['coppe' if cup and kind == 'campionati' else kind].append(name)
    leagues = adopt._load(comp / 'leagues.json').get('leagues', [])
    row = next((r for r in leagues if r['comp']['team_number'] == number), None)
    dossier = root / country_data.section_path(country, '2627', 'dossier')
    decided = {}
    if dossier.is_file():
        doc = json.loads(dossier.read_text(encoding='utf-8-sig'))
        # any dossier entry that lists the playable leagues is an approved scope (its name differs from state to state);
        # the latest by the date at the end of its name wins
        for key in sorted((k for k in doc if isinstance(doc[k], dict) and isinstance(doc[k].get('playableLeagues'), list)
                           and doc[k]['playableLeagues'] and not any(str(n).strip().isdigit() for n in doc[k]['playableLeagues'])),
                          key=lambda k: (k[-8:] if k[-8:].isdigit() else '0', k)):
            decided = doc[key]
    if dossier.is_file():                       # the last approved scope that lists its competitions and its pool (Uruguay)
        approved = [doc[k]['scope'] for k in sorted(doc) if isinstance(doc[k], dict) and isinstance(doc[k].get('scope'), dict)
                    and doc[k]['scope'].get('competitions') and isinstance(doc[k]['scope'].get('pool'), int)]
        if approved:
            for name in approved[-1]['competitions']:
                out[kind_of(name)].append(str(name))
            out['pool'] = approved[-1]['pool']
            return out
    if decided.get('playableLeagues'):
        out['campionati'] = [str(n) for n in decided['playableLeagues']]
    elif row:
        names = row.get('name') or []
        out['campionati'] = [names[2 * i] if 2 * i < len(names) else 'Divisione %d' % (i + 1)
                             for i in range(row['divisions_count'])]
    ce = adopt._load(comp / 'ce_competitions.json').get('competitions', [])
    for c in ce:
        if c.get('country') == number and not c.get('on_demand') and not c.get('register_only') and c.get('type'):
            add(c['name'], cup=True)
    for r in read_country(root / country_data.MATRIX, country):
        if r.get('world') == '2627' and kind_of(r.get('name')) != 'campionati':
            add(r.get('name'))
    pools = comp / 'bottom_pools.json'
    clubs = adopt._load(pools).get('clubs', []) if pools.is_file() else []
    out['pool'] = (decided.get('pool') or {}).get('count') or sum(1 for c in clubs if c.get('country') == number)
    return out


GENERIC_WORDS = {'fc', 'cf', 'sc', 'ac', 'club', 'deportivo', 'dep', 'sport', 'sporting', 'atletico', 'atl', 'union',
                 'juventud', 'real', 'social', 'universidad', 'academia'}


def similar_clubs(name, have):
    """Clubs of the game that may be the same club under another spelling: they share a telling word."""
    import recipes                                          # its matching also drops the accents
    words = {w for w in recipes.plain(name).split() if len(w) > 3 and w not in GENERIC_WORDS}
    out = []
    reserve = recipes.plain(name).split()[-1:] in (['b'], ['ii'])
    for other in have:
        theirs = recipes.plain(other).split()
        if reserve and theirs[-1:] not in (['b'], ['ii']):     # a reserve side is never the first team
            continue
        if any(w == t or (len(t) > 4 and w.startswith(t)) for w in words for t in theirs if t not in GENERIC_WORDS):
            out.append(other)
    return sorted(out)


def bare_name(name):
    import recipes
    words = [w for w in recipes.plain(name).split() if w not in GENERIC_WORDS]
    return ' '.join(words)


def match_top_division(names, clubs, strict=False):
    """The collected first division and the game's first division are the same clubs: pair them one to one.
    Equal names first, then names equal without generic words, then the only look-alike, and at the end the only
    club left on each side. -> {collected name: game name}; what is not certain is left out."""
    import native_clubs
    import recipes
    free, out, names = set(clubs), {}, sorted(set(names))
    same_count = len(names) == len(free)

    def take(rule):
        changed = False
        for n in names:
            if n in out:
                continue
            found = [c for c in free if rule(n, c)]
            if len(found) == 1:
                out[n] = found[0]
                free.discard(found[0])
                changed = True
        return changed

    take(lambda n, c: native_clubs.ascii_upper(n, 16) == c or recipes.plain(n) == recipes.plain(c))
    take(lambda n, c: bool(bare_name(n)) and bare_name(n) == bare_name(c))
    if strict:      # outside the first division only the same name, or the same name without generic words
        return out
    take(lambda n, c: difflib.SequenceMatcher(None, bare_name(n), bare_name(c)).ratio() >= 0.85)
    while take(lambda n, c: c in similar_clubs(n, free)):
        pass
    left = [n for n in names if n not in out]
    if same_count and len(left) == 1 and len(free) == 1:
        out[left[0]] = free.pop()
    return out


def short_name(name, taken):
    """A 16-character game name that is not already used: the longest word is cut first, the last one is kept."""
    import native_clubs
    words = native_clubs.ascii_upper(name, 64).split()
    while len(' '.join(words)) > 16:
        longest = max(range(max(1, len(words) - 1)), key=lambda i: len(words[i]))
        if len(words[longest].rstrip('.')) <= 3:
            break
        words[longest] = words[longest].rstrip('.')[:-2] + '.'
    text = ' '.join(words)[:16]
    n = 2
    while text in taken:
        text = text[:14] + ' %d' % n
        n += 1
    return text


CLUB_ANSWER = 'CLUB '


def club_answers(country, folder=None):
    """Lines "CLUB <name> = <game club>" or "CLUB <name> = NUOVO" of the answer files. -> {name: game club or ''}"""
    raw_folder = folder
    folder = Path(folder or downloads_folder())
    out = {}
    for source in answer_files(country, raw_folder):
        for line in source.read_text(encoding='utf-8-sig').splitlines():
            line = line.strip()
            if line.startswith(CLUB_ANSWER) and '=' in line:
                name, _, value = line[len(CLUB_ANSWER):].partition('=')
                out[name.strip()] = '' if value.strip().upper() == 'NUOVO' else value.strip()
    return out


def top_division_matches(root, structure, source):
    """Names of the collected results paired one to one with the clubs the game already has, division by division: the
    results block of a division (the first one may sit in `apertura_clausura.results`) with the game's clubs of that
    level. A level the game does not have gives nothing."""
    import adopt
    import recipes
    number = structure.get('number')
    league = next((r for r in structure.get('recipes') or [] if r.get('template') == 'league'), None)
    if not league or not source.is_file():
        return {}
    collected = recipes.collected(adopt._load(source))
    game = {}
    for f in (Path(root) / 'data_json/worlds/2627/teams').glob('*.json'):
        if f.name.endswith('_POOL.json'):
            continue
        for t in adopt._load(f).get('teams', []):
            if t['team']['country_number'] == number:
                game.setdefault(t['team']['league'], []).append(t['team']['team_name'])
    out = {}
    for level, d in enumerate(league.get('divisions') or []):
        block = d.get('results') or ((league.get('apertura_clausura') or {}).get('results') if not level else None)
        blocks = block if isinstance(block, list) else [block] if block else []
        rows = [r for b in blocks for r in (collected.get(b) or [])]
        if rows and game.get(level):
            out.update(match_top_division([r[k] for r in rows for k in ('home', 'away')], game[level]))
    return out


GENERIC_CLUB_WORDS = {'fc', 'cf', 'club', 'ca', 'cd', 'sc', 'ac', 'atletico', 'deportivo', 'montevideo', 'de', 'del', 'la', 'el'}


def equivalent_names(wanted, matched):
    """Names written in other recipes (cups) for a club the results already paired with a game club: the same words
    without the generic ones (FC, Club, Atlético, Deportivo, Montevideo ...) are the same club ("Deportivo Maldonado" =
    "Maldonado"); any other word ("Racing Durazno", "Nacional Florida") makes it another club. Only when one paired
    name fits. -> {wanted name: game club}"""
    import recipes

    def core(name):
        return frozenset(w for w in recipes.plain(name).split() if w not in GENERIC_CLUB_WORDS)
    by_core = {}
    for rname, gname in matched.items():
        by_core.setdefault(core(rname), set()).add(gname)
    out = {}
    for name in wanted:
        if '(' in name or name in matched:
            continue
        found = by_core.get(core(name)) or set()
        if len(found) == 1 and core(name):
            out[name] = next(iter(found))
    return out


def create_missing_clubs(root, country, read=None, write=print):
    """Clubs named by the league recipes (or by the results they use) that the game does not have: listed, and on
    confirmation written as real clubs with TEST players in the state's club file, which the normal insertion
    then builds. -> names added"""
    read = read or ask
    import adopt
    import native_clubs
    import recipes
    root = Path(root)
    structure = adopt.structure_path(country, root)
    if not structure.is_file():
        return []
    s = adopt._load(structure)
    source = root / 'SWOS_Roster_Research/results_2627/competition_candidates' / (country + '.json')
    wanted_names = recipes.new_club_names(s.get('recipes') or [], adopt.country_dossier(root, country))
    seen_names, unique_names = set(), []      # "Bella Vista" and "BELLA VISTA" are one club, not two packets
    for n in wanted_names:
        key = native_clubs.ascii_upper(n, 64)          # two clubs may share the first 16 letters: they are still two
        if key not in seen_names:
            seen_names.add(key)
            unique_names.append(n)
    wanted_names = unique_names
    have = adopt.country_clubs(root, adopt.definition_number(country, root))
    aliases = dict(s.get('clubAliases') or {})
    # a club made by an earlier run (listed as new in the approval) is the club that exists now: not a new one, and
    # its 16-letter game name must not be taken for a clash with itself
    sys.path.insert(0, str(root / 'tools/competition_research'))
    import country_operational
    created = set((country_operational.approval(root, country, '2627') or {}).get('testClubs') or [])
    # the clubs an earlier run put in the state's extra club files (<NAME>_2.json) are the importer's own: a wanted
    # name whose 16-letter game name is one of them already exists, whatever the approval says
    number = adopt.definition_number(country, root)
    manifest = adopt._load(root / 'data_json/worlds/2627/competitions/team_files.json').get('files', [])
    ours = set()
    for e in manifest:
        if e.get('country') == number and e.get('file'):
            ours |= {t['team']['team_name'] for t in adopt._load(root / 'data_json/worlds/2627' / e['file']).get('teams', [])}
    already = {n for n in wanted_names if native_clubs.ascii_upper(n, 16) in ours}
    created |= already
    # an alias to a game name that does not exist (left by a run that did not finish) is dropped: it is worked out again
    aliases = {k: v for k, v in aliases.items() if v in have or v in created}
    all_wanted = set(wanted_names)       # a club registered by an earlier run that the recipes still name stays registered
    wanted_names = [n for n in wanted_names if n not in created and aliases.get(n) not in created]
    matched = top_division_matches(root, s, source)
    game_names = []
    def save_approval(missing):
        # the decisions of a country live in its matrix file: change them only through the canonical writer
        sys.path.insert(0, str(root / 'tools/competition_research'))
        import country_operational
        current = country_operational.approval(root, country, '2627')
        approval = json.loads(json.dumps(current)) if current else {
            'schema': 'SWOS_USER_APPROVALS_1', 'world': '2627', 'country': country, 'competitions': {},
            'approvedBy': 'utente 15/12/2026: club reali con rosa TEST; elenco confermato nell importatore'}
        approval['testClubs'] = list(game_names) if game_names else (
            [n for n in (approval.get('testClubs') or [])
             if n in already or n in have or n in missing or n in all_wanted]
            + [n for n in sorted(already) + missing if n not in (approval.get('testClubs') or [])])
        # a club of another country with the same name is a different club: declared, or it would be skipped
        elsewhere = {t['team']['team_name'] for f in (root / 'data_json/worlds/2627/teams').glob('*.json')
                     for t in adopt._load(f).get('teams', [])}
        twins = [n for n in missing if native_clubs.ascii_upper(n, 16) in elsewhere]
        if twins:
            bindings = approval.setdefault('catalogueBindings', {})
            have_rows = {r.get('name') for r in bindings.get('newClubs', [])}
            bindings['newClubs'] = list(bindings.get('newClubs', [])) + [{'name': n, 'homonym': True}
                                                                        for n in twins if n not in have_rows]
            write('Stesso nome di un club di un altro Stato (creati come club diversi): ' + ', '.join(twins))
        country_operational.refresh(root, country, '2627', new_approval=approval, expected_approval=current)
        return missing
    matched = dict(matched, **equivalent_names(wanted_names, matched))
    new_matches = {n: c for n, c in matched.items() if n not in aliases and n not in have and n != c}
    if new_matches:
        write('\nCLUB GIA NEL GIOCO CON UN ALTRO NOME (%d), abbinati da soli: ' % len(new_matches) +
              ', '.join('%s = %s' % kv for kv in sorted(new_matches.items())))
        aliases.update(new_matches)
        s['clubAliases'] = aliases
        adopt._write(structure, s)
    # a game name is 16 characters: "Sporting Cristal B" must not be taken for "SPORTING CRISTAL"
    taken, renamed, missing = set(have), {}, []
    for n in wanted_names:
        cut = native_clubs.ascii_upper(n, 16)
        if n in aliases or n in have:
            continue
        full = native_clubs.ascii_upper(n, 64)
        if cut in taken and len(full) > 16:
            renamed[n] = short_name(n, taken - ours)      # a club this importer made is not a clash with itself
            if renamed[n] in ours:
                already.add(n)
            else:
                taken.add(renamed[n])
                missing.append(renamed[n])
        elif cut not in have:
            taken.add(cut)
            missing.append(n)
    if renamed:
        aliases.update(renamed)
        s['clubAliases'] = aliases
        adopt._write(structure, s)
        write('Nomi accorciati per il gioco (16 lettere): ' + ', '.join('%s -> %s' % kv for kv in renamed.items()))
    # 16-letter game names: two distinct new clubs may share the first 16 letters (Academia Puerto Cabello B / C):
    # the next one gets a shortened game name, kept as an alias of its real name
    approved_now = [n for n in (country_operational.approval(root, country, '2627') or {}).get('testClubs') or []
                    if n not in have]
    ours_cuts = {native_clubs.ascii_upper(c, 16) for c in ours}
    taken16 = {native_clubs.ascii_upper(c, 16) for c in have} | ours_cuts
    game_names, renamed16 = [], {}
    for orig in approved_now + [m for m in missing if m not in approved_now]:
        cur = aliases.get(orig, orig)
        cut = native_clubs.ascii_upper(cur, 16)
        if cut in ours_cuts:                     # already built in an earlier run
            if cur not in game_names:
                game_names.append(cur)
            continue
        if cut in taken16:
            cur = short_name(cur, taken16)
            aliases[orig] = cur
            renamed16[orig] = cur
            cut = native_clubs.ascii_upper(cur, 16)
        taken16.add(cut)
        if cur not in game_names:
            game_names.append(cur)
    if renamed16:
        s['clubAliases'] = aliases
        adopt._write(structure, s)
        write('Nomi accorciati per il gioco (16 lettere): ' + ', '.join('%s -> %s' % kv for kv in sorted(renamed16.items())))
    said_all = club_answers(country)
    extra_alias = {k: v for k, v in said_all.items() if v and aliases.get(k) != v}
    if extra_alias:
        aliases.update(extra_alias)
        s['clubAliases'] = aliases
        adopt._write(structure, s)
    if not missing:
        return save_approval([]) and [] if already else []
    used = set(aliases.values()) | set(matched.values())    # a game club already paired is not offered again
    doubts = {n: c for n, c in ((n, [c for c in similar_clubs(n, have) if c not in used]) for n in missing) if c}
    for n, candidates in list(doubts.items()):             # the one candidate is a club this importer made: it is that club
        if len(candidates) == 1 and candidates[0] in ours:
            aliases[n] = candidates[0]
            missing.remove(n)
            already.add(n)
            del doubts[n]
            s['clubAliases'] = aliases
    said = club_answers(country)
    for name, target in said.items():                       # aliases of source names (players files) to game clubs
        if target:
            aliases[name] = target
            if name in missing:
                missing.remove(name)
    for name, candidates in list(doubts.items()):           # answers written by the agent in the questions file
        if name in said:
            if said[name]:
                aliases[name] = said[name]
                missing.remove(name)
            del doubts[name]
    if said:
        s['clubAliases'] = aliases
    s.pop('clubDoubts', None)
    if doubts:                                              # never make a second copy of a club: these wait
        s['clubDoubts'] = doubts
        missing = [n for n in missing if n not in doubts]
        write('\nNOMI DA CONTROLLARE (%d), messi nel file delle domande per l agente: ' % len(doubts) +
              ', '.join(sorted(doubts)))
    adopt._write(structure, s)
    if not missing:
        return save_approval([]) and [] if already else []
    write('\nCLUB NUOVI DA CREARE (%d), con giocatori TEST finche non arrivano le rose:' % len(missing))
    write('  ' + ', '.join(missing))
    write('Club del paese gia nel gioco: ' + ', '.join(sorted(have)))
    return save_approval(missing)


def game_divisions(root, number):
    """[(league competition id, club names)] of the divisions the game has for a country."""
    import adopt
    import recipes
    comp = adopt.competitions_dir(Path(root))
    row = next((r for r in adopt._load(comp / 'leagues.json').get('leagues', [])
                if r['comp']['team_number'] == number), None)
    if not row:
        return []
    clubs = {}
    for f in (comp.parent / 'teams').glob('*.json'):
        if f.name.endswith('_POOL.json'):
            continue
        for t in adopt._load(f).get('teams', []):
            if t['team']['country_number'] == number:
                clubs.setdefault(t['team']['league'], []).append(t['team']['team_name'])
    return [(recipes.league_id(number, row['comp']['comp_id'], level), sorted(clubs.get(level) or []))
            for level in range(row.get('divisions_count') or 0)]


def add_cups(root, country, write=print):
    """Cups and supercups of the confirmed list for a country whose championships are already there."""
    import adopt
    path = adopt.structure_path(country, Path(root))
    if not path.is_file():
        return 0
    cups = auto_cups(root, country, None, write)
    if cups:
        s = adopt._load(path)
        s['recipes'] = list(s.get('recipes') or []) + cups
        adopt._write(path, s)
    return len(cups)


def scope_sizes(dossier, count):
    """The number of clubs of each division when an approved scope of the dossier lists them (a list of integers as long as
    the pyramid, e.g. "AUF": [16, 14, 29, 12]). [] when it does not."""
    found = []

    def walk(o):
        if isinstance(o, dict):
            for k, v in o.items():
                if isinstance(v, list) and len(v) == count and all(isinstance(x, int) and 4 <= x <= 40 for x in v):
                    found.append(v)
                walk(v)
        elif isinstance(o, list):
            for v in o:
                walk(v)
    walk(dossier or {})
    return found[-1] if found else []


def pool_from_dossier(dossier):
    """The clubs of the reserve pool the dossier holds as a draw: (mandatory, candidates), each a list of {name, city}.
    Mandatory = clubs already in (a list under a key that says "mandatory"), candidates = the list under pool.candidates."""
    mandatory, candidates = [], []

    def walk(o, key):
        if isinstance(o, dict):
            for k, v in o.items():
                walk(v, k)
        elif isinstance(o, list) and o and all(isinstance(x, dict) and x.get('name') for x in o):
            if key == 'mandatory' and not mandatory:
                mandatory.extend(o)
            elif key == 'candidates' and not candidates:
                candidates.extend(o)
    walk(dossier or {}, '')
    return mandatory, candidates


def draw_pool(root, country, structure, dossier, wanted, taken):
    """The pool of `wanted` clubs: the mandatory ones plus the rest drawn once from the candidates, and the draw is saved
    in the state's definition (seed and clubs) so that it does not change at the next insertion.
    -> (club names, note) or ([], reason). A club name that another club already has gets its town: "Nacional (Florida)"."""
    import random
    import secrets
    import recipes
    saved = structure.get('poolDraw')
    if isinstance(saved, dict) and len(saved.get('clubs') or []) == wanted:
        return list(saved['clubs']), 'sorteggio gia salvato (seme %s)' % saved.get('seed')
    mandatory, candidates = pool_from_dossier(dossier)
    if not candidates or len(candidates) < wanted:
        return [], 'nel dossier ci sono %d candidati, ne servono %d' % (len(candidates), wanted)
    key = lambda c: (recipes.plain(c['name']), recipes.plain(c.get('city') or ''))
    chosen = []
    for c in mandatory:
        if key(c) not in [key(x) for x in chosen]:
            chosen.append(c)
    rest = [c for c in candidates if key(c) not in [key(x) for x in chosen]]
    need = wanted - len(chosen)
    if need < 0 or need > len(rest):
        return [], 'gli obbligatori sono %d, il pool e %d, i restanti %d' % (len(chosen), wanted, len(rest))
    seed = secrets.randbits(48)
    drawn = random.Random(seed).sample(rest, need)
    everyone = chosen + drawn
    count = {}
    for c in everyone:
        count[recipes.plain(c['name'])[:9]] = count.get(recipes.plain(c['name'])[:9], 0) + 1
    names = []
    for c in everyone:
        stem = recipes.plain(c['name'])[:9]
        clash = count[stem] > 1 or stem in taken
        names.append('%s (%s)' % (c['name'], c['city']) if clash and c.get('city') else c['name'])
    structure['poolDraw'] = {'seed': seed, 'clubs': names, 'mandatory': [n for n in names[:len(chosen)]],
                             'drawn': names[len(chosen):], 'candidates': len(candidates), 'date': time.strftime('%Y-%m-%d')}
    return names, 'sorteggio fatto ora (seme %d): %d obbligatori + %d estratti su %d' % (seed, len(chosen), need, len(rest))


def auto_recipe(root, country, read=None, write=print):
    """Prepare the league recipe from the confirmed pyramid, the collected results and the written finals, so the
    operator does not have to. -> True when a recipe was accepted"""
    read = read or ask
    import adopt
    import recipes
    path = adopt.structure_path(country, Path(root))
    if not path.is_file():
        return False
    s = adopt._load(path)
    names = (s.get('scope') or {}).get('campionati') or []
    if not names or any(r.get('template') == 'league' for r in s.get('recipes') or []):
        return False
    number = s.get('number')
    rows = adopt._load(adopt.competitions_dir(Path(root)) / 'leagues.json').get('leagues', [])
    have = next((r for r in rows if r['comp']['team_number'] == number), None)
    if have and have['divisions_count'] == len(names):
        return False                                        # the pyramid is already in the game
    dossier = adopt.country_dossier(root, country)
    partial = {}
    hints = {'sizes': scope_sizes(dossier, len(names)), 'moves': (s.get('scope') or {}).get('movements'), 'levels': [
        {recipes.plain(c) for c in clubs} for _id, clubs in game_divisions(root, number)]}
    recipe, missing = recipes.propose_league(names, dossier, s.get('finals'), partial, hints)
    if not recipe:
        write('\nCampionati non preparabili da soli, mancano: ' + '; '.join(missing))
        if partial.get('divisions'):       # the questions file gets a recipe already filled with what is known
            s['leagueMissing'] = missing
            wanted_pool = (s.get('scope') or {}).get('pool') or 0
            if wanted_pool and not recipes.pool_candidates(dossier):
                taken = {recipes.plain(c)[:9] for _i, clubs in game_divisions(root, number) for c in clubs}
                picked, why = draw_pool(root, country, s, dossier, wanted_pool, taken)
                if picked:
                    partial['divisions'][-1]['pool'] = {'clubs': picked}
                write('  Pool da %d club: %s' % (wanted_pool, why))
            s['leagueTemplate'] = {'template': 'league', 'name': names[0].upper(), 'replace': True,
                                   'divisions': partial['divisions']}
            adopt._write(path, s)
            write('Nel file delle domande trovi la ricetta del campionato gia compilata con quello che si sa.')
        return False
    write('\nCAMPIONATI PREPARATI DAI DATI RACCOLTI:')
    for name, d in zip(names, recipe['divisions']):
        finals = d.get('then') or (recipe.get('apertura_clausura') or {}).get('then') if d is recipe['divisions'][0] \
            else d.get('then')
        write('  %s: risultati "%s", regolare %s / %s%s%s' % (
            name, d['results'].split('.')[-2], d['first'], d['last'],
            ', Apertura e Clausura' if d is recipe['divisions'][0] and recipe.get('apertura_clausura') else '',
            ', fasi finali scritte' if finals else ''))
    wanted = (s.get('scope') or {}).get('pool') or 0
    clubs = recipes.pool_candidates(dossier)
    if recipe and wanted:
        if len(clubs) >= wanted:
            recipe['divisions'][-1]['pool'] = {'clubs': clubs[:wanted]}
            write('  Pool sotto l ultima divisione (%d club raccolti): %s' % (wanted, ', '.join(clubs[:wanted])))
        else:
            write('  Pool: servono %d club, nei dati ce ne sono %d' % (wanted, len(clubs)))
    cups = auto_cups(root, country, recipe, write) if recipe else []
    write('Invio = li uso, n = no')
    try:
        if read('> ').strip().lower().startswith('n'):
            return False
    except (EOFError, KeyboardInterrupt):
        return False
    # "afterLeague": cups and supercups of clubs that only exist once these championships are created
    s['recipes'] = list(s.get('recipes') or []) + [recipe] + cups + list(s.pop('afterLeague', []))
    s['cupMissing'] = adopt._load(path).get('cupMissing') or {}        # written while preparing the cups
    adopt._write(path, s)
    return True


def auto_cups(root, country, league=None, write=print):
    """Cups of the confirmed list that nobody described yet, prepared from the matrix sheets. `league` = the league
    recipe just accepted. -> recipes"""
    import adopt
    import recipes
    s = adopt._load(adopt.structure_path(country, Path(root)))
    scope = s.get('scope') or {}
    described = {r.get('name', '').upper(): r for r in (s.get('recipes') or []) + (s.get('afterLeague') or [])}
    have_already = [set(recipes.plain(c['name']).split()) - set(CUP_WORDS) for c in
                    adopt._load(adopt.competitions_dir(Path(root)) / 'ce_competitions.json').get('competitions', [])
                    if c.get('country') == s.get('number')]
    for name in list(scope.get('coppe') or []) + list(scope.get('supercoppe') or []):
        words = set(recipes.plain(name).split()) - set(CUP_WORDS)
        if any(words <= n or (n and n <= words) for n in have_already):     # already in the game
            described[name.upper()] = {}
    missing = [n for n in scope.get('coppe') or [] if n.upper() not in described]
    supercups = [n for n in scope.get('supercoppe') or [] if n.upper() not in described]
    if not missing and not supercups:
        return []
    number = s.get('number')
    dossier = adopt.country_dossier(root, country)
    leagues = []
    blocks = recipes.collected(dossier or {})
    rows_ = adopt._load(adopt.competitions_dir(Path(root)) / 'leagues.json').get('leagues', [])
    have = next((r for r in rows_ if r['comp']['team_number'] == number), None)     # its id is kept
    comp = have['comp']['comp_id'] if have else (league or {}).get('comp_id')
    if not league:
        leagues = game_divisions(root, number)
    for level, d in enumerate((league or {}).get('divisions') or [] if comp else []):
        rows = blocks.get(d.get('results')) or []
        if rows:
            leagues.append((recipes.league_id(number, comp, level),
                            sorted({r[k] for r in rows for k in ('home', 'away')})))
    out, lacking = [], {}
    for name in missing:
        recipe, why = recipes.propose_cup(name, dossier, leagues)
        if not recipe:
            write('  %s non preparabile da sola (va nel file delle domande): %s' % (name, '; '.join(why)))
            lacking[name] = '; '.join(why)
            continue
        rules = (s.get('cupRules') or {}).get(recipe['name'])           # regulation crossings of the state file
        if rules:
            recipe.update(rules)
        write('  %s: gironi e risultati dalla scheda, %s' % (
            recipe['name'], 'incroci da regolamento' if rules else 'tabellone sorteggiato dal CE'))
        out.append(recipe)
    cups = [r for r in out + list(described.values()) if r.get('template') == 'coppa']
    top = leagues[0][0] if leagues else None
    if top and (league or {}).get('apertura_clausura', {}).get('annual'):
        top = (top & ~0xFF) + 2                       # the champion is decided in the Clausura competition
    for name in supercups:
        recipe, why = recipes.propose_supercup(name, dossier, top, [c['name'] for c in cups])
        if not recipe:
            write('  %s non preparabile da sola (va nel file delle domande): %s' % (name, '; '.join(why)))
            lacking[name] = '; '.join(why)
            continue
        write('  %s: campione contro vincitrice della coppa, dalla regola scritta' % recipe['name'])
        out.append(recipe)
    s['cupMissing'] = lacking
    adopt._write(adopt.structure_path(country, Path(root)), s)
    return out


def ask_scope(root, country, read=None, write=print):
    """Show the proposal, let the user correct it, keep the confirmed answer in the country's definition file."""
    read = read or ask
    import adopt
    scope = json.loads(json.dumps(proposal(root, country)))
    write('\nCOMPETIZIONI DA INSERIRE PER %s (Invio = va bene, oppure riscrivi l\'elenco separato da virgole, '
          '- = nessuna)' % country)
    try:
        for key, label in KINDS:
            write('%s (%d): %s' % (label, len(scope[key]), ', '.join(scope[key]) or 'nessuna'))
            answer = read('> ').strip()
            if answer:
                scope[key] = [] if answer == '-' else [n.strip() for n in answer.split(',') if n.strip()]
        write('Club nel pool sotto i campionati: %d' % scope['pool'])
        answer = read('> ').strip()
        if answer.isdigit():
            scope['pool'] = int(answer)
    except (EOFError, KeyboardInterrupt):
        write('Nessuna risposta: elenco non confermato.')
        return scope
    path = adopt.structure_path(country, Path(root))
    if path.is_file():
        structure = adopt._load(path)
    else:
        structure = {'schema': adopt.STRUCTURE_SCHEMA, 'world': '2627', 'country': country,
                     'number': adopt.definition_number(country, Path(root)), 'parts': {}}
    structure['scope'] = scope
    adopt._write(path, structure)
    return scope


def scope_gaps(root, country, scope):
    """-> what the user asked for and the game does not have"""
    import adopt
    root = Path(root)
    number = adopt.definition_number(country, root)
    comp = root / 'data_json/worlds/2627/competitions'
    row = next((r for r in adopt._load(comp / 'leagues.json').get('leagues', [])
                if r['comp']['team_number'] == number), None)
    missing = []
    have = row['divisions_count'] if row else 0
    if len(scope['campionati']) != have:
        missing.append('campionati: richiesti %d, nel gioco %d' % (len(scope['campionati']), have))
    names = [set(plain(c['name']).split()) - set(CUP_WORDS)
             for c in adopt._load(comp / 'ce_competitions.json').get('competitions', []) if c.get('country') == number]
    for key in ('coppe', 'supercoppe'):
        for wanted_name in scope[key]:
            words = set(plain(wanted_name).split()) - set(CUP_WORDS)
            if not any(words <= n or (n and n <= words) for n in names):
                missing.append('manca %s' % wanted_name)
    pools = comp / 'bottom_pools.json'
    clubs = adopt._load(pools).get('clubs', []) if pools.is_file() else []
    count = sum(1 for c in clubs if c.get('country') == number)
    doc = adopt._load(pools) if pools.is_file() else {}
    for entry in doc.get('countries', []):          # pool clubs that are ordinary team records
        if entry.get('country') == number:
            count += sum(len(p.get('pool_keys') or []) for p in entry.get('pyramids', []) if p.get('native_pool'))
    # a division whose native definition draws its members from a shared family pool (pool_draw):
    # the pool is the listed reserve clubs plus the division's own places
    divisions_row = row.get('divisions') or [] if row else []
    for cal in adopt._load(comp / 'league_calendar.json').get('leagues', []):
        if cal.get('team_number') != number:
            continue
        pd = ((cal.get('native_ce_definition') or {}).get('pool_draw'))
        if isinstance(pd, dict) and isinstance(pd.get('pool'), list):
            lvl = cal.get('division') or 0
            teams = divisions_row[lvl]['teams'] if lvl < len(divisions_row) else 0
            count = max(count, len(pd['pool']) + int(teams))
    if count < scope['pool']:
        missing.append('pool: richiesti %d club, nel gioco %d' % (scope['pool'], count))
    return missing


# --------------------------------------------------------------- the whole state in one go
def step(log, title, run):
    start = time.time()
    print('\n=== %s ===' % title, flush=True)
    try:
        ok, note = run()
    except Exception as exc:                  # one failed step must not hide the others
        ok, note = False, str(exc)[:600]
    seconds = round(time.time() - start)
    log.append((title, ok, seconds, note))
    print('%s  %s (%d s) %s' % ('OK' if ok else 'NO', title, seconds, note), flush=True)
    return ok


def inserter(*args):
    r = subprocess.run([sys.executable, '-u', str(HERE / 'inserter.py')] + list(args), cwd=ROOT,
                       capture_output=True, text=True, encoding='utf-8', errors='replace')
    return r.returncode, (r.stdout or '') + (r.stderr or '')


def insert_state(country, years=3, game=True):
    import adopt
    import inserter as ins
    os.environ['SWOS_SKIP_GAME_CHECK'] = '1'      # this flow runs the game check itself, once, at the end
    log, output = [], []
    pick_pyramid(ROOT, country)               # a pyramid handed over in the answer file is proposed first
    scope = ask_scope(ROOT, country)          # asked before anything is written
    pick_finals(ROOT, country)                # finals written in the answer file, before the recipes that name them
    pick_recipes(ROOT, country)               # the recipes of the answer file say which clubs are needed
    pick_honours(ROOT, country)               # past winners of the answer file are kept for later
    decide_conflicts(ROOT, country)           # what the answers change in held values: the user decides
    if not auto_recipe(ROOT, country):
        add_cups(ROOT, country)
    create_missing_clubs(ROOT, country)
    # First run: the whole batch of missing-data questions (rules, clubs, players) is written before inserting anything
    gap_dir = ROOT / 'diagnostica/LOG/LACUNE' / country
    if not all((gap_dir / name).is_file() for name in ('LACUNE_REGOLE.txt', 'LACUNE_CLUB.txt', 'LACUNE_GIOCATORI.txt')):
        print('Domande iniziali (lacune regole, club, giocatori) in ' + str(gap_dir))
        write_gap_files(ROOT, country)
    started = time.time()

    def files():
        copied = ins.fetch_downloaded_exports(ROOT)
        accepted, rejected = pick_answers(ROOT, country)
        apply_open_answers(ROOT, country)
        _taken, wrong_finals = pick_finals(ROOT, country)
        rejected += wrong_finals
        described, wrong = pick_recipes(ROOT, country)
        rejected += wrong
        skipped = []
        try:
            import bookmark_players
            there = [p.name for p, _ in bookmark_players.standard_files(ROOT, country)]
            skipped = ['%s NON LETTO: %s' % kv for kv in bookmark_players.rejected_files(ROOT, country)]
        except (OSError, ValueError, KeyError, ImportError):
            there = []
        return not rejected, '%d file dei preferiti presi dai Download, %d gia nella cartella (%s); %d risposte, %d ricette; %s' % (
            len(copied or []), len(there), ', '.join(there) or 'nessuno', accepted, described, ' | '.join((rejected + skipped)[:3]))

    def run(ok_codes, *args):
        def call():
            code, text = inserter(*args)
            output.append(text)
            tail = [x for x in text.strip().splitlines() if x.strip()]
            bad = [x for x in tail if 'BLOCCAT' in x or x.startswith('NO  ')]
            note = ' | '.join(bad[:4] or tail[-1:])[:600]
            if 'COMPILABILI: 0' in note and 'BLOCCATI' in note and code in ok_codes:
                note = ('schede della matrice: nessun pacchetto pronto da pubblicare (restano come prova, nulla viene '
                        'sovrascritto); i dati inseriti vengono dalle definizioni e dalle risposte')
            if any('serve ricompilare il gioco' in x for x in tail):
                note = ('ATTENZIONE: il programma del gioco e cambiato (voci originali tolte dai menu): ricompilarlo con '
                        'AVVIA_SWOS prima di provarlo, la prova nel gioco usa quello vecchio')
            elif note.startswith('ELENCO INTERNO') and 'non toccato' in note:
                note = 'elenco interno del gioco non modificato: il gioco lo allarga da solo dalle definizioni'
            return code in ok_codes, note
        return call

    step(log, 'File scaricati', files)

    def manifest_check():
        import native_clubs
        lines = native_clubs.register_orphan_segments('2627')       # a club file the manifest lost is registered again
        return True, ' | '.join(lines) or 'club file tutti registrati'
    step(log, 'Registro dei file club', manifest_check)

    def own_competitions():
        # the competitions of a state put in by the importer are the CE's: the original play-off and cup rows of the
        # country in the game's lists (the "OG links" in the competition menus) are taken out by the next step
        import adopt
        path = adopt.structure_path(country, ROOT)
        if not path.is_file():
            return True, 'nessuna definizione dello Stato'
        definition = adopt._load(path)
        if definition.get('ceOwnsCompetitions') is True:
            return True, 'gia impostato: le voci originali del paese escono dai menu'
        definition['ceOwnsCompetitions'] = True
        adopt._write(path, definition)
        return True, 'impostato: le voci originali del paese escono dai menu'
    step(log, 'Competizioni del CE', own_competitions)
    def questions():
        import evidence_publish
        import gap_exchange
        converted, _ = gap_exchange.prepare(ROOT, country, apply=False, row_overrides={})
        rule_lines = gap_exchange.gap_log(ROOT, country, converted)
        rows = question_rows('\n'.join(rule_lines))
        answered = answered_keys(ROOT, country)          # what an accepted answer already holds is not asked again
        asked = len(rows)
        rows = [r for r in rows if (r[0], r[2]) not in answered]
        placed = evidence_publish.approval_path(country, '2627', ROOT).is_file()
        if placed:
            rows = [r for r in rows if not r[0].startswith('legacy:')]
            extra = []
        else:
            def is_question(line):
                parts = [p.strip() for p in line.lstrip('# ').split('|')]
                return len(parts) == 4 and parts[1] in NEEDED and parts[3] in ('DATA_MISSING_OR_UNKNOWN',
                                                                              'SCOPE_OR_BINDING_REVIEW')
            extra = [l for l in rule_lines[1:] if not is_question(l)]
        path = write_questions(ROOT, country, rows, names=row_names(ROOT, country), extra_lines=extra)
        return True, '%d domande in %s (%d gia risposte, non richieste)' % (len(rows), path, asked - len(rows))

    def skip_list():
        path, doc = wanted(ROOT, country)
        return True, '%d rose complete, %d da scaricare: %s' % (len(doc['players']['done']),
                                                               len(doc['players']['todo']), path)

    def requested():
        missing = scope_gaps(ROOT, country, scope)
        return not missing, '; '.join(missing) or 'tutte le competizioni richieste sono nel gioco'

    def once(title, fn):
        if not any(t == title for t, _ok, _s, _n in log):
            step(log, title, fn)

    if step(log, 'Controllo definizioni', run((0,), '--check-definitions', country)):
        step(log, 'Inserimento dati verificati', run((0, 2), '--batch-countries', country, '--apply-verified'))
        step(log, 'Competizioni dalle definizioni', run((0,), '--build-definitions', country))
        adopt.refresh_offer_levels(ROOT)      # before the game check reads it
        step(log, 'Giocatori nelle rose', run((0,), '--players', country, '--apply-verified'))
        # the questions for the agent first: they are what the operator needs, whatever the tests say
        once('Competizioni richieste', requested)
        once('Domande per l\'agente', questions)
        once('Elenco per i preferiti', skip_list)
        missing_now = scope_gaps(ROOT, country, scope)
        fingerprint = tested_fingerprint(ROOT)
        structure_path = adopt.structure_path(country, ROOT)
        unchanged = structure_path.is_file() and adopt._load(structure_path).get('testedFingerprint') == fingerprint
        if missing_now:        # nothing to test: the competitions asked for are not in the game (user: tests are a waste of time)
            step(log, 'Prove del motore e del gioco', lambda: (True, 'saltate: mancano nel gioco ' + '; '.join(missing_now)[:300]))
        elif unchanged:        # same data and same game as at the last test that passed
            step(log, 'Prove del motore e del gioco', lambda: (True, 'saltate: dati del gioco e programma uguali all ultima prova riuscita'))
        else:
            import concurrent.futures
            with concurrent.futures.ThreadPoolExecutor(2) as pool:      # engine and game run side by side
                jobs = [pool.submit(step, log, 'Prova del motore',
                                    run((0,), '--state-check', country, '--years', str(years)))]
                if game:
                    def game_run():
                        r = subprocess.run([sys.executable, '-u', str(HERE / 'game_check.py'), country], cwd=ROOT,
                                           capture_output=True, text=True, encoding='utf-8', errors='replace')
                        output.append(r.stdout or '')
                        bad = [x for x in (r.stdout or '').splitlines() if x.startswith('NO  ')]
                        detail = ' | '.join(bad)[:400]
                        if r.returncode != 0 and (r.stderr or '').strip():
                            output.append(r.stderr or '')
                            if not detail:
                                detail = (r.stderr or '').strip().splitlines()[-1][:400]
                        return r.returncode == 0, detail
                    jobs.append(pool.submit(step, log, 'Prova nel gioco', game_run))
                for job in jobs:
                    job.result()
            if all(ok for title, ok, _s, _n in log if title in ('Prova del motore', 'Prova nel gioco')) and any(
                    title in ('Prova del motore',) for title, _ok, _s, _n in log) and structure_path.is_file():
                definition = adopt._load(structure_path)
                definition['testedFingerprint'] = fingerprint
                adopt._write(structure_path, definition)

    once('Competizioni richieste', requested)
    once('Domande per l\'agente', questions)
    once('Elenco per i preferiti', skip_list)

    def coverage():
        rows = dossier_coverage(ROOT, country)
        target = ROOT / 'diagnostica/LOG' / ('COPERTURA_%s.txt' % country)
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text('\n\n'.join(rows) + '\n', encoding='utf-8')
        lost = sum(r.count('NON nella definizione') for r in rows)
        return True, '%d temi con frasi nel dossier e nulla nella definizione (elenco: %s)' % (lost, target)
    step(log, 'Dati del dossier non usati', coverage)

    def matrix_marks():
        marked, files = mark_matrix_inserted(ROOT, country)
        return True, ('%d righe della matrice segnate come inserite nel gioco (%d file)' % (marked, files)
                      if marked else 'nessuna riga da segnare (competizioni non ancora nel gioco o gia segnate)')
    step(log, 'Matrice: competizioni inserite', matrix_marks)
    try:
        step(log, 'File delle lacune (regole, club, giocatori)', lambda: (True, '; '.join(
            ['aggiornati'] + [x for x in [str(len(club_gap_lines(ROOT, country))) + ' club con lacune',
                                          str(len(player_gap_lines(ROOT, country))) + ' con giocatori senza dati']])))
        write_gap_files(ROOT, country, say=lambda *x: None)
    except (OSError, ValueError, KeyError, ImportError) as exc:
        log.append(('File delle lacune (regole, club, giocatori)', False, 0, 'NON AGGIORNATI: %s' % exc))
    total = round(time.time() - started)
    report = ['INSERIMENTO %s: %d min %02d s' % (country, total // 60, total % 60)]
    report += ['%s  %-32s %4d s  %s' % ('OK' if ok else 'NO', title, seconds, note)
               for title, ok, seconds, note in log]
    target = ROOT / 'diagnostica/LOG' / ('INSERIMENTO_%s.txt' % country)
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_text('\n'.join(report) + '\n\n' + '\n'.join(output), encoding='utf-8')
    print('\n' + '\n'.join(report) + '\nDettagli: %s' % target)
    return 0 if all(ok for _, ok, _, _ in log) else 2


def state_team_records(root, country):
    """-> [(file name, team record)] of the clubs the game holds for a state (TEAM files named after the country)."""
    import glob
    import game_check
    root = Path(root)
    name = game_check.country_name(country)
    if not name:
        return []
    out = []
    for f in sorted(glob.glob(str(root / 'data_json/worlds/2627/teams' / (name.upper().replace(' ', '_') + '*.json')))):
        doc = json.loads(Path(f).read_text(encoding='utf-8-sig'))
        out += [(Path(f).name, t) for t in doc.get('teams') or []]
    return out


PLACEHOLDER_KITS = (0, 1, 1, 1, 1, 0, 5)       # the provisional kit pair written for a club with no collected kits


def expected_club_names(root, country):
    """Clubs the approved leagues/cups of the state must hold (dossier membership lists / approval)."""
    root = Path(root)
    out = []

    def add(value):
        if isinstance(value, str) and len(value.strip()) > 2 and not value.startswith('http'):
            if value.strip() not in out:
                out.append(value.strip())

    def add_list(v):
        if isinstance(v, list) and 1 <= len(v) <= 80 and all(isinstance(x, str) for x in v):
            for x in v:
                add(x)

    try:
        import country_data
        dp = root / country_data.section_path(country, '2627', 'dossier')
        dossier = json.loads(dp.read_text(encoding='utf-8-sig')) if dp.is_file() else {}
    except Exception:
        dossier = {}
    superseded = set()
    for name, block in dossier.items():
        if isinstance(block, dict):
            sup = block.get('supersedes')
            for x in ([sup] if isinstance(sup, str) else (sup or [])):
                if isinstance(x, str):
                    tok = x.split('.')[0].split(' ')[0].strip()
                    if tok in dossier:
                        superseded.add(tok)

    def scan(o, path):
        if isinstance(o, dict):
            for k, v in o.items():
                if k == 'membership' and isinstance(v, dict):
                    for kk in ('names', 'active24', 'reserve12', 'allNames'):
                        add_list(v.get(kk))
                elif k == 'groups' and isinstance(v, dict) and 'pyramid' in path:
                    for gv in v.values():
                        add_list(gv)
                elif isinstance(v, (dict, list)):
                    scan(v, path + '.' + k)
        elif isinstance(o, list):
            for v in o:
                scan(v, path)

    for name, block in dossier.items():
        if isinstance(block, dict) and name not in superseded:
            scan(block, name)
    try:
        import evidence_publish
        approval = evidence_publish.load_approval(country, root=root) or {}
        for nd in approval.get('newDivisions') or []:
            add_list(nd.get('clubs') or [])
        for c in (approval.get('bracketCups') or {}).values():
            add_list(c.get('clubs') or [])
        add_list(approval.get('testClubs') or [])
        for n in (approval.get('clubDetails') or {}):
            add(n)
    except Exception:
        pass
    return out

def _norm_club(s):
    import unicodedata
    return ''.join(c for c in unicodedata.normalize('NFKD', str(s or '')).encode('ascii', 'ignore').decode().upper()
                   if c.isalnum())


def missing_expected_clubs(root, country, records):
    import native_clubs
    have = set()
    for _source, rec in records:
        n = rec['team'].get('team_name') or ''
        have.add(_norm_club(n))
        have.add(_norm_club(native_clubs.ascii_upper(n, 16)))
    out = []
    for n in expected_club_names(root, country):
        key = _norm_club(native_clubs.ascii_upper(n, 16))
        if _norm_club(n) in have or key in have:
            continue
        out.append(n)
    return out


def club_gap_lines(root, country):
    """Fields a club needs in the game that are still provisional or missing (the name is not asked): kits, coach, tactics.
    Only the clubs with at least one gap are listed, each with the fields (user 18/12/2026)."""
    lines = []
    for source, rec in state_team_records(root, country):
        t = rec['team']
        gaps = []
        kit = tuple(t.get(k) for k in ('primary_shirt_type', 'primary_stripes_color', 'primary_basic_color',
                                       'primary_shorts_color', 'primary_socks_color', 'secondary_shirt_type',
                                       'secondary_basic_color'))
        if kit == PLACEHOLDER_KITS:
            gaps.append('kit casa e trasferta (provvisori)')
        if str(t.get('coach_name') or '').startswith('COACH TBD') or not t.get('coach_name'):
            gaps.append('allenatore (provvisorio)')
        if not t.get('tactics') and t.get('tactics') != 0:
            gaps.append('tattica')
        if gaps:
            lines.append('%s (%s): %s' % (t.get('team_name'), source, '; '.join(gaps)))
    for n in missing_expected_clubs(root, country, state_team_records(root, country)):
        lines.append('%s (da inserire): squadra non ancora nel gioco; kit casa e trasferta, allenatore, tattica (mancanti)' % n)
    return lines


def player_gap_lines(root, country):
    """Clubs whose squad has players with missing data (skills and price all zero = TEST player) and which players."""
    lines = []
    records = state_team_records(root, country)
    for source, rec in records:
        t = rec['team']
        bad = [p for p in rec.get('players') or []
               if not any(p.get(k) for k in ('passing', 'velocity', 'heading', 'tackling', 'control', 'speed', 'finishing', 'price'))]
        if bad:
            names = ', '.join(str(p.get('player_name')) for p in bad)
            lines.append('%s (%s): %d giocatori su %d senza dati (%s)' % (t.get('team_name'), source, len(bad),
                                                                         len(rec.get('players') or []), names))
    for n in missing_expected_clubs(root, country, records):
        lines.append('%s (da inserire): rosa non ancora creata (26 giocatori TEST da inserire)' % n)
    return lines


def write_gap_files(root, country, say=print):
    """The three gap files of a state, written without inserting anything and refreshed by every later run:
    rules (what the matrix and the dossier still lack, then the questions file), club fields, players."""
    import adopt
    import gap_exchange
    root = Path(root)
    folder = root / 'diagnostica/LOG/LACUNE' / country
    folder.mkdir(parents=True, exist_ok=True)
    frozen = {}
    apply_open_answers(root, country)
    converted, _changed = gap_exchange.prepare(root, country, apply=False, row_overrides={}, frozen_out=frozen)
    rule_lines = gap_exchange.gap_log(root, country, converted)
    rows = question_rows('\n'.join(rule_lines))
    answered = answered_keys(root, country)
    rows = [r for r in rows if (r[0], r[2]) not in answered]
    # fields already covered by USER_APPROVED dossier decisions are definitive; cup movement is NA, never asked
    import unicodedata

    def _nm(x):
        return ''.join(c for c in unicodedata.normalize('NFKD', str(x or '')).encode('ascii', 'ignore').decode().lower()
                       if c.isalnum())
    try:
        import country_data
        dpath = root / country_data.section_path(country, '2627', 'dossier')
        dossier = json.loads(dpath.read_text(encoding='utf-8-sig')) if dpath.is_file() else {}
    except Exception:
        dossier = {}
    approved_blocks, approved_parts = set(), []
    for bk, bv in dossier.items():
        if isinstance(bv, dict) and str(bv.get('status', '')).upper().startswith(('USER_APPROVED', 'USER_DIRECTION_APPROVED')):
            approved_blocks.add(bk)
            approved_parts.append(json.dumps(bv, ensure_ascii=False))
    approved_text = _nm(' '.join(approved_parts))

    def _definitive(target, name, field):
        if field == 'movement' and any(w in _nm(name) + _nm(target) for w in ('copa', 'cup', 'supercopa')):
            return True
        if target.startswith('legacy:') and target.split(':')[1].split('/')[0] in approved_blocks:
            return True
        n = _nm(name)
        return len(n) >= 3 and n in approved_text
    names_all = row_names(root, country)
    rows = [r for r in rows if not _definitive(r[0], names_all.get(r[0], r[1]), r[2])]
    import evidence_publish
    placed = evidence_publish.approval_path(country, '2627', root).is_file()
    if placed:
        # RULE (user, 18/12/2026): only what is really missing. A state already placed by the importer has no
        # scope/binding review questions any more: its competitions and rules come from the dossier and approval.
        rows = [r for r in rows if not r[0].startswith('legacy:')]
        extra = []
    else:
        def is_question(line):
            parts = [p.strip() for p in line.lstrip('# ').split('|')]
            return len(parts) == 4 and parts[1] in NEEDED and parts[3] in ('DATA_MISSING_OR_UNKNOWN',
                                                                          'SCOPE_OR_BINDING_REVIEW')
        extra = [l for l in rule_lines[1:] if not is_question(l)]
    questions = write_questions(root, country, rows, names=row_names(root, country), extra_lines=extra)
    say('LACUNE REGOLE: %d righe informative, %d domande in %s' % (len(extra), len(rows), questions))
    clubs = club_gap_lines(root, country)
    (folder / 'LACUNE_CLUB.txt').write_text(
        '# Campi dei club che il gioco richiede e che mancano o sono provvisori (il nome non si chiede).\n'
        '# Un club senza lacune non compare. Aggiornato a ogni giro dell importatore.\n' + '\n'.join(clubs) + '\n',
        encoding='utf-8')
    say('LACUNE CLUB: %d club con campi mancanti o provvisori: %s' % (len(clubs), folder / 'LACUNE_CLUB.txt'))
    players = player_gap_lines(root, country)
    (folder / 'LACUNE_GIOCATORI.txt').write_text(
        '# Club con giocatori senza dati (abilita e prezzo a zero = giocatore TEST) e quali giocatori.\n'
        '# Un club con la rosa completa non compare. Aggiornato a ogni giro dell importatore.\n' + '\n'.join(players) + '\n',
        encoding='utf-8')
    say('LACUNE GIOCATORI: %d club con giocatori senza dati: %s' % (len(players), folder / 'LACUNE_GIOCATORI.txt'))
    return 0


def selftest():
    import tempfile
    text = ('# Honor | Copa de Primera | edizione 2026 | riga 283\n# Honor | july1 | P | DATA_MISSING_OR_UNKNOWN\n'
            '# Honor | format | V | CONVERSION_OR_VALIDATION\n# row:9 | roundDates | ? | DATA_MISSING_OR_UNKNOWN\n')
    rows = question_rows(text)
    assert [(r[0], r[2]) for r in rows] == [('Honor', 'july1'), ('row:9', 'roundDates')]
    with tempfile.TemporaryDirectory() as td:
        path = write_questions(td, 'ZZZ', rows, folder=td)
        assert pick_answers(td, 'ZZZ', folder=td) == (0, [])
        filled = path.read_text(encoding='utf-8').replace('"state": "?", "value": null, "sources": [{"url": ""}]',
                                                          '"state": "V", "value": "x", "sources": [{"url": "u"}]', 1)
        path.write_text(filled, encoding='utf-8')
        assert pick_answers(td, 'ZZZ', folder=td) == (1, [])
        assert recipe_lines(path.read_text(encoding='utf-8')) == []       # the examples are comments
        assert recipe_lines('RICETTA {"name": "X"}') == [{'name': 'X'}]
        assert pick_pyramid(td, 'ZZZ', folder=td) == (False, [])
        import gap_exchange
        (Path(td) / 'docs/competition_research/structures/2627').mkdir(parents=True)
        (Path(td) / 'docs/competition_research/structures/2627/ZZZ.json').write_text('{"schema":"x"}', encoding='utf-8')
        c1 = {'k1': {'target': 't', 'field': 'f', 'state': 'P', 'held': {'a': 1}, 'new': {'a': 2}, 'sources': ['u']}}
        gap_exchange.write_conflicts(td, 'ZZZ', c1)
        assert gap_exchange.load_conflicts(td, 'ZZZ')['k1']['decision'] is None
        assert decide_conflicts(td, 'ZZZ', read=lambda _: 'n', write=lambda *x: None) == 1
        assert gap_exchange.load_conflicts(td, 'ZZZ')['k1']['decision'] == 'nuovo'
        assert decide_conflicts(td, 'ZZZ', read=lambda _: 'n', write=lambda *x: None) == 0      # not asked twice
        gap_exchange.write_conflicts(td, 'ZZZ', {})                                                # decided ones stay
        assert gap_exchange.load_conflicts(td, 'ZZZ')['k1']['decision'] == 'nuovo'
        got, wrong = honours_lines('ALBO {"competition":"Liga1","records":[{"year":2025,"winner":"A","runnerUp":"B"}]}\n'
                                   'ALBO {"competition":"Copa","records":[{"year":2025}]}\n')
        assert list(got) == ['Liga1'] and len(wrong) == 1
        assert kind_of('Supercopa Paraguay') == 'supercoppe' and kind_of('Copa de la Liga') == 'coppe'
        assert kind_of('Division de Honor') == 'campionati'
        from gap_exchange import answers
        assert len(answers(Path(td) / ANSWERS / 'ZZZ.txt', 'ZZZ')) == 1
    got = match_top_division(['Sport Huancayo', 'Alianza Atlético', 'Alianza Lima', 'ADT', 'FC Cajamarca'],
                             ['HUANCAYO', 'ALIANZA ATL.', 'ALIANZA LIMA', 'TARMA', 'CAJAMARCA'])
    assert got == {'Sport Huancayo': 'HUANCAYO', 'Alianza Atlético': 'ALIANZA ATL.', 'Alianza Lima': 'ALIANZA LIMA',
                   'ADT': 'TARMA', 'FC Cajamarca': 'CAJAMARCA'}
    assert match_top_division(['Uno', 'Due'], ['ALTRO', 'DIVERSO']) == {}
    print('PASS state insert: questions, answers back, importer format')


if __name__ == '__main__':
    args = sys.argv[1:]
    if args[:1] == ['--selftest']:
        selftest()
        sys.exit(0)
    gaps_only = '--gaps-only' in args
    args = [x for x in args if x != '--gaps-only']
    quick = '--quick' in args
    args = [x for x in args if x != '--quick']
    code = (args[0] if args else ask('Sigla dello Stato (es. PER): ')).strip().upper()
    if gaps_only:           # first start: only the gap files, after the sources have been read; nothing is inserted
        sys.exit(write_gap_files(ROOT, code))
    if quick:               # development: one season only, no game check, no restore (full check stays the default)
        sys.exit(insert_state(code, years=1, game=False))
    sys.exit(insert_state(code))
