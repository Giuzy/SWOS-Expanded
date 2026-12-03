"""From the research to the game, for any country the user has approved: clubs, squads, participants, competitions.

Driven ONLY by data:
  docs/competition_research/approvals/<world>/<CC>.json  (schema SWOS_USER_APPROVALS_1)
    {"competitions": {"<identity key>": {"approved": [fields at P the user accepts], "set": {"roundDates.lastMatch": d},
        "clubs": [{"name": "<team name>", "native": true?, "squad": {"from": "import"|"official", "club": "<name>"},
                   "kit": "<club in the research kit rows>", "coach": "<club in the research appointments>"}]}},
     "provisionalValues": true}   # the user allows placeholder kit/coach where the research has none (always reported)

Everything is first built in a temporary copy of the world data, verified by the CE gate, and only then copied into
the repository. Nothing is published when the gate fails; a second run changes nothing.
"""
import json
import re
import shutil
import tempfile
import unicodedata
import uuid
from datetime import date, timedelta
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
import sys
sys.path.insert(0, str(ROOT / 'tools/competition_research'))
import candidate_registration
import coaches
import compile_ce
import evidence_ce
import evidence_links
import gate
import native_clubs

SCHEMA = 'SWOS_USER_APPROVALS_1'
POS_BY_CODE = ('GK', 'RB', 'LB', 'D', 'RW', 'LW', 'M', 'FW')
OFFICIAL_POS = {'GK': 'GK', 'DF': 'D', 'MF': 'M', 'FW': 'FW'}
PROVISIONAL_KIT = ({'shirt_type': 0, 'stripes': 1, 'basic': 1}, {'shirt_type': 0, 'stripes': 5, 'basic': 5})
NATION_ALIASES = {'korea south': 'KOR', "cote d'ivoire": 'CIV', 'ivory coast': 'CIV', 'dr congo': 'COD', 'usa': 'USA',
                  'united states': 'USA', 'russia': 'RUS', 'türkiye': 'TUR', 'turkiye': 'TUR', 'czech republic': 'CZE',
                  'north macedonia': 'MKD', 'the gambia': 'GAM', 'chinese taipei': 'TPE', 'hongkong': 'HKG',
                  'korea north': 'PRK', 'cape verde': 'CPV', 'iran': 'IRN', 'syria': 'SYR', 'brunei darussalam': 'BRU'}


def approval_path(country, world='2627', root=None):
    return Path(root or ROOT) / 'docs/competition_research/approvals' / world / (country + '.json')


def load_approval(country, root=None):
    p = approval_path(country, root=root)
    if not p.is_file():
        return None
    d = json.loads(p.read_text(encoding='utf-8'))
    if d.get('schema') != SCHEMA or d.get('country') != country or d.get('world') != '2627':
        raise ValueError('invalid approval file: %s' % p)
    return d


def _fold(s):
    return unicodedata.normalize('NFKD', str(s or '')).encode('ascii', 'ignore').decode().casefold().strip()


def nation_code(name):
    import wikipedia_seasons as wps
    wps.country_name('ITA')
    key = _fold(name).replace(',', '')
    for code, nm in wps.FIFA_NAMES.items():
        if _fold(nm).replace(',', '') == key:
            return code
    return NATION_ALIASES.get(str(name or '').casefold().replace(',', ''), NATION_ALIASES.get(key))


class Research:
    """The research of one country, read once."""

    def __init__(self, country, root=ROOT):
        base = root / 'SWOS_Roster_Research/results_2627'
        self.audits = json.loads((base / 'competition_candidates' / (country + '.json')).read_text(encoding='utf-8'))['pilotResearchAudits']
        p = base / 'import_candidates/clubs' / (country + '.json')
        self.imported = {c['name']: c for c in json.loads(p.read_text(encoding='utf-8'))['clubs']} if p.is_file() else {}
        self.official, self.kits, self.appointments = {}, {}, {}
        for a in self.audits:                      # later audits win
            if isinstance(a.get('clubs'), list):
                for c in a['clubs']:
                    if isinstance(c, dict) and c.get('players'):
                        self.official[c['club']] = c
            if a.get('tuple') == ['basic', 'stripes', 'shirt_type']:
                for r in a.get('rows') or []:
                    self.kits[r['club']] = r
            for r in a.get('appointments') or []:
                if isinstance(r, dict) and r.get('club') and r.get('coachNameRef') and r.get('edition') == '2026-27':
                    old = self.appointments.get(r['club'])        # the most recently observed appointment of THIS season
                    if not old or str(r.get('observedOn') or '') >= str(old.get('observedOn') or ''):
                        self.appointments[r['club']] = r

    def squad(self, ref):
        """-> [{'no','pos','nat','name'}] from the named club of the named source."""
        out = []
        if ref['from'] == 'typed':
            return out
        if ref['from'] == 'official':
            for p in self.official[ref['club']]['players']:
                out.append({'no': p.get('shirt'), 'pos': OFFICIAL_POS.get(p.get('position'), ''), 'name': p['name'],
                            'nat': nation_code(p.get('nationality'))})
        else:
            for p in self.imported[ref['club']]['players']:
                code = (p.get('positionCandidate') or {}).get('swosCode')
                prof = p.get('profileCandidate') or {}
                names = prof.get('nationalityCandidates') or prof.get('citizenshipCandidates') or []
                nat = None
                for n in names:
                    nat = nat or nation_code(n)
                out.append({'no': None, 'pos': POS_BY_CODE[code] if isinstance(code, int) and 0 <= code < 8 else '',
                            'name': p['name'], 'nat': nat})
        return [p for p in out if p['pos']]


