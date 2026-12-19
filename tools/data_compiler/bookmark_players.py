"""Real players from the standard favourite files (SWOS_IMPORT_V1) into the clubs' native squads.

Only TEST places are filled: a real player already in a squad is never touched or repeated. Skills and price stay
0 (conversion deferred by the user). A club or a player that cannot be matched is reported, never guessed."""
import json
import re
import unicodedata
from pathlib import Path

import adopt
import native_clubs

# favourite position codes (EFEM/FM) -> native position
POSITIONS = {'GK': 0, 'RB': 1, 'RWB': 1, 'DR': 1, 'WBR': 1, 'LB': 2, 'LWB': 2, 'DL': 2, 'WBL': 2,
             'CB': 3, 'SW': 3, 'D': 3, 'DC': 3, 'RW': 4, 'RM': 4, 'MR': 4, 'AMR': 4, 'LW': 5, 'LM': 5, 'ML': 5,
             'AML': 5, 'DM': 6, 'CM': 6, 'MC': 6, 'AM': 6, 'AMC': 6, 'M': 6, 'ST': 7, 'CF': 7, 'F': 7,
             'CDM': 6, 'CAM': 6, 'LF': 7, 'RF': 7}
NOISE = {'CLUB', 'CA', 'CD', 'CS', 'FC', 'SC', 'DE', 'DEL', 'LA', 'EL', 'DEPORTIVO', 'SPORTIVO', 'ATLETICO', 'SPORT'}


def words(name):
    text = unicodedata.normalize('NFKD', name or '').encode('ascii', 'ignore').decode().upper()
    return [w for w in re.sub(r'[^A-Z0-9 ]', ' ', text).split()]


def slug_name(club):
    """The short name of a club in the address of its page ("303815-Melgar" -> "Melgar")."""
    tail = (club.get('url') or '').rstrip('/').rsplit('/', 1)[-1]
    from urllib.parse import unquote
    tail = re.sub(r'^\d+-', '', unquote(tail))
    tail = re.sub(r'\s*\(.*?\)', '', tail.replace('-', ' ').replace('_', ' '))
    return ' '.join(tail.split())


def club_match(club, clubs, aliases):
    """match_club on the full name, then on the short name of the page address."""
    key = match_club(club['name'], club['id'], clubs, aliases)
    if key:
        return key
    slug = slug_name(club)
    return match_club(slug, club['id'], clubs, aliases) if slug and slug.lower() != club['name'].lower() else None


def match_club(name, source_id, clubs, aliases):
    """clubs: {native name: key}. aliases: {source id or source name: native name}. One exact answer or None."""
    for ref in (str(source_id), name):
        if aliases.get(ref) in clubs:
            return clubs[aliases[ref]]
    exact = native_clubs.ascii_upper(name, 16)
    if exact in clubs:
        return clubs[exact]
    core = [w for w in words(name) if w not in NOISE]
    hits = {key for native, key in clubs.items() if core and [w for w in words(native) if w not in NOISE] == core}
    if not hits and core:      # native names carry a town suffix or are cut at 16 letters
        hits = {key for native, key in clubs.items()
                if [w for w in words(native) if w not in NOISE][:len(core)] == core}
    return hits.pop() if len(hits) == 1 else None


GENERIC = NOISE | {'ASOCIACION', 'CORPORACION', 'FUTBOL', 'FOOTBALL', 'FUT', 'BOL', 'ESCUELA', 'SOCIAL', 'CULTURAL',
                   'CENTRO', 'ACADEMIA', 'UNIVERSIDAD', 'COLLEGE', 'REAL', 'FBC', 'CSD', 'AD', 'CDS'}


ABBREVIATIONS = {'DEP': 'DEPORTIVO', 'ATL': 'ATLETICO', 'UNIV': 'UNIVERSIDAD', 'NAC': 'NACIONAL'}
STOP_WORDS = {'DE', 'DEL', 'LA', 'EL', 'Y', 'LOS', 'LAS'}


