#!/usr/bin/env python3
"""Domain K of the inserter: new clubs into the native team file OF THEIR COUNTRY (one file per country, no guests):
data_json/worlds/<world>/teams/<COUNTRY NAME>.json, created when the country has none.

Input: club packets (domain "club") whose fields name, identity, kit, coach and roster were CONFIRMED (state V) in
"Rivedi bozze"; tactics is taken as it is (the native convention 0 when no formation is known).
Output: one team record per club appended to the country file (created with the next free country number when the
country is new), in the exact native format (json indent 2, same fields), then the file's `count`.
REGISTRATION (capacity plan phases 2-3): a country or segment new to the game is registered in the world's manifest
data_json/worlds/<world>/competitions/team_files.json (number, name, file, club count, logical country, aliases), read by
the game's loader right after the world is installed; no engine code is edited. A country over 256 clubs is ONE logical
country: further files (segments, "<NAME>_2.json", ...) take the next free file numbers and name their country in the
manifest. A club that exists only in a baked guest file (GUESTS_*) and belongs to a real country is MIGRATED: a record with
the same uuid, players, kits, coach and tactics in the country file, and a manifest alias guest key -> real key (one club,
one roster, one sporting state); the guest record is left in place.

Rules (user, 02/12/2026 and the native files themselves):
  * clubs already native are never duplicated; only explicitly bound V metadata can be completed in a staged K plan;
  * kit: shirt type 0..3 and colours 0..10 from the packet; shorts/socks = main colour of the shirt;
  * coach: the NAME of the coach record of the coaches database (the club packet refers to it by id);
  * players: the 16 slots of the native lineup template (GK, RB, LB, D, D, RW, LW, M, M, A, A | GK, D, M, A, LW),
    filled with the squad of the club page; names, numbers and positions come from the source, skills are 0, price 0,
    face 0 (as every guest club), nationality = the native index of the player's country; a slot filled by another
    position than the listed one is marked in the report (derived by game convention);
  * team uuid: uuid5 of a fixed namespace + world/country/ordinal; player uuid from the team uuid + slot; checksum = the
    native formula (first 16 hex of SHA-1 over position, 7 skills, price of the 16 players);
  * atomic write with backup, idempotent (the second run finds the club native and does nothing).
Not touched: the engine, UI, CE, CAR, the club's league (a guest club has league 0).
"""
import hashlib
import json
import os
import re
import shutil
import sys
import time
import unicodedata
import uuid
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(ROOT / 'tools/competition_research'))

SLOTS = (0, 1, 2, 3, 3, 4, 5, 6, 6, 7, 7, 0, 3, 6, 7, 5)          # position of each of the 16 lineup slots (native guests)
PREFER = {0: (0,), 1: (1, 3, 2), 2: (2, 3, 1), 3: (3, 1, 2), 4: (4, 6, 5, 7), 5: (5, 6, 4, 7), 6: (6, 4, 5, 7), 7: (7, 6, 4, 5)}
POS = {'GK': 0, 'RB': 1, 'LB': 2, 'CB': 3, 'DF': 3, 'D': 3, 'WB': 3, 'SW': 3, 'RW': 4, 'LW': 5, 'DM': 6, 'CM': 6, 'AM': 6,
       'MF': 6, 'M': 6, 'RM': 4, 'LM': 5, 'FW': 7, 'CF': 7, 'ST': 7, 'SS': 7, 'F': 7, 'WG': 4}
NS = uuid.uuid5(uuid.NAMESPACE_URL, 'https://us.swos.eu/team-data')
PLAYER_NUMBERS = [0, 1, 3, 4, 2, 5, 7, 8, 6, 9, 10, 11, 12, 13, 14, 15]   # identical in every native guest team


def ascii_upper(s, n):
    s = unicodedata.normalize('NFKD', s or '').encode('ascii', 'ignore').decode().upper()
    s = re.sub(r"[^A-Z0-9 .'-]", '', s)
    return re.sub(r'\s+', ' ', s).strip()[:n].strip()


def squad_players(text, wps):
    """First-team squad of a club page: [{'no','pos','nat','name'}] from the Football squad templates (first block)."""
    block = re.split(r'\{\{\s*(?:Football squad end|fs end)', text, maxsplit=1, flags=re.I)[0] if re.search(
        r'\{\{\s*(?:Football squad end|fs end)', text, re.I) else text
    out = []
    for m in re.finditer(r'\{\{\s*(?:Football squad2? player|fs2? player|fs player)\b', block, re.I):
        p = wps.template_params(block, m.start())
        name = re.sub(r"\[\[(?:[^\]|]*\|)?([^\]]+)\]\]", r'\1', p.get('name') or '').strip()
        name = re.sub(r"<[^>]+>|\{\{[^}]*\}\}|'''?", '', name).strip()
        pos = (p.get('pos') or '').strip().upper()
        if name and pos:
            no = re.sub(r'\D', '', p.get('no') or '')
            out.append({'no': int(no) if no else None, 'pos': pos, 'nat': (p.get('nat') or p.get('country') or '').strip().upper()[:3],
                        'name': name})
    return out


def assign_slots(players):
    """16 lineup slots from the squad. Returns (slots[{player, position, derived}] | None, why)."""
    pool = [dict(p, code=POS.get(p['pos'])) for p in players if POS.get(p['pos']) is not None]
    if len(pool) < 16:
        return None, 'squad has %d players with a known position, 16 needed' % len(pool)
    used = set()
    out = []
    for si, want in enumerate(SLOTS):
        pick = None
        for pref in PREFER[want]:
            pick = next((i for i, p in enumerate(pool) if i not in used and p['code'] == pref), None)
            if pick is not None:
                break
        if pick is None and want != 0:      # any remaining outfield player rather than leaving the slot empty
            pick = next((i for i, p in enumerate(pool) if i not in used and p['code'] != 0), None)
        if pick is None:
            return None, 'no player available for slot %d (position %d)' % (si, want)
        used.add(pick)
        out.append({'player': pool[pick], 'position': want, 'derived': pool[pick]['code'] != want})
    return out, None


NAT_ALIASES = {'SER': 'SRB', 'SCG': 'SRB', 'ZAI': 'COD', 'IRI': 'IRN', 'HOL': 'NED', 'DEU': 'GER', 'KVX': 'KOS',   # other
               'LAT': 'LVA', 'SIN': 'SGP', 'INA': 'IDN', 'GBS': 'GNB', 'CRI': 'CRC', 'PHL': 'PHI', 'LIB': 'LBN'}   # codes of the same nations
_NAT = {}


def nationality_table():
    """FIFA code -> the game's nationality index for ALL 211 national teams, read from the engine's own table
    (sorgenti/include/expanded_national_2627.h: file, ordinal, nationalityCode, ... "FIFA", name). Nothing is learned
    or guessed: a code that is not there has NO native representation (every index 0..223 is a real nation)."""
    if not _NAT:
        txt = (Path(__file__).resolve().parents[2] / 'sorgenti/include/expanded_national_2627.h').read_text(encoding='utf-8')
        for m in re.finditer(r'\{\{(\d+),(\d+),(\d+),(\d+),(\d+)\},(\d+),"([A-Z]{3})"', txt):
            _NAT[m.group(7)] = int(m.group(3))
        assert len(_NAT) == 211 and len(set(_NAT.values())) == 211, 'national table not read'
    return dict(_NAT)


def nat_index(table, code):
    code = (code or '').upper()
    return table.get(code, table.get(NAT_ALIASES.get(code, ''), None))


def unknown_nationalities(players, table):
    """Names of the players whose nationality has no native representation (reported, never replaced)."""
    return [p['name'] + ' (%s)' % (p.get('nat') or '?') for p in players if nat_index(table, p.get('nat')) is None]


def checksum(players):
    b = bytearray()
    for p in players:
        b += bytes([p['position'], p['passing'], p['velocity'], p['heading'], p['tackling'], p['control'], p['speed'],
                    p['finishing'], p['price']])
    return hashlib.sha1(b).hexdigest()[:16]