def kit_of(research, club, provisional, notes, name):
    row = research.kits.get(club) if club else None
    out = []
    for i, side in enumerate(('home', 'away')):
        t = (row or {}).get(side)
        if t is None:
            if not provisional:
                return None
            t = [PROVISIONAL_KIT[i]['basic'], PROVISIONAL_KIT[i]['stripes'], PROVISIONAL_KIT[i]['shirt_type']]
            notes.append('PROVVISORIO %s: divisa %s non presente nella ricerca' % (name, side))
        out.append({'basic': t[0], 'stripes': t[1], 'shirt_type': t[2], 'shorts': t[0], 'socks': t[0]})
    return {'primary': out[0], 'secondary': out[1]}


def club_packet(country, club, research, db, provisional, notes):
    """A confirmed (user-approved) club packet for the existing domain K, or None with the reason in notes."""
    name = club['name']
    key = '2627:%s:CLUB:%s' % (country, native_clubs.file_stem(name))
    src = [{'ref': 'research of %s, approved by the user' % country}]
    squad = research.squad(club['squad'])
    added = {p['name'] for p in club.get('addPlayers') or []}          # typed or completed by the user: they win
    squad = [p for p in squad if p['name'] not in added] + list(club.get('addPlayers') or [])
    over = club.get('kitOverride') or {}
    kit = kit_of(research, club.get('kit'), provisional or bool(over), notes, name)
    if kit:
        for side, (basic, stripes, kind) in over.items():
            kit[side] = {'basic': basic, 'stripes': stripes, 'shirt_type': kind, 'shorts': basic, 'socks': basic}
    appointment = research.appointments.get(club.get('coach') or '')
    coach_name = club.get('coachName') or (appointment['coachNameRef'] if appointment else None)
    if not coach_name or not native_clubs.ascii_upper(coach_name, 22):
        if not provisional and 'coach' not in club:             # asked and left empty = placeholder accepted
            notes.append('BLOCCATO %s: allenatore assente' % name)
            return None
        notes.append('PROVVISORIO %s: allenatore %s' % (name, 'non scrivibile in alfabeto latino (%s)' % coach_name if coach_name else 'assente'))
        coach_name = 'COACH TBD ' + native_clubs.file_stem(name).replace('_', ' ')[:10]
    if not kit:
        notes.append('BLOCCATO %s: divisa assente' % name)
        return None
    rec, _ = coaches.ensure(db, coach_name, None, club_key=key)
    fields = {'name': name, 'identity': {'country': country, 'name': name}, 'kit': kit,
              'coach': {'name': coach_name, 'coachId': rec['id']}, 'roster': {'players': squad}}
    return {'schema': 'swos-packet-1', 'domain': 'club', 'world': '2627', 'season': '2026-27',
            'identity': {'key': key, 'country': country, 'name': name},
            'fields': {k: {'state': 'V', 'value': v, 'sources': src} for k, v in fields.items()},
            'provenance': {'producer': 'evidence_publish'}}


def drop_unknown_nationalities(packet, table, notes):
    """A player whose nationality has no native index cannot be one of the 16 (never replaced by a guess): he stays
    in the research and the club is built from the players that can be represented."""
    players = packet['fields']['roster']['value']['players']
    keep = [p for p in players if native_clubs.nat_index(table, p.get('nat')) is not None]
    if len(keep) != len(players):
        notes.append('%s: %d giocatori senza nazionalita rappresentabile restano solo nella ricerca' % (
            packet['identity']['name'], len(players) - len(keep)))
        packet['fields']['roster']['value'] = {'players': keep}


def register_test_clubs(work, approval, keys, notes):
    """The approval's "testClubs": outside every league (division 4) and listed in test_clubs.json as real clubs with
    TEST players, so the engine gives them a roster and their matches are really played."""
    wanted = {keys.get(native_clubs.ascii_upper(n, 16)) for n in approval.get('testClubs') or []} - {None}
    if not wanted:
        return
    for f in sorted((work / 'data_json/worlds/2627/teams').glob('*.json')):
        doc = json.loads(f.read_text(encoding='utf-8'))
        changed = False
        for t in doc.get('teams', []):
            if '%d:%d' % (t['team']['country_number'], t['team']['team_ordinal'] + 1) in wanted and t['team']['league'] != 4:
                t['team']['league'] = 4
                changed = True
        if changed:
            f.write_bytes(native_clubs.encode(doc))
    path = work / 'data_json/worlds/2627/competitions/test_clubs.json'
    raw = path.read_bytes().decode('utf-8')
    have = json.loads(raw).get('real_clubs_with_test_players') or []
    missing = sorted(wanted - set(have))
    if missing:          # only that list changes: the rest of the hand-written file stays as it is
        text, n = re.subn(r'("real_clubs_with_test_players"\s*:\s*)\[[^\]]*\]',
                          lambda m: m.group(1) + json.dumps(have + missing), raw)
        if n != 1:
            notes.append('BLOCCATO test_clubs.json: elenco real_clubs_with_test_players non trovato')
            return
        path.write_bytes(text.encode('utf-8'))
        notes.append('SQUADRE TEST: %d aggiunte a test_clubs.json (%s)' % (len(missing), ', '.join(missing)))