def confident_pairs(names, free, slugs=None):
    """Pair a source name with a game club only when every meaningful word of the game name is in the source name
    (the last word of a name cut at 16 letters may be the start of a source word; a short form of the page address
    counts as part of the source name; DEP./ATL. are the full words; an acronym of 3 or more letters is the initials
    of the source name). A wrong pairing would put the players of another club in a club, so a doubt is left out:
    two candidates, one short word. A reserve side ("MELGAR B") never takes the place of its first team.
    -> {source name: game name}"""
    cores, cut = {}, set()
    for native in free:
        core = [ABBREVIATIONS.get(w, w) for w in words(native)]
        core = [w for w in core if w not in GENERIC]
        if len(core) >= 2 and len(core[-1]) < 3:
            core = core[:-1]                       # "JUVENTUD SANTO D" or "MELGAR B": the cut tail says nothing
            cut.add(native)
        if len(core) >= 2 or (core and len(core[0]) >= 4):
            cores[native] = core
    found = {}
    for name in names:
        source = words(name) + words((slugs or {}).get(name, ''))
        hits = []
        for native, core in cores.items():
            head, last = core[:-1], core[-1]
            if all(w in source for w in head) and (last in source or (len(last) >= (5 if not head else 4) and any(
                    x.startswith(last) for x in source))):
                hits.append((len(core), native))
        if hits:
            best = max(n for n, _ in hits)
            top = [native for n, native in hits if n == best]
            whole = [n for n in top if n not in cut]
            top = whole or top
            if len(top) == 1:
                found[name] = top[0]
    for name in names:                                       # acronyms: UTC = Universidad Tecnica de Cajamarca
        if name in found:
            continue
        initials = ''.join(w[0] for w in words(name) if w not in STOP_WORDS)
        hits = [n for n in free if len(n) >= 3 and n.isalpha() and n.isupper() and n == initials]
        if len(hits) == 1:
            found[name] = hits[0]
    owners = {}
    for name, native in found.items():
        owners.setdefault(native, []).append(name)
    return {name: native for native, ns in owners.items() if len(ns) == 1 for name in ns}


def position_code(text):
    up = (text or '').upper()
    for part in re.split(r'[/,() ]+', up):
        if part in POSITIONS:
            return POSITIONS[part]
    # FM exports the role attached to the position code, e.g. "DCNo-Nonsense Centre-Back", "GKGoalkeeper"
    for code in sorted((k for k in POSITIONS if len(k) >= 2), key=len, reverse=True):
        if up.startswith(code) and len(up) > len(code):
            return POSITIONS[code]
    return None


def nationality_index(table, fields, names):
    code = (fields.get('nationalityCode') or '').upper()
    if not code:
        text = fields.get('nationality') or ''
        code = text.upper() if re.fullmatch(r'[A-Za-z]{3}', text) else names.get(' '.join(words(text)), '')
    return native_clubs.nat_index(table, code) if code else None


def nation_code(table, text, names):
    return text.upper() if re.fullmatch(r'[A-Za-z]{3}', text or '') else names.get(' '.join(words(text or '')), '')


def nation_names(root):
    """{NATION NAME: FIFA code} from the game's own national table."""
    out = {}
    header = root / 'sorgenti/include/expanded_national_2627.h'
    if header.is_file():
        for code, name in re.findall(r'"([A-Z]{3})",\s*"([^"]+)"', header.read_text(encoding='utf-8', errors='replace')):
            out[' '.join(words(name))] = code
    return out


def ea_clubs(root):
    """EA FC27 men's players grouped by the club they play for. Third source, used only when no favourite file has
    the club: names, position and nationality only, never skills (user 17/12/2026). -> {club name: [player rows]}"""
    folder = Path(root) / 'SWOS_Roster_Research/ea_local/countries/fc27'
    groups = {}
    for path in sorted(folder.glob('*.json')) if folder.is_dir() else []:
        try:
            rows = json.loads(path.read_text(encoding='utf-8-sig'))
        except (OSError, ValueError):
            continue
        for r in rows if isinstance(rows, list) else []:
            club = (r.get('club') or '').strip()
            if club and "Men" in str(r.get('gender') or "Men") and r.get('name'):
                groups.setdefault(club, {})[r['name']] = r
    return {club: list(players.values()) for club, players in groups.items()}


