#!/usr/bin/env python3
"""Adoption of the hand-written CE definitions as packets (no behaviour change).

Each definition of ce_competitions.json without a packet_key is split into the
standard packet fields (identity, viewer, participants, format, regulation,
table, calendar, qualification, ...). The compiler, given that packet, must
reproduce EXACTLY the same definition (compared without the documentation
keys packet_key/source); only then the definition is marked with its
packet_key (ADOPTED) and from then on is owned by the compiler.

State of the adopted fields: 'P' with the packet-level `approvedPartial` list.
These definitions are already active in the game by owner approval (their own
`missing` / provenance notes are kept untouched in the definition); the
packet records that approval, it does not upgrade the research state to V.
"""
import json
import re
import native_clubs
import sys
import uuid
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(HERE))


def install_safe_writes():
    """Windows can refuse to truncate a file that another program has open (an indexer, a scanner): Errno 22 when a
    file is rewritten (seen 17/12/2026 on PER.json and SWOS_GIA_FATTI_PER.json). Every Path.write_text/write_bytes of the
    importer then writes the data aside and puts it in place at once, which also never leaves a half-written file."""
    import os
    import pathlib
    if getattr(pathlib.Path, '_swos_safe_writes', False):
        return
    plain_bytes, plain_text = pathlib.Path.write_bytes, pathlib.Path.write_text

    def aside(path, data):
        tmp = path.with_name(path.name + '.swos_tmp')
        plain_bytes(tmp, data)
        os.replace(tmp, path)

    def write_bytes(self, data):
        try:
            return plain_bytes(self, data)
        except OSError as exc:
            if exc.errno != 22:
                raise
            aside(self, data)
            return len(data)

    def write_text(self, data, encoding=None, errors=None, newline=None):
        try:
            return plain_text(self, data, encoding=encoding, errors=errors, newline=newline)
        except OSError as exc:
            if exc.errno != 22:
                raise
            text = data.replace('\n', os.linesep if newline is None else newline) if newline != '' else data
            aside(self, text.encode(encoding or 'utf-8', errors or 'strict'))
            return len(data)
    pathlib.Path.write_bytes, pathlib.Path.write_text = write_bytes, write_text
    pathlib.Path._swos_safe_writes = True


install_safe_writes()
import ce_contract  # noqa: E402
import compile_ce  # noqa: E402
import packets  # noqa: E402
sys.path.insert(0,str(HERE.parent/'competition_research'))
from squad_limit_profile import validate_squad_limits, validate_catalog, reader_supports

OUT = ROOT / 'docs/competition_research/packets/2627/adopted'
GROUPS = {
    'identity': ('id', 'name', 'country', 'type'),
    'viewer': ('viewer_button', 'viewer_native_comp_id', 'viewer_region', 'viewer_region_slot'),
    'participants': ('first_edition', 'next_entrants', 'participants', 'last_year', 'start_year_offset', 'family',
                     'cycle_years', 'ct_gate', 'historical', 'note_successor', 'note_final_tournament'),
    'qualification': ('allocation', 'final_ranking', 'final_ranking_note', 'interim', 'placements_check'),
    'regulation': ('match', 'authentic_regulation', 'og_reference', 'player_discipline'),
    'table': ('table',),
    'calendar': ('expiry',),
    'evolution': ('missing', 'rules_source', 'source'),
}
PHASE_CAL = ('window', 'first_edition_days', 'first_edition_tie_days', 'first_edition_group_days',
             'first_edition_match_days', 'first_edition_draw', 'status_days', 'calendar')
CATEGORY = {0: 'LEAGUE_DIVISION', 1: 'NATIONAL_CUP', 2: 'NATIONAL_CUP'}


def category(d):
    n = d['name'].upper()
    if any(x in n for x in ('LIBERTADORES', 'CHAMPIONS', 'CONFERENCE')):
        return 'CONTINENTAL_CLUB'
    if any(x in n for x in ('NATIONS LEAGUE', 'EURO', 'WORLD CUP')):
        return 'NATIONAL_TEAM'
    if 'SUPERCOPPA' in n:
        return 'SUPER_CUP'
    return 'NATIONAL_CUP'


def confederation(d):
    n = d['name'].upper()
    if 'LIBERTADORES' in n:
        return 'CONMEBOL'
    for k in ('UEFA', 'FIFA'):
        if n.startswith(k) or k in n.split():
            return k
    if 'WORLD CUP' in n:
        return 'FIFA'
    return 'NATIONAL'


def split(defn):
    """Definition -> packet field values (lossless: every key is placed)."""
    placed, vals = set(), {}
    for f, keys in GROUPS.items():
        v = {k: defn[k] for k in keys if k in defn}
        if v:
            vals[f] = v
            placed.update(v)
    ph = defn.get('phases', [])
    cal, fmt = {}, []
    for i, p in enumerate(ph):
        c = {k: p[k] for k in PHASE_CAL if k in p}
        if c:
            cal[str(i)] = c
        fmt.append({k: v for k, v in p.items() if k not in PHASE_CAL})
    vals['format'] = {'phases': fmt}
    placed.add('phases')
    if cal:
        vals.setdefault('calendar', {})['phases'] = cal
    rest = {k: v for k, v in defn.items() if k not in placed}
    if rest:
        vals.setdefault('evolution', {}).update(rest)
    return vals


def packet_for(defn):
    vals = split(defn)
    src = [{'ref': 'ce_competitions.json hand-written definition id %d (active, owner-approved)' % defn['id']}]
    fields = {k: {'state': 'P', 'value': v, 'sources': src} for k, v in vals.items()}
    return {'schema': packets.SCHEMA, 'domain': 'competition', 'world': '2627', 'season': '2026-27',
            'identity': {'key': '2627:ADOPTED:%d' % defn['id'], 'category': category(defn),
                         'confederation': confederation(defn), 'country': str(defn.get('country'))},
            'fields': fields, 'approvedPartial': sorted(fields),
            'provenance': {'producer': 'tools/data_compiler/adopt.py',
                           'note': 'adoption of an active hand-written definition; states are P, approval = already active'}}


def strip(d):
    return {k: v for k, v in d.items() if k not in ('packet_key',)}


def run(write=False):
    """Returns [(id, name, ok, detail)]; writes the packets when write=True."""
    contract = ce_contract.build()
    doc = json.loads(compile_ce.CE_FILE.read_text(encoding='utf-8'))
    out = []
    for d in doc['competitions']:
        if d.get('packet_key'):
            continue
        p = packet_for(d)
        try:
            r = compile_ce.compile_packet(p, contract, tuple(p['approvedPartial']))
        except (ValueError, KeyError) as e:
            out.append((d['id'], d['name'], False, 'packet error: %s' % e))
            continue
        if r['status'] != 'READY':
            out.append((d['id'], d['name'], False, '%s %s %s' % (r['status'], r.get('reason', ''), r['notConnected'][:3])))
            continue
        got = strip(r['definition'])
        got.pop('packet_key', None)
        if got != strip(d):
            diff = sorted(set(got) ^ set(strip(d)) | {k for k in got if k in d and got[k] != d[k]})
            out.append((d['id'], d['name'], False, 'round trip differs in %s' % diff))
            continue
        if write:
            OUT.mkdir(parents=True, exist_ok=True)
            slug = re.sub(r'[^a-z0-9]+', '_', d['name'].lower()).strip('_')
            (OUT / ('%d_%s.json' % (d['id'], slug))).write_text(json.dumps(p, indent=1, ensure_ascii=False) + '\n', encoding='utf-8')
        out.append((d['id'], d['name'], True, 'round trip identical'))
    return out


def selftest():
    test_squad_limits_validation()
    odd_programme_selftest()
    res = run(False)
    for r in res:
        print('ADOPT', 'OK  ' if r[2] else 'FAIL', r[0], r[1], '-', r[3])
    return res


# ------------------------------------------------------------- country structure (08/12/2026)
# Everything of one country that is not derived from research rows: leagues, calendar rows (native CE
# definitions, pyramid exchange, zones, play-offs), CE competitions, play-off buttons, extra team files,
# pool clubs, TEST club list, the game's internal league list and the TEST players up to 30.
# The file is the input of a new country and the adoption of one already in the game. Rule: what is
# missing is added, what is identical is left, what differs is reported and never overwritten.
STRUCTURE_SCHEMA = 'SWOS_COUNTRY_STRUCTURE_1'
PARTS = (   # file, list key, country of a record, identity of a record
    ('leagues.json', 'leagues', lambda r: r['comp']['team_number'], lambda r: r['id']),
    ('league_calendar.json', 'leagues', lambda r: r.get('team_number'),
     lambda r: (r.get('team_number'), r.get('comp_id'), r.get('division'))),
    ('ce_competitions.json', 'competitions', lambda r: r.get('country'), lambda r: r['id']),
    ('ce_viewer_links.json', 'leagues', lambda r: r.get('country'),
     lambda r: (r.get('country'), r.get('comp_id'), r.get('division'))),
    ('team_files.json', 'files', lambda r: r.get('country', r.get('number')), lambda r: r['number']),
    ('bottom_pools.json', 'clubs', lambda r: r.get('country'), lambda r: r['key']),
    ('club_locations.json', 'clubs', lambda r: int(str(r['club']).split(':')[0]), lambda r: r['club']),
    ('league_start_history.json', 'leagues', lambda r: r.get('country'),
     lambda r: (r.get('country'), r.get('comp_id'), r.get('division'))),
)


def structure_path(country, root=ROOT):
    return root / 'docs/competition_research/structures/2627' / ('%s.json' % country)


def competitions_dir(root):
    return root / 'data_json/worlds/2627/competitions'