def keys_by_name(root, country_name):
    out = {}
    for f in sorted((root / 'data_json/worlds/2627/teams').glob('*.json')):
        d = json.loads(f.read_text(encoding='utf-8'))
        if native_clubs.norm_country(d.get('country_name')) != native_clubs.norm_country(country_name):
            continue
        for t in d['teams']:
            out[t['team']['team_name']] = '%d:%d' % (t['team']['country_number'], t['team']['team_ordinal'] + 1)
    return out


def build(country, work, root=ROOT):
    """Everything into the temporary tree `work`. -> (report lines, competitions built)."""
    import wikipedia_seasons as wps
    approval = load_approval(country, root)
    if not approval:
        return ['%s: nessuna approvazione dell\'utente (docs/competition_research/approvals/2627/%s.json)' % (country, country)], 0
    shutil.copytree(root / 'data_json', work / 'data_json')
    research = Research(country, root)
    db = coaches.load('2627', work / 'data_json/coaches/2627.json')
    notes, packets = [], {}
    present = keys_by_name(work, wps.country_name(country))      # already in the country's files: nothing to build again
    for comp in approval['competitions'].values():
        for club in comp['clubs']:
            if club['name'] in packets or native_clubs.ascii_upper(club['name'], 16) in present:
                continue
            if club.get('native'):          # already in the game: moved to its country's file as it is, nothing re-derived
                packets[club['name']] = {'schema': 'swos-packet-1', 'domain': 'club', 'world': '2627', 'declaredNative': True,
                                         'identity': {'key': '2627:%s:CLUB:%s' % (country, native_clubs.file_stem(club['name'])),
                                                      'country': country, 'name': club['name']},
                                         'fields': {'name': {'state': 'V', 'value': club['name']}}}
                continue
            p = club_packet(country, club, research, db, approval.get('provisionalValues', False), notes)
            if p:
                packets[club['name']] = p
    test_names = [n for n in approval.get('testClubs') or [] if native_clubs.ascii_upper(n, 16) not in present]
    for name in test_names:      # real clubs outside every league that only have TEST players (cup entrants)
        places = ['GK', 'GK', 'RB', 'LB', 'D', 'D', 'D', 'D', 'RW', 'LW', 'M', 'M', 'M', 'FW', 'FW', 'FW']
        roster = [{'no': None, 'pos': q, 'nat': country, 'name': 'TEST'} for q in places]
        p = club_packet(country, {'name': name, 'squad': {'from': 'typed'}, 'addPlayers': roster}, research, db, True, notes)
        if p:
            packets[name] = p
    table = native_clubs.nationality_table()
    for p in packets.values():
        if not p.get('declaredNative'):
            drop_unknown_nationalities(p, table, notes)
    old_root, native_clubs.ROOT = native_clubs.ROOT, work
    try:
        lines, _ = native_clubs.plan_and_apply('2627', [(Path(n + '.json'), p) for n, p in packets.items()], db, True)
    finally:
        native_clubs.ROOT = old_root
    notes += [l for l in lines if l.startswith(('BLOCKED', 'SKIP', 'ADD', 'MIGRATE', 'NEW', 'MANIFEST'))]
    coaches.save(db, work / 'data_json/coaches/2627.json')
    keys = keys_by_name(work, wps.country_name(country))
    register_test_clubs(work, approval, keys, notes)
    entries = {e['key']: e for e in candidate_registration.reviewed(root, lambda **k: k.get('country') == country, country)}
    resolved = evidence_links.resolve(country, research.audits, evidence_links.load(root, country))
    ce_path = work / 'data_json/worlds/2627/competitions/ce_competitions.json'
    raw_ce = ce_path.read_bytes()
    doc = json.loads(raw_ce)
    actions = {}      # only the competitions this run adds or changes are rewritten: the rest stays byte-identical
    built = 0
    for key, comp in approval['competitions'].items():
        entry = entries.get(key)
        if not entry:
            notes.append('BLOCCATO %s: identita non revisionata' % key)
            continue
        entrants = [keys.get(native_clubs.ascii_upper(c['name'], 16)) for c in comp['clubs']]
        absent = [c['name'] for c, k in zip(comp['clubs'], entrants) if not k]
        if absent:
            notes.append('BLOCCATA %s: squadre non inserite: %s' % (entry['name'], ', '.join(absent)))
            continue
        linked = [v for _, link, _, v in resolved if link['target'] == key]
        for path, value in (comp.get('set') or {}).items():          # the user's decisions, last so they win
            node = leaf = {}
            parts = path.split('.')
            for part in parts[:-1]:
                node[part] = {}
                node = node[part]
            node[parts[-1]] = value
            linked.append(leaf)
        used = {c['id'] for c in doc['competitions']}
        mine = next((c['id'] for c in doc['competitions'] if c.get('packet_key') == key), None)
        number = int(entrants[0].split(':')[0])
        comp_id = mine or next((number << 16) | (n << 8) | 2 for n in range(200, 256) if ((number << 16) | (n << 8) | 2) not in used)
        definition, missing = evidence_ce.convert(entry, entrants, comp_id, linked, tuple(comp.get('approved') or ()))
        if not definition:
            notes += ['BLOCCATA %s: %s' % (entry['name'], m) for m in missing]
            continue
        definition.setdefault('match', {'bench': 7, 'subs': 5, 'provenance': 'GAME_TEMPLATE'})
        definition.setdefault('table', {'points': [3, 1, 0], 'provenance': 'GAME_TEMPLATE'})
        definition['table'].setdefault('tiebreak', ['POINTS', 'GOAL_DIFF', 'GOALS_FOR', 'NAME'])
        definition['match'].setdefault('discipline', 0)
        for k in ('table', 'match'):
            if definition[k].get('provenance') == 'USER_APPROVED':
                definition[k]['provenance'] = 'GAME_TEMPLATE'
        old = next((c for c in doc['competitions'] if c.get('packet_key') == key), None)
        if old is not None and 'viewer_button' in old:
            definition['viewer_button'] = old['viewer_button']
        if old is not None and approval.get('movement'):      # the movement step below owns the successor sources
            definition['next_entrants'] = old['next_entrants']
        if old is None:
            doc['competitions'].append(definition)
            actions[comp_id] = ('ADDED', definition)
        elif old != definition:
            doc['competitions'][doc['competitions'].index(old)] = definition
            actions[comp_id] = ('UPDATED', definition)
        built += 1
        notes.append('COMPETIZIONE %s: id %d, %d squadre, %d fasi' % (definition['name'], comp_id, len(entrants), len(definition['phases'])))
    movement(doc, approval, entries, actions, notes)
    built += knockouts(doc, approval, entries, keys, actions, notes)
    # menu connection, automatic: a published club competition is listed in the game's menus (viewer_button)
    for c in doc['competitions']:
        if str(c.get('packet_key', '')).startswith('2627:%s:' % country) and not any(k in c for k in ('viewer_button', 'viewer_region')):
            c['viewer_button'] = True
            actions[c['id']] = (actions.get(c['id'], ('UPDATED',))[0], c)
            notes.append('MENU %s: collegata (viewer_button)' % c['name'])
    notes += apply_coaches(work, wps.country_name(country), approval, db)
    notes += apply_reserves(work, wps.country_name(country), approval, research, table)
    notes += apply_country_menu(work, country, wps.country_name(country), approval, entries, doc['competitions'])
    coaches.save(db, work / 'data_json/coaches/2627.json')
    if actions:
        ce_path.write_bytes(compile_ce.patch_text(raw_ce, doc, actions))
    return notes, built