def standard_files(root, country):
    import sys
    folder = str(Path(__file__).resolve().parents[2] / 'SWOS_Roster_Research')
    if folder not in sys.path:
        sys.path.insert(0, folder)
    from bookmark_discovery import archive_paths
    from efem_bookmark import read_archive
    for path in archive_paths(root):
        try:
            obj, _ = read_archive(path)
        except (OSError, ValueError, KeyError, TypeError, EOFError):
            continue
        if obj.get('schema') == 'SWOS_IMPORT_V1' and obj.get('country') == country:
            yield path, obj


def rejected_files(root, country):
    """[(file name, why)] of the favourite files of this state that the reader refuses: they were skipped without a word."""
    import gzip
    import sys
    folder = str(Path(__file__).resolve().parents[2] / 'SWOS_Roster_Research')
    if folder not in sys.path:
        sys.path.insert(0, folder)
    from bookmark_discovery import archive_paths
    from efem_bookmark import read_archive
    out = []
    for path in archive_paths(root):
        try:
            obj, _ = read_archive(path)
        except (OSError, ValueError, KeyError, TypeError, EOFError) as exc:
            try:
                raw = path.read_bytes()
                head = json.loads(gzip.decompress(raw) if raw[:2] == b'\x1f\x8b' else raw)
            except (OSError, ValueError, EOFError):
                continue
            if isinstance(head, dict) and head.get('country') == country:
                out.append((path.name, str(exc)[:120]))
    return out


def club_aliases(root, country):
    out = {}
    targets = root / 'docs/competition_research/ROSTER_RESEARCH_TARGETS.json'
    if targets.is_file():
        for row in json.loads(targets.read_text(encoding='utf-8-sig')).get('bookmarkAliases', []):
            if row.get('country') == country:
                out[str(row.get('sourceId'))] = row.get('targetName')
                for name in row.get('sourceNames', []):
                    out[name] = row.get('targetName')
    structure = adopt.structure_path(country, root)
    if structure.is_file():
        out.update(adopt._load(structure).get('clubAliases') or {})
    return out


def fill(team_players, extras, squad, taken_names):
    """Replace TEST entries in place with the best remaining real player. -> players placed"""
    placed = 0
    pool = list(squad)
    used_numbers = {p['shirt_number'] for p in team_players + extras if p['player_name'] != 'TEST'}

    def put(slot, player):
        nonlocal placed
        slot.update(player_name=player['name'], nationality=player['nationality'], position=player['position'])
        number = slot['shirt_number']
        if not number or number in used_numbers:
            number = next(n for n in range(1, 100) if n not in used_numbers)
        slot['shirt_number'] = number
        used_numbers.add(number)
        taken_names.add(player['name'])
        pool.remove(player)
        placed += 1

    for index, slot in enumerate(team_players):
        if slot['player_name'] != 'TEST' or not pool:
            continue
        want = native_clubs.SLOTS[index % len(native_clubs.SLOTS)]
        order = [want] + [c for c in native_clubs.PREFER[want] if c != want]
        pick = next((p for code in order for p in pool if p['position'] == code), None)
        if pick is None and want != 0:
            pick = next((p for p in pool if p['position'] != 0), None)
        if pick:
            put(slot, pick)
    for slot in extras:
        if slot['player_name'] == 'TEST' and pool:
            put(slot, pool[0])
    return placed


