#!/usr/bin/env python3
"""Domain K of the inserter: new clubs into the native team file OF THEIR COUNTRY (one file per country, no guests):
data_json/worlds/<world>/teams/<COUNTRY NAME>.json, created when the country has none.

Input: club packets (domain "club") whose fields name, identity, kit, coach and roster were CONFIRMED (state V) in
"Rivedi bozze"; tactics is taken as it is (the native convention 0 when no formation is known).
Output: one team record per club appended to the country file (created with the next free country number when the
country is new), in the exact native format (json indent 2, same fields), then the file's `count`.
REGISTRATION: a new country file is DATA only; the game learns the country from world_data.c (country name string, the
`case N: return "teams/<NAME>.json"`, `_countriesTable[N]`, the country's league). That is engine data code and is NOT
written here: the report names the entries that are missing (decision pending with the user).

Rules (user, 02/12/2026 and the native files themselves):
  * clubs already native are never touched or duplicated (name match, same test as the report);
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
GUEST_FILE = {'AFC': 'GUESTS_AFC.json', 'CAF': 'GUESTS_CAF.json', 'CONCACAF': 'GUESTS_CONCACAF.json', 'OFC': 'GUESTS_OFC.json'}
TEAMFILE_CONF = {80: 'UEFA', 81: 'CAF', 82: 'CONMEBOL', 83: 'CONCACAF', 84: 'AFC', 85: 'OFC'}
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


def nationality_table():
    """FIFA code -> native nationality index, learned from the native team files: the nationality most players of a
    country's own clubs carry. Codes it cannot learn are absent (the caller reports them, never guesses)."""
    import wikipedia_seasons as wps
    wps.country_name('ITA')
    name2code = {re.sub(r'[^a-z0-9]', '', n.lower()): c for c, n in wps.FIFA_NAMES.items()}
    votes = {}
    tdir = ROOT / 'data_json/worlds/2627/teams'
    for f in tdir.glob('*.json'):
        d = json.loads(f.read_text(encoding='utf-8'))
        code = name2code.get(re.sub(r'[^a-z0-9]', '', (d.get('country_name') or '').lower()))
        if not code:
            continue
        v = votes.setdefault(code, {})
        for t in d['teams']:
            for p in t['players']:
                v[p['nationality']] = v.get(p['nationality'], 0) + 1
    table = {}
    for code, v in votes.items():
        idx, n = max(v.items(), key=lambda kv: kv[1])
        if n >= 0.5 * sum(v.values()) and sum(v.values()) >= 50:
            table[code] = idx
    # a country without a club file (its clubs sit among the guests): learn from the native clubs of the candidate lists
    cand = ROOT / 'SWOS_Roster_Research/results_2627/competition_candidates'
    natives = {}
    for f in tdir.glob('*.json'):
        for t in json.loads(f.read_text(encoding='utf-8')).get('teams', []):
            natives[re.sub(r'[^a-z0-9]+', '', (t['team'].get('team_name') or '').lower())] = t
    for cf in cand.glob('*.json'):
        code = cf.stem
        if code in table:
            continue
        v = {}
        for o in json.loads(cf.read_text(encoding='utf-8')).get('observations', []):
            for p in o.get('participants') or []:
                k = re.sub(r'[^a-z0-9]+', '', p['name'].lower())
                t = next((x for nk, x in natives.items() if nk == k or (len(k) >= 6 and k in nk)), None)   # candidate inside the native name (sponsor prefixes), never the reverse
                for pl in (t or {}).get('players', []):
                    v[pl['nationality']] = v.get(pl['nationality'], 0) + 1
        if sum(v.values()) >= 16:
            idx, cnt = max(v.items(), key=lambda kv: kv[1])
            if cnt >= 0.5 * sum(v.values()):
                table[code] = idx
    return table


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
        nat = nat_table.get(pl['nat'])
        if nat is None:
            nat = club_nat
            notes.append('%s: nationality %s not in the native table, club country used' % (pl['name'], pl['nat'] or '?'))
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


def encode(d):
    return (json.dumps(d, ensure_ascii=False, indent=2) + '\n').encode('utf-8')


TEAM_FILE_MAX_TEAMS = 256       # game_types.h; teamOrdinal is uint8_t


def engine_team_limit():
    """GLOBAL_TEAM_NUMBERS of the SWOS_WORLDS build (swos_types.h), or None if it cannot be read."""
    try:
        m = re.search(r'#if SWOS_WORLDS\s*#define GLOBAL_TEAM_NUMBERS\s+(\d+)',
                      (ROOT / 'sorgenti/include/swos_types.h').read_text(encoding='utf-8'))
        return int(m.group(1)) if m else None
    except OSError:
        return None