def apply_coaches(work, country_name, approval, db):
    """Coach of every approved club: the user's name when the approval gives one (it replaces a placeholder), and the
    coach record linked to the club's record. Only the team record's coach name changes."""
    keys = keys_by_name(work, country_name)
    wanted, kits = {}, {}
    for comp in approval['competitions'].values():
        for club in comp['clubs']:
            key = keys.get(native_clubs.ascii_upper(club['name'], 16))
            if key and club.get('kitOverride'):      # colours the user gives later: {"primary": [basic, stripes, type], ...}
                kits[key] = club['kitOverride']
            if key:
                name = club.get('coachName')
                wanted[key] = (name if club.get('keepCase') else name.upper()) if name else wanted.get(key)
    notes = []
    for f in sorted((work / 'data_json/worlds/2627/teams').glob('*.json')):
        raw = f.read_bytes()
        doc = json.loads(raw)
        changed = False
        for t in doc.get('teams', []):
            key = '%d:%d' % (t['team']['country_number'], t['team']['team_ordinal'] + 1)
            for side, (basic, stripes, kind) in sorted((kits.get(key) or {}).items()):
                new = {side + '_shirt_type': kind, side + '_stripes_color': stripes, side + '_basic_color': basic,
                       side + '_shorts_color': basic, side + '_socks_color': basic}
                if any(t['team'][k] != v for k, v in new.items()):
                    t['team'].update(new)
                    changed = True
                    notes.append('DIVISA %s (%s): aggiornata' % (t['team']['team_name'], side))
            if key not in wanted:
                continue
            name, old = wanted[key], t['team']['coach_name']
            current = name[:23] if name else old
            rec = next((c for c in db['coaches'] if (c.get('current') or {}).get('club') == key), None)
            if rec is None:
                rec = next((c for c in db['coaches'] if c['name']['full'].upper().startswith(old.upper()) and old), None)
            if rec is None:
                continue
            if name and rec['name']['full'] != name:
                rec['name']['full'] = name
                rec['name']['state'] = 'V'
            if (rec.get('current') or {}).get('club') != key:
                coaches.set_current(rec, key, None, [{'ref': 'approved by the user'}], 'EMPLOYED', 'V')
            if current != old:
                t['team']['coach_name'] = current
                changed = True
                notes.append('ALLENATORE %s: %s' % (t['team']['team_name'], current))
        if changed:
            f.write_bytes(native_clubs.encode(doc))
    return notes