def build_team(world, country_number, ordinal, name, coach_name, tactics, kit1, kit2, slots, nat_table, club_nat):
    """-> (team record, notes). `club_nat` = the native nationality index of the club's own country."""
    tid = uuid.uuid5(NS, '%s/team/%d/%d' % ('26-27' if world == '2627' else '96-97', country_number, ordinal))
    used_nums, players, notes = set(), [], []
    for si, s in enumerate(slots):
        pl = s['player']
        num = pl['no'] if pl['no'] and 1 <= pl['no'] <= 99 and pl['no'] not in used_nums else None
        if num is None:
            num = next(n for n in range(1, 100) if n not in used_nums)
        used_nums.add(num)
        nat = nat_index(nat_table, pl['nat'])
        if nat is None:
            raise ValueError('%s: nationality %s has no native representation' % (pl['name'], pl['nat'] or '?'))
        if s['derived']:
            notes.append('%s listed %s plays slot %d as position %d (game convention)' % (pl['name'], pl['pos'], si, s['position']))
        players.append({'uuid': str(uuid.uuid5(tid, 'player/%d' % si)), 'nationality': nat, 'cached_match_value': 0,
                        'shirt_number': num, 'player_name': ascii_upper(pl['name'], 22), 'position': s['position'], 'face': 0,
                        'flags': 0, 'cards': 0, 'injury': 0, 'status_bucket': 0, 'passing': 0, 'velocity': 0, 'heading': 0,
                        'tackling': 0, 'control': 0, 'speed': 0, 'finishing': 0, 'price': 0, 'goal_stats': [0, 0, 0, 0],
                        'form': 0})
    team = {'country_number': country_number, 'team_ordinal': ordinal, 'global_team_number': 0, 'team_controls': 0,
            'team_name': ascii_upper(name, 16), 'writes_zero_here': 0, 'and_with_0xfe': 0, 'tactics': tactics, 'league': 0,
            'primary_shirt_type': kit1['shirt_type'], 'primary_stripes_color': kit1['stripes'],
            'primary_basic_color': kit1['basic'], 'primary_shorts_color': kit1['shorts'], 'primary_socks_color': kit1['socks'],
            'secondary_shirt_type': kit2['shirt_type'], 'secondary_stripes_color': kit2['stripes'],
            'secondary_basic_color': kit2['basic'], 'secondary_shorts_color': kit2['shorts'],
            'secondary_socks_color': kit2['socks'], 'coach_name': ascii_upper(coach_name, 22), 'player_values_dirty': 0,
            'player_numbers': list(PLAYER_NUMBERS)}
    return {'uuid': str(tid), 'checksum': checksum(players), 'team': team, 'players': players}, notes


SQX_MAX = 14                    # extras a club: 16 + 14 = the game's squad of 30 (squad_extras.h)


def build_extras(tid, rest, taken, nat_table, limit=SQX_MAX):
    """The club's extra players (places 17..30): the squad's remaining players with a known position AND a native
    nationality, in squad order, at most `limit`. Shirt numbers: the source's when free, else the first free one.
    Skills and price 0 like the base players; returns (players, notes)."""
    out, notes, taken = [], [], set(taken)
    for p in rest:
        if len(out) >= limit:
            notes.append('EXTRA beyond %d kept in research only: %s' % (limit, p['name']))
            continue
        code = POS.get(p['pos'])
        nat = nat_index(nat_table, p['nat'])
        if code is None or nat is None:
            notes.append('EXTRA omitted (%s): %s' % ('no native nationality for %s' % (p['nat'] or '?') if nat is None else 'position %s unknown' % p['pos'], p['name']))
            continue
        num = p['no'] if p['no'] and 1 <= p['no'] <= 99 and p['no'] not in taken else next(n for n in range(1, 100) if n not in taken)
        taken.add(num)
        out.append({'uuid': str(uuid.uuid5(tid, 'extra/%d' % len(out))), 'nationality': nat, 'cached_match_value': 0,
                    'shirt_number': num, 'player_name': ascii_upper(p['name'], 22), 'position': code, 'face': 0, 'flags': 0,
                    'cards': 0, 'injury': 0, 'status_bucket': 0, 'passing': 0, 'velocity': 0, 'heading': 0, 'tackling': 0,
                    'control': 0, 'speed': 0, 'finishing': 0, 'price': 0, 'goal_stats': [0, 0, 0, 0], 'form': 0})
    return out, notes


def extras_dir(world):
    return ROOT / 'data_json/worlds' / world / 'squad_extras'


def upsert_extras(world, path, team_doc, entries, edir=None):
    """The squad_extras document of a team file (same leaf name): entries upserted by club uuid, the rest kept."""
    p = (Path(edir) if edir else extras_dir(world)) / path.name
    d = json.loads(p.read_text(encoding='utf-8')) if p.exists() else {
        'type': 'squad_extras', 'world': world, 'country': team_doc['country'], 'source_fingerprint': 'data-compiler', 'teams': []}
    by = {t['uuid']: i for i, t in enumerate(d['teams'])}
    for e in entries:
        if e['uuid'] in by:
            d['teams'][by[e['uuid']]] = e
        else:
            by[e['uuid']] = len(d['teams'])
            d['teams'].append(e)
    return p, d


def encode(d):
    return (json.dumps(d, ensure_ascii=False, indent=2) + '\n').encode('utf-8')


TEAM_FILE_MAX_TEAMS = 256       # game_types.h; teamOrdinal is uint8_t (re-read from the engine by engine_limits())


def engine_limits():
    """The capacity the ENGINE declares, read from its own headers every run (never a copy of the numbers here):
    clubs per team file, the first global number of the extension region, the ceiling of TeamFile.globalTeamNumber."""
    eng = Path(__file__).resolve().parents[2] / 'sorgenti/include'
    def num(file, pat, default):
        try:
            m = re.search(pat, (eng / file).read_text(encoding='utf-8'))
            return int(m.group(1)) if m else default
        except OSError:
            return default
    return {'file_max': num('game_types.h', r'#define\s+TEAM_FILE_MAX_TEAMS\s+(\d+)', 256),
            'ext_start': num('swos_types.h', r'#if SWOS_WORLDS\s*#define\s+GLOBAL_TEAM_NUMBERS\s+(\d+)', 2629),
            'ceiling': num('world.h', r'#define\s+WORLD_GLOBAL_CEILING\s+(\d+)u?', 32768), 'segments': 255}


GUEST_FILES = (186, 187, 188, 189)       # the baked guest files (world_data.c): confederation pools, never a real country
COUNTRY_ALIASES = {'USA': 'UNITEDSTATES', 'UAE': 'UNITEDARABEMIRATES', 'NMACEDONIA': 'NORTHMACEDONIA',
                   'CZECHREPUBLIC': 'CZECHIA', 'FAROEISLANDS': 'FAROEISLES'}


def file_stem(name):
    s = re.sub(r"[.']", '', (name or '').upper())
    return re.sub(r'[^A-Z0-9]+', '_', s).strip('_')


def norm_country(name):
    k = re.sub(r'[^A-Z0-9]', '', (name or '').upper())
    return COUNTRY_ALIASES.get(k, k)


def teams_dir(world):
    return ROOT / 'data_json/worlds' / world / 'teams'


def manifest_path(world):
    return ROOT / 'data_json/worlds' / world / 'competitions/team_files.json'


def read_manifest(world, path=None):
    p = Path(path) if path else manifest_path(world)
    if p.exists():
        return json.loads(p.read_text(encoding='utf-8'))
    return {'files': [], 'aliases': []}


def register_orphan_segments(world, apply=True):
    """A segment file "<NAME>_2.json" that is on disk but not in the manifest (the manifest was put back to an older
    state while the file stayed) is registered again, with the logical country of the base file of the same name.
    The game reads clubs only through the manifest, so such clubs would exist and not be found. -> list of lines"""
    manifest = read_manifest(world)
    known = {e['number'] for e in manifest.get('files', [])}
    docs = {}
    for f in sorted(teams_dir(world).glob('*.json')):
        try:
            docs[f.name] = json.loads(f.read_text(encoding='utf-8'))
        except (OSError, ValueError):
            continue
    lines = []
    for name, d in docs.items():
        if not re.search(r'_\d+\.json$', name) or d.get('country') in known or not isinstance(d.get('country'), int):
            continue
        base = docs.get(re.sub(r'_\d+\.json$', '.json', name))
        if not base or base.get('country') == d['country'] or d.get('country_name') != base.get('country_name'):
            continue
        entry = {'number': d['country'], 'name': d['country_name'], 'file': 'teams/' + name,
                 'teams': len(d.get('teams', [])), 'country': base['country']}
        manifest.setdefault('files', []).append(entry)
        known.add(d['country'])
        lines.append('MANIFEST: %s registrato di nuovo (numero %d, Stato %d, %d club)' % (name, entry['number'], entry['country'], entry['teams']))
    if lines and apply:
        path = manifest_path(world)
        text = json.dumps(manifest, ensure_ascii=False, indent=2) + '\n'
        tmp = path.with_name(path.name + '.swos_tmp')
        tmp.write_text(text, encoding='utf-8')
        os.replace(tmp, path)
    return lines