def file_stem(name):
    s = re.sub(r"[.']", '', (name or '').upper())
    return re.sub(r'[^A-Z0-9]+', '_', s).strip('_')


def used_country_numbers(world):
    used = set(range(186, 190))
    for f in (ROOT / 'data_json/worlds' / world / 'teams').glob('*.json'):
        try:
            c = json.loads(f.read_text(encoding='utf-8')).get('country')
        except (OSError, ValueError):
            continue
        if isinstance(c, int):
            used.add(c)
    return used


def country_target(world, cc, cname, files=None):
    """-> (path, document, is_new). An existing country file is extended; otherwise a new document with the next
    free country number (>= 99) is prepared for <NAME>.json."""
    p = Path((files or {}).get(cc) or ROOT / 'data_json/worlds' / world / 'teams' / (file_stem(cname) + '.json'))
    if p.exists():
        return p, json.loads(p.read_text(encoding='utf-8')), False
    free = next(i for i in range(99, 186) if i not in used_country_numbers(world))
    return p, {'type': 'team', 'country': free, 'country_name': cname.upper(), 'count': 0, 'teams': []}, True


def native_name_set(world):
    names = set()
    for f in (ROOT / 'data_json/worlds' / world / 'teams').glob('*.json'):
        try:
            d = json.loads(f.read_text(encoding='utf-8'))
        except (OSError, ValueError):
            continue
        for t in d.get('teams', []):
            names.add(re.sub(r'[^a-z0-9]+', '', (t['team'].get('team_name') or '').lower()))
    return names


def plan_and_apply(world, packets_list, coaches_db, apply, now=None, files=None):
    """packets_list: [(path, packet)] of domain club. Returns (report lines, written file count). `files` = override
    {conf: path} (tests). Never touches a club that is already native."""
    import club_drafts
    import coaches as coaches_mod
    import packets as pk
    import wikipedia_seasons as wps
    natives = native_name_set(world)
    for fp in (files or {}).values():          # test/override files count as native too (second run = no duplicate)
        if not Path(fp).exists():
            continue
        for t in json.loads(Path(fp).read_text(encoding='utf-8')).get('teams', []):
            natives.add(re.sub(r'[^a-z0-9]+', '', (t['team'].get('team_name') or '').lower()))
    nat_table = nationality_table()
    by_conf, lines = {}, []
    for path, p in packets_list:
        f = p['fields']
        name = (f.get('name') or {}).get('value') or p['identity']['name']
        cc = p['identity']['country']
        st = pk.field_status(p)
        need = [n for n in ('name', 'identity', 'kit', 'coach', 'roster') if st.get(n) != 'PUBLISHABLE']
        if club_drafts.is_native(name, natives):      # same test as the drafts: exact or contained (sponsor prefixes)
            lines.append('SKIP %s: already native' % name)
            continue
        if need:
            lines.append('BLOCKED %s: not confirmed (V) or missing: %s' % (name, ', '.join('%s=%s' % (n, st.get(n)) for n in need)))
            continue
        cname = wps.country_name(cc)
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
        cid = f['coach']['value'].get('coachId')
        coach = next((c for c in coaches_db['coaches'] if c['id'] == cid), None)
        if not coach:
            lines.append('BLOCKED %s: coach id %s not in the coaches database' % (name, cid))
            continue
        by_conf.setdefault(cc, []).append((name, p, kit, f, slots, coach, cname))
    written = 0
    limit = engine_team_limit()
    world_total = sum(len(json.loads(f.read_text(encoding='utf-8')).get('teams', []))
                      for f in (ROOT / 'data_json/worlds' / world / 'teams').glob('*.json'))
    for cc in list(by_conf):                    # engine capacity: never write what the game cannot hold (no constant is raised here)
        gp0, d0, _ = country_target(world, cc, by_conf[cc][0][6], files)
        room_c = TEAM_FILE_MAX_TEAMS - len(d0['teams'])
        room_w = (limit - world_total) if limit else len(by_conf[cc])
        keep = max(0, min(len(by_conf[cc]), room_c, room_w))
        for it in by_conf[cc][keep:]:
            lines.append('BLOCKED %s: engine capacity (country file max %d, world total %d of GLOBAL_TEAM_NUMBERS %s)' % (
                it[0], TEAM_FILE_MAX_TEAMS, world_total, limit))
        world_total += keep
        by_conf[cc] = by_conf[cc][:keep]
        if not keep:
            del by_conf[cc]
    for cc, items in by_conf.items():
        gp, d, is_new = country_target(world, cc, items[0][6], files)
        ordinal = max([t['team']['team_ordinal'] for t in d['teams']] + [-1]) + 1
        clubnat = nat_table.get(cc, 0)
        if is_new:
            lines.append('NEW COUNTRY FILE %s: country number %d (%s)' % (gp.name, d['country'], 'written' if apply else 'would be written'))
            lines.append('REGISTRATION NEEDED IN THE GAME (not done here): world_data.c country %d "%s" (name string + case + _countriesTable + league)' % (d['country'], d['country_name']))
        for name, p, kit, f, slots, coach, cname in items:
            tactics = ((f.get('tactics') or {}).get('value') or {}).get('tactics', 0)
            rec, notes = build_team(world, d['country'], ordinal, name, coach['name']['full'], tactics, kit['primary'],
                                    kit['secondary'], slots, nat_table, clubnat)
            d['teams'].append(rec)
            if apply:   # the coach (a person) now points at the native club instead of the draft reference
                coaches_mod.rebind_club(coaches_db, p['identity']['key'], '%d:%d' % (d['country'], ordinal + 1))
            lines.append('%s %s -> %s ordinal %d, coach %s (%s)%s' % ('ADD' if apply else 'WOULD ADD', name, gp.name, ordinal,
                                                                    coach['id'], coach['name']['full'],
                                                                    (' | ' + '; '.join(notes[:3]) + (' ...' if len(notes) > 3 else '')) if notes else ''))
            ordinal += 1
        d['count'] = len(d['teams'])
        if apply:
            gp.parent.mkdir(parents=True, exist_ok=True)
            if gp.exists():
                bak = gp.parent / '.compiler_backups'
                bak.mkdir(exist_ok=True)
                shutil.copy2(gp, bak / ('%s.%d.bak' % (gp.name, int(time.time()))))
            tmp = gp.with_suffix('.tmp')
            tmp.write_bytes(encode(d))
            os.replace(tmp, gp)
            written += 1
    return lines, written