def movement(doc, approval, entries, actions, notes):
    """Promotion, relegation and play-off between two published leagues (the user's game rule, from the approval):
    {"upper": key, "lower": key, "direct": n, "playoff": {"upperRank", "lowerRank", "window": [MM-DD, MM-DD]}}.
    Upper next season = its ranks 1..(n_up - direct - 1) + the lower champions + the play-off winner."""
    for m in approval.get('movement') or []:
        by_key = {c.get('packet_key'): c for c in doc['competitions']}
        up, low = by_key.get(m['upper']), by_key.get(m['lower'])
        if not up or not low:
            notes.append('BLOCCATA promozione: i due campionati non sono entrambi costruiti')
            continue
        direct, po = m['direct'], m.get('playoff')
        n_up, n_low = len(up['first_edition']['entrants']), len(low['first_edition']['entrants'])
        if not po:
            top = [{'source': 'LEAGUE_RANK', 'competition': up['id'], 'from': 1, 'to': n_up - direct},
                   {'source': 'LEAGUE_RANK', 'competition': low['id'], 'from': 1, 'to': direct}]
            bottom = [{'source': 'LEAGUE_RANK', 'competition': low['id'], 'from': direct + 1, 'to': n_low},
                      {'source': 'LEAGUE_RANK', 'competition': up['id'], 'from': n_up - direct + 1, 'to': n_up}]
            for before, after in ((up, dict(up, next_entrants=top)), (low, dict(low, next_entrants=bottom))):
                if direct and before != after:
                    doc['competitions'][doc['competitions'].index(before)] = after
                    prev = actions.get(after['id'])
                    actions[after['id']] = (prev[0] if prev else 'UPDATED', after)
            notes.append('PROMOZIONE %s <-> %s: %d diretta, senza spareggio' % (up['name'], low['name'], direct))
            continue
        key = m['upper'] + ':PLAYOFF'
        old = by_key.get(key)
        used = {c['id'] for c in doc['competitions']}
        pid = old['id'] if old else next(i for i in ((up['country'] << 16) | (n << 8) | 2 for n in range(200, 256)) if i not in used)
        sources = [{'source': 'LEAGUE_RANK', 'competition': up['id'], 'from': po['upperRank'], 'to': po['upperRank']},
                   {'source': 'LEAGUE_RANK', 'competition': low['id'], 'from': po['lowerRank'], 'to': po['lowerRank']}]
        cup = {'id': pid, 'packet_key': key, 'name': (up['name'][:20] + ' PLAYOFF'), 'country': up['country'], 'type': 1,
               'source': 'game rule approved by the user: upper stays at %d clubs' % n_up,
               'match': dict(up['match']), 'phases': [{'kind': 'KNOCKOUT', 'pairing': 'LISTED',
                                                     'match': {'legs': 2, 'extra_time': 1, 'penalties': 1},
                                                     'window': {'first': po['window'][0], 'last': po['window'][1],
                                                                'weekdays': 'SAT,SUN', 'rest': 3}}],
               'expiry': {'date': '06-30', 'year_offset': 0},     # played after the leagues end, closed before they restart
               'first_edition': {'year': up['first_edition']['year'] + 1, 'from_sources': True}, 'next_entrants': sources}
        upper_next = [{'source': 'LEAGUE_RANK', 'competition': up['id'], 'from': 1, 'to': n_up - direct - 1},
                      {'source': 'LEAGUE_RANK', 'competition': low['id'], 'from': 1, 'to': direct},
                      {'source': 'CUP_WINNER', 'competition': pid}]
        lower_next = [{'source': 'LEAGUE_RANK', 'competition': low['id'], 'from': direct + 2, 'to': n_low},
                      {'source': 'LEAGUE_RANK', 'competition': up['id'], 'from': n_up - direct + 1, 'to': n_up},
                      {'source': 'CUP_RUNNER_UP', 'competition': pid}]
        if old and 'viewer_button' in old:
            cup['viewer_button'] = old['viewer_button']
        wanted = [(up, dict(up, next_entrants=upper_next)), (low, dict(low, next_entrants=lower_next)), (old, cup)]
        for before, after in wanted:
            if before == after:
                continue
            if before is None:
                doc['competitions'].append(after)
                actions[after['id']] = ('ADDED', after)
            else:
                doc['competitions'][doc['competitions'].index(before)] = after
                prev = actions.get(after['id'])
                actions[after['id']] = (prev[0] if prev else 'UPDATED', after)
        notes.append('PROMOZIONE %s <-> %s: %d diretta, spareggio %d-a contro %d-a (id %d)' % (
            up['name'], low['name'], direct, po['upperRank'], po['lowerRank'], pid))


def knockout_phases(count, rounds, pairing):
    """One KNOCKOUT phase a round. A round where clubs come in is drawn, the others follow the bracket.
    A play-off (count = the clubs, no "enter") gives byes to the best to reach a power of two."""
    size = 1
    while size < count:
        size *= 2
    phases = []
    for i, r in enumerate(rounds):
        kind = pairing if i == 0 else ('DRAW' if r.get('enter') else 'BRACKET')
        phase = {'kind': 'KNOCKOUT', 'pairing': kind,
                 'match': {'legs': r['legs'], 'extra_time': r.get('extra_time', 1), 'penalties': 1},
                 'window': {'first': r['first'][5:], 'last': r['last'][5:], 'weekdays': 'MON,TUE,WED,THU,FRI,SAT,SUN',
                            'rest': 1}}   # the dates are the ones asked for: only a same-day clash moves them
        if r.get('away_goals'):
            phase['match']['away_goals'] = 1
        if kind != 'LISTED':
            phase['higher_home'] = 1      # the engine needs it for drawn rounds: the better seed hosts
        if i == 0 and size != count and not r.get('enter'):
            phase['byes'] = size - count
        phases.append(phase)
    return phases