def used_file_numbers(world, manifest=None):
    """Every team-file number in use: the files on disk, the baked guest files and the manifest's."""
    used = set(GUEST_FILES)
    for f in teams_dir(world).glob('*.json'):
        try:
            c = json.loads(f.read_text(encoding='utf-8')).get('country')
        except (OSError, ValueError):
            continue
        if isinstance(c, int):
            used.add(c)
    for e in (manifest or read_manifest(world)).get('files', []):
        used.add(e['number'])
    return used


def find_country_docs(world, cname, files=None, cc=None):
    """The documents of a country's team files, in segment order: [(path, doc)]. A country is ONE logical country in
    the data: its own file first, then its manifest segments (same country name)."""
    want = norm_country(cname)
    if files and cc in files:
        p = Path(files[cc])
        return [(p, json.loads(p.read_text(encoding='utf-8')))] if p.exists() else []
    docs = []
    for f in sorted(teams_dir(world).glob('*.json')):
        try:
            d = json.loads(f.read_text(encoding='utf-8'))
        except (OSError, ValueError):
            continue
        if d.get('country') in GUEST_FILES or not d.get('country_name'):
            continue
        if norm_country(d['country_name']) == want:
            docs.append((f, d))
    return docs


def native_index(world, files=None, *, all_matches=False):
    """normalized club name -> (file path, document, team record) of every native club (guests included)."""
    idx, docs = {}, []
    paths = sorted(set(teams_dir(world).glob('*.json')) | {Path(v) for v in (files or {}).values() if Path(v).exists()})
    for f in paths:
        try:
            docs.append((f, json.loads(f.read_text(encoding='utf-8'))))
        except (OSError, ValueError):
            continue
    docs.sort(key=lambda fd: fd[1].get('country') in GUEST_FILES)      # real countries first: a migrated club is found there
    for f, d in docs:
        for t in d.get('teams', []):
            k = re.sub(r'[^a-z0-9]+', '', (t['team'].get('team_name') or '').lower())
            if all_matches:
                idx.setdefault(k, []).append((f,d,t))
            else:
                idx.setdefault(k, (f,d,t))
    return idx


def native_name_set(world):
    return set(native_index(world))


class Country:
    """One logical country being written: its documents (files of at most 256 clubs), new files created on demand."""

    def __init__(self, world, cc, cname, files=None, manifest=None, used=None):
        self.world, self.cc, self.cname, self.manifest, self.files = world, cc, cname, manifest, files
        self.used = used            # the file numbers taken, SHARED by every country of one run (no number handed out twice)
        man = {e['number'] for e in (manifest or {}).get('files', [])}
        docs = find_country_docs(world, cname, files, cc)
        # a baked country file (on disk, not in the manifest) is FULL for good: its clubs' global numbers are fixed by
        # the baked table (resize_country), so a new club of that country goes to a segment of its own, never past its end
        docs.sort(key=lambda pd: pd[1]['country'] in man)
        self.docs = [[p, d, False] for p, d in docs]
        self.baked = {id(d) for _, d in docs if d['country'] not in man}

    def slot(self):
        """The document entry with room for one more club; a new file (country or segment) when all are full."""
        for e in self.docs:
            if len(e[1]['teams']) < TEAM_FILE_MAX_TEAMS and (id(e[1]) not in self.baked):
                return e
        if self.used is None:
            self.used = used_file_numbers(self.world, self.manifest)
        n = next((i for i in range(99, 256) if i not in self.used), None)
        if n is None:
            raise ValueError('no free native team file number')
        self.used.add(n)
        stem = file_stem(self.cname) + ('' if not self.docs else '_%d' % (len(self.docs) + 1))
        over = (self.files or {}).get(self.cc)
        base = Path(over).with_name(stem + '.json') if over else teams_dir(self.world) / (stem + '.json')
        e = [base, {'type': 'team', 'country': n, 'country_name': self.cname.upper(), 'count': 0, 'teams': []}, True]
        self.docs.append(e)
        return e


def source_display_name(name):
    """Preserve the documented locality in the 16-byte OG name."""
    packed=ascii_upper(name,16)
    match=re.fullmatch(r'(.+?)\s*\(([^()]+)\)',name.strip())
    if not match or len(ascii_upper(name,200))<=16:
        return packed
    words=ascii_upper(match[2],200).split()
    if not words:
        return packed
    suffix=''.join(w[0] for w in words) if len(words)>1 else words[0][:5]
    suffix=suffix[:5]
    return ascii_upper(match[1],16-len(suffix)-1)+' '+suffix


def source_name_conflict(name, display, cname, all_native, pool_rows, local_numbers):
    """Only same-association or unresolved guest/pool hits are duplicates."""
    labels={file_stem(ascii_upper(name,200)),file_stem(display),file_stem(name)}
    for rows in all_native.values():
        for _,d,t in rows:
            if file_stem(t['team']['team_name']) not in labels:
                continue
            country=d.get('country')
            if (country in GUEST_FILES or country in local_numbers or
                    not d.get('country_name') or norm_country(d['country_name'])==norm_country(cname)):
                return True
    for row in pool_rows:
        if file_stem(row.get('name')) in labels and (
                row.get('country') in local_numbers or not isinstance(row.get('country'),int)):
            return True
    return False


def filter_ambiguous_operations(by_cc):
    """Reject every colliding planned native club, before allocating any slots.
    The existing native name/guest binding checks remain in the caller.
    Distinct approved homonyms in different associations are not merged.
    """
    claims, blocked, operations = {}, set(), {}
    for cc, items in by_cc.items():
        for i, item in enumerate(items):
            token = (cc, i)
            operations[token] = item
            if item[0] == 'MIGRATE':
                _, _, (_, doc, row), _ = item
                label = row['team']['team_name']
                keys = [('uuid', row['uuid']), ('raw', doc['country'], row['team']['team_ordinal'])]
            else:
                label = source_display_name(item[1]) if item[0]=='ADD_SOURCE' else ascii_upper(item[1],16)
                keys = [('packet', item[2]['identity']['key'])]
                if item[0]=='ADD_SOURCE':
                    keys.extend(('provider',provider,str(value['id'])) for provider,value in
                                item[2].get('researchEvidence',{}).items())
            packed = re.sub(r'[^A-Z0-9]+', '', label.upper())
            if not packed:
                blocked.add(token)
            else:
                keys.append(('packed', cc, packed))
            for key in keys:
                claims.setdefault(key, set()).add(token)
    for owners in claims.values():
        if len(owners) > 1:
            blocked.update(owners)
    filtered = {cc: [item for i, item in enumerate(items) if (cc, i) not in blocked]
                for cc, items in by_cc.items()}
    messages = ['BLOCKED %s (%s): ambiguous planned native club identity/name; review all colliding packets' %
                (operations[token][1], token[0]) for token in sorted(blocked)]
    return {cc: items for cc, items in filtered.items() if items}, messages


def catalogue_defaults(packet, nat_table):
    """Only the in-memory, scoped 1:1 source match can use approved defaults.
    Do not promote observed metadata or claim sporting membership.
    """
    import verified_inputs
    from evidence_publish import PROVISIONAL_KIT
    ident, fields = packet['identity'], packet['fields']
    name,cc=ident['name'],ident['country']
    ev=packet.get('researchEvidence')
    witness=packet.get('catalogueMembershipEvidence')
    if (packet.get('world')!='2627' or packet.get('season')!='2026-27'
            or not verified_inputs.valid_v(fields.get('name',{}))
            or fields['name']['value']!=name
            or fields.get('identity',{}).get('value')!={'country':cc,'name':name}
            or not isinstance(ev,dict) or not (ev or witness) or not ascii_upper(name,16)
            or nat_index(nat_table,cc) is None):
        raise ValueError('catalogue source identity unresolved')
    if not all(provider in ('EFEM','FM') and isinstance(row,dict)
            and isinstance(row.get('id'),str) and row['id'].isdigit()
            and isinstance(row.get('url'),str) and row['url'].startswith('https://')
            for provider,row in ev.items()):
        raise ValueError('catalogue provider identity unresolved')
    if witness:
        import country_operational
        country_operational.validate_membership_witness(witness,cc,name)
    kit={side:dict(v,shorts=v['basic'],socks=v['basic'])
         for side,v in zip(('primary','secondary'),PROVISIONAL_KIT)}
    pos=('GK','RB','LB','CB','RW','LW','CM','FW')
    slots=[{'player':{'name':'TEST','nat':cc,'no':i+1,'pos':pos[role]},
            'position':role,'derived':False} for i,role in enumerate(SLOTS)]
    return kit,slots


def catalogue_binding_path(root,key,country):
    digest=hashlib.sha256(key.encode('utf-8')).hexdigest()[:20]
    return root/'docs/competition_research/packets/2627/clubs'/('catalogue_'+country+'_'+digest+'.json')