def _load(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def _write(path, doc):
    data = path.read_bytes()
    first = re.search(rb'\n( +)', data)                 # keep the file's own indentation: no whole-file rewrite
    text = json.dumps(doc, ensure_ascii=False, indent=len(first.group(1)) if first else 2) + '\n'
    if b'\r\n' in data:
        text = text.replace('\n', '\r\n')
    # written next to the file and put in place at once: never a half-written file, and it works also when Windows
    # refuses to truncate a file that another program (an indexer, a scanner) has open (Errno 22, seen 17/12/2026)
    import os
    tmp = path.with_name(path.name + '.swos_tmp')
    tmp.write_bytes(text.encode('utf-8'))
    os.replace(tmp, path)


def snapshot(country, number, root=ROOT):
    """The structure of a country as it is in the game now."""
    out = {'schema': STRUCTURE_SCHEMA, 'world': '2627', 'country': country, 'number': number, 'parts': {}}
    for name, key, owner, _ in PARTS:
        path = competitions_dir(root) / name
        rows = [r for r in _load(path).get(key, []) if owner(r) == number] if path.is_file() else []
        if rows:
            out['parts'][name] = rows
    tc = competitions_dir(root) / 'test_clubs.json'
    if tc.is_file():
        keys = [k for k in _load(tc).get('real_clubs_with_test_players', []) if str(k).split(':')[0] == str(number)]
        if keys:
            out['testClubs'] = keys
    return out


_DOSSIERS = {}


def country_dossier(root, code):
    """Everything already collected on a state: its research dossier plus, under "sheets", the competition sheets of
    the matrix (docs/competition_research/<region>/<code>/2627/<SHEET>.json), so nothing is looked for twice."""
    root = Path(root)
    path = root / 'SWOS_Roster_Research/results_2627/competition_candidates' / (code + '.json')
    files = [path] + sorted((root / 'docs/competition_research').glob('*/%s/2627/*.json' % code))
    stamp = tuple((str(f), f.stat().st_mtime_ns) for f in files if f.is_file())
    if _DOSSIERS.get((str(root), code, stamp)) is not None:          # the same files, read already
        return _DOSSIERS[(str(root), code, stamp)]
    dossier = _load(path) if path.is_file() else {}
    sheets = {p.stem: _load(p) for p in files[1:]}
    if sheets:
        dossier = dict(dossier, sheets=sheets)
    _DOSSIERS[(str(root), code, stamp)] = dossier or None
    return dossier or None


def resolve_club_names(value, clubs, aliases, unknown):
    """Replace every "@Club name" in a definition with its club key. `clubs` is {game name: key}; a game
    name is 16 ASCII capitals, `aliases` maps other spellings to it. Unknown names are all collected."""
    if isinstance(value, dict):
        return {k: resolve_club_names(v, clubs, aliases, unknown) for k, v in value.items()}
    if isinstance(value, list):
        return [resolve_club_names(v, clubs, aliases, unknown) for v in value]
    if isinstance(value, str) and value.startswith('@'):
        name = aliases.get(value[1:], value[1:])
        key = clubs.get(name) or clubs.get(native_clubs.ascii_upper(name, 16))
        if key:
            return key
        unknown.add(value[1:])
    return value


def refresh_offer_levels(root=ROOT):
    """Keep the leagues-less countries of offer_levels.json in step with the team files: a country whose divisions
    exist only as competitions offers jobs from its last one. Written entries for parallel groups stay."""
    comp = competitions_dir(root)
    path = comp / 'offer_levels.json'
    if not path.is_file() or not (comp / 'team_files.json').is_file():
        return 0
    doc = _load(path)
    leagues = {r['comp']['team_number'] for r in _load(comp / 'leagues.json').get('leagues', [])}
    rows = {e['country']: e for e in doc.get('countries', [])}
    added = 0
    for e in _load(comp / 'team_files.json').get('files', []):
        number = e.get('number')
        if e.get('divisions') and 'country' not in e and number not in leagues:
            row = {'country': number, 'ce_only': number, 'divisions': [len(e['divisions']) - 1]}
            if rows.get(number) != row:
                rows[number] = row
                added += 1
    if added:
        text = '{"schema": 1,\n "note": %s,\n "countries": [\n' % json.dumps(doc.get('note', ''))
        text += ',\n'.join('  ' + json.dumps(rows[k]) for k in sorted(rows)) + '\n ]}\n'
        path.write_text(text, encoding='utf-8', newline='\n')
    return added


def with_menu_buttons(rows, root):
    """A new playable competition gets its button in the competition menus by itself. Records already in the game,
    stages reached from a parent screen, deciders and qualification registers are left as written."""
    path = competitions_dir(root) / 'ce_competitions.json'
    have = {r['id'] for r in _load(path).get('competitions', [])} if path.is_file() else set()
    out = []
    for r in rows:
        if r.get('id') not in have and 'viewer_button' not in r and not (
                r.get('viewer_parent') or r.get('on_demand') or r.get('register_only')):
            r = dict(r, viewer_button=True)
        out.append(r)
    return out


def apply_structure(work, country, notes, root=ROOT):
    """Add to the working copy what the country's structure has and the game lacks. -> records added"""
    src = structure_path(country, root)
    if not src.is_file():
        return 0
    s = _load(src)
    if s.get('schema') != STRUCTURE_SCHEMA or s.get('country') != country:
        notes.append('BLOCCATO struttura %s: schema o paese errato' % country)
        return 0
    number = s.get('number')
    if type(number) is int:          # club names may be written instead of keys: "@Olimpia"
        import recipes
        try:
            own = competitions_dir(root) / 'leagues.json'
            rows = _load(own).get('leagues', []) if own.is_file() else []
            s = recipes.expand(s, existing=next((r for r in rows if r['comp']['team_number'] == number), None),
                               dossier=country_dossier(root, country))
        except (ValueError, KeyError) as exc:
            notes.append('BLOCCATO struttura %s: ricetta: %s' % (country, exc))
            return 0
        squads = work if (work / 'data_json/worlds/2627/teams').is_dir() else root     # a copy may hold only competitions
        known_names = country_clubs(squads, number)
        expanded = s

        def resolve_all(aliases):
            unknown = set()
            out = dict(expanded, parts=resolve_club_names(expanded['parts'], known_names, aliases, unknown))
            if expanded.get('clubDivisions'):
                out['clubDivisions'] = {resolve_club_names(k, known_names, aliases, unknown): v
                                        for k, v in expanded['clubDivisions'].items()}
            if expanded.get('recipePools'):
                out['recipePools'] = resolve_club_names(expanded['recipePools'], known_names, aliases, unknown)
            return out, unknown
        s, unknown = resolve_all(expanded.get('clubAliases') or {})
        if unknown:       # spellings found in results or answers that name a club the game has: paired by themselves
            import state_insert
            same = state_insert.match_top_division(sorted(unknown), set(known_names), strict=True)
            if same:
                notes.append('NOMI ABBINATI DA SOLI (%d): %s' % (len(same), ', '.join('%s = %s' % kv for kv in sorted(same.items()))))
                s, unknown = resolve_all(dict(expanded.get('clubAliases') or {}, **same))
        if unknown:
            new_clubs = set()          # clubs that the approval lists as new: they exist from the next step on
            try:
                sys.path.insert(0, str(root / 'tools/competition_research'))
                import country_operational
                new_clubs = set((country_operational.approval(root, country, '2627') or {}).get('testClubs') or [])
            except (ImportError, OSError, ValueError, KeyError):
                pass
            if unknown <= new_clubs:
                notes.append('STRUTTURA %s RIMANDATA, non e un errore: %d club nuovi ancora da creare, la struttura si applica '
                             'nel passo "Competizioni dalle definizioni" (es. %s)'
                             % (country, len(unknown), ', '.join(sorted(unknown)[:4])))
            else:
                notes.append('BLOCCATO struttura %s: %d nomi di club sconosciuti (aggiungerli a clubAliases): %s'
                             % (country, len(unknown), ', '.join(sorted(unknown))))
            return 0
        problems = recipes.check(s['parts'].get('ce_competitions.json') or [], set(country_clubs(squads, number).values()),
                                 number)
        if problems:                 # found here in seconds, not after an engine run
            notes.append('BLOCCATO struttura %s: %s' % (country, ' | '.join(problems[:12])))
            return 0
    added = 0
    for name, key, _, ident in PARTS:
        rows = s['parts'].get(name)
        if not rows:
            continue
        if name == 'ce_competitions.json':
            rows = with_menu_buttons(rows, root)
        path = competitions_dir(work) / name
        doc = _load(path)
        # "replaces": records this definition supersedes (str of their identity)
        gone = set((s.get('replaces') or {}).get(name) or ())
        stale = [r for r in doc.setdefault(key, []) if str(ident(r)) in gone and r not in rows]
        if stale:
            doc[key] = [r for r in doc[key] if r not in stale]
        have = {ident(r): r for r in doc.setdefault(key, [])}
        new = []
        for r in rows:
            old = have.get(ident(r))
            if old is None:
                new.append(r)
            elif old != r:
                notes.append('STRUTTURA %s: %s %s diverso nel gioco, NON sovrascritto' % (country, name, ident(r)))
        if new or stale:
            doc[key] = doc[key] + new
            if isinstance(doc.get('count'), int):
                doc['count'] = len(doc[key])
            _write(path, doc)
            added += len(new)
            notes.append('STRUTTURA %s: %d record aggiunti a %s' % (country, len(new), name))
    for rule in s.get('recipePools') or []:      # reserve pools asked by a league recipe, same writer as approvals
        if not (work / 'data_json/worlds/2627/teams').is_dir():
            continue
        import evidence_publish
        path = competitions_dir(work) / 'bottom_pools.json'
        have = {c.get('name') for c in (_load(path).get('clubs', []) if path.is_file() else [])
                if c.get('country') == rule['country']}
        if rule.get('nativeClubs'):
            added += evidence_publish.bottom_pool(work, {'country': country, 'bottomPool': rule}, notes)
            continue
        clubs = [c for c in rule['clubs'] if c not in have]
        if clubs:
            added += evidence_publish.bottom_pool(work, {'country': country, 'bottomPool': dict(rule, clubs=clubs,
                                                  direct=min(rule['direct'], len(clubs)))}, notes)
    divisions = s.get('clubDivisions') or {}     # {club key: division of the pyramid, 4 = outside}
    if divisions:
        world = work / 'data_json/worlds/2627'
        manifest = _load(competitions_dir(work) / 'team_files.json')
        segment = {e['number']: e['country'] for e in manifest.get('files', []) if 'country' in e}
        moved = 0
        for f in sorted((world / 'teams').glob('*.json')):
            doc = _load(f)
            dirty = False
            for t in doc.get('teams', []):
                number, ordinal = t['team']['country_number'], t['team']['team_ordinal']
                club = ('%d:%d' % (segment[number], 257 + ordinal) if number in segment
                        else '%d:%d' % (number, ordinal + 1))
                if club in divisions and t['team']['league'] != divisions[club]:
                    t['team']['league'] = divisions[club]
                    dirty, moved = True, moved + 1
            if dirty:
                f.write_bytes(native_clubs.encode(doc))
        if moved:
            added += moved
            notes.append('STRUTTURA %s: %d club assegnati alla loro divisione' % (country, moved))
    keys = s.get('testClubs') or []
    if keys:
        path = competitions_dir(work) / 'test_clubs.json'
        doc = _load(path)
        missing = [k for k in keys if k not in doc.get('real_clubs_with_test_players', [])]
        if missing:
            doc['real_clubs_with_test_players'] = doc.get('real_clubs_with_test_players', []) + missing
            _write(path, doc)
            added += len(missing)
    return added


def defined_numbers(root=ROOT):
    """Every logical country (and continental number) owning a competition record in the game."""
    numbers = set()
    for name, key, owner, _ in PARTS:
        path = competitions_dir(root) / name
        if path.is_file():
            numbers.update(owner(r) for r in _load(path).get(key, []))
    if None in numbers:
        raise ValueError('competition record without a country: it cannot be exported as a definition')
    return sorted(numbers)


def definition_codes(root=ROOT):
    """number -> FIFA code from the team files; numbers without clubs of their own are continental."""
    import evidence_publish
    import native_clubs
    codes = {}
    for code in sorted(native_clubs.nationality_table()):
        try:
            number = evidence_publish.country_number(code, root)
        except (KeyError, ValueError):
            continue
        if number is not None:
            codes.setdefault(number, code)
    return codes


def definition_number(country, root=ROOT):
    """The number a definition declares, else the country's team files."""
    path = structure_path(country, root)
    if path.is_file():
        number = _load(path).get('number')
        if type(number) is int:
            return number
    import evidence_publish
    return evidence_publish.country_number(country, root)


def export_definitions(root=ROOT):
    """Write one definition file per country from the competitions now in the game."""
    codes = definition_codes(root)
    written = []
    for number in defined_numbers(root):
        code = codes.get(number, 'N%03d' % number)
        doc = snapshot(code, number, root)
        path = structure_path(code, root)
        if path.is_file():          # what was authored and cannot be read back from the game is kept
            old = _load(path)
            doc.update({k: old[k] for k in ('replaces', 'clubDivisions') if k in old})
        data = json.dumps(doc, ensure_ascii=False, separators=(',', ':')) + '\n'
        path.parent.mkdir(parents=True, exist_ok=True)
        if not path.is_file() or path.read_text(encoding='utf-8') != data:
            path.write_text(data, encoding='utf-8', newline='\n')
            written.append(code)
    return written


def verify_definitions(root=ROOT):
    """Remove every competition from a copy of the game and rebuild all of them from the definitions.
    -> list of differences (empty = the definitions reproduce the game)."""
    import shutil
    import tempfile
    problems, notes = [], []
    with tempfile.TemporaryDirectory(prefix='swos_definitions_') as td:
        work = Path(td)
        shutil.copytree(competitions_dir(root), competitions_dir(work))
        for name, key, _, _ in PARTS:
            path = competitions_dir(work) / name
            if path.is_file():
                doc = _load(path)
                doc[key] = []
                if isinstance(doc.get('count'), int):
                    doc['count'] = 0
                _write(path, doc)
        tc = competitions_dir(work) / 'test_clubs.json'
        if tc.is_file():
            doc = _load(tc)
            doc['real_clubs_with_test_players'] = []
            _write(tc, doc)
        for path in sorted(structure_path('X', root).parent.glob('*.json')):
            apply_structure(work, path.stem, notes, root)
        for name, key, _, ident in PARTS:
            if not (competitions_dir(root) / name).is_file():
                continue
            want = {str(ident(r)): r for r in _load(competitions_dir(root) / name).get(key, [])}
            got = {str(ident(r)): r for r in _load(competitions_dir(work) / name).get(key, [])}
            problems += ['%s: %s non ricostruito' % (name, k) for k in sorted(set(want) - set(got))]
            problems += ['%s: %s in piu' % (name, k) for k in sorted(set(got) - set(want))]
            problems += ['%s: %s diverso' % (name, k) for k in sorted(set(want) & set(got)) if want[k] != got[k]]
        if tc.is_file():
            want = set(map(str, _load(competitions_dir(root) / 'test_clubs.json').get('real_clubs_with_test_players', [])))
            got = set(map(str, _load(tc).get('real_clubs_with_test_players', [])))
            if want - got:
                problems.append('test_clubs.json: %d club TEST non ricostruiti' % len(want - got))
    return problems + [n for n in notes if 'BLOCCATO' in n or 'NON sovrascritto' in n]


# ------------------------------------------------------------- league programme with real pre-START results
def _pointer(root, ref):
    node = _load(root / ref['file'])
    for part in ref['path']:
        node = node[part]
    return node


def complete_round_robin(n, played, tries=400):
    """played: {round index: [(home, away)]} of the first leg (n-1 rounds), clubs 0..n-1. Completes the single
    round robin keeping every played pairing in its round; deterministic. -> list of rounds of (home, away)."""
    import random
    done = {frozenset(m) for ms in played.values() for m in ms}
    if len(done) != sum(len(ms) for ms in played.values()):
        raise ValueError('same pairing twice in the first leg')
    for attempt in range(tries):
        rng = random.Random(attempt)
        left = {frozenset((a, b)) for a in range(n) for b in range(a + 1, n)} - done
        free = []
        for r in range(n - 1):
            busy = [c for m in played.get(r, []) for c in m]
            if len(busy) != len(set(busy)):
                raise ValueError('club twice in round %d' % (r + 1))
            free.append(set(range(n)) - set(busy))
        extra = [[] for _ in range(n - 1)]
        budget = [200000]

        def fill():
            # most constrained (round, club) first
            best = None
            for r, clubs in enumerate(free):
                for c in clubs:
                    opts = [o for o in clubs if o != c and frozenset((c, o)) in left]
                    if best is None or len(opts) < len(best[2]):
                        best = (r, c, opts)
                        if not opts:
                            return False
            if best is None:
                return True
            budget[0] -= 1
            if budget[0] < 0:
                return False
            r, c, opts = best
            rng.shuffle(opts)
            for o in opts:
                pair = frozenset((c, o))
                left.discard(pair)
                free[r] -= {c, o}
                extra[r].append((c, o))
                if fill():
                    return True
                extra[r].pop()
                free[r] |= {c, o}
                left.add(pair)
            return False

        if fill():
            homes = [0] * n
            last = [None] * n
            rounds = []
            for r in range(n - 1):
                out = list(played.get(r, []))
                for h, a in out:
                    homes[h] += 1
                    last[h], last[a] = 'H', 'A'
                for a, b in sorted(tuple(sorted(m)) for m in extra[r]):
                    swap = (homes[a], last[a] == 'H') > (homes[b], last[b] == 'H')
                    h, w = (b, a) if swap else (a, b)
                    out.append((h, w))
                    homes[h] += 1
                    last[h], last[w] = 'H', 'A'
                rounds.append(out)
            return rounds
    raise ValueError('round robin cannot be completed')


def _assign_days(matches, dates, last):
    """Give the dates of one round to its matches: nobody twice on a day, the longest shortest rest."""
    import itertools
    best, best_gap = None, -1
    for perm in itertools.permutations(sorted(dates)) if len(dates) <= 8 else [sorted(dates)]:
        gap = 10 ** 6
        for (h, a), day in zip(matches, perm):
            for c in (h, a):
                for old in last[c]:
                    gap = min(gap, abs((day - old).days))
        if gap > best_gap:
            best, best_gap = perm, gap
            if gap >= 4:
                break
    if best_gap < 1:
        raise ValueError('two matches of a club on the same day')
    return list(best)


def country_clubs(root, number):
    """{club name: club key} of every club of a logical country, also those in its extra team files."""
    world = root / 'data_json/worlds/2627'
    manifest = world / 'competitions/team_files.json'
    segment = {e['number']: e['country'] for e in _load(manifest).get('files', []) if 'country' in e}         if manifest.is_file() else {}
    out = {}
    for f in sorted((world / 'teams').glob('*.json')):
        doc = _load(f)
        file_number = doc.get('country')
        if segment.get(file_number, file_number) != number:
            continue
        for t in doc.get('teams', []):
            ordinal = t['team']['team_ordinal'] + (256 if file_number in segment else 0)
            out.setdefault(t['team']['team_name'], '%d:%d' % (number, ordinal + 1))
    return out


def spread_days(programme, scores):
    """No club on two days in a row: two matches still to play of the same round exchange their dates when
    that lowers the number of such cases. The dates and the results already played never change."""
    import datetime

    def close():
        seen = {}
        for (r, h, a), d in list(programme.items()) + [(k, v[0]) for k, v in scores.items()]:
            for club in (h, a):
                seen.setdefault(club, []).append(datetime.date.fromisoformat(d))
        return sum(1 for days in seen.values() for x, y in zip(sorted(days), sorted(days)[1:]) if (y - x).days < 2)

    best = close()
    keys = sorted(programme)
    for i, one in enumerate(keys):
        for two in keys[i + 1:]:
            if not best:
                return
            if one[0] != two[0] or programme[one] == programme[two]:
                continue
            programme[one], programme[two] = programme[two], programme[one]
            now = close()
            if now < best:
                best = now
            else:
                programme[one], programme[two] = programme[two], programme[one]


def start_deductions(start, clubs):
    """Only explicit, verified cutoff deductions; never infer a sanction from results."""
    out, seen = [], set()
    for item in start.get('deductions', []):
        club = clubs[start['names'][item['club']]]
        points = item['points']
        if type(points) is not int or not 0 < points <= 0xffffffff or club in seen:
            raise ValueError('invalid or duplicate START deduction')
        seen.add(club)
        out.append({'club': club, 'points': points})
    return out


def league_programme(root, number, start, notes, work=None):
    """table_start_history of a round robin (start["meetings"], 2 when absent): real results before the cutoff, the postponed matches on
    their published recovery dates, the other rounds on their round dates (pairings completed by the rules of
    the round robin, second leg mirrored). The clubs are those of the name map (one division of the country).
    -> (entrant keys, history)"""
    import datetime
    day = datetime.date.fromisoformat
    def _ref(ref):                                   # a {file, path} pointer or a list written in the approval
        return ref if isinstance(ref, list) else _pointer(root, ref)
    clubs = country_clubs(work or root, number)      # a new division's clubs exist in the work tree
    n = len(start['names'])
    keys = sorted((clubs[dst] for dst in start['names'].values()), key=lambda k: int(k.split(':')[1]))
    if len(set(keys)) != n or n<2:
        raise ValueError('name map must give %d different clubs' % n)
    ordinal = {src: keys.index(clubs[dst]) for src, dst in start['names'].items()}
    cutoff = day(start['cutoff'])
    results = {}
    scores = {}
    for m in _ref(start['results']):
        r = int(m.get('round', m.get('phase'))) - 1
        h, a = ordinal[str(m['home'])], ordinal[str(m['away'])]      # a source may name clubs by number
        hg, ag = m['score'] if 'score' in m else (m['homeGoals'], m['awayGoals'])
        if day(m['date']) >= cutoff:
            raise ValueError('result on or after the cutoff')
        results.setdefault(r, []).append((h, a))
        scores[(r, h, a)] = (m['date'], int(hg), int(ag))
    prefix = start['prefixRounds']
    rows = _ref(start['roundDates'])
    if rows and isinstance(rows[0], str):      # one published date per round, from round 1: the whole round on it
        rows = [{'round': i + 1, 'dates': [d] * (n // 2)} for i, d in enumerate(rows)]
    elif rows and isinstance(rows[0], list):   # a list of rounds' date lists, starting at roundDatesStartRound
        base = int(start.get('roundDatesStartRound', 1))
        rows = [{'round': base + i, 'dates': list(r)} for i, r in enumerate(rows)]
    template = {row['round']: [day(d) for d in row['dates']] for row in rows}
    # the played rounds are kept exactly as the league played them (a second leg does not always
    # mirror the first); only the pairs still to play are spread over the published round dates
    played, used, orient = {}, {}, {}
    for (r, h, a), _ in scores.items():
        played.setdefault(r, []).append((h, a))
        k = frozenset((h, a)); used[k] = used.get(k, 0) + 1
        orient[(h, a)] = orient.get((h, a), 0) + 1
    postponed = []
    for p in start.get('postponed') or []:
        r = int(p['round']) - 1
        h, a = ordinal[str(p['home'])], ordinal[str(p['away'])]
        played.setdefault(r, []).append((h, a))
        k = frozenset((h, a)); used[k] = used.get(k, 0) + 1
        orient[(h, a)] = orient.get((h, a), 0) + 1
        postponed.append((r, h, a, p['date']))
    meetings = int(start.get('meetings', 2))
    total_rounds = meetings * (n if n % 2 else n - 1)
    remaining = []
    for i in range(n):
        for j in range(i + 1, n):
            left = meetings - used.get(frozenset((i, j)), 0)
            for _ in range(left):   # the two meetings of a pair are played on opposite grounds
                if orient.get((i, j), 0) <= orient.get((j, i), 0):
                    remaining.append((i, j)); orient[(i, j)] = orient.get((i, j), 0) + 1
                else:
                    remaining.append((j, i)); orient[(j, i)] = orient.get((j, i), 0) + 1
    slots = [(r, len(template.get(r, [None] * (n // 2)))) for r in range(prefix + 1, total_rounds + 1)]
    if sum(c for _, c in slots) != len(remaining):
        raise ValueError('remaining %d pairs, %d published places' % (len(remaining), sum(c for _, c in slots)))
    def round_matching(pool, count):
        """A set of `count` oriented pairs of `pool` with no club twice (club-based backtracking)."""
        from collections import Counter
        left = Counter(pool)
        chosen = []
        byes=set()
        def options(c, usedc):
            return [(i, j) for (i, j) in list(left) if left[(i, j)] and
                    ((i == c and j not in usedc) or (j == c and i not in usedc))]
        def bt():
            if len(chosen) == count:
                return True
            usedc = set(byes)
            for p in chosen:
                usedc.update(p)
            best = None
            for c in range(n):
                if c in usedc:
                    continue
                opts = options(c, usedc)
                if best is None or len(opts) < len(best[1]):
                    best = (c, opts)
                    if not opts:
                        break
            if best is None:
                return len(chosen) == count
            # A round of an odd table has exactly one bye. A published
            # shorter round may have additional idle clubs; never invent games.
            if len(byes)<n-2*count:
                byes.add(best[0])
                if bt():
                    return True
                byes.remove(best[0])
            for p in best[1]:
                if not left[p]:
                    continue
                left[p] -= 1
                chosen.append(p)
                if bt():
                    return True
                chosen.pop(); left[p] += 1
            return False
        return list(chosen) if bt() else None
    spread = []
    pool = list(remaining)
    if start.get('programme'):        # the real pairings of the rounds still to play
        real = {}
        for m in _ref(start['programme']):
            real.setdefault(int(m['round']), []).append((ordinal[str(m['home'])], ordinal[str(m['away'])]))
        if sorted(real) != [r for r, _ in slots]:
            raise ValueError('programme rounds differ from the rounds still to play')
        for rnd, count in slots:
            clubs_in_round = [c for p in real[rnd] for c in p]
            if len(real[rnd]) != count or len(clubs_in_round) != len(set(clubs_in_round)):
                raise ValueError('programme round %d: wrong number of matches or club twice' % rnd)
            for h, a in real[rnd]:
                if (h, a) in pool:
                    pool.remove((h, a))
                elif (a, h) in pool:          # two-meeting pairs: the real home ground wins
                    pool.remove((a, h))
                else:
                    raise ValueError('programme round %d: pairing already played out' % rnd)
            spread.append((rnd, real[rnd]))
        slots = []
    for rnd, count in slots:
        pick = round_matching(pool, count)
        if pick is None:
            raise ValueError('remaining fixtures cannot be spread over the published rounds')
        for p in pick:
            pool.remove(p)
        spread.append((rnd, pick))
    if pool:
        raise ValueError('remaining fixtures cannot be spread over the published rounds')
    last = [[] for _ in range(n)]
    for (r, h, a), (d, _, _) in scores.items():
        last[h].append(day(d)); last[a].append(day(d))
    for _, h, a, d in postponed:
        last[h].append(day(d)); last[a].append(day(d))
    programme = {}
    for rnd, pick in spread:
        dates = template[rnd]
        if len(pick) != len(dates):
            raise ValueError('round %d: %d matches, %d dates' % (rnd, len(pick), len(dates)))
        for (h, a), d in zip(pick, _assign_days(pick, dates, last)):
            programme[(rnd - 1, h, a)] = d.isoformat()
            last[h].append(d); last[a].append(d)
    spread_days(programme, scores)
    fixtures = []
    for r, matches in sorted(played.items()):
        for h, a in matches:
            row = {'round': r + 1, 'home': keys[h], 'away': keys[a]}
            if (r, h, a) in scores:
                row['date'], row['hg'], row['ag'] = scores[(r, h, a)]
            else:
                row['date'] = next(d for rr, hh, aa, d in postponed if (rr, hh, aa) == (r, h, a))
                row['postponed'] = True
            fixtures.append(row)
    for (r, h, a), d in sorted(programme.items()):
        fixtures.append({'round': r + 1, 'home': keys[h], 'away': keys[a], 'date': d})
    fixtures.sort(key=lambda f: (f['round'], f['home'], f['away']))
    notes.append('CAMPIONATO %d: %d risultati reali, %d recuperi, %d gare successive' % (
        number, len(scores), sum(1 for f in fixtures if f.get('postponed')),
        sum(1 for f in fixtures if f['round'] > prefix)))
    return keys, {'cutoff': start['cutoff'], 'groups': [
        {'prefix_rounds': prefix, 'fixtures': fixtures, 'deductions': start_deductions(start, clubs)}]}


def odd_programme_selftest():
    from tempfile import TemporaryDirectory
    from datetime import date,timedelta
    from pathlib import Path
    with TemporaryDirectory() as td:
        root=Path(td)
        base=root/'data_json/worlds/2627/teams'
        base.mkdir(parents=True)
        names=['A','B','C','D','E']
        (base/'odd.json').write_text(json.dumps({'country':1,'teams':[
            {'team':{'team_ordinal':i,'team_name':name}} for i,name in enumerate(names)]}))
        # A complete odd first phase: five rounds, one idle club per round.
        rotation=list(range(6))
        results=[];rounds=[]
        for rnd in range(1,6):
            day=(date(2026,5,1)+timedelta(days=7*rnd)).isoformat()
            rounds.append({'round':rnd,'dates':[day,day]})
            for k in range(3):
                h,aw=rotation[k],rotation[-1-k]
                if 5 not in (h,aw):
                    results.append({'round':rnd,'date':day,'home':names[h],'away':names[aw],
                                    'homeGoals':1,'awayGoals':0})
            rotation=[rotation[0],rotation[-1],*rotation[1:-1]]
        start={'year':2026,'cutoff':'2026-07-01','names':dict(zip(names,names)),
               'meetings':1,'prefixRounds':5,'results':results,'roundDates':rounds}
        keys,history=league_programme(root,1,start,[])
        fixtures=history['groups'][0]['fixtures']
        assert len(keys)==5 and len(fixtures)==10 and all('hg' in f for f in fixtures)
        assert len({frozenset((f['home'],f['away'])) for f in fixtures})==10
        # A three-club, one-round prefix, two future rounds: the odd matching
        # chooses a legitimate idle club instead of requiring a perfect match.
        start={'year':2026,'cutoff':'2026-07-01','names':dict(zip(names[:3],names[:3])),
               'meetings':1,'prefixRounds':1,
               'results':[{'round':1,'date':'2026-06-20','home':'A','away':'B','homeGoals':1,'awayGoals':0}],
               'roundDates':['2026-06-20','2026-07-05','2026-07-12']}
        _,history=league_programme(root,1,start,[])
        fixtures=history['groups'][0]['fixtures']
        assert len(fixtures)==3 and sum('hg' in f for f in fixtures)==1
        assert len({frozenset((f['home'],f['away'])) for f in fixtures})==3
        # real pairings of the rounds still to play replace the generated ones
        start['programme']=[{'round':2,'home':'C','away':'B'},{'round':3,'home':'A','away':'C'}]
        keys,history=league_programme(root,1,start,[])
        later={(f['round'],f['home'],f['away']) for f in history['groups'][0]['fixtures'] if f['round']>1}
        assert later=={(2,keys[2],keys[1]),(3,keys[0],keys[2])}
    print('PASS native START odd round-robin / exact history / future bye / real programme')


def groups_listed(work, number, spec, notes):
    """A first phase of groups whose real composition is known and NO match has been played before the cutoff:
    spec["groups"] = {"A": [club names], ...} in the game's own names. -> (entrants [(key, group)], history)"""
    clubs = country_clubs(work, number)
    entrants, used = [], set()
    for gi, (label, names) in enumerate(sorted(spec['groups'].items()), 1):
        for name in names:
            k = clubs.get(name) or clubs.get(native_clubs.ascii_upper(name, 16))
            if not k:
                raise ValueError('group %s: club %s not in the country files' % (label, name))
            if k in used:
                raise ValueError('club %s listed twice' % name)
            used.add(k)
            entrants.append((k, gi))
    if 'count' in spec and len(entrants) != int(spec['count']):
        raise ValueError('groups: %d clubs, %d expected' % (len(entrants), int(spec['count'])))
    notes.append('CAMPIONATO %d: %d gironi elencati, %d club, nessun risultato prima del cutoff' % (
        number, len(spec['groups']), len(entrants)))
    return entrants, {'cutoff': spec['cutoff'], 'groups': []}


def groups_in_progress(root, work, number, spec, notes):
    """Groups of a double round robin under way at the cutoff: spec["groups"] lists the source names of each group,
    spec["results"] the matches played (with their round), spec["roundDates"] one date per round. The matches still
    to play are the missing home/away pairs, spread over the rounds left (a group of odd size rests one club).
    -> (entrants [(key, group)], history)"""
    clubs = country_clubs(work, number)
    keys = {str(label): clubs[name] for label, name in spec['names'].items()}
    cutoff = spec['cutoff']
    played = _pointer(root, spec['results'])
    dates = _pointer(root, spec['roundDates'])
    if any(m['date'] >= cutoff for m in played):
        raise ValueError('result on or after the cutoff')
    entrants, history = [], []
    for g, labels in enumerate(spec['groups'], 1):
        members = [keys[str(x)] for x in labels]
        rows = [{'round': int(m['round']), 'home': keys[str(m['home'])], 'away': keys[str(m['away'])],
                 'date': m['date'], 'hg': int(m['score'][0]), 'ag': int(m['score'][1])}
                for m in played if keys[str(m['home'])] in members]
        prefix = max(r['round'] for r in rows)
        size = len(members)
        total = 2 * (size - 1 if size % 2 == 0 else size)
        per_round = size // 2
        done = {(r['home'], r['away']) for r in rows}
        if len(done) != len(rows) or len(rows) != prefix * per_round:
            raise ValueError('group %d: %d results for %d rounds' % (g, len(rows), prefix))
        missing = [(h, a) for h in members for a in members if h != a and (h, a) not in done]

        def split(left, rounds):
            if not rounds:
                return [] if not left else None
            first = left[0]

            def grow(chosen, busy, at):
                if len(chosen) == per_round:
                    rest = split([m for m in left if m not in chosen], rounds - 1)
                    return None if rest is None else [chosen] + rest
                for i in range(at, len(left)):
                    h, a = left[i]
                    if h not in busy and a not in busy:
                        found = grow(chosen + [left[i]], busy | {h, a}, i + 1)
                        if found is not None:
                            return found
                return None
            return grow([first], set(first), 1)
        rest = split(missing, total - prefix)
        if rest is None or len(missing) != (total - prefix) * per_round:
            raise ValueError('group %d: the matches left do not fill the rounds left' % g)
        for i, matches in enumerate(rest):
            when = dates[prefix + i]
            if when < cutoff:
                raise ValueError('round %d still to play is dated before the cutoff' % (prefix + i + 1))
            rows += [{'round': prefix + i + 1, 'home': h, 'away': a, 'date': when} for h, a in matches]
        entrants += [(k, g) for k in sorted(members, key=lambda k: int(k.split(':')[1]))]
        history.append({'prefix_rounds': prefix, 'deductions': [],
                        'fixtures': sorted(rows, key=lambda r: (r['round'], r['date'], r['home']))})
    if len({k for k, _ in entrants}) != len(keys):
        raise ValueError('groups do not cover the %d clubs once' % len(keys))
    notes.append('CAMPIONATO %d: %d gironi in corso, %d risultati reali, %d gare da giocare' % (
        number, len(history), len(played), sum(1 for h in history for f in h['fixtures'] if 'hg' not in f)))
    return entrants, {'cutoff': cutoff, 'groups': history}


def department_programme(root, work, number, spec, approval, notes):
    """table_start_history of a two-tier-of-groups tournament played by area: the opening groups (every match
    already played) and the area quadrangulars under way at the cutoff. Source: the dossier groups; the user's
    corrections replace the conflicting rows. The quadrangular matches not yet played are completed by the
    rules of a double round robin (second leg mirrored) on the published round dates.
    -> (entrants [(key, group)], [history of phase 0, history of phase 1])"""
    import datetime
    import evidence_publish
    import wikipedia_seasons as wps
    day = datetime.date.fromisoformat
    cutoff = day(spec['cutoff'])
    keys = evidence_publish.keys_by_name(work, wps.country_name(approval['country']))
    names = {c['sourceLabel']: c['name'] for c in approval['identities']['secondTier']}
    club = lambda label: keys[names[label]]
    groups = _pointer(root, spec['groups'])
    quads = _pointer(root, spec['quadrangulars'])
    dated = {row['department']: {r['round']: [day(d) for d in r['dates']] for r in row['rounds']}
             for row in _pointer(root, spec['quadrangularDates'])}
    fixes = {}
    for c in approval.get('preStartCorrections') or []:
        fixes[(c['date'], frozenset((c['raw']['home'], c['candidate']['home'])), c['raw']['score'][0])] = c['candidate']
    entrants, phase0, phase1, last, filled = [], [], [], {}, 0

    def used(c, d):
        last.setdefault(c, []).append(d)

    for a, dept in enumerate(spec['departments'], 1):
        table = {g['group']: g for g in groups[dept]['groups']}
        if sorted(table) != ['A', 'B']:
            raise ValueError('%s: two groups expected' % dept)
        sibling = {m['round']: m['date'] for g in table.values() for m in g['matches'] if m.get('date')}
        for gi, letter in enumerate(('A', 'B')):
            g = table[letter]
            number_of_group = 2 * a - 1 + gi
            entrants += [(club(c), number_of_group) for c in g['clubs']]
            per = len(g['clubs']) // 2
            fixtures = []
            for i, m in enumerate(sorted(g['matches'], key=lambda x: (x['round'], x.get('date') or '', x['home']))):
                home, away, hg, ag = m['home'], m['away'], m['homeGoals'], m['awayGoals']
                date = m.get('date')
                if not date:
                    date = sibling[m['round']]
                    filled += 1
                for (fd, pair, goals), cand in fixes.items():
                    if fd == date and goals == hg and home in pair:
                        home, away = cand['home'], cand['away']
                        hg, ag = cand['score']
                home = home if home in names else m['home']
                away = away if away in names else m['away']
                if day(date) >= cutoff or m['round'] != i // per + 1:
                    raise ValueError('%s %s: round or date out of order' % (dept, letter))
                fixtures.append({'round': m['round'], 'home': club(home), 'away': club(away), 'date': date,
                                 'hg': hg, 'ag': ag})
                used(club(home), day(date))
                used(club(away), day(date))
            phase0.append({'prefix_rounds': 6, 'fixtures': fixtures, 'deductions': []})
    for dept in spec['departments']:
        q = quads[dept]
        order = [club(c) for c in q['clubs']]
        played = {}
        scores = {}
        for m in q['matches']:
            r, h, w = m['round'] - 1, order.index(club(m['home'])), order.index(club(m['away']))
            if day(m['date']) >= cutoff:
                raise ValueError('%s: quadrangular result after the cutoff' % dept)
            played.setdefault(r, []).append((h, w))
            scores[(r, h, w)] = (m['date'], m['homeGoals'], m['awayGoals'])
            used(order[h], day(m['date']))
            used(order[w], day(m['date']))
        if sorted(played) != [0, 1]:
            raise ValueError('%s: two quadrangular rounds expected before the cutoff' % dept)
        first = complete_round_robin(4, played)
        rounds = first + [[(w, h) for h, w in ms] for ms in first]
        fixtures = []
        for r, matches in enumerate(rounds):
            if r < 2:
                for h, w in matches:
                    date, hg, ag = scores[(r, h, w)]
                    fixtures.append({'round': r + 1, 'home': order[h], 'away': order[w], 'date': date,
                                     'hg': hg, 'ag': ag})
                continue
            pairs = [(order[h], order[w]) for h, w in matches]
            for (h, w), d in zip(pairs, _assign_days(pairs, dated[dept][r + 1], _Days(last))):
                fixtures.append({'round': r + 1, 'home': h, 'away': w, 'date': d.isoformat()})
                used(h, d)
                used(w, d)
        phase1.append({'prefix_rounds': 2, 'fixtures': fixtures, 'deductions': []})
    notes.append('CAMPIONATO %d: %d gare di girone e %d di quadrangolare gia giocate, %d da giocare%s' % (
        number, sum(len(g['fixtures']) for g in phase0), 2 * 2 * len(phase1), 8 * len(phase1),
        ', %d date mancanti prese dal girone gemello' % filled if filled else ''))
    return entrants, [{'cutoff': spec['cutoff'], 'groups': phase0},
                      {'phase': 1, 'cutoff': spec['cutoff'], 'groups': phase1}]


class _Days(dict):
    def __getitem__(self, key):
        return self.get(key, [])


def area_exchange(work, country, approval, notes):
    """approval['areaExchange']: every club of the two divisions and of the pool with its area, on the first
    tier's calendar row. -> rows written"""
    import evidence_publish
    import native_clubs
    import wikipedia_seasons as wps
    spec = (approval or {}).get('areaExchange')
    if not spec:
        return 0
    path = competitions_dir(work) / 'league_calendar.json'
    row = next(r for r in _load(path)['leagues'] if r['id'] == spec['row'])
    names = spec.get('names') or [native_clubs.ascii_upper(d, 16) for d in spec['departments']]
    if row.get('area_exchange'):
        if row['area_exchange'].get('names'):
            return 0
        row['area_exchange']['names'] = names          # only the missing data
        _replace_row(path, row)
        notes.append('SCAMBIO %s: nomi delle %d aree aggiunti' % (country, len(names)))
        return 1
    ident = approval['identities']
    keys = evidence_publish.keys_by_name(work, wps.country_name(country))
    pool = {p['native_name']: p['key'] for p in _load(competitions_dir(work) / 'bottom_pools.json')['clubs']
            if p['country'] == row['team_number']}
    clubs = []
    for a, dept in enumerate(spec['departments'], 1):
        clubs += [{'club': keys[n], 'area': a} for n in ident['firstTier'][dept]] if dept in ident['firstTier'] else []
        clubs += [{'club': keys[c['name']], 'area': a} for c in ident['secondTier'] if c['department'] == dept]
        clubs += [{'club': pool[n], 'area': a} for n in ident['pool'][dept]]
    if len({c['club'] for c in clubs}) != len(clubs) or len(clubs) != spec['clubs']:
        raise ValueError('areaExchange: %d clubs, %d expected' % (len(clubs), spec['clubs']))
    row['area_exchange'] = {'playoff': spec['playoff'], 'areas': len(spec['departments']), 'names': names, 'clubs': clubs}
    _replace_row(path, row)
    notes.append('SCAMBIO %s: %d club in %d aree' % (country, len(clubs), len(spec['departments'])))
    return 1


def selector_equal(a,b):
    return all(a.get(k)==b.get(k) for k in ('team_number','comp_id','division'))


def _replace_row(path, row, *, exact=False):
    """Rewrite one league row on one line; every other byte of the file stays as it is."""
    text = path.read_bytes().decode('utf-8')
    # the rows of a family split by division share their id: the division tells them apart
    for found in re.finditer(r'"id"\s*:\s*"%s"' % re.escape(row['id']), text):
        start = text.rfind('{', 0, found.start())
        old, end = json.JSONDecoder().raw_decode(text, start)
        if (selector_equal(old,row) if exact else old.get('division') in (None, row.get('division'))):
            break
    else:
        raise ValueError('league row %s division %s not found' % (row['id'], row.get('division')))
    text = text[:start] + json.dumps(row, ensure_ascii=False, separators=(',', ':')) + text[end:]
    json.loads(text.lstrip('﻿'))
    path.write_bytes(text.encode('utf-8'))


def viewer_links(work, country, approval, notes):
    """approval['viewerLinks']: the competition screen buttons of knockout phases (PLAYOFF, PLAYOUT...). A league
    that already has its row is never overwritten. -> rows added"""
    wanted = (approval or {}).get('viewerLinks') or []
    if not wanted:
        return 0
    path = competitions_dir(work) / 'ce_viewer_links.json'
    doc = _load(path)
    have = {(r.get('country'), r.get('comp_id'), r.get('division')) for r in doc['leagues']}
    new = [r for r in wanted if (r['country'], r['comp_id'], r['division']) not in have]
    if not new:
        return 0
    doc['leagues'] += new
    _write(path, doc)
    notes.append('TASTI %s: %d righe di schermata competizione aggiunte' % (country, len(new)))
    return len(new)


def ce_definitions(work, country, approval, notes):
    """approval['ceCompetitions']: complete CE definitions. A new id is appended; an id that is only a blocked
    placeholder ("missing") is completed; a working definition is never overwritten. -> definitions written"""
    wanted = (approval or {}).get('ceCompetitions') or []
    if not wanted:
        return 0
    path = competitions_dir(work) / 'ce_competitions.json'
    written = 0
    for definition in wanted:
        text = path.read_bytes().decode('utf-8')
        doc = json.loads(text.lstrip('\ufeff'))
        old = next((c for c in doc['competitions'] if c['id'] == definition['id']), None)
        if old == definition:
            continue
        if old is not None and not old.get('missing'):
            notes.append('STRUTTURA %s: competizione %d diversa nel gioco, NON sovrascritta' % (country, old['id']))
            continue
        crlf = '\r\n' in text
        body = json.dumps(definition, ensure_ascii=False, indent=2).replace('\n', '\n    ')
        if old is None:
            end = text.rindex(']')
            text = text[:end].rstrip() + ',\n    ' + body + '\n  ' + text[end:]
        else:
            at = re.search(r'"id"\s*:\s*%d\b' % old['id'], text).start()
            start = text.rfind('{', 0, at)
            _, end = json.JSONDecoder().raw_decode(text, start)
            text = text[:start] + body + text[end:]
        text = text.replace('\r\n', '\n')
        if crlf:
            text = text.replace('\n', '\r\n')
        json.loads(text.lstrip('\ufeff'))
        path.write_bytes(text.encode('utf-8'))
        written += 1
        notes.append('COMPETIZIONE %s: %s (%d) scritta' % (country, definition['name'], definition['id']))
    return written


def group_programme(root, work, number, definition, spec, notes):
    """A first phase of groups completely played before the cutoff, optionally with the first knockout round
    played too (spec["knockout"]: two-legged ties). -> (entrants [(key, group)], table history, KO witnesses)"""
    clubs = country_clubs(work, number)
    keys = {label: clubs[name] for label, name in spec['names'].items()}
    if len(set(keys.values())) != len(keys):
        raise ValueError('name map gives the same club twice')
    cutoff = spec['cutoff']
    groups = {}
    for m in _pointer(root, spec['results']):
        if m['date'] >= cutoff:
            raise ValueError('result on or after the cutoff')
        groups.setdefault(int(m['group']), []).append(m)
    entrants, history = [], []
    for g in sorted(groups):
        members = sorted({keys[m[side]] for m in groups[g] for side in ('home', 'away')},
                         key=lambda k: int(k.split(':')[1]))
        entrants += [(k, g) for k in members]
        matches = sorted(groups[g], key=lambda m: (m['round'], m['date'], m['home']))
        history.append({'prefix_rounds': matches[-1]['round'], 'deductions': [], 'fixtures': [
            {'round': m['round'], 'home': keys[m['home']], 'away': keys[m['away']], 'date': m['date'],
             'hg': m['score'][0], 'ag': m['score'][1]} for m in matches]})
    if sorted(groups) != list(range(1, len(groups) + 1)) or len(entrants) != len(keys):
        raise ValueError('groups do not cover the %d clubs once' % len(keys))
    witnesses = []
    ko = spec.get('knockout')
    if ko:
        table = {t['group']: [keys[r['label']] for r in t['rows']] for t in _pointer(root, ko['standings'])}
        ties = {frozenset(keys[leg[side]] for leg in t['legs'] for side in ('home', 'away')): t
                for t in _pointer(root, ko['results'])}
        for index, tie in enumerate(definition['phases'][ko['phase'] - 1]['ties'], 1):
            pair = frozenset(table[tie[side]['group'][0]][tie[side]['group'][1] - 1] for side in ('home', 'away'))
            real = ties.pop(pair)
            for leg, m in enumerate(real['legs'], 1):
                row = {'club_start': True, 'year': spec['year'], 'phase': ko['phase'], 'tie': index, 'leg': leg,
                       'date': m['date'], 'home': keys[m['home']], 'away': keys[m['away']],
                       'hg': m['score'][0], 'ag': m['score'][1], 'pre_start': True}
                if leg == 2 and real.get('penalties'):
                    pens = real['penalties']
                    if isinstance(pens, dict):
                        pens = pens['score'] if pens['home'] == m['home'] else pens['score'][::-1]
                    row['pens'] = pens
                witnesses.append(row)
        if ties:
            raise ValueError('%d played ties do not match the bracket' % len(ties))
    notes.append('CAMPIONATO %d: %d gironi, %d risultati reali, %d gare di eliminazione gia giocate' % (
        number, len(history), sum(len(h['fixtures']) for h in history), len(witnesses)))
    return entrants, {'cutoff': cutoff, 'groups': history}, witnesses


def later_stages(work, number, start, history, notes):
    """What was also played before the cutoff after the first table: start["laterTables"] (a later group phase,
    clubs named as in the game) and start["witnesses"] (knockout matches, one row per leg).
    -> (table history, KO witnesses)"""
    clubs = country_clubs(work, number)

    def row(m, extra):
        if m['date'] >= start['cutoff']:
            raise ValueError('result on or after the cutoff')
        return dict(m, home=clubs[m['home']], away=clubs[m['away']], **extra)

    tables = [history]
    for later in start.get('laterTables') or []:
        tables.append({'phase': later['phase'], 'cutoff': start['cutoff'], 'groups': [
            {'prefix_rounds': g['prefix_rounds'], 'deductions': [], 'fixtures': [row(m, {}) for m in g['fixtures']]}
            for g in later['groups']]})
    witnesses = [row(m, {'club_start': True, 'year': start['year'], 'pre_start': True})
                 for m in start.get('witnesses') or []]
    notes.append('CAMPIONATO %d: %d gironi successivi e %d gare di eliminazione gia giocati' % (
        number, sum(len(t['groups']) for t in tables[1:]), len(witnesses)))
    return (tables if len(tables) > 1 else history), witnesses


def native_leagues(work, country, approval, notes, root=ROOT):
    """approval['nativeLeagues']: add a CE definition; existing definitions stay
    unchanged except explicit compare-and-replace ranking or START deduction migrations. -> rows changed"""
    rows = (approval or {}).get('nativeLeagues') or []
    if not rows:
        return 0
    path = competitions_dir(work) / 'league_calendar.json'
    doc = _load(path)
    added = 0
    for name in sorted({x['row'] for x in rows if x.get('division', 0)}):
        family = [r for r in doc['leagues'] if r['id'] == name]
        if len(family) == 1 and 'division' not in family[0]:
            import evidence_publish          # one row for the whole pyramid: one row per division first
            evidence_publish.division_rows(work, family[0]['team_number'], family[0]['comp_id'], notes)
            doc = _load(path)
    for spec in rows:
        row = next((r for r in doc['leagues'] if r['id'] == spec['row']
                    and r.get('division', spec.get('division', 0)) == spec.get('division', 0)), None)
        if row is None:
            notes.append('BLOCCATO %s: riga campionato %s assente' % (country, spec['row']))
            continue
        if row.get('native_ce_definition'):
            # Explicit, compare-and-replace migration of affiliation rules only.
            for field, marker in (('affiliate_pairs', 'replaceAffiliatePairsFrom'),
                                  ('promotion_exclude', 'replacePromotionExcludeFrom')):
                if marker not in spec:
                    continue
                current = row['native_ce_definition']
                wanted = spec['definition'].get(field)
                if current.get(field) == wanted:
                    continue
                if current.get(field) != spec[marker]:
                    raise ValueError('native affiliate migration: unexpected existing ' + field)
                updated = dict(current)
                if wanted is None:
                    updated.pop(field, None)
                else:
                    updated[field] = wanted
                new_row = dict(row, native_ce_definition=updated)
                _replace_row(path, new_row)
                row.update(new_row)
                added += 1
                notes.append('CAMPIONATO %s: affiliazioni CE aggiornate %s divisione %s' %
                             (country, spec['row'], spec.get('division', 0)))
            if 'replaceStartDeductionsFrom' in spec:
                current = row['native_ce_definition']
                history = current['table_start_history']
                if len(history['groups']) != 1 or history['cutoff'] != spec['start']['cutoff']:
                    raise ValueError('native deductions migration: unexpected START shape')
                group = history['groups'][0]
                wanted = start_deductions(spec['start'], country_clubs(work, row['team_number']))
                if group['deductions'] != wanted:
                    if group['deductions'] != spec['replaceStartDeductionsFrom']:
                        raise ValueError('native deductions migration: unexpected existing deductions')
                    if any(d['club'] not in {e['club'] for e in current['first_edition']['entrants']}
                           for d in wanted):
                        raise ValueError('native deductions migration: club not in edition')
                    new_group = dict(group, deductions=wanted)
                    new_history = dict(history, groups=[new_group])
                    new_row = dict(row, native_ce_definition=dict(current, table_start_history=new_history))
                    _replace_row(path, new_row)
                    row.update(new_row)
                    added += 1
                    notes.append('CAMPIONATO %s: penalita START CE aggiornate %s divisione %s' %
                                 (country, spec['row'], spec.get('division', 0)))
            # Explicit, owner-approved migration of just the final ranking.
            # Never replace fixtures, historic scores, club bindings or other rules.
            if 'replaceFinalRankingFrom' in spec:
                current = row['native_ce_definition']
                wanted = spec['definition']['final_ranking']
                if current.get('final_ranking') != wanted:
                    if current.get('final_ranking') != spec['replaceFinalRankingFrom']:
                        raise ValueError('native ranking migration: unexpected existing ranking')
                    new_row = dict(row, native_ce_definition=dict(current, final_ranking=wanted))
                    _replace_row(path, new_row)
                    row.update(new_row)
                    added += 1
                    notes.append('CAMPIONATO %s: ranking CE aggiornato %s divisione %s' %
                                 (country, spec['row'], spec.get('division', 0)))
            # Explicit, owner-approved migration of named existing definition fields and calendar.
            if 'replaceDefinitionFrom' in spec:
                cur = row['native_ce_definition']
                wanted = spec['definition']
                upd = {}
                for f, old in spec['replaceDefinitionFrom'].items():
                    if f in wanted:
                        upd[f] = wanted[f]
                if any(cur.get(f) != v for f, v in upd.items()):
                    for f, old in spec['replaceDefinitionFrom'].items():
                        if cur.get(f) != old and f in upd and cur.get(f) != upd[f]:
                            raise ValueError('native definition migration: unexpected existing ' + f)
                    new_row = dict(row, native_ce_definition=dict(cur, **upd))
                    _replace_row(path, new_row)
                    row.update(new_row)
                    added += 1
                    notes.append('CAMPIONATO %s: definizione CE aggiornata %s divisione %s' %
                                 (country, spec['row'], spec.get('division', 0)))
            if 'replaceCalendarFrom' in spec:
                cal = spec.get('calendar') or {}
                if any(row.get(k) != v for k, v in cal.items()):
                    if any(row.get(k) != v for k, v in spec['replaceCalendarFrom'].items()):
                        raise ValueError('native calendar migration: unexpected existing calendar')
                    new_row = dict(row, **cal)
                    _replace_row(path, new_row)
                    row.update(new_row)
                    added += 1
                    notes.append('CAMPIONATO %s: calendario CE aggiornato %s divisione %s' %
                                 (country, spec['row'], spec.get('division', 0)))
            continue
        number, division = row['team_number'], spec.get('division', 0)
        witnesses = []
        try:
            if spec['start'].get('kind') == 'compiled':
                start=spec['start']
                clubs=country_clubs(work,number)
                entrants=[tuple(x) for x in start['entries']]
                if (len(entrants)!=len(start['names']) or
                        [k for k,_ in entrants]!=[clubs[n] for n in start['names']] or
                        len({k for k,_ in entrants})!=len(entrants)):
                    raise ValueError('compiled native START binding differs')
                history=start.get('history')
            elif spec['start'].get('kind') == 'groups':
                entrants, history, witnesses = group_programme(root, work, number, spec['definition'],
                                                               spec['start'], notes)
            elif spec['start'].get('kind') == 'groups_listed':
                entrants, history = groups_listed(work, number, spec['start'], notes)
                witnesses = []
            elif spec['start'].get('kind') == 'groups_in_progress':
                entrants, history = groups_in_progress(root, work, number, spec['start'], notes)
            elif spec['start'].get('kind') == 'departments':
                entrants, history = department_programme(root, work, number, spec['start'], approval, notes)
            else:
                keys, history = league_programme(root, number, spec['start'], notes, work)
                entrants = [(k, 0) for k in keys]
                if spec['start'].get('laterTables') or spec['start'].get('witnesses'):
                    history, witnesses = later_stages(work, number, spec['start'], history, notes)
        except (KeyError, ValueError, StopIteration, OSError) as err:
            notes.append('BLOCCATO %s: programma %s non costruito (%s)' % (country, spec['row'], err))
            continue
        definition = {'id': ((number + 1) << 24) | (row['comp_id'] << 16) | ((division + 1) << 8) | 1,
                      'country': number, 'type': 0}
        definition.update(spec['definition'])
        # club names in the approval -> the stable keys the engine reads (promotion ban, pool universe)
        if definition.get('promotion_excludeNames') or (isinstance(definition.get('pool_draw'), dict)
                                                        and definition['pool_draw'].get('poolNames')):
            clubs = country_clubs(work, number)
            def _ck(name):
                return clubs.get(name) or clubs.get(native_clubs.ascii_upper(name, 16))
        if definition.get('promotion_excludeNames'):
            definition['promotion_exclude'] = [_ck(n) for n in definition.pop('promotion_excludeNames')]
        pd = definition.get('pool_draw')
        if isinstance(pd, dict) and pd.get('poolNames'):
            pd['pool'] = [_ck(n) for n in pd.pop('poolNames')]
        definition['first_edition'] = {'year': spec['start']['year'],
                                       'entrants': [dict({'club': k, 'source': 'VERIFIED'},
                                                         **({'group': g} if g else {})) for k, g in entrants]}
        if history and history.get('groups'):      # no played match: the listed groups need no start witness
            definition['table_start_history'] = history
        if witnesses:
            definition['historical'] = witnesses
        row.update({'division': division, 'deferred_first_edition': True, 'native_ce_definition': definition})
        row.update(spec.get('calendar') or {})
        if spec.get('semesterExchange'):
            clubs = country_clubs(work, number)
            exchange = dict(spec['semesterExchange'])
            exchange['seed'] = [[dict(x, club=clubs[x['club']]) for x in rows_of] for rows_of in exchange['seed']]
            row['semester_exchange'] = exchange
        _replace_row(path, row)
        added += 1
        notes.append('CAMPIONATO %s: definizione CE di %s aggiunta' % (country, spec['row']))
    return added


# ------------------------------------------------------------- TEST players up to 30 (user rule 08/12/2026)
EXTRA_ROLES = (0, 1, 2, 3, 3, 4, 5, 6, 6, 7, 7, 3, 6, 7)


def _free_shirts(taken, n):
    out, num = [], 1
    while len(out) < n and num < 100:
        if num not in taken:
            out.append(num)
        num += 1
    return out



def squad_limits(work, country, approval, notes):
    """Stage exact existing CE profiles; refuse unimplemented or conflicting rules."""
    wanted = approval.get('squadLimits') or []
    if not wanted:
        return 0
    if not isinstance(wanted,list):
        raise ValueError('squadLimits must be a list')
    path = competitions_dir(work) / 'league_calendar.json'
    doc = _load(path)
    planned=[]; selected=set()
    keys=('team_number','comp_id','division')
    for spec in wanted:
        if not isinstance(spec,dict) or not isinstance(spec.get('limits'),dict):
            raise ValueError('invalid squadLimits review')
        target=tuple(spec.get(k) for k in keys)
        if (any(type(v) is not int or not 0<=v<=maxv for v,maxv in zip(target,(254,255,15)))
                or target in selected):
            raise ValueError('invalid or duplicate squadLimits target')
        selected.add(target)
        rows=[r for r in doc.get('leagues',[]) if tuple(r.get(k) for k in keys)==target]
        if len(rows)!=1:
            raise ValueError('missing or ambiguous squadLimits target: '+str(target))
        row=rows[0]; have=row.get('squad_limits',{})
        if not isinstance(have,dict):
            raise ValueError('invalid existing squad_limits profile')
        for k,v in spec['limits'].items():
            if k in have and (type(have[k]) is not type(v) or have[k]!=v):
                raise ValueError('conflicting squad_limits field: '+k)
        merged=validate_squad_limits(dict(have,**spec['limits']))
        if merged!=have:
            planned.append(dict(row,squad_limits=merged))
    # Validate the final global side table, including aliases and the real
    # reader capacity, before writing any requested row in the staging tree.
    source=(ROOT/'sorgenti/src/expanded_ce_engine.c').read_text(encoding='utf-8')
    replacements={tuple(r.get(k) for k in keys):r for r in planned}
    final=dict(doc,leagues=[replacements.get(tuple(r.get(k) for k in keys),r) for r in doc['leagues']])
    for spec in wanted:
        if not reader_supports(source,spec['limits']):raise ValueError('squad_limits CE reader not connected')
    validate_catalog(_load(path.parent/'leagues.json'),final,_load(path.parent/'ce_competitions.json'))
    for row in planned:
        _replace_row(path,row,exact=True)
    if planned:
        notes.append('LIMITI ROSA %s: %d campionati' % (country,len(planned)))
    return len(planned)


def test_squad_limits_validation():
    base=dict(max_foreign=5,max_over_age=26,min_young=2,home_nationality=1,young_age=21,over_age=30)
    assert validate_squad_limits(base)==base
    assert validate_squad_limits(dict(base,strict_limits=1,young_birth_from=2005,young_birth_to=2008))
    for patch in ({'max_foreign':True},{'min_young':12},{'extra_eu':3},
                  {'young_birth_from':2005},{'also':[1,1]},
                  {'strict_limits':1,'young_birth_from':2008,'young_birth_to':2005}):
        try:validate_squad_limits(dict(base,**patch))
        except ValueError:pass
        else:raise AssertionError('unsupported quota accepted: '+str(patch))


def _test_player(uid, shirt, role):
    return {'uuid': uid, 'nationality': 0, 'cached_match_value': 0, 'shirt_number': shirt, 'player_name': 'TEST',
            'position': role, 'face': 0, 'flags': 0, 'cards': 0, 'injury': 0, 'status_bucket': 0, 'passing': 0,
            'velocity': 0, 'heading': 0, 'tackling': 0, 'control': 0, 'speed': 0, 'finishing': 0, 'price': 0,
            'goal_stats': [0, 0, 0, 0], 'form': 0}


SQUAD_TARGET = 26      # user rule 09/12/2026: TEST players complete a squad only up to 26 (never remove or overwrite real players)


def fill_test_squads(root=ROOT, numbers=None, complete=()):
    """Every club that has TEST players gets TEST reserves up to SQUAD_TARGET (26: user rule 09/12/2026, was 30). Real players are never touched.
    numbers: the logical countries to do (None: all). complete: countries whose real clubs are all filled,
    also those whose real squad is only partial. -> (clubs filled, players added)"""
    world = root / 'data_json/worlds/2627'
    manifest = world / 'competitions/team_files.json'
    segment = {e['number']: e['country'] for e in _load(manifest).get('files', []) if 'country' in e} \
        if manifest.is_file() else {}
    clubs = players = 0
    for f in sorted((world / 'teams').glob('*.json')):
        doc = _load(f)
        number = segment.get(doc.get('country'), doc.get('country'))
        if numbers is not None and number not in numbers:
            continue
        xp = world / 'squad_extras' / f.name
        extra = _load(xp) if xp.is_file() else {'type': 'squad_extras', 'world': '2627', 'country': doc['country'],
                                                'source_fingerprint': 'data-compiler', 'teams': []}
        by = {e['uuid']: e for e in extra['teams']}
        changed = False
        for t in doc.get('teams', []):
            if number not in complete and not any(p['player_name'] == 'TEST' for p in t['players']):
                continue
            old = by.get(t['uuid'], {}).get('extra_players', [])
            need = SQUAD_TARGET - len(t['players']) - len(old)
            if need <= 0:
                continue
            taken = {p['shirt_number'] for p in t['players'] + old}
            new = [_test_player(str(uuid.uuid5(uuid.UUID(t['uuid']), 'test30/%d' % (len(old) + i))), shirt,
                                EXTRA_ROLES[(len(old) + i) % len(EXTRA_ROLES)])
                   for i, shirt in enumerate(_free_shirts(taken, need))]
            entry = by.get(t['uuid'])
            if entry is None:
                entry = {'uuid': t['uuid'], 'checksum': t['checksum'], 'team': {
                    k: t['team'][k] for k in ('country_number', 'team_ordinal', 'team_name')}, 'extra_players': []}
                extra['teams'].append(entry)
                by[t['uuid']] = entry
            entry['extra_players'] = old + new
            changed = True
            clubs += 1
            players += len(new)
        if changed:
            compact = xp.is_file() and xp.read_bytes().count(b'\n') <= 1
            xp.write_bytes(json.dumps(extra, ensure_ascii=False, separators=(',', ':')).encode('utf-8') if compact
                           else (json.dumps(extra, ensure_ascii=False, indent=2) + '\n').encode('utf-8'))
    pool = world / 'competitions/bottom_pools.json'
    if pool.is_file():
        doc = _load(pool)
        changed = False
        for c in doc.get('clubs', []):
            if numbers is not None and c.get('country') not in numbers:
                continue
            roster = c['roster']
            real = [bytes.fromhex(p['record']) for p in roster.get('real_players', [])]
            if len(real) >= 16:
                continue
            old = roster.get('extra_players', [])
            need = SQUAD_TARGET - 16 - len(old)
            if need <= 0:
                continue
            taken = set(range(1, 17)) | {r[2] for r in real} | {bytes.fromhex(x)[2] for x in old}
            new = [(bytes([0, 0, shirt]) + b'TEST'.ljust(23, bytes(1))
                    + bytes([EXTRA_ROLES[(len(old) + i) % len(EXTRA_ROLES)] << 5])).ljust(38, bytes(1)).hex()
                   for i, shirt in enumerate(_free_shirts(taken, need))]
            roster['extra_players'] = old + new
            changed = True
            clubs += 1
            players += len(new)
        if changed:
            _write(pool, doc)
    return clubs, players


def fill_missing_test_club(root, key, target=SQUAD_TARGET):
    """Fill ONLY the missing places of one existing native real club with TEST
    players up to `target` (user rule 09/12/2026: real players are never touched).
    Native base placeholders (TEST/RESERVE or empty) are replaced by TEST zero
    records, the club is registered in real_clubs_with_test_players, and the
    squad_extras file receives the remaining TEST reserves. Uses the importer's
    own templates, UUID scheme and checksum. -> dict report."""
    import re
    import native_clubs
    world = Path(root) / 'data_json/worlds/2627'
    try:
        country, ordinal = (int(x) for x in str(key).split(':'))
    except ValueError:
        raise ValueError('club key must be country:ordinal')
    manifest = _load(world / 'competitions/team_files.json')
    segment = {e['number']: e.get('country', e['number']) for e in manifest.get('files', [])}
    found = None
    for f in sorted((world / 'teams').glob('*.json')):
        doc = _load(f)
        number = segment.get(doc.get('country'), doc.get('country'))
        for rec in doc.get('teams', []):
            t = rec['team']
            logical = '%d:%d' % (number, t['team_ordinal'] + 1 + (256 if doc.get('country') != number else 0))
            if logical == '%d:%d' % (country, ordinal) or (
                    '%d:%d' % (t['country_number'], t['team_ordinal'] + 1) == '%d:%d' % (country, ordinal)
                    and doc.get('country') == number):
                found = (f, doc, rec, number, t['team_ordinal'] + 1 + (256 if doc.get('country') != number else 0))
                break
        if found:
            break
    if not found:
        raise ValueError('native club not found: ' + str(key))
    f, doc, rec, number, logical_ordinal = found
    logical = '%d:%d' % (number, logical_ordinal)
    players = rec['players']
    if len(players) != 16:
        raise ValueError('unexpected native base size for %s: %d' % (logical, len(players)))
    replaced = []
    for i, p in enumerate(players):
        label = str(p.get('player_name') or '')
        invalid = (not p.get('uuid')) or (not label.strip()) or bool(re.match(r'^(TEST|RESERVE)(?:\s|$)', label, re.I))
        if not invalid:
            continue
        uid = p.get('uuid') or str(uuid.uuid5(uuid.UUID(rec['uuid']), 'test30/base/%d' % i))
        shirt = p.get('shirt_number') or (i + 1)
        role = p.get('position') if isinstance(p.get('position'), int) else 0
        newp = _test_player(uid, shirt, role)
        replaced.append({'slot': i + 1, 'old': label, 'shirt': shirt, 'uuid': uid})
        players[i] = newp
    if replaced:
        rec['players'] = players
        rec['checksum'] = native_clubs.checksum(players)
    xp = world / 'squad_extras' / f.name
    extra = _load(xp) if xp.is_file() else {'type': 'squad_extras', 'world': '2627',
                                           'country': doc['country'],
                                           'source_fingerprint': 'data-compiler', 'teams': []}
    entry = next((e for e in extra.get('teams', []) if e.get('uuid') == rec['uuid']), None)
    old = list(entry.get('extra_players', [])) if entry else []
    need = max(0, int(target) - len(players) - len(old))
    taken = {p['shirt_number'] for p in players + old if isinstance(p.get('shirt_number'), int)}
    new = [_test_player(str(uuid.uuid5(uuid.UUID(rec['uuid']), 'test30/%d' % (len(old) + i))), shirt,
                        EXTRA_ROLES[(len(old) + i) % len(EXTRA_ROLES)])
           for i, shirt in enumerate(_free_shirts(taken, need))]
    if need:
        if entry is None:
            entry = {'uuid': rec['uuid'], 'checksum': rec['checksum'], 'team': {
                k: rec['team'][k] for k in ('country_number', 'team_ordinal', 'team_name')}, 'extra_players': []}
            extra.setdefault('teams', []).append(entry)
        entry['checksum'] = rec['checksum']
        entry['extra_players'] = old + new
    elif entry is not None and replaced:
        entry['checksum'] = rec['checksum']
    _write(f, doc)
    if need or entry is not None:
        if xp.parent.is_dir():
            compact = xp.is_file() and xp.read_bytes().count(b'\n') <= 1
            xp.write_bytes(json.dumps(extra, ensure_ascii=False, separators=(',', ':')).encode('utf-8') if compact
                           else (json.dumps(extra, ensure_ascii=False, indent=2) + '\n').encode('utf-8'))
    tc = world / 'competitions/test_clubs.json'
    if tc.is_file():
        admin = _load(tc)
        real = list(admin.get('real_clubs_with_test_players') or [])
        if logical not in real and logical not in (admin.get('clubs') or []):
            real.append(logical)
            real.sort(key=lambda x: tuple(int(v) for v in str(x).split(':')) if str(x).replace(':','').isdigit() else (999999,))
            admin['real_clubs_with_test_players'] = real
            _write(tc, admin)
    else:
        admin = {'world': '2627', 'clubs': [], 'real_clubs_with_test_players': [logical]}
        _write(tc, admin)
    return {'file': f.name, 'logicalKey': logical, 'replaced': replaced,
            'extraBefore': len(old), 'extraAdded': len(new), 'totalPlayers': len(players) + len(old) + len(new),
            'checksum': rec['checksum']}


# ------------------------------------------------------------- the game's internal league list (world_data.c)
def _c_name(league):
    return 'kWorld2627' + league['id']


def _c_league(league):
    c = league['comp']
    head = [c[k] for k in ('comp_id', 'type', 'team_number', 'begin_month', 'end_month', 'name_table_offset',
                           'reserved', 'team_list_offset', 'seed_reorder_flag')]
    divs = ', '.join('{ %d, %d, %d, %d, %d, %d }' % tuple(d[k] for k in (
        'teams', 'promoted', 'promoted_po', 'relegated', 'relegated_po', 'qualifier_link_offset'))
        for d in league['divisions'])
    names = ['%s_n%d' % (_c_name(league), i) for i in range(len(league['name']))]
    strings = ','.join('%s[]=%s' % (n, json.dumps(v)) for n, v in zip(names, league['name']))
    return ('static char %s;\n' % strings +
            'static CompetitionLeague %s = {\n' % _c_name(league) +
            '    { { %s }, %d, %d, %d, %d },\n' % (', '.join(map(str, head)), league['divisions_count'], league['rounds'],
                                                  league['points_for_win'],
                                                  (league['substitutes'] << 4) | league['max_subs']) +
            '    { %s },\n' % divs +
            '    %d,\n' % league.get('reserved1', 0) +
            '    { %s }\n};\n' % ', '.join(names))


def _c_block(source, league):
    return re.search(r'static CompetitionLeague %s = \{\n(.*?)\n\};\n' % _c_name(league), source, re.S)


def internal_league_state(source, league):
    """'ABSENT', 'OK' or 'DIFFERENT': the division sizes the game's start screen shows against leagues.json."""
    m = _c_block(source, league)
    if not m:
        return 'ABSENT'
    line = m.group(1).split('\n')[1]
    sizes = [int(x) for x in re.findall(r'\{ *(\d+),', line.strip()[1:])]
    return 'OK' if sizes == [d['teams'] for d in league['divisions']] else 'DIFFERENT'


def _levels_function(leagues):
    rows = [(l['comp']['team_number'], l['division_levels']) for l in leagues if l.get('division_levels')]
    body = ''.join('    static const uint8_t c%d[] = { %s };\n'
                   '    if (World_Current() == WORLD_2627 && country == %du) { *count = (uint32_t)sizeof c%d; return c%d; }\n'
                   % (n, ', '.join(map(str, v)), n, n, n) for n, v in rows)
    return ('const uint8_t *World_DivisionLevels(uint16_t country, uint32_t *count)\n{\n#if SWOS_WORLDS\n' + body +
            '#endif\n    (void)country;\n    *count = 0;\n    return 0;\n}\n')


def sync_internal(number, root=ROOT, apply=False, ce_owns=False):
    """Align the compiled league list and level table with leagues.json for one country. ce_owns also drops
    the country's OG groups, play-offs and cups (the CE runs them). -> notes; a rebuild is needed after a change."""
    path = root / 'sorgenti/src/world_data.c'
    raw = path.read_bytes()
    crlf = b'\r\n' in raw
    source = raw.decode('utf-8', errors='surrogateescape').replace('\r\n', '\n')
    before = source
    leagues = _load(competitions_dir(root) / 'leagues.json')['leagues']
    notes = []
    for league in (l for l in leagues if l['comp']['team_number'] == number):
        state = internal_league_state(source, league)
        if state == 'ABSENT':
            notes.append('ELENCO INTERNO %s: lega assente in world_data.c, serve la sua installazione' % league['id'])
        elif state == 'DIFFERENT' and not ce_owns:
            # England and Italy keep a compact internal block and extend it at run time (checked in game).
            notes.append('ELENCO INTERNO %s: diverso da leagues.json, il gioco lo estende da se: non toccato' % league['id'])
        elif state == 'DIFFERENT':
            m = _c_block(source, league)
            source = source[:m.start()] + _c_league(league) + source[m.end():]
            notes.append('ELENCO INTERNO %s: aggiornato a %d divisioni' % (league['id'], len(league['divisions'])))
    if ce_owns:
        for table in ('kWorld2627Groups', 'kWorld2627Playoffs', 'kWorld2627Cups'):
            m = re.search(r'static const \w+ %s\[\] = \{\n(.*?)\n\};' % table, source, re.S)
            if m:
                kept = [l for l in m.group(1).split('\n') if not re.match(r'    \{ %d,' % number, l)]
                if len(kept) != len(m.group(1).split('\n')):
                    source = source[:m.start(1)] + '\n'.join(kept) + source[m.end(1):]
                    notes.append('ELENCO INTERNO: tolte le righe OG del paese %d da %s' % (number, table))
    m = re.search(r'const uint8_t \*World_DivisionLevels\(uint16_t country, uint32_t \*count\)\n\{\n.*?\n\}\n', source, re.S)
    if m and any(l['comp']['team_number'] == number and l.get('division_levels') for l in leagues):
        want = _levels_function(leagues)
        have_pairs = (sorted(re.findall(r'country == (\d+)u', m.group(0))), sorted(re.findall(r'\[\] = \{ ([\d, ]+) \}', m.group(0))))
        want_pairs = (sorted(re.findall(r'country == (\d+)u', want)), sorted(re.findall(r'\[\] = \{ ([\d, ]+) \}', want)))
        if have_pairs != want_pairs:
            source = source[:m.start()] + want + source[m.end():]
            notes.append('ELENCO INTERNO: livelli delle divisioni aggiornati')
    if apply and source != before:
        text = source.replace('\n', '\r\n') if crlf else source
        path.write_bytes(text.encode('utf-8', errors='surrogateescape'))
        notes.append('ELENCO INTERNO scritto: serve ricompilare il gioco')
    return notes


if __name__ == '__main__':
    res = selftest()
    sys.exit(0 if all(r[2] for r in res) else 1)