def publish(root, country, number, apply=False, files=None):
    """-> list of report lines. `number` is the logical country number of the game."""
    root = Path(root)
    world = root / 'data_json/worlds/2627'
    clubs = adopt.country_clubs(root, number)
    aliases = club_aliases(root, country)
    table = native_clubs.nationality_table()
    names = nation_names(Path(__file__).resolve().parents[2])
    squads, lines = {}, []
    files = list(files if files is not None else standard_files(root, country))
    def glued(obj):
        # an FM export whose names run into the nationality ("Luis MejiaPanama"): the names are not usable
        names = [p['name'] for c in obj['clubs'] for p in c.get('players') or [] if p.get('name')]
        bad = sum(1 for n in names if re.search(r'[a-z\u00e0-\u00ff][A-Z\u00c0-\u00dd][a-z\u00e0-\u00ff]{3,}$', n))
        return obj.get('provider') == 'FM' and names and bad / len(names) > 0.3
    wrong = [p.name for p, obj in files if glued(obj)]
    files = [(p, obj) for p, obj in files if not glued(obj)]
    lines += ['GIOCATORI %s: %s NON USATO: i nomi sono attaccati alla nazionalita, rifare l estrazione FM' % (country, n)
              for n in wrong]
    # names of the source that match no club of the game by the plain rules are paired by themselves, one to one,
    # with the clubs of the game that no other source name took (same rules as the other club names of the importer)
    unmatched = sorted({c['name'] for _, obj in files for c in obj['clubs']
                        if c.get('players') and not club_match(c, clubs, aliases)})
    slugs = {c['name']: slug_name(c) for _, obj in files for c in obj['clubs']}
    free, paired, not_found = set(), {}, []
    if unmatched:
        taken = {club_match(c, clubs, aliases) for _, obj in files for c in obj['clubs']
                 if c.get('players') and club_match(c, clubs, aliases)}
        free = {native for native, key in clubs.items() if key not in taken}
        paired = confident_pairs(unmatched, free, slugs)
        if paired:
            aliases = dict(aliases, **paired)
            lines.append('GIOCATORI %s: %d nomi di club abbinati da soli' % (country, len(paired)))
    for path, obj in files:
        for club in obj['clubs']:
            if not club.get('players'):
                continue
            key = club_match(club, clubs, aliases)
            if not key:
                not_found.append(club)
                continue
            rows = squads.setdefault(key, {})
            for p in club['players']:
                fields = p.get('fields', {})
                position = position_code(fields.get('position'))
                nationality = nationality_index(table, fields, names)
                name = native_clubs.ascii_upper(p['name'], 22)
                if position is None or nationality is None or not name:
                    lines.append('GIOCATORI %s: %s (%s) escluso: ruolo o nazionalita non riconosciuti'
                                 % (country, p['name'], club['name']))
                    continue
                ability = int(fields['ca']) if str(fields.get('ca', '')).isdigit() else 0
                rows[name] = {'name': name, 'nationality': nationality, 'position': position, 'order': ability}
    if not_found:
        # a source club with no club of the game is simply not in the game (e.g. amateur sides of a cup); only one that
        # shares a word with a game club still without a source is a possible alias and is named
        left = free - set(paired.values())
        left_words = {w for n in left for w in words(n) if w not in GENERIC and len(w) >= 4}
        doubts = [c for c in not_found if left_words & {w for w in words(c['name']) + words(slug_name(c)) if len(w) >= 4}]
        lines.append('GIOCATORI %s: %d club della fonte non sono nel gioco, nessun alias da cercare' % (
            country, len(not_found) - len(doubts)))
        for c in doubts:
            lines.append('GIOCATORI %s: club della fonte "%s" forse e un club del gioco: aggiungere clubAliases' % (country, c['name']))
    # third source, only for clubs that no favourite file filled: EA FC27 (names, position, nationality)
    ea = ea_clubs(root)
    if ea:
        names_ea = sorted(ea)
        known = {n: match_club(n, 'EA:' + n, clubs, aliases) for n in names_ea}
        loose = [n for n in names_ea if not known[n]]
        taken_keys = set(squads) | {k for k in known.values() if k}
        free_ea = {native for native, key in clubs.items() if key not in taken_keys}
        for n, native in confident_pairs(loose, free_ea).items():
            known[n] = clubs[native]
        from_ea = 0
        def domestic(players):
            # EA names a club but not its country: the same name exists in many countries (Juventus, Nacional, UD Las
            # Palmas). A club of this country has mostly players of this country; anything else is not taken.
            mine = sum(1 for p in players if nation_code(table, p.get('nationality'), names) == country)
            return mine >= 5 and mine * 5 >= len(players) * 2
        for n in names_ea:
            key = known[n]
            if not key or key in squads or not domestic(ea[n]):
                continue
            rows = {}
            for p in ea[n]:
                fields = {'position': p.get('position'), 'nationality': p.get('nationality'),
                          'ca': 0}
                position = position_code(fields['position'])
                nationality = nationality_index(table, fields, names)
                name = native_clubs.ascii_upper(p['name'], 22)
                if position is None or nationality is None or not name:
                    continue
                rows[name] = {'name': name, 'nationality': nationality, 'position': position,
                              'order': int(p.get('overall_rating') or 0) if str(p.get('overall_rating') or '').isdigit() else 0}
            if rows:
                squads[key] = rows
                from_ea += 1
        if from_ea:
            lines.append('GIOCATORI %s: %d club con rosa da EA FC27 (terza fonte: nome, ruolo, nazionalita; abilita 0)'
                         % (country, from_ea))
    if not squads:
        return lines
    manifest = adopt._load(world / 'competitions/team_files.json')
    segment = {e['number']: e['country'] for e in manifest.get('files', []) if 'country' in e}
    total, full = 0, set()
    for path in sorted((world / 'teams').glob('*.json')):
        doc = adopt._load(path)
        file_number = doc.get('country')
        if segment.get(file_number, file_number) != number:
            continue
        extra_path = world / 'squad_extras' / path.name
        extra_doc = adopt._load(extra_path) if extra_path.is_file() else {'teams': []}
        by_uuid = {t['uuid']: t for t in extra_doc.get('teams', [])}
        changed = 0
        for team in doc.get('teams', []):
            ordinal = team['team']['team_ordinal'] + (256 if file_number in segment else 0)
            key = '%d:%d' % (number, ordinal + 1)
            if key not in squads:
                continue
            extras = by_uuid.get(team['uuid'], {}).get('extra_players', [])
            taken = {p['player_name'] for p in team['players'] + extras if p['player_name'] != 'TEST'}
            squad = sorted((p for n, p in squads[key].items() if n not in taken), key=lambda p: -p['order'])
            placed = fill(team['players'], extras, squad, taken)
            if not placed:
                continue
            team['checksum'] = native_clubs.checksum(team['players'])
            if team['uuid'] in by_uuid:
                by_uuid[team['uuid']]['checksum'] = team['checksum']
            changed += placed
            if not any(p['player_name'] == 'TEST' for p in team['players'] + extras):
                full.add(key)
        total += changed
        if changed and apply:
            adopt._write(path, doc)
            if extra_path.is_file():
                adopt._write(extra_path, extra_doc)
    if apply and full:
        test_path = world / 'competitions/test_clubs.json'
        if test_path.is_file():
            doc = adopt._load(test_path)
            doc['real_clubs_with_test_players'] = [k for k in doc.get('real_clubs_with_test_players', []) if k not in full]
            adopt._write(test_path, doc)
    lines.append('GIOCATORI %s: %d giocatori reali %s in %d club (%d senza piu TEST)'
                 % (country, total, 'inseriti' if apply else 'da inserire', len(squads), len(full)))
    return lines