def catalogue_binding(packet,rec,kit,raw):
    """Build the exact native binding in memory for the existing matrix writer."""
    from copy import deepcopy
    ident=deepcopy(packet['identity'])
    refs=deepcopy(packet['fields']['name']['sources'])
    refs.append({'ref':'15/12/2026 user-approved real club catalogue registration'})
    p={'schema':'swos-packet-1','domain':'club','world':'2627','season':'2026-27',
       'identity':ident,'fields':{'name':deepcopy(packet['fields']['name']),
       'identity':{'state':'V','value':{'stableClub':raw,'uuid':rec['uuid'],'country':ident['country']},'sources':refs}},
       'provisionalKit':deepcopy(kit),
       'catalogueSourceIds':{k:v['id'] for k,v in packet['researchEvidence'].items()},
       'researchTargetRefs':deepcopy(packet.get('researchTargetRefs',[])),
       'provenance':{'producer':'native_clubs:catalogue_registration'}}
    if packet.get('catalogueMembershipEvidence'):
        p['catalogueMembershipEvidence']=deepcopy(packet['catalogueMembershipEvidence'])
    return p


def plan_and_apply(world, packets_list, coaches_db, apply, now=None, files=None, manifest_file=None, extras_path=None, planned=None, approved_placeholder_keys=(), new_only_keys=(), source_catalogue_keys=()):
    """packets_list: [(path, packet)] of domain club. Returns (report lines, written file count). `files` = override
    {cc: path} and `manifest_file` = override manifest path (tests). Staged K may complete explicitly bound metadata.
    A club that exists only in a baked guest file and belongs to a real country gets a record in that country (same
    identity, players, kits, coach, tactics) and a manifest ALIAS from its guest key: one club, one roster."""
    if planned is not None and apply:
        raise ValueError('planned and apply are mutually exclusive')
    import club_drafts
    import coaches as coaches_mod
    import packets as pk
    import wikipedia_seasons as wps
    import native_updates
    # Only the existing approval builder may pass explicit provisional keys.
    # An external native packet cannot authorize a placeholder by itself.
    approved_placeholder_keys = frozenset(approved_placeholder_keys)
    new_only_keys = frozenset(new_only_keys)
    source_catalogue_keys=frozenset(source_catalogue_keys)
    if source_catalogue_keys and (planned is None or apply or world!='2627'):
        raise ValueError('source catalogue requires staged modern K transaction')
    source_test_keys=set()
    source_bindings={}
    comp=ROOT/'data_json/worlds/2627/competitions'
    active_leagues=json.loads((comp/'leagues.json').read_bytes())['leagues'] if source_catalogue_keys else []
    pool=comp/'bottom_pools.json'
    pool_rows=json.loads(pool.read_bytes()).get('clubs',[]) if source_catalogue_keys and pool.is_file() else []
    all_native=native_index(world,files,all_matches=True) if source_catalogue_keys else {}
    coach_claims = native_updates.coach_claim_counts(packets_list)
    bound = [(path, p) for path, p in packets_list if native_updates.bound(p)]
    packets_list = [(path, p) for path, p in packets_list if not native_updates.bound(p)]
    idx = native_index(world, files)
    natives = set(idx)
    nat_table = nationality_table()
    manifest = read_manifest(world, manifest_file)
    lim = engine_limits()
    global TEAM_FILE_MAX_TEAMS
    TEAM_FILE_MAX_TEAMS = lim['file_max']
    ext_used = lim['ext_start'] + sum(e['teams'] for e in manifest.get('files', []))
    by_cc, lines = {}, []
    for path, p in packets_list:
        f = p['fields']
        name = (f.get('name') or {}).get('value') or p['identity']['name']
        cc = p['identity']['country']
        cname = wps.country_name(cc)
        if p.get('provenance',{}).get('producer') == 'club_catalogue:scoped_source_association':
            if p['identity']['key'] not in source_catalogue_keys:
                lines.append('BLOCKED %s: source draft requires exact reviewed native binding or authorized catalogue registration' % name)
                continue
            try:
                kit,slots=catalogue_defaults(p,nat_table)
                packed=source_display_name(name)
                local_numbers={d['country'] for _,d in find_country_docs(world,cname,files,cc)} if cname else set()
                if not cname or source_name_conflict(name,packed,cname,all_native,pool_rows,local_numbers):
                    raise ValueError('same-country native/pool or unresolved guest identity; reconcile')
                by_cc.setdefault(cc,[]).append(('ADD_SOURCE',name,p,kit,f,slots,None,cname))
            except (ValueError,TypeError,KeyError) as exc:
                lines.append('BLOCKED %s: %s'%(name,exc))
            continue
        hit = idx.get(re.sub(r'[^a-z0-9]+', '', name.lower()))
        if hit and p.get('homonym') and cname and norm_country(hit[1].get('country_name')) != norm_country(cname)                 and hit[1].get('country') not in GUEST_FILES:
            hit = None                      # a declared homonym of another country is not this club
        pool = bool(hit and p.get('declaredNative') and Path(hit[0]).stem.endswith('_POOL'))   # a reserve-pool club
        if hit and (hit[1].get('country') in GUEST_FILES or pool) and cname:       # declared by the approval file
            if p['identity']['key'] in new_only_keys:
                lines.append('BLOCKED %s: existing guest/pool identity; use approved C migration route' % name)
                continue
            # homonym guard: the guest club's own players must include the country's nationality (a club of another
            # country with the same name is never migrated)
            want = nat_index(nat_table, cc)
            mine = sum(1 for pl in hit[2]['players'] if pl['nationality'] == want)
            if not p.get('declaredNative') and (want is None or mine * 4 < len(hit[2]['players'])):   # declared by the user's approval file
                lines.append('SKIP %s: a guest club of that name exists but only %d of its %d players carry the nationality of %s (homonym? review)' % (
                    name, mine, len(hit[2]['players']), cc))
                continue
            by_cc.setdefault(cc, []).append(('MIGRATE', name, hit, cname))    # a guest club of a real country
            continue
        if (hit if p.get('distinctName') else club_drafts.is_native(name, natives)):      # same test as the drafts: exact or contained (sponsor prefixes)
            lines.append('SKIP %s: already native' % name)
            continue
        st = pk.field_status(p)
        need = [n for n in ('name', 'identity', 'kit', 'coach', 'roster') if st.get(n) != 'PUBLISHABLE']
        if need:
            lines.append('BLOCKED %s: not confirmed (V) or missing: %s' % (name, ', '.join('%s=%s' % (n, st.get(n)) for n in need)))
            continue
        if not cname:
            lines.append('BLOCKED %s: unknown country %s' % (name, cc))
            continue
        kit = f['kit']['value']
        if not (kit.get('primary') and kit.get('secondary')):
            lines.append('BLOCKED %s: both kits (home, away) are needed' % name)
            continue
        slots, why = assign_slots(f['roster']['value']['players'])
        if not slots:
            lines.append('BLOCKED %s: %s' % (name, why))
            continue
        missing = unknown_nationalities([sl['player'] for sl in slots], nat_table)
        if missing:      # no native representation of an unknown nationality exists: the club waits, the players are named
            lines.append('BLOCKED %s: nationality without a native index for %s' % (name, ', '.join(missing)))
            continue
        cid = f['coach']['value'].get('coachId')
        coach = next((c for c in coaches_db['coaches'] if c['id'] == cid), None)
        if not coach:
            lines.append('BLOCKED %s: coach id %s not in the coaches database' % (name, cid))
            continue
        by_cc.setdefault(cc, []).append(('ADD', name, p, kit, f, slots, coach, cname))
    by_cc, conflicts = filter_ambiguous_operations(by_cc)
    lines.extend(conflicts)
    for cc, items in by_cc.items():
        accepted = []
        for item in items:
            if item[0] == 'ADD':
                _, name, p, _, fields, _, coach, _ = item
                draft = p['identity']['key']
                expected = fields['coach']['value'].get('name')
                if (coach_claims[coach['id']] != 1
                        or expected != coach['name']['full']
                        or (native_updates.missing_coach(expected) and not
                            (draft in approved_placeholder_keys and isinstance(expected, str)
                             and expected.startswith('COACH TBD ')))
                        or coach['current'].get('club') not in (None, draft)
                        or any(c is not coach and c['current'].get('club') == draft
                               for c in coaches_db['coaches'])):
                    lines.append('BLOCKED %s: ambiguous coach identity or current club; review' % name)
                    continue
            accepted.append(item)
        by_cc[cc] = accepted
    by_cc = {cc: items for cc, items in by_cc.items() if items}
    written, touched, new_paths, aliases, extras = 0, {}, set(), [], {}
    used = used_file_numbers(world, manifest)
    for cc, items in by_cc.items():
        cn = Country(world, cc, items[0][-1], files, manifest, used)
        clubnat = nat_table.get(cc, 0)
        for it in items:
            if ext_used + 1 > lim['ceiling']:      # the engine's own ceiling of global numbers: never written past it
                lines.append('BLOCKED %s: engine capacity (global numbers %d of %d)' % (it[1], ext_used, lim['ceiling']))
                continue
            if len(cn.docs) > lim['segments']:
                lines.append('BLOCKED %s: engine capacity (a country takes at most %d segments)' % (it[1], lim['segments']))
                continue
            e = cn.slot()
            ext_used += 1
            path_, d, is_new = e
            if is_new and path_ not in new_paths:
                new_paths.add(path_)
                lines.append('NEW TEAM FILE %s: file number %d for %s%s' % (
                    path_.name, d['country'], cn.cname, ' (segment %d)' % len(cn.docs) if len(cn.docs) > 1 else ''))
            ordinal = max([t['team']['team_ordinal'] for t in d['teams']] + [-1]) + 1
            if it[0] == 'MIGRATE':
                _, name, (gf, gd, grec), _cn = it
                rec = json.loads(json.dumps(grec))          # same uuid, players, kits, coach, tactics: nothing re-derived
                rec['team']['country_number'], rec['team']['team_ordinal'] = d['country'], ordinal
                rec['team']['global_team_number'] = 0
                d['teams'].append(rec)
                gx = (Path(extras_path) if extras_path else extras_dir(world)) / gf.name     # the guest's EXTRAS travel with him
                if gx.exists():
                    for ge in json.loads(gx.read_text(encoding='utf-8')).get('teams', []):
                        if ge['uuid'] == grec['uuid'] and ge.get('checksum') == grec.get('checksum'):
                            ne = json.loads(json.dumps(ge))
                            ne['team'] = dict(ne['team'], country_number=d['country'], team_ordinal=ordinal)
                            extras.setdefault(str(path_), []).append(ne)
                aliases.append(('%d:%d' % (gd['country'], grec['team']['team_ordinal'] + 1), '%d:%d' % (d['country'], ordinal + 1)))
                lines.append('%s %s: guest %d:%d -> %s ordinal %d (identity kept, the guest key becomes an alias)' % (
                    'MIGRATE' if apply else 'WOULD MIGRATE', name, gd['country'], grec['team']['team_ordinal'], path_.name, ordinal))
            else:
                _, name, p, kit, f, slots, coach, _cn = it
                source_add=it[0]=='ADD_SOURCE'
                if source_add:
                    from copy import deepcopy
                    suffix=hashlib.sha256(p['identity']['key'].encode('utf-8')).hexdigest()[:4].upper()
                    coach_name='COACH TBD '+file_stem(name).replace('_',' ')[:6]+' '+suffix
                    coach,_=coaches_mod.ensure(coaches_db,coach_name,None,club_key=p['identity']['key'])
                    f=deepcopy(f)
                    f['coach']={'state':'P','value':{'name':coach_name,'coachId':coach['id']},
                                'sources':[{'ref':'user-approved provisional coach 15/12/2026'}]}
                tactics = 0 if source_add else ((f.get('tactics') or {}).get('value') or {}).get('tactics', 0)
                display=source_display_name(name) if source_add else name
                rec, notes = build_team(world, d['country'], ordinal, display, coach['name']['full'], tactics, kit['primary'],
                                        kit['secondary'], slots, nat_table, None)
                if source_add:
                    import adopt
                    parent=cn.docs[0][1]['country']
                    rec['team']['league']=max([4]+[len(l['divisions']) for l in active_leagues
                        if l['comp']['team_number']==parent and l['comp']['type']==0])
                    rec['players']=[adopt._test_player(pl['uuid'],pl['shirt_number'],pl['position'])
                                    for pl in rec['players']]
                    rec['checksum']=checksum(rec['players'])
                    need=adopt.SQUAD_TARGET-len(rec['players'])
                    xp=[adopt._test_player(str(uuid.uuid5(uuid.UUID(rec['uuid']),'test30/%d'%j)),shirt,
                            adopt.EXTRA_ROLES[j%len(adopt.EXTRA_ROLES)])
                        for j,shirt in enumerate(adopt._free_shirts({pl['shirt_number'] for pl in rec['players']},need))]
                    if len(xp)!=need:raise ValueError('cannot allocate TEST reserves')
                    logical='%d:%d'%(parent,ordinal+1+(256 if parent!=d['country'] else 0))
                    raw='%d:%d'%(d['country'],ordinal+1)
                    if logical in source_test_keys:raise ValueError('duplicate logical catalogue slot')
                    source_test_keys.add(logical)
                    source_bindings.setdefault(cc,[]).append(catalogue_binding(p,rec,kit,raw))
                    xnotes=['provisional kits and coach; 26 TEST, source values retained; no sporting membership']
                else:
                    used_players = {sl['player']['name'] for sl in slots}
                    rest = [pl for pl in f['roster']['value']['players'] if pl['name'] not in used_players]
                    xp, xnotes = build_extras(uuid.UUID(rec['uuid']), rest, {p_['shirt_number'] for p_ in rec['players']}, nat_table)
                d['teams'].append(rec)
                lines += ['NOTE %s: %s' % (name, xn) for xn in xnotes]      # every omitted/overflowing extra, by name
                if xp:
                    extras.setdefault(str(path_), []).append({'uuid': rec['uuid'], 'checksum': rec['checksum'], 'team': {
                        'country_number': d['country'], 'team_ordinal': ordinal, 'team_name': rec['team']['team_name']},
                        'extra_players': xp})
                if apply or planned is not None:   # the coach is rebound in the staged registry too
                    raw = '%d:%d' % (d['country'], ordinal + 1)
                    coaches_mod.rebind_club(coaches_db, p['identity']['key'], raw)
                    placeholder = native_updates.missing_coach(coach['name']['full'])
                    state = 'P' if placeholder else 'V'
                    coaches_mod.set_current(coach, raw, None, f['coach']['sources'], 'EMPLOYED', state)
                    coach['current']['state'] = state
                    for src in f['coach']['sources']:
                        if src not in coach['current']['sources']:
                            coach['current']['sources'].append(src)
                lines.append('%s %s -> %s ordinal %d, coach %s (%s)%s' % (
                    'ADD' if apply else 'WOULD ADD', name, path_.name, ordinal, coach['id'], coach['name']['full'],
                    (' | ' + '; '.join(notes[:3]) + (' ...' if len(notes) > 3 else '')) if notes else ''))
            touched[str(path_)] = (path_, d, cn)
    # the manifest: every file this run created or already registered, with its real club count; segments name their country
    man_files = {e['number']: e for e in manifest.get('files', [])}
    for pth, d, cn in touched.values():
        d['count'] = len(d['teams'])
        if pth in new_paths or d['country'] in man_files:
            own = cn.docs[0][1]['country']
            man_files[d['country']] = dict(man_files.get(d['country'], {}), **{'number': d['country'], 'name': d['country_name'], 'file': 'teams/' + pth.name,
                                            'teams': d['count']}, **({'country': own} if d['country'] != own else {'fifa': cn.cc}))
    alias_list = list(manifest.get('aliases', []))
    have = {a['from'] for a in alias_list}
    for frm, to in aliases:
        if frm not in have:
            alias_list.append({'from': frm, 'to': to})
            have.add(frm)
    out_manifest = {'files': sorted(man_files.values(), key=lambda e: e['number']), 'aliases': alias_list}
    if planned is not None:
        if source_bindings:
            import country_operational
            for cc, bindings in sorted(source_bindings.items()):
                country_operational.stage_catalogue_bindings(ROOT,cc,bindings,planned)
        if source_test_keys:
            tp=ROOT/'data_json/worlds/2627/competitions/test_clubs.json'
            td=json.loads(tp.read_bytes())
            have=td.get('real_clubs_with_test_players')
            if td.get('world')!='2627' or not isinstance(have,list) or source_test_keys & set(td.get('clubs',[])):
                raise ValueError('invalid real TEST club registry')
            have.extend(sorted(source_test_keys-set(have)))
            planned[tp]=encode(td)
        for key, (pth, d, _cn) in touched.items():
            xp, xd = upsert_extras(world, pth, d, extras.get(key, []), extras_path)
            if not xp.is_file() or extras.get(key):
                planned[xp] = encode(xd)
            planned[pth] = encode(d)
        if touched:
            planned[Path(manifest_file) if manifest_file else manifest_path(world)] = encode(out_manifest)
    if apply:
        for key, entries in extras.items():     # squad_extras beside the team file (same leaf name), upserted by club uuid
            pth, d, _cn = touched[key]
            xp, xd = upsert_extras(world, pth, d, entries, extras_path)
            xp.parent.mkdir(parents=True, exist_ok=True)
            tmp = xp.with_suffix('.tmp')
            tmp.write_bytes(encode(xd))
            os.replace(tmp, xp)
        for pth, d, cn in touched.values():
            pth.parent.mkdir(parents=True, exist_ok=True)
            if pth.exists():
                bak = pth.parent / '.compiler_backups'
                bak.mkdir(exist_ok=True)
                shutil.copy2(pth, bak / ('%s.%d.bak' % (pth.name, int(time.time()))))
            tmp = pth.with_suffix('.tmp')
            tmp.write_bytes(encode(d))
            os.replace(tmp, pth)
            written += 1
        if touched:
            mp = Path(manifest_file) if manifest_file else manifest_path(world)
            mp.parent.mkdir(parents=True, exist_ok=True)
            tmp = mp.with_suffix('.tmp')
            tmp.write_bytes(encode(out_manifest))
            os.replace(tmp, mp)
            lines.append('MANIFEST %s: %d files, %d aliases' % (mp.name, len(out_manifest['files']), len(alias_list)))
    if bound:
        if apply:
            lines.extend('BLOCKED %s: exact native metadata requires staged K transaction' % p['identity']['name'] for _, p in bound)
        else:
            from copy import deepcopy
            lines.extend(native_updates.plan(ROOT, world, bound, coaches_db if planned is not None else deepcopy(coaches_db),
                                             planned if planned is not None else {}, files, manifest_file, coach_claims=coach_claims))
    lines.append('CAPACITY (read from the engine): %d of %d global numbers used, %d clubs per file, %d files registered' % (
        ext_used, lim['ceiling'], lim['file_max'], len(out_manifest['files'])))
    return lines, written