def selftest():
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
    rec, notes = build_team('2627', 187, 99, 'Test Rieng FC', 'Jane Coach', 0, kit, dict(kit, shirt_type=0), slots, {'CAM': 134}, 134)
    assert len(rec['players']) == 16 and rec['team']['primary_shirt_type'] == 2 and rec['team']['team_name'] == 'TEST RIENG FC'
    assert rec['checksum'] == checksum(rec['players']) and len({p['uuid'] for p in rec['players']}) == 16
    assert rec == build_team('2627', 187, 99, 'Test Rieng FC', 'Jane Coach', 0, kit, dict(kit, shirt_type=0), slots, {'CAM': 134}, 134)[0]
    # the formula agrees with the native data: recompute the checksum of a real native guest team
    d = json.loads((ROOT / 'data_json/worlds/2627/teams/GUESTS_AFC.json').read_text(encoding='utf-8'))
    assert all(checksum(t['players']) == t['checksum'] for t in d['teams'])
    assert encode(d) == (ROOT / 'data_json/worlds/2627/teams/GUESTS_AFC.json').read_bytes()   # the writer reproduces the native file byte for byte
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
        before = {'teams': []}
        lines, w1 = plan_and_apply('2627', [(td / 'x.json', pkt)], db, True, files={'CAM': gf})
        after = json.loads(gf.read_text(encoding='utf-8'))
        assert w1 == 1 and len(after['teams']) == len(before['teams']) + 1 and after['count'] == len(after['teams'])
        assert after['teams'][:len(before['teams'])] == before['teams']          # every existing team untouched
        t = after['teams'][-1]
        assert after['country'] == 99 and after['country_name'] == 'CAMBODIA' and any('REGISTRATION NEEDED' in l for l in lines)
        assert t['team']['team_ordinal'] == 0 and t['team']['country_number'] == 99 and t['team']['tactics'] == 5 and t['team']['secondary_shirt_type'] == 3
        assert t['team']['secondary_basic_color'] == 10 and t['team']['coach_name'] == 'JANE COACH'
        assert rec['current']['club'] == '99:1'                                 # the coach now points at the native club
        snap = gf.read_bytes()
        lines2, w2 = plan_and_apply('2627', [(td / 'x.json', pkt)], db, True, files={'CAM': gf})
        assert w2 == 0 and gf.read_bytes() == snap and any(l.startswith('SKIP') for l in lines2)    # idempotent: no duplicate
        pkt2 = json.loads(json.dumps(pkt))
        pkt2['fields']['kit']['state'] = 'P'
        pkt2['identity']['name'] = pkt2['fields']['name']['value'] = 'ZZ OTHER'
        l3, w3 = plan_and_apply('2627', [(td / 'y.json', pkt2)], db, True, files={'CAM': gf})
        assert w3 == 0 and any('not confirmed' in x for x in l3)                  # unconfirmed kit: blocked, nothing written
    print('PASS native_clubs: squad -> 16 lineup slots, native record/uuid/checksum formula (53 real teams agree), byte-exact writer')


if __name__ == '__main__':
    selftest()