def selftest():
    squad = [{'name': 'GOAL', 'nationality': 1, 'position': 0, 'order': 1},
             {'name': 'STRIKER', 'nationality': 1, 'position': 7, 'order': 2}]
    slot = lambda n, name='TEST': {'player_name': name, 'shirt_number': n, 'nationality': 0, 'position': 0}
    team = [slot(1), slot(2, 'REAL ONE'), slot(3)]
    extras = [slot(17)]
    assert fill(team, extras, squad, set()) == 2
    assert team[0]['player_name'] == 'GOAL' and team[1]['player_name'] == 'REAL ONE'
    assert [p['player_name'] for p in team + extras].count('STRIKER') == 1
    assert match_club('Club Sportivo Ameliano', '1', {'AMELIANO': '64:1'}, {}) == '64:1'
    assert match_club('Sconosciuto', '1', {'AMELIANO': '64:1'}, {}) is None
    assert match_club('10 de Julio', '1', {'10 DE JULIO PH': '64:2'}, {}) == '64:2'
    assert match_club('General Caballero', '1', {'GENERAL CABAL CG': '64:3', 'GENERAL CABAL ZC': '64:4'}, {}) is None
    assert position_code('CB/LB') == 3 and position_code('??') is None
    print('PASS bookmark players: TEST places only, exact club match, positions')


if __name__ == '__main__':
    selftest()