def can_finish(through, rest, turns):
    """Can `through` clubs in the draw and `rest` still to come in reach one winner in `turns` rounds?"""
    if not rest and through == 1:
        return True
    if turns <= 0:
        return False
    return any((through + j) >= 2 and not (through + j) % 2 and can_finish((through + j) // 2, rest - j, turns - 1)
               for j in range(rest + 1))


def round_count(count):
    n, size = 0, 1
    while size < count:
        size, n = size * 2, n + 1
    return n


def knockouts(doc, approval, entries, keys, actions, notes):
    """Cups and supercups (approval "cups") and a league's own play-off (approval "playoffs"): knockout
    competitions of the CE, built from the answers. -> how many were built."""
    by_key = {c.get('packet_key'): c for c in doc['competitions']}
    built = 0

    def publish(key, name, country, source, phases, first, next_entrants, expiry, match, yellows=0):
        old = by_key.get(key)
        used = {c['id'] for c in doc['competitions']}
        ident = old['id'] if old else next(i for i in ((country << 16) | (n << 8) | 2 for n in range(200, 256)) if i not in used)
        for s in next_entrants:
            if s.get('competition') == 'SELF':
                s['competition'] = ident
        cup = {'id': ident, 'packet_key': key, 'name': name[:31], 'country': country, 'type': 1, 'source': source,
               'match': dict(match, provenance='GAME_TEMPLATE', discipline=0), 'phases': phases, 'expiry': expiry,
               'first_edition': first, 'next_entrants': next_entrants}
        if yellows:                   # one match out every `yellows` cautions, for the whole competition
            cup['match']['discipline'] = 1
            cup['player_discipline'] = {'red_matches': 1, 'resets': [], 'rules': [
                {'phases': [1, len(phases)], 'thresholds': [yellows * i for i in range(1, 7) if yellows * i <= 20]}]}
        if old and 'viewer_button' in old:
            cup['viewer_button'] = old['viewer_button']
        if old is None:
            doc['competitions'].append(cup)
            actions[ident] = ('ADDED', cup)
        elif old != cup:
            doc['competitions'][doc['competitions'].index(old)] = cup
            actions[ident] = ('UPDATED', cup)
        by_key[key] = cup
        notes.append('COMPETIZIONE %s: id %d, %d turni' % (cup['name'], ident, len(phases)))

    for key, c in sorted((approval.get('cups') or {}).items(), key=lambda kv: kv[1]['kind'] != 'cup'):
        entry = entries.get(key)
        ids = [keys.get(native_clubs.ascii_upper(n, 16)) for n in c['clubs']]
        if not entry or None in ids:
            notes.append('BLOCCATA %s: %s' % (key, 'squadre non inserite: ' + ', '.join(
                n for n, i in zip(c['clubs'], ids) if not i) if entry else 'identita non revisionata'))
            continue
        league, cup = by_key.get(c.get('league')), by_key.get(c.get('cup'))
        join = {n: i for i, r in enumerate(c['rounds']) for n in r.get('enter') or []}
        following, missing = [], []
        if c['kind'] == 'supercup' and league and cup:
            champion = {'source': 'LEAGUE_RANK', 'competition': league['id'], 'from': 1, 'to': 1}
            winner = {'source': 'CUP_WINNER', 'competition': cup['id']}
            if c.get('double') == 'cup':      # champion v cup winner, or v the cup runner-up
                following = [champion, dict(winner, else_next=True)]
            else:                             # cup winner v champion, or v the league runner-up
                following = [winner, dict(champion, reallocate=True)]
        elif c['kind'] == 'supercup':
            following = [{'source': 'LISTED', 'count': len(ids), 'clubs': ids}]
        else:
            for i, r in enumerate(c['rounds']):
                for q in r.get('next') or []:
                    if q['type'] in ('same', 'fixed'):
                        same = [keys[native_clubs.ascii_upper(n, 16)] for n in q.get('clubs') or r['enter']]
                        s = {'source': 'LISTED', 'count': len(same), 'clubs': same}
                    else:
                        source = by_key.get(q.get('league') or q.get('cup'))
                        if not source:
                            missing.append(q.get('league') or q.get('cup'))
                            continue
                        if q['type'] == 'members':
                            s = {'source': 'LEAGUE_MEMBERS', 'competition': source['id'], 'skip_qualified': True}
                        elif q['type'] == 'rank':
                            s = {'source': 'LEAGUE_RANK', 'competition': source['id'], 'from': q['from'],
                                 'to': q['to'], 'reallocate': True}
                        else:
                            s = {'source': 'CUP_WINNER', 'competition': source['id']}
                    if i:
                        s['join_phase'] = i
                    following.append(s)
        if c['kind'] == 'cup':      # fixed places first: a table position then moves down past them
            order = ('LISTED', 'LEAGUE_MEMBERS', 'CUP_WINNER', 'LEAGUE_RANK')
            following.sort(key=lambda s: order.index(s['source']))
        if missing:
            notes.append('BLOCCATA %s: le qualificazioni usano competizioni non costruite: %s' % (key, ', '.join(missing)))
            continue
        entrants = []
        for name_, ident in zip(c['clubs'], ids):
            e = {'club': ident, 'source': 'VERIFIED'}
            if join.get(name_):
                e['join_phase'] = join[name_]
            entrants.append(e)
        year, month, day = (int(x) for x in c['rounds'][0]['first'].split('-'))
        publish(key, entry['name'].upper(), int(ids[0].split(':')[0]), 'answers given to the inserter',
                knockout_phases(len(ids), c['rounds'], 'LISTED' if c['kind'] == 'supercup' else 'DRAW'),
                {'year': year, 'entrants': entrants}, following,
                {'date': '%02d-%02d' % (month, max(1, day - 1)), 'year_offset': 1}, c['match'], c.get('yellows') or 0)
        built += 1
    for key, p in (approval.get('playoffs') or {}).items():
        league = by_key.get(key)
        if not league:
            notes.append('BLOCCATI i playoff di %s: il campionato non e costruito' % key)
            continue
        end = date.fromisoformat(p['rounds'][-1]['last']) + timedelta(days=10)
        publish(key + ':TITLE_PLAYOFF', league['name'][:23] + ' PLAYOFF', league['country'],
                'play-off of the league, answers given to the inserter', knockout_phases(p['teams'], p['rounds'], 'DRAW'),
                {'year': int(p['rounds'][0]['first'][:4]), 'from_sources': True},
                [{'source': 'LEAGUE_RANK', 'competition': league['id'], 'from': 1, 'to': p['teams']}],
                {'date': end.strftime('%m-%d'), 'year_offset': 0}, p['match'])
        built += 1
    return built


def person(name):
    """A player's name as a set of words: "CHIEM SAMNANG" and "Samnang Chiem" are the same person."""
    return frozenset(native_clubs.ascii_upper(name, 40).split())


def apply_reserves(work, country_name, approval, research, table):
    """Reserves (places 17..30) for approved clubs that already had only their 16 ("reserves": squad source): the
    research players not among the 16, with a representable nationality, up to 14. The 16 are not touched."""
    keys = keys_by_name(work, country_name)
    wanted = {keys[k]: club for comp in approval['competitions'].values() for club in comp['clubs']
              if club.get('reserves') for k in [native_clubs.ascii_upper(club['name'], 16)] if k in keys}
    notes = []
    for f in sorted((work / 'data_json/worlds/2627/teams').glob('*.json')):
        doc = json.loads(f.read_text(encoding='utf-8'))
        entries = []
        for t in doc.get('teams', []):
            club = wanted.get('%d:%d' % (t['team']['country_number'], t['team']['team_ordinal'] + 1))
            if not club:
                continue
            xp = work / 'data_json/worlds/2627/squad_extras' / f.name
            have = json.loads(xp.read_text(encoding='utf-8'))['teams'] if xp.exists() else []
            if any(e['uuid'] == t['uuid'] and e['extra_players'] for e in have):
                continue                                   # already has reserves: never rebuilt
            base = [person(p['player_name']) for p in t['players']]
            rest = []
            for p in research.squad(club['reserves']):
                words = person(p['name'])
                if words and not any(words <= b or b <= words for b in base) and words not in [person(x['name']) for x in rest]:
                    rest.append(p)
            extra, why = native_clubs.build_extras(uuid.UUID(t['uuid']), rest, {p['shirt_number'] for p in t['players']}, table)
            if extra:
                entries.append({'uuid': t['uuid'], 'checksum': t['checksum'], 'team': {
                    'country_number': t['team']['country_number'], 'team_ordinal': t['team']['team_ordinal'],
                    'team_name': t['team']['team_name']}, 'extra_players': extra})
                notes.append('RISERVE %s: %d aggiunte (%d candidati non inseriti)' % (t['team']['team_name'], len(extra), len(why)))
        if entries:
            path, xdoc = native_clubs.upsert_extras('2627', f, doc, entries, work / 'data_json/worlds/2627/squad_extras')
            path.write_bytes(native_clubs.encode(xdoc))
    return notes


def apply_country_menu(work, country, country_name, approval, entries, ce_defs=()):
    """A country new to the game becomes selectable: the manifest describes it (name, FIFA code, continent list,
    divisions) and every club of a published league carries its division number. Countries the game already has (no
    manifest file of their own) are left alone. Divisions = the approved leagues, in the order of the approval."""
    mp = work / 'data_json/worlds/2627/competitions/team_files.json'
    if not mp.is_file():
        return []
    manifest = json.loads(mp.read_text(encoding='utf-8'))
    own = next((e for e in manifest['files'] if 'country' not in e and
                native_clubs.norm_country(e['name']) == native_clubs.norm_country(country_name)), None)
    if not own:
        return []
    fifa = json.loads((work / 'data_json/worlds/2627/rankings/fifa_nations.json').read_text(encoding='utf-8'))['records']
    region = next((r['teamFile'] for r in fifa if r['code'] == country), None)
    keys = keys_by_name(work, country_name)
    leagues = [(k, c) for k, c in approval['competitions'].items()
               if (entries.get(k) or {}).get('category') == 'LEAGUE_DIVISION']
    if not leagues or region not in range(80, 86):
        return []
    division = {}
    divisions = []
    for index, (key, comp) in enumerate(leagues):
        for club in comp['clubs']:
            k = keys.get(native_clubs.ascii_upper(club['name'], 16))
            if k:
                division.setdefault(k, index)
        words = native_clubs.ascii_upper(entries[key]['name'], 60).split()      # "CAMBODIAN LEAGUE 2" -> "LEAGUE 2"
        if len(words) > 1 and words[0].startswith(native_clubs.ascii_upper(country_name, 6)):
            words = words[1:]
        division_row = {'name': ' '.join(words)[:23], 'clubs': len(comp['clubs'])}
        defined = next((d['id'] for d in ce_defs if d.get('packet_key') == key), None)
        if defined:                      # the row opens this CE competition: calendar, scorers, rules
            division_row['competition'] = defined
        divisions.append(division_row)
    notes = []
    wanted = dict(own, display=native_clubs.ascii_upper(country_name, 16), fifa=country, region=region, confed=0,
                  divisions=divisions)
    if wanted != own:
        manifest['files'][manifest['files'].index(own)] = wanted
        mp.write_bytes(native_clubs.encode(manifest))
        notes.append('MENU %s: paese selezionabile (continente %d, %d serie)' % (wanted['display'], region, len(divisions)))
    for f in sorted((work / 'data_json/worlds/2627/teams').glob('*.json')):
        doc = json.loads(f.read_text(encoding='utf-8'))
        changed = False
        for t in doc.get('teams', []):
            k = '%d:%d' % (t['team']['country_number'], t['team']['team_ordinal'] + 1)
            if k in division and t['team']['league'] != division[k]:
                t['team']['league'] = division[k]
                changed = True
        if changed:
            f.write_bytes(native_clubs.encode(doc))
            notes.append('MENU %s: serie assegnate ai club' % f.name)
    return notes


def changed_files(work, root=ROOT):
    out = {}
    for f in (work / 'data_json').rglob('*.json'):
        rel = f.relative_to(work)
        if '.compiler_backups' in rel.parts:
            continue
        real = root / rel
        if not real.exists() or real.read_bytes() != f.read_bytes():
            out[rel.as_posix()] = f.read_bytes()
    return out


def run(country, apply=False, years=2, root=ROOT):
    """-> report lines. apply=True copies into the repository only after the CE gate accepts the new definitions."""
    with tempfile.TemporaryDirectory(prefix='swos_evidence_') as td:
        work = Path(td)
        notes, built = build(country, work, root)
        if not built:
            return notes + ['ESITO %s: nessuna competizione costruita, nessuna scrittura' % country]
        files = changed_files(work, root)
        if not files:
            return notes + ['ESITO %s: gia inserito, nessuna modifica' % country]
        world = {k[len('data_json/worlds/2627/'):]: v for k, v in files.items() if k.startswith('data_json/worlds/2627/')}
        report = gate.run(world, years=years)
        ce = world.get('competitions/ce_competitions.json') or (root / 'data_json/worlds/2627/competitions/ce_competitions.json').read_bytes()
        ids = {c['id'] for c in json.loads(ce)['competitions']
               if str(c.get('packet_key', '')).startswith('2627:%s:' % country)}
        verdicts = {i: gate.verdict(report, i, years) for i in ids} if report.get('ok') else {}
        # a cup, supercup or play-off that never starts its second edition has qualifications that do not add up
        for c in json.loads(ce)['competitions']:
            if c['id'] in verdicts and c.get('type') == 1 and years >= 2 and 'editions=1,' in verdicts[c['id']]:
                verdicts[c['id']] = 'BLOCCATA_DAL_SECONDO_ANNO'
                notes.append('QUALIFICAZIONI id %d: dal secondo anno non ci sono le squadre giuste, ricontrollale' % c['id'])
        notes += ['VERIFICA MOTORE id %d: %s' % kv for kv in sorted(verdicts.items())]
        if not report.get('ok') or any(not v.startswith('CE_PASS') for v in verdicts.values()):
            notes += ['NON GIOCATA id %d: controlla le DATE (una squadra ha gia una altra partita quel giorno)' % i
                      for i, v in sorted(verdicts.items()) if v.startswith('NOT_')]
            return notes + ['ESITO %s: VERIFICA NON SUPERATA (%s), nessuna scrittura' % (country, report.get('error') or 'competizione non accettata')]
        if not apply:
            return notes + ['ESITO %s: verificato, sola lettura (%d file cambierebbero)' % (country, len(files))]
        for rel, data in files.items():
            dst = root / rel
            dst.parent.mkdir(parents=True, exist_ok=True)
            tmp = dst.with_suffix('.tmp')
            tmp.write_bytes(data)
            tmp.replace(dst)
        return notes + ['ESITO %s: INSERITO (%d file scritti)' % (country, len(files))]