def selftest():
    """Isolated: runs on a temporary world that holds only a real guest file, so published countries never affect it."""
    global ROOT
    import tempfile as _tf
    real = ROOT
    with _tf.TemporaryDirectory() as _td:
        tdir = Path(_td) / 'data_json/worlds/2627/teams'
        tdir.mkdir(parents=True)
        shutil.copy2(real / 'data_json/worlds/2627/teams/GUESTS_AFC.json', tdir / 'GUESTS_AFC.json')
        ROOT = Path(_td)
        try:
            _selftest_body()
        finally:
            ROOT = real


def _selftest_body():
    import tempfile
    import wikipedia_seasons as wps
    text = '{{Football squad start}}\n' + '\n'.join(
        '{{Football squad player |no=%d |nat=CAM |pos=%s |name=[[Player %d]]}}' % (i + 1, pos, i)
        for i, pos in enumerate(['GK', 'GK', 'DF', 'DF', 'DF', 'DF', 'DF', 'MF', 'MF', 'MF', 'MF', 'MF', 'MF', 'FW', 'FW', 'FW', 'FW'])) + \
        '\n{{Football squad end}}\n{{Football squad player |no=99 |nat=CAM |pos=GK |name=Loanee}}'
    pl = squad_players(text, wps)
    assert len(pl) == 17 and pl[0]['name'] == 'Player 0' and all(p['nat'] == 'CAM' for p in pl)     # block before "end" only
    slots, why = assign_slots(pl)
    assert slots and [s['position'] for s in slots] == list(SLOTS) and sum(1 for s in slots if s['player']['code'] == 0) == 2
    assert assign_slots(pl[:10])[0] is None
    kit = {'shirt_type': 2, 'stripes': 1, 'basic': 4, 'shorts': 4, 'socks': 4}
    rec, notes = build_team('2627', 187, 99, 'Test Rieng FC', 'Jane Coach', 0, kit, dict(kit, shirt_type=0), slots, {'CAM': 201}, None)
    assert len(rec['players']) == 16 and rec['team']['primary_shirt_type'] == 2 and rec['team']['team_name'] == 'TEST RIENG FC'
    assert rec['checksum'] == checksum(rec['players']) and len({p['uuid'] for p in rec['players']}) == 16
    assert rec == build_team('2627', 187, 99, 'Test Rieng FC', 'Jane Coach', 0, kit, dict(kit, shirt_type=0), slots, {'CAM': 201}, None)[0]
    # the formula agrees with the native data: recompute the checksum of a real native guest team
    d = json.loads((ROOT / 'data_json/worlds/2627/teams/GUESTS_AFC.json').read_text(encoding='utf-8'))
    assert all(checksum(t['players']) == t['checksum'] for t in d['teams'])
    # Windows git archives may contain CRLF. Compare all bytes except line endings.
    assert encode(d) == (ROOT / 'data_json/worlds/2627/teams/GUESTS_AFC.json').read_bytes().replace(b'\r\n', b'\n')
    # end to end on temporary copies: confirmed club -> guest file -> second run changes nothing; unconfirmed is blocked
    import coaches
    import packets as pk
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        gf = td / 'CAMBODIA.json'                     # a country with no file yet: created
        db = coaches.empty('2627')
        rec, _ = coaches.ensure(db, 'Jane Coach', None, club_key='2627:CAM:CLUB:ZZ_TEST_RIENG')
        src = [{'url': 'https://example.org', 'ref': 'test'}]
        coaches.set_current(rec, '2627:CAM:CLUB:ZZ_TEST_RIENG', None, src, 'EMPLOYED', 'P')
        pkt = {'schema': pk.SCHEMA, 'domain': 'club', 'world': '2627', 'season': '2026-27',
               'identity': {'key': '2627:CAM:CLUB:ZZ_TEST_RIENG', 'country': 'CAM', 'name': 'ZZ TEST RIENG'},
               'fields': {'name': {'state': 'V', 'value': 'ZZ TEST RIENG', 'sources': src},
                          'identity': {'state': 'V', 'value': {'country': 'CAM', 'name': 'ZZ TEST RIENG'}, 'sources': src},
                          'kit': {'state': 'V', 'value': {'primary': kit, 'secondary': dict(kit, shirt_type=3, basic=10, shorts=10, socks=10)}, 'sources': src},
                          'coach': {'state': 'V', 'value': {'name': 'Jane Coach', 'coachId': rec['id']}, 'sources': src},
                          'roster': {'state': 'V', 'value': {'players': pl}, 'sources': src},
                          'tactics': {'state': 'V', 'value': {'tactics': 5, 'basis': 'test'}, 'sources': src}},
               'provenance': {'producer': 'selftest'}}
        pk.validate(pkt)
        from copy import deepcopy
        # Regression: even an apparent existing native name cannot skip the
        # source identity gate, and a draft can never mutate TEAM or coaches.
        draft = deepcopy(pkt)
        draft['identity']['name'] = draft['fields']['name']['value'] = 'LIBERTAD'
        draft['fields']['identity']['state'] = 'P'
        draft['provenance']['producer'] = 'club_catalogue:scoped_source_association'
        draft_plan = {}
        draft_db = deepcopy(db)
        draft_lines, draft_written = plan_and_apply('2627', [(None,draft)], draft_db, False,
                                                   files={'CAM':gf}, planned=draft_plan)
        assert not draft_plan and draft_written==0 and draft_db==db
        assert any('source draft requires exact reviewed native binding' in line for line in draft_lines)
        catalogue=deepcopy(draft)
        catalogue['identity']['key']='2627:CAM:CLUB:ZZ_CATALOGUE'
        catalogue['identity']['name']=catalogue['fields']['name']['value']='ZZ CATALOGUE'
        catalogue['fields']={'name':catalogue['fields']['name'],
             'identity':{'state':'P','value':{'country':'CAM','name':'ZZ CATALOGUE'},'sources':src}}
        catalogue['researchEvidence']={'EFEM':{'id':'123','url':'https://efem.club/clubs/123-zz'}}
        cbase=ROOT/'data_json/worlds/2627/competitions';cbase.mkdir(parents=True,exist_ok=True)
        (cbase/'leagues.json').write_text('{"leagues":[]}',encoding='utf-8')
        (cbase/'test_clubs.json').write_text('{"world":"2627","real_clubs_with_test_players":[],"clubs":[]}',encoding='utf-8')
        import country_operational
        import country_data
        matrix=ROOT/country_data.MATRIX
        matrix.parent.mkdir(parents=True,exist_ok=True)
        matrix.write_text('{"rows":[],"ceOnlyEntries":[]}',encoding='utf-8')
        cplan={}; cdb=coaches.empty('2627')
        cm=td/'source_manifest.json'; cx=td/'source_extras'
        cpath=td/'source'/'CAMBODIA.json'
        clines,_=plan_and_apply('2627',[(None,catalogue)],cdb,False,
            files={'CAM':cpath},manifest_file=cm,extras_path=cx,planned=cplan,
            source_catalogue_keys={catalogue['identity']['key']})
        assert any(l.startswith('WOULD ADD ZZ CATALOGUE') for l in clines),clines
        team=json.loads(cplan[cpath])['teams'][0]
        extra=json.loads(cplan[cx/'CAMBODIA.json'])['teams'][0]['extra_players']
        assert team['team']['league']==4 and len(team['players'])==16 and len(extra)==10
        assert all(p['player_name']=='TEST' for p in team['players']+extra)
        assert not cpath.exists() and not cm.exists()
        cp=country_operational.path(ROOT,'CAM','2627')
        key=catalogue['identity']['key']
        binding=json.loads(cplan[cp])[country_operational.CATALOGUE_BINDINGS][key]
        assert binding['fields']['identity']['value']['uuid']==team['uuid']
        assert binding['provisionalKit'] and len(json.loads(cplan[cbase/'test_clubs.json'])['real_clubs_with_test_players'])==1
        assert not cp.exists() and not any(p.name.startswith('catalogue_CAM_') for p in cplan)
        other=deepcopy(binding)
        other['identity']['key']='2627:CAM:CLUB:SECOND'
        other['identity']['name']=other['fields']['name']['value']='Second'
        other['fields']['identity']['value'].update(stableClub='187:999',uuid='second-uuid')
        other['catalogueSourceIds']={'EFEM':'456'}
        country_operational.stage_catalogue_bindings(ROOT,'CAM',[other],cplan)
        assert len(json.loads(cplan[cp])[country_operational.CATALOGUE_BINDINGS])==2
        cp.parent.mkdir(parents=True,exist_ok=True)
        cp.write_bytes(cplan[cp])
        assert not country_operational.refresh(ROOT,'CAM')[1]
        assert country_operational.catalogue_bindings(ROOT,'CAM')[key]==binding
        import verified_inputs
        ok,bad=verified_inputs.load(ROOT,'club',countries={'CAM'})
        assert not bad and {p['identity']['key'] for _,p in ok}=={key,other['identity']['key']}
        conflicting=deepcopy(other);conflicting['identity']['key']='2627:CAM:CLUB:CONFLICT'
        original_plan=cplan[cp]
        try:country_operational.stage_catalogue_bindings(ROOT,'CAM',[conflicting],cplan)
        except ValueError:pass
        else:raise AssertionError('duplicate UUID/raw/source accepted')
        assert cplan[cp]==original_plan
        cp.unlink()
        # Real nominal evidence may register a club without inventing EFEM/FM.
        nominal=deepcopy(catalogue)
        nominal['identity'].update(key='2627:CAM:CLUB:ZZ_NOMINAL',name='ZZ NOMINAL')
        nominal['fields']['name']['value']='ZZ NOMINAL'
        nominal['fields']['identity']['value']['name']='ZZ NOMINAL'
        nominal['researchEvidence']={}
        nominal['catalogueMembershipEvidence']={'country':'CAM','world':'2627','season':'2026',
            'name':'ZZ NOMINAL','file':'SWOS_Roster_Research/results_2627/competition_candidates/CAM.json',
            'target':'league','path':['league','names'],'sha256':'a'*64,'valueSha256':'b'*64,
            'sources':['https://example.org/league']}
        nplan={}; ndb=coaches.empty('2627')
        nlines,_=plan_and_apply('2627',[(None,nominal)],ndb,False,
            files={'CAM':cpath},manifest_file=cm,extras_path=cx,planned=nplan,
            source_catalogue_keys={nominal['identity']['key']})
        assert any(l.startswith('WOULD ADD ZZ NOMINAL') for l in nlines),nlines
        nb=json.loads(nplan[cp])[country_operational.CATALOGUE_BINDINGS][nominal['identity']['key']]
        assert nb['catalogueSourceIds']=={} and nb['catalogueMembershipEvidence']==nominal['catalogueMembershipEvidence']
        assert not cp.exists()
        invalid=deepcopy(nominal);invalid['catalogueMembershipEvidence']['country']='PAR'
        badplan={}
        badlines,_=plan_and_apply('2627',[(None,invalid)],coaches.empty('2627'),False,
            files={'CAM':cpath},manifest_file=cm,extras_path=cx,planned=badplan,
            source_catalogue_keys={invalid['identity']['key']})
        assert not badplan and any(l.startswith('BLOCKED ZZ NOMINAL') for l in badlines)
        before = {'teams': []}
        # Different packet keys can still collide at the packed 16-character
        # club name, or target the same existing guest UUID/raw club.
        def add(key, name):
            return ('ADD', name, {'identity':{'key':key}})
        guest = ('MIGRATE','Guest',(None,{'country':187},{'uuid':'same',
                 'team':{'team_name':'GUEST','team_ordinal':0}}),'Cambodia')
        operations = {'CAM':[add('a','ABCDEFGHIJKLMNOP First'),add('b','ABCDEFGHIJKLMNOP Second'),
                             add('c','Independent'),guest],
                      'THA':[guest,add('d','ABCDEFGHIJKLMNOP Third')]}
        filtered, blocked = filter_ambiguous_operations(operations)
        assert filtered == {'CAM':[operations['CAM'][2]],'THA':[operations['THA'][1]]}
        assert len(blocked)==4 and all(s.startswith('BLOCKED') for s in blocked)
        assert filter_ambiguous_operations({'CAM':[add('a','One')],'THA':[add('a','Two')]})[0] == {}
        labels=['General Caballero (Campo Grande)','General Caballero (JLM)','General Caballero (Zeballos Cué)']
        names=[source_display_name(x) for x in labels]
        assert len(set(names))==3 and all(len(x)<=16 for x in names)
        ops={'PAR':[('ADD_SOURCE',name,{'identity':{'key':str(j)},'researchEvidence':{'EFEM':{'id':str(j)}}}) for j,name in enumerate(labels)]}
        assert filter_ambiguous_operations(ops)==(ops,[])
        repeated=deepcopy(ops); repeated['PAR'][1][2]['researchEvidence']['EFEM']['id']='0'
        assert len(filter_ambiguous_operations(repeated)[1])==2
        foreign={'riverplate':[(None,{'country':46,'country_name':'ARGENTINA'},{'team':{'team_name':'RIVER PLATE'}})]}
        assert not source_name_conflict('River Plate','RIVER PLATE','Paraguay',foreign,[],{47})
        local={'riverplate':foreign['riverplate']+[(None,{'country':47,'country_name':'PARAGUAY'},{'team':{'team_name':'RIVER PLATE'}})]}
        assert source_name_conflict('River Plate','RIVER PLATE','Paraguay',local,[],{47})
        mf = td / 'team_files.json'
        xd = td / 'extras'
        from copy import deepcopy
        staged = {}
        preview_db = deepcopy(db)
        # Exact duplicate input may reach the isolated test/legacy route even
        # when the production packet merger normally removes it.
        dupe_plan = {}
        dupe_db = deepcopy(db)
        duplicate = deepcopy(pkt)
        duplicate['identity']['key'] = 'another-key'
        dup_lines, dup_written = plan_and_apply('2627', [(td/'x.json',pkt),(td/'y.json',duplicate)],
            dupe_db, False, files={'CAM':gf}, manifest_file=mf, extras_path=xd, planned=dupe_plan)
        assert not dupe_plan and dup_written==0 and dupe_db==db
        assert sum('ambiguous planned native club' in line for line in dup_lines)==2
        distinct = deepcopy(duplicate)
        distinct['identity']['name'] = distinct['fields']['name']['value'] = 'ZZ DIFFERENT CLUB'
        clash_lines, _ = plan_and_apply('2627', [(td/'x.json',pkt),(td/'y.json',distinct)],
            dupe_db, False, files={'CAM':gf}, manifest_file=mf, extras_path=xd, planned=dupe_plan)
        assert not dupe_plan and dupe_db==db
        assert sum('ambiguous coach identity' in line for line in clash_lines)==2
        plan_and_apply('2627', [(td / 'x.json', pkt)], preview_db, False, files={'CAM': gf}, manifest_file=mf, extras_path=xd, planned=staged)
        assert not gf.exists() and not mf.exists() and not xd.exists()
        assert set(staged) == {gf, mf, xd / 'CAMBODIA.json'}
        assert preview_db != db
        lines, w1 = plan_and_apply('2627', [(td / 'x.json', pkt)], db, True, files={'CAM': gf}, manifest_file=mf, extras_path=xd)
        assert all(path.read_bytes() == data for path, data in staged.items())
        after = json.loads(gf.read_text(encoding='utf-8'))
        assert w1 == 1 and len(after['teams']) == len(before['teams']) + 1 and after['count'] == len(after['teams'])
        assert after['teams'][:len(before['teams'])] == before['teams']          # every existing team untouched
        t = after['teams'][-1]
        assert after['country'] == 99 and after['country_name'] == 'CAMBODIA' and any(l.startswith('NEW TEAM FILE') for l in lines)
        assert t['team']['team_ordinal'] == 0 and t['team']['country_number'] == 99 and t['team']['tactics'] == 5 and t['team']['secondary_shirt_type'] == 3
        assert t['team']['secondary_basic_color'] == 10 and t['team']['coach_name'] == 'JANE COACH'
        assert rec['current']['club'] == '99:1'                                 # the coach now points at the native club
        man = json.loads(mf.read_text(encoding='utf-8'))      # the new country is registered for the game's loader
        assert man['files'] == [{'number': 99, 'name': 'CAMBODIA', 'file': 'teams/CAMBODIA.json', 'teams': 1, 'fifa': 'CAM'}] and man['aliases'] == []
        xf = json.loads((xd / 'CAMBODIA.json').read_text(encoding='utf-8'))          # the 17th player of the squad = the club's EXTRA
        assert [len(e['extra_players']) for e in xf['teams']] == [1] and xf['teams'][0]['uuid'] == t['uuid'] and xf['teams'][0]['checksum'] == t['checksum']
        assert xf['country'] == 99 and xf['teams'][0]['extra_players'][0]['nationality'] == 201 and all(
            pl['nationality'] == 201 for pl in t['players'])                                    # CAM = 201 in the engine's own table
        snap, msnap = gf.read_bytes(), mf.read_bytes()
        lines2, w2 = plan_and_apply('2627', [(td / 'x.json', pkt)], db, True, files={'CAM': gf}, manifest_file=mf, extras_path=xd)
        assert w2 == 0 and gf.read_bytes() == snap and mf.read_bytes() == msnap and any(l.startswith('SKIP') for l in lines2)    # idempotent
        pkt2 = json.loads(json.dumps(pkt))
        pkt2['fields']['kit']['state'] = 'P'
        pkt2['identity']['name'] = pkt2['fields']['name']['value'] = 'ZZ OTHER'
        l3, w3 = plan_and_apply('2627', [(td / 'y.json', pkt2)], db, True, files={'CAM': gf}, manifest_file=mf, extras_path=xd)
        assert w3 == 0 and any('not confirmed' in x for x in l3)                  # unconfirmed kit: blocked, nothing written
        # an unknown nationality has no native representation: the club is BLOCKED and the player named; an extra is omitted
        pkt_u = json.loads(json.dumps(pkt))
        pkt_u['identity']['name'] = pkt_u['fields']['name']['value'] = 'ZZ UNKNOWN NAT'
        pkt_u['fields']['roster']['value']['players'][3]['nat'] = 'XXX'
        lu, wu = plan_and_apply('2627', [(td / 'u.json', pkt_u)], db, True, files={'CAM': gf}, manifest_file=mf, extras_path=xd)
        assert wu == 0 and any(l.startswith('BLOCKED') and 'Player 3 (XXX)' in l for l in lu)
        pkt_x = json.loads(json.dumps(pkt))
        pkt_x['identity']['name'] = pkt_x['fields']['name']['value'] = 'ZZ EXTRA NAT'
        pkt_x['identity']['key'] = '2627:CAM:CLUB:ZZ_EXTRA_NAT'
        coach_x, _ = coaches.ensure(db, 'Other Coach', club_key=pkt_x['identity']['key'])
        pkt_x['fields']['coach']['value'] = {'name':'Other Coach','coachId':coach_x['id']}
        pkt_x['fields']['roster']['value']['players'][16]['nat'] = 'XXX'                      # the extra: omitted, club inserted
        lx, wx = plan_and_apply('2627', [(td / 'v.json', pkt_x)], db, True, files={'CAM': gf}, manifest_file=mf, extras_path=xd)
        assert wx == 1 and any('EXTRA omitted' in l for l in lx)
        after = json.loads(gf.read_text(encoding='utf-8'))
        assert len(after['teams']) == 2 and nat_index({'CAM': 201}, 'SER') is None and nat_index(nationality_table(), 'SER') == 37
        # a guest club of a real country: same identity in the country file, the guest key is an alias, nothing duplicated
        gst = td / 'GUESTS_X.json'
        grec = json.loads(json.dumps(after['teams'][0]))
        gx = {'type': 'squad_extras', 'world': '2627', 'country': 187, 'teams': [{'uuid': grec['uuid'], 'checksum': grec['checksum'], 'team': {'country_number': 187, 'team_ordinal': 0, 'team_name': 'ZZ GUEST FC'}, 'extra_players': xf['teams'][0]['extra_players']}]}
        (xd / 'GUESTS_X.json').write_bytes(encode(gx))
        grec['team'].update(country_number=187, team_ordinal=0, team_name='ZZ GUEST FC')
        gst.write_bytes(encode({'type': 'team', 'country': 187, 'count': 1, 'teams': [grec]}))
        pkt3 = json.loads(json.dumps(pkt))
        pkt3['identity']['name'] = pkt3['fields']['name']['value'] = 'ZZ GUEST FC'
        l4, w4 = plan_and_apply('2627', [(td / 'z.json', pkt3)], db, True, files={'CAM': gf, 'GST': gst}, manifest_file=mf, extras_path=xd)
        d4 = json.loads(gf.read_text(encoding='utf-8'))
        assert w4 == 1 and len(d4['teams']) == 3 and d4['teams'][2]['uuid'] == grec['uuid'] and d4['teams'][2]['players'] == grec['players']
        assert d4['teams'][2]['team']['team_ordinal'] == 2 and d4['teams'][2]['team']['country_number'] == 99
        mx = {e['uuid']: e for e in json.loads((xd / 'CAMBODIA.json').read_text(encoding='utf-8'))['teams']}
        assert mx[grec['uuid']]['team']['team_ordinal'] == 2 and mx[grec['uuid']]['extra_players'] == gx['teams'][0]['extra_players']   # EXTRAS migrated, same ids
        assert json.loads(mf.read_text(encoding='utf-8'))['aliases'] == [{'from': '187:1', 'to': '99:3'}]
        snap4, mf4 = gf.read_bytes(), mf.read_bytes()
        l5, w5 = plan_and_apply('2627', [(td / 'z.json', pkt3)], db, True, files={'CAM': gf, 'GST': gst}, manifest_file=mf, extras_path=xd)
        assert gf.read_bytes() == snap4 and mf.read_bytes() == mf4                  # second run: no second club, no second alias
        # a baked country file is never appended to (its global numbers are fixed): the new club opens a SEGMENT of that country
        baked = td / 'THAILAND.json'
        baked.write_bytes(encode({'type': 'team', 'country': 50, 'country_name': 'THAILAND', 'count': 1, 'teams': [json.loads(json.dumps(grec))]}))
        bb = baked.read_bytes()
        pkt_t = json.loads(json.dumps(pkt))
        pkt_t['identity'].update(country='THA', name='ZZ BAKED SEGMENT')
        pkt_t['fields']['name']['value'] = 'ZZ BAKED SEGMENT'
        pkt_t['identity']['key'] = '2627:THA:CLUB:ZZ_BAKED_SEGMENT'
        coach_t, _ = coaches.ensure(db, 'Third Coach', club_key=pkt_t['identity']['key'])
        pkt_t['fields']['coach']['value'] = {'name':'Third Coach','coachId':coach_t['id']}
        lt, wt = plan_and_apply('2627', [(td / 't.json', pkt_t)], db, True, files={'THA': baked}, manifest_file=mf, extras_path=xd)
        mt = json.loads(mf.read_text(encoding='utf-8'))
        seg_e = [e for e in mt['files'] if e['name'] == 'THAILAND']
        assert baked.read_bytes() == bb and wt == 1 and any(l.startswith('NEW TEAM FILE THAILAND_2.json') for l in lt)
        assert len(seg_e) == 1 and seg_e[0]['country'] == 50 and seg_e[0]['teams'] == 1 and seg_e[0]['file'] == 'teams/THAILAND_2.json'
        # capacity: a full file opens the next segment (a new file number, the same country, the manifest names it)
        cn = Country('2627', 'CAM', 'CAMBODIA', files={'CAM': gf}, used={99, 187})
        cn.docs[0][1]['teams'] += [json.loads(json.dumps(grec)) for _ in range(TEAM_FILE_MAX_TEAMS - len(cn.docs[0][1]['teams']))]
        seg = cn.slot()
        assert seg[2] and seg[1]['country'] not in (99, 187) and seg[0].name == 'CAMBODIA_2.json' and len(cn.docs) == 2
    print('PASS native_clubs: country files, segments past 256, manifest, guest migration with alias, idempotent, byte-exact writer')


if __name__ == '__main__':
    selftest()
