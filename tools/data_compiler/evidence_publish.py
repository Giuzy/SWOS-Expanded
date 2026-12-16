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
import country_data
import country_operational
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


PLACEHOLDERS = {}      # placeholder coach name -> the club it was given to in this run


def approval_path(country, world='2627', root=None):
    return Path(root or ROOT) / 'docs/competition_research/approvals' / world / (country + '.json')


def load_approval(country, root=None):
    return country_operational.approval(root or ROOT, country)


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
        self.source_sections = {name: country_operational.section(root, country, '2627', name)
                                for name in ('dossier', 'evidenceLinks', 'clubCandidates')}
        dossier = self.source_sections['dossier']['data']
        self.audits = (dossier or {}).get('pilotResearchAudits', [])
        links = self.source_sections['evidenceLinks']['data']
        self.frozen_evidence = {'dossier': dossier, 'links': (links or {}).get('links', [])}
        imported = self.source_sections['clubCandidates']['data']
        self.imported = {c['name']: c for c in imported['clubs']} if imported is not None else {}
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

    def assert_sources(self, root, country):
        """Reject changed evidence before persisting a new explicit operator answer."""
        for name, previous in self.source_sections.items():
            if country_data.read_section(root, country, '2627', name) != previous:
                raise ValueError('Research source changed during operator review: ' + name)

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


def kit_of(research, club, provisional, notes, name, given=False):
    row = research.kits.get(club) if club else None
    out = []
    for i, side in enumerate(('home', 'away')):
        t = (row or {}).get(side)
        if t is None:
            if not provisional:
                return None
            t = [PROVISIONAL_KIT[i]['basic'], PROVISIONAL_KIT[i]['stripes'], PROVISIONAL_KIT[i]['shirt_type']]
            if not given:    # "given": the approval supplies both kits, nothing provisional remains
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
    kit = kit_of(research, club.get('kit'), provisional or bool(over), notes, name, bool(club.get('kits')))
    if kit:
        for side, (basic, stripes, kind) in over.items():
            kit[side] = {'basic': basic, 'stripes': stripes, 'shirt_type': kind, 'shorts': basic, 'socks': basic}
    if club.get('kits'):            # both kits given by the approval ("clubDetails")
        kit = club['kits']
    appointment = research.appointments.get(club.get('coach') or '')
    coach_name = club.get('coachName') or (appointment['coachNameRef'] if appointment else None)
    if not coach_name or not native_clubs.ascii_upper(coach_name, 22):
        if not provisional and 'coach' not in club:             # asked and left empty = placeholder accepted
            notes.append('BLOCCATO %s: allenatore assente' % name)
            return None
        notes.append('PROVVISORIO %s: allenatore %s' % (name, 'non scrivibile in alfabeto latino (%s)' % coach_name if coach_name else 'assente'))
        coach_name = 'COACH TBD ' + native_clubs.file_stem(name).replace('_', ' ')[:10]
        # "Deportivo Lute" and "Deportivo Anba" share the first ten letters: the placeholder of another club is not ours
        stem, extra = native_clubs.file_stem(name).split('_'), 1
        while PLACEHOLDERS.get((id(db), coach_name), key) != key or any(
                c['name']['full'] == coach_name and (c.get('current') or {}).get('club') not in (None, key)
                for c in db['coaches']):
            extra += 1
            coach_name = 'COACH TBD %s%s' % (stem[-1][:10], '' if extra == 2 else extra)
        PLACEHOLDERS[(id(db), coach_name)] = key
    if not kit:
        notes.append('BLOCCATO %s: divisa assente' % name)
        return None
    # a placeholder is derived from the club name: a new run reuses it instead of adding one more record
    rec = next((c for c in db['coaches'] if c['name']['full'] == coach_name
                and (c.get('current') or {}).get('club') in (None, key)), None)         if coach_name.startswith('COACH TBD ') else None
    if rec is None:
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


def archive_managers(approval, root):
    """approval["coachArchives"]: {files: [club archives .json.gz], aliases: {game name: archive name}}.
    -> {game name: manager} only where the archive shows a manager for that very club."""
    import gzip
    import unicodedata
    rule = approval.get('coachArchives')
    if not rule:
        return {}

    def norm(text):
        text = unicodedata.normalize('NFKD', text).encode('ascii', 'ignore').decode().lower()
        return ''.join(c for c in text if c.isalnum())

    wanted = {}
    for club in (approval.get('identities') or {}).get('secondTier') or []:
        wanted[norm(club['name'])] = wanted[norm(club['sourceLabel'])] = club['name']
    for game, other in (rule.get('aliases') or {}).items():
        wanted[norm(other)] = game
    out = {}
    for name in rule['files']:
        data = json.load(gzip.open(root / name, 'rt', encoding='utf-8'))
        managers = {c['clubUid']: c for c in data.get('coaches') or [] if c.get('role') == 'Manager'}
        for comp in data.get('competitions') or []:
            for club in comp.get('clubs') or []:
                game, coach = wanted.get(norm(club['name'])), managers.get(club['uid'])
                if game and coach:      # the page address carries the person's name without the nationality
                    person = coach['sourceUrl'].rstrip('/').rsplit('/', 1)[-1].split('-', 1)[-1].replace('-', ' ')
                    out[game] = native_clubs.ascii_upper(person, 22)
    return out


def placeholder_coaches(work, country, country_name, managers, db, notes):
    """A club already in the game keeps its record: only a missing coach (placeholder) is filled. -> filled"""
    filled = []
    for f in sorted((work / 'data_json/worlds/2627/teams').glob('*.json')):
        doc = json.loads(f.read_text(encoding='utf-8'))
        if native_clubs.norm_country(doc.get('country_name')) != native_clubs.norm_country(country_name):
            continue
        dirty = False
        for t in doc['teams']:
            team = t['team']
            old, new = team.get('coach_name') or '', managers.get(team['team_name'])
            if new and (old.startswith('COACH TBD ') or old == country_name.upper() or not old):
                team['coach_name'] = new
                coaches.ensure(db, new, None, club_key='2627:%s:CLUB:%s' % (
                    country, native_clubs.file_stem(team['team_name'])))
                filled.append(team['team_name'])
                dirty = True
        if dirty:
            f.write_bytes(native_clubs.encode(doc))
    if filled:
        notes.append('ALLENATORI %s: %d completati dagli archivi (%s)' % (country, len(filled), ', '.join(filled)))
    return len(filled)


def derive_native_divisions(approval, leagues, rows, number):
    """Derive missing technical expansion inputs from an already approved native
    league spec and exact verified movement facts. Never authorize a competition,
    infer a branch, or replace explicit newDivision/newDivisions decisions.
    """
    from copy import deepcopy
    if not approval or approval.get('catalogueOnly') or not approval.get('nativeLeagues'):
        return approval
    explicit = approval.get('newDivisions') or ([approval['newDivision']] if approval.get('newDivision') else [])
    pending = []
    for spec in approval['nativeLeagues']:
        family = [l for l in leagues['leagues'] if l['id'] == spec['row'] and
                  l['comp']['team_number'] == number and l['comp']['type'] == 0]
        if len(family) != 1:
            raise ValueError('nativeLeagues: missing or ambiguous family '+str(spec['row']))
        family = family[0]
        div = spec.get('division', 0)
        cid = family['comp']['comp_id']
        if type(div) is not int or not 0 <= div < 16:
            raise ValueError('nativeLeagues: invalid division')
        if div < len(family['divisions']) or any((x['country'],x['compId'],x['division']) ==
                                               (number,cid,div) for x in explicit):
            continue
        pending.append((cid, div, family, spec))
    if not pending:
        return approval
    result = deepcopy(approval)
    additions = deepcopy(explicit)
    def verified_move(family, div):
        matches = [r for r in rows if r.get('world') == '2627' and
                   r.get('technicalIdentity') == {'world':'2627','country':approval['country'],
                     'category':'LEAGUE_DIVISION','id':family['id'],'detail':'div'+str(div+1)}]
        if len(matches) != 1:
            raise ValueError('newDivision: missing/ambiguous reviewed row '+family['id']+' div'+str(div+1))
        row = matches[0]
        if row.get('conflicts'):
            raise ValueError('newDivision: unresolved matrix conflict')
        state = row.get('operationalFields', row.get('fields',{}))
        packet = row.get('sportCompilerInput') or {}
        selector = {'country':number,'compId':family['comp']['comp_id'],'division':div}
        fields = packet.get('fields') or {}
        move = fields.get('movement')
        valid_packet = (packet.get('schema') == 1 and packet.get('scope') == 'REVIEWED_CE_SPORT_FIELDS' and
                packet.get('world') == '2627' and packet.get('identity') == row['technicalIdentity'] and
                packet.get('selector') == selector and (packet.get('verification') or {}).get('movement') == 'V' and
                isinstance((packet.get('sources') or {}).get('movement'),str) and bool(packet['sources']['movement'].strip()))
        if not packet:
            audit = row.get('pilotResearchAudit') or {}
            valid_packet = (not row.get('pilotResearchAudits') and audit.get('world')=='2627' and
                            audit.get('country')==approval['country'] and audit.get('category')=='LEAGUE_DIVISION' and
                            audit.get('season') in ('2026','2026/27') and
                            (audit.get('fields') or {}).get('movement')=='V' and
                            isinstance(audit.get('sources'),list) and any(isinstance(u,str) and u.startswith(('https://','http://')) for u in audit['sources']))
            move = audit.get('movement')
        if (state.get('movement') != 'V' or not valid_packet or
                not isinstance(move,dict) or set(move) != {'promoted','relegated'} or
                any(type(v) is not int or v < 0 for v in move.values()) or
                any(k in fields for k in ('parallelLevel','playout','finals')) or row.get('familyCompilerInput')):
            raise ValueError('newDivision: exact simple movement V missing for '+family['id']+' div'+str(div+1))
        return row, move
    derived = []
    for cid, div, family, spec in sorted(pending, key=lambda x:(x[0],x[1])):
        present = len(family['divisions'])
        earlier = sorted(x['division'] for x in additions if (x['country'],x['compId']) == (number,cid)
                         and present <= x['division'] < div)
        if earlier != list(range(present,div)) or not div:
            raise ValueError('newDivision: non-contiguous expansion '+family['id'])
        row, move = verified_move(family, div)
        _, above = verified_move(family, div-1)
        if not move['promoted'] or move['promoted'] != above['relegated']:
            raise ValueError('newDivision: unbalanced direct movement '+family['id'])
        state = row.get('operationalFields',row.get('fields',{}))
        if state.get('name') != 'V' or state.get('participants') != 'V':
            raise ValueError('newDivision: name/participants not V '+family['id'])
        start = spec['start']
        if start.get('year') != 2026 or start.get('cutoff') != '2026-07-01':
            raise ValueError('newDivision: incorrect START edition')
        if isinstance(start.get('names'),dict):
            clubs = list(start['names'].values())
        elif start.get('kind') == 'groups_listed' and isinstance(start.get('groups'),dict):
            clubs = [name for group in start['groups'].values() for name in group]
        else:
            raise ValueError('newDivision: explicit START club membership missing')
        if not 2 <= len(clubs) <= 128 or any(not isinstance(n,str) or not n.strip() for n in clubs) or len({n.casefold().strip() for n in clubs}) != len(clubs):
            raise ValueError('newDivision: incomplete or duplicate START club list')
        names = spec.get('nativeNames')
        if names is None:
            name = row.get('name')
            if not isinstance(name,str) or not name.isascii() or not 1 <= len(name) <= 16:
                raise ValueError('newDivision: explicit native display names required')
            names = [name.upper(), name.upper()]
        if not isinstance(names,list) or len(names) != 2 or any(not isinstance(n,str) or not n.strip() for n in names):
            raise ValueError('newDivision: invalid native display names')
        calendar = spec.get('calendar')
        required = {'first_match','last_match','last_match_year_offset','match_weekdays','extra_weekdays','min_rest_days'}
        if not isinstance(calendar,dict) or not required <= set(calendar):
            raise ValueError('newDivision: explicit calendar incomplete')
        if not isinstance(spec.get('definition'),dict) or not {'match','table','phases','expiry'} <= set(spec['definition']):
            raise ValueError('newDivision: explicit CE definition incomplete')
        derived.append((cid,div,move['relegated']))
        additions.append({'country':number,'compId':cid,'division':div,'clubs':clubs,
                          'promoted':move['promoted'],'upperRelegated':above['relegated'],
                          'name':deepcopy(names),'row':deepcopy(calendar)})
    for cid,div,down in derived:
        lower = [x for x in additions if (x['country'],x['compId'],x['division'])==(number,cid,div+1)]
        pools = result.get('bottomPools') or ([result['bottomPool']] if result.get('bottomPool') else [])
        reserve = [x for x in pools if (x['country'],x['compId'],x['division'])==(number,cid,div)]
        if lower and reserve or len(lower)>1 or len(reserve)>1:
            raise ValueError('newDivision: ambiguous lower destination')
        if lower and lower[0]['upperRelegated']!=down or reserve and reserve[0]['direct']!=down:
            raise ValueError('newDivision: inconsistent lower movement')
        if down and not (lower or reserve):
            raise ValueError('newDivision: approved lower destination missing')
    owners = {}
    for nd in additions:
        for name in nd['clubs']:
            key = (nd['country'],name.casefold().strip())
            target = (nd['compId'],nd['division'])
            if key in owners and owners[key]!=target:
                raise ValueError('newDivision: club belongs to multiple divisions '+name)
            owners[key]=target
    result.pop('newDivision',None)
    result['newDivisions'] = sorted(additions,key=lambda x:(x['country'],x['compId'],x['division']))
    return result


def new_divisions(approval):
    """"newDivision" (one) or "newDivisions" (several, in division order)."""
    return approval.get('newDivisions') or ([approval['newDivision']] if approval.get('newDivision') else [])


def native_in_build(approval):
    """A family whose divisions are all CE definitions: a new division must come with its definition."""
    return bool(approval.get('areaExchange') or approval.get('nativeLeagues') and new_divisions(approval))


def register_test_clubs(work, approval, keys, notes):
    """The approval's "testClubs": outside every league (division 4) and listed in test_clubs.json as real clubs with
    TEST players, so the engine gives them a roster and their matches are really played."""
    nds = new_divisions(approval)
    members = {keys.get(native_clubs.ascii_upper(n, 16)) or keys.get(n) for nd in nds for n in nd['clubs']}
    outside = max(nd['division'] for nd in nds) + 1 if nds else max(4, len((approval.get('catalogueFamily') or {}).get('divisions', [])))
    wanted = {keys.get(native_clubs.ascii_upper(n, 16)) or keys.get(n)
              for n in approval.get('testClubs') or []} - {None} - members
    if not wanted:
        return 0
    manifest = json.loads((work / 'data_json/worlds/2627/competitions/team_files.json').read_text(encoding='utf-8'))
    segments = {e['number']: e['country'] for e in manifest.get('files', []) if 'country' in e}
    for f in sorted((work / 'data_json/worlds/2627/teams').glob('*.json')):
        doc = json.loads(f.read_text(encoding='utf-8'))
        changed = False
        for t in doc.get('teams', []):
            number, ordinal = t['team']['country_number'], t['team']['team_ordinal']
            if number in segments:                     # clubs past slot 255 of their country
                number, ordinal = segments[number], 256 + ordinal
            if '%d:%d' % (number, ordinal + 1) in wanted and t['team']['league'] != outside:
                t['team']['league'] = outside
                changed = True
        if changed:
            f.write_bytes(native_clubs.encode(doc))
    path = work / 'data_json/worlds/2627/competitions/test_clubs.json'
    raw = path.read_bytes().decode('utf-8')
    have = json.loads(raw).get('real_clubs_with_test_players') or []
    missing = sorted(wanted - set(have) - set(json.loads(raw).get('clubs') or []))
    if missing:          # only that list changes: the rest of the hand-written file stays as it is
        text, n = re.subn(r'("real_clubs_with_test_players"\s*:\s*)\[[^\]]*\]',
                          lambda m: m.group(1) + json.dumps(have + missing), raw)
        if n != 1:
            notes.append('BLOCCATO test_clubs.json: elenco real_clubs_with_test_players non trovato')
            return 0
        path.write_bytes(text.encode('utf-8'))
        notes.append('CLUB REALI CON GIOCATORI TEST: %d aggiunti a test_clubs.json (%s)' % (len(missing), ', '.join(missing)))
        return len(missing)
    return 0


def new_division(work, approval, keys, notes):
    return sum(one_division(work, nd, approval, keys, notes) for nd in new_divisions(approval))


def one_division(work, nd, approval, keys, notes):
    """One more played division under the league's last one (approval "newDivision": {country, compId, division,
    clubs, promoted, upperRelegated, name, from_row_fields{calendar fields of the new row}}). Clubs that were in the
    reserve pool of the division above leave the pool (their records are written like every new club), and the
    division above relegates "upperRelegated" clubs into the new one. Repeatable. -> changes"""
    import definition_publish as dp
    import publish_files
    country, comp_id, division = nd['country'], nd['compId'], nd['division']
    base = work / 'data_json/worlds/2627'
    members = {keys.get(native_clubs.ascii_upper(n, 16)) or keys.get(n) for n in nd['clubs']}
    if None in members or len(members) != len(nd['clubs']):
        raise ValueError('newDivision: squadre mancanti ' + ', '.join(
            n for n in nd['clubs'] if not (keys.get(native_clubs.ascii_upper(n, 16)) or keys.get(n))))
    changed = 0
    manifest = json.loads((base / 'competitions/team_files.json').read_text(encoding='utf-8'))
    segments = {e['number']: e['country'] for e in manifest.get('files', []) if 'country' in e}
    for f in sorted((base / 'teams').glob('*.json')):
        doc = json.loads(f.read_text(encoding='utf-8'))
        dirty = False
        for t in doc.get('teams', []):
            number, ordinal = t['team']['country_number'], t['team']['team_ordinal']
            key = '%d:%d' % ((segments[number], 257 + ordinal) if number in segments else (number, ordinal + 1))
            if key in members and t['team']['league'] != division:
                t['team']['league'] = division
                dirty, changed = True, changed + 1
        if dirty:
            f.write_bytes(native_clubs.encode(doc))
    # the reserve pool of the division above
    path = base / 'competitions/bottom_pools.json'
    pools = json.loads(path.read_text(encoding='utf-8'))
    names = {native_clubs.ascii_upper(n, 16) for n in nd['clubs']}
    before = list(pools['clubs'])
    from_above = any(c['country'] == country and c['home_pyramid_division'] == division - 1
                     and native_clubs.ascii_upper(c['name'], 16) in names for c in pools['clubs'])
    gone = {c['key'] for c in pools['clubs'] if c['country'] == country
            and c['home_pyramid_division'] in (division - 1, 15)      # 15: reserved identity, no pyramid yet
            and native_clubs.ascii_upper(c['name'], 16) in names}
    if gone:
        pools['clubs'] = [c for c in pools['clubs'] if c['key'] not in gone]
        for entry in pools['countries']:
            if entry['country'] == country and from_above:
                entry['pyramids'] = [y for y in entry['pyramids']
                                     if (y.get('comp_id'), y.get('division')) != (comp_id, division - 1)]
        path.write_bytes(publish_files.encode(pools))
        changed += len(gone)
        moved = {c: keys.get(native_clubs.ascii_upper(n, 16)) for n, c in
                 ((n, k) for k in gone for n in nd['clubs']
                  if any(native_clubs.ascii_upper(n, 16) == native_clubs.ascii_upper(old['name'], 16) and old['key'] == k
                         for old in nd.setdefault('_pool_before', before))) }
        ce_path = base / 'competitions/ce_competitions.json'      # the competitions that named the pool identity
        text = ce_path.read_bytes().decode('utf-8')
        for old, new in moved.items():
            text = text.replace('"%s"' % old, '"%s"' % new)
        ce_path.write_bytes(text.encode('utf-8'))
    # leagues.json
    path = base / 'competitions/leagues.json'
    raw = path.read_bytes()
    data = json.loads(raw)
    def family(x):
        return (x['comp']['team_number'], x['comp']['comp_id'])
    row = next(x for x in data['leagues'] if family(x) == (country, comp_id))
    if row['divisions_count'] == division:
        divisions = [dict(d) for d in row['divisions']]
        divisions[division - 1]['relegated'] = nd['upperRelegated']
        divisions.append({'teams': len(members), 'promoted': nd['promoted'], 'promoted_po': 0, 'relegated': 0,
                          'relegated_po': 0, 'qualifier_link_offset': 0})
        new = dict(row, divisions_count=division + 1, divisions=divisions, name=list(row['name']) + list(nd['name']))
        path.write_bytes(dp.render_array_update(raw, data, {family(row): new}, family))
        changed += 1
    # league_calendar.json: no pool under the division above, one row for the new division
    division_rows(work, country, comp_id, notes)
    path = base / 'competitions/league_calendar.json'
    raw = path.read_bytes()
    cal = json.loads(raw)
    rows = {x.get('division'): x for x in cal['leagues'] if (x.get('team_number'), x.get('comp_id')) == (country, comp_id)}
    above = rows[division - 1]
    if 'pool' in above and from_above:
        new = {k: v for k, v in above.items() if k != 'pool'}
        path.write_bytes(dp.render_array_update(raw, cal, {dp.selector(new): new}, dp.selector))
        changed += 1
    if division not in rows:
        new = {k: v for k, v in above.items() if k not in ('pool', 'finals', 'calendar_rules', 'playout',
                                                           'native_ce_definition', 'area_exchange')}
        new.update(division=division, **nd['row'])
        text = path.read_bytes().decode('utf-8')
        decoder = json.JSONDecoder()
        for i, ch in enumerate(text):
            if ch == '{':
                try:
                    obj, end = decoder.raw_decode(text, i)
                except ValueError:
                    continue
                if (obj.get('team_number'), obj.get('comp_id'), obj.get('division')) == (country, comp_id, division - 1):
                    break
        indent = ' ' * (i - (text.rfind(chr(10), 0, i) + 1))
        eol = chr(13) + chr(10) if chr(13) in text else chr(10)
        block = json.dumps(new, ensure_ascii=False, indent=2).replace(chr(10), eol + indent)
        text = text[:end] + ',' + eol + indent + block + text[end:]
        total = cal['count']
        text = text.replace('"count": %d' % total, '"count": %d' % (total + 1), 1)
        path.write_bytes(text.encode('utf-8'))
        changed += 1
    if changed:
        notes.append('NUOVA DIVISIONE %d: %d squadre (%d tolte dal pool)' % (division + 1, len(members), len(gone)))
    return changed


def keys_by_name(root, country_name):
    out = {}
    files = root / 'data_json/worlds/2627/competitions/team_files.json'
    segments = {f['number']: f['country'] for f in json.loads(files.read_text(encoding='utf-8')).get('files', [])
                if 'country' in f} if files.exists() else {}      # clubs past slot 255 of their country
    for f in sorted((root / 'data_json/worlds/2627/teams').glob('*.json')):
        d = json.loads(f.read_text(encoding='utf-8'))
        if native_clubs.norm_country(d.get('country_name')) != native_clubs.norm_country(country_name):
            continue
        for t in d['teams']:
            number, ordinal = t['team']['country_number'], t['team']['team_ordinal']
            if number in segments:
                number, ordinal = segments[number], 256 + ordinal
            out[t['team']['team_name']] = '%d:%d' % (number, ordinal + 1)
    return out


def league_clubs(work, approval, keys, notes):
    """The approval's "leagueClubs": real clubs of a league that are already in the game outside it (the country's
    reserve pool file). They move to the country's files as they are (same uuid, players, kits, coach), the pool key
    becomes an alias, and they get their league division."""
    wanted = {}
    for c in approval.get('leagueClubs') or []:
        key = keys.get(native_clubs.ascii_upper(c['name'], 16))
        if key:
            wanted[key] = c['division']
    if not wanted:
        return
    for f in sorted((work / 'data_json/worlds/2627/teams').glob('*.json')):
        doc = json.loads(f.read_text(encoding='utf-8'))
        changed = []
        for t in doc.get('teams', []):
            key = '%d:%d' % (t['team']['country_number'], t['team']['team_ordinal'] + 1)
            if key in wanted and t['team']['league'] != wanted[key]:
                t['team']['league'] = wanted[key]
                changed.append(t['team']['team_name'])
        if changed:
            f.write_bytes(native_clubs.encode(doc))
            notes.append('CAMPIONATO: %s assegnate alla loro divisione' % ', '.join(changed))
    division_sizes(work, approval['leagueFinals']['country'], approval['leagueFinals']['compId'],
                   {c['division'] for c in approval['leagueClubs']}, notes)


def division_sizes(work, country, comp_id, divisions, notes):
    """leagues.json declares every division's size and the game refuses a division whose members differ: make the
    listed divisions say how many clubs the team files put in them."""
    import definition_publish as dp
    size = {d: 0 for d in divisions}
    manifest = json.loads((work / 'data_json/worlds/2627/competitions/team_files.json').read_text(encoding='utf-8'))
    doc_files = {country} | {e['number'] for e in manifest['files'] if e.get('country') == country}
    for f in (work / 'data_json/worlds/2627/teams').glob('*.json'):
        doc = json.loads(f.read_text(encoding='utf-8'))
        if doc.get('teams'):
            for t in doc['teams']:
                if t['team']['country_number'] in doc_files and t['team']['league'] in size:
                    size[t['team']['league']] += 1
    path = work / 'data_json/worlds/2627/competitions/leagues.json'
    raw = path.read_bytes()
    data = json.loads(raw)
    def family(x):
        return (x['comp']['team_number'], x['comp']['comp_id'])
    row = next(x for x in data['leagues'] if family(x) == (country, comp_id))
    new = dict(row, divisions=[dict(d, teams=size[i]) if i in size else d for i, d in enumerate(row['divisions'])])
    if new != row:
        path.write_bytes(dp.render_array_update(raw, data, {family(row): new}, family))
        notes.append('CAMPIONATO: dimensioni delle divisioni aggiornate (%s)' % ', '.join(
            '%d=%d' % kv for kv in sorted(size.items())))


def activation_ids(approval, before, after):
    """Exact approval keys and actual changed definitions, including the newer bracket route."""
    wanted = set(approval.get('competitions') or {}) | set(approval.get('cups') or {})
    wanted |= set(approval.get('bracketCups') or {})
    wanted |= {key + ':TITLE_PLAYOFF' for key in approval.get('playoffs') or {}}
    for m in approval.get('movement') or []:
        wanted.update((m['upper'], m['lower']))
        if m.get('playoff'):
            wanted.add(m['upper'] + ':PLAYOFF')
    old = {d['id']: d for d in before['competitions']}
    new = {d['id']: d for d in after['competitions']}
    if len(old) != len(before['competitions']) or len(new) != len(after['competitions']):
        raise ValueError('duplicate CE id')
    if old.keys() - new.keys():
        raise ValueError('unexpected CE deletion')
    by_key = {}
    for d in new.values():
        key = d.get('packet_key')
        if key in wanted:
            if key in by_key:
                raise ValueError('duplicate approval binding: ' + key)
            by_key[key] = d['id']
    if wanted - by_key.keys():
        raise ValueError('missing approval binding: ' + ', '.join(sorted(wanted - by_key.keys())))
    for key, cup in (approval.get('bracketCups') or {}).items():
        if by_key[key] != cup['id']:
            raise ValueError('bracket id mismatch: ' + key)
    selected = set(by_key.values()) | {u['id'] for u in approval.get('successors') or []}
    if not selected <= new.keys():
        raise ValueError('missing successor definition')
    changed = {i for i, d in new.items() if old.get(i) != d}
    for i in selected | changed:
        d = new[i]
        # a hidden qualifier is reached from the screen of the competition it feeds (viewer cv_qualifiers)
        hidden_qualifier = d.get('viewer_button') is False and (d.get('regional_rank') or any(
            src.get('competition') == i for o in new.values() for src in o.get('sources') or []) or any(
            (new.get(src.get('competition')) or {}).get('regional_rank') for src in d.get('next_entrants') or []))
        if not (d.get('viewer_button') or d.get('viewer_region') in range(80, 86) or hidden_qualifier):
            raise ValueError('missing declared menu route: %d' % i)
    return selected, changed


def activation_blocker(notes, counts):
    """Counts are per requested conversion, not the number of changed native rows."""
    for name, actual, expected in counts:
        if actual != expected:
            return 'BLOCCATO lotto %s: %d/%d costruiti' % (name, actual, expected)
    if any(n.strip().startswith(('BLOCCAT', 'BLOCKED')) for n in notes):
        return 'BLOCCATO lotto: dipendenza non costruita'
    return None



def catalogue_only_check(work, approval, country_name, after=False):
    """Identity-only K staging: fail closed on a changed family or wrong binding.
    The existing league membership and all sporting definitions must stay intact."""
    if not approval.get('catalogueOnly'):
        return {}
    allowed = {'schema', 'world', 'country', 'approvedBy', 'competitions',
               'catalogueOnly', 'catalogueFamily', 'catalogueBindings', 'testClubs', 'cataloguePools'}
    if set(approval) - allowed or approval.get('competitions'):
        raise ValueError('catalogueOnly: sporting changes are not allowed')
    fam = approval['catalogueFamily']
    base = work / 'data_json/worlds/2627'
    leagues = json.loads((base / 'competitions/leagues.json').read_text(encoding='utf-8'))['leagues']
    hit = [x for x in leagues if (x['comp']['team_number'], x['comp']['comp_id']) ==
           (fam['country'], fam['compId'])]
    if len(hit) != 1 or [x['teams'] for x in hit[0]['divisions']] != fam['divisions']:
        raise ValueError('catalogueOnly: active native family has changed; do not overwrite')
    keys = keys_by_name(work, country_name)
    manifest = json.loads((base / 'competitions/team_files.json').read_text(encoding='utf-8'))
    segments = [e['number'] for e in manifest['files'] if e.get('country') == fam['country']]
    records = {}
    raw_ids = set()
    for path in (base / 'teams').glob('*.json'):
        doc = json.loads(path.read_text(encoding='utf-8'))
        for t in doc.get('teams', []):
            file, ordinal = t['team']['country_number'], t['team']['team_ordinal']
            raw = (file, ordinal)
            if file == fam['country'] or file in segments:
                if raw in raw_ids:
                    raise ValueError('catalogueOnly: duplicate native raw key')
                raw_ids.add(raw)
                slot = ordinal + 1 + (256 * (segments.index(file) + 1) if file in segments else 0)
                key = '%d:%d' % (fam['country'], slot)
                if key in records:
                    raise ValueError('catalogueOnly: duplicate logical key')
                records[key] = t
    spec = approval['catalogueBindings']
    bound = [row['key'] for row in spec['existing'] + spec['newClubs'] + spec['pools']]
    if len(bound) != len(set(bound)):
        raise ValueError('catalogueOnly: duplicate approved identity')
    outside = max(4, len(fam['divisions']))
    for row in spec['existing']:
        if row['key'] not in records or records[row['key']]['uuid'] != row['uuid']:
            raise ValueError('catalogueOnly: existing identity changed: ' + row['key'])
    intended = [x['name'] for x in spec['newClubs']]
    if len(intended) != len(set(intended)) or intended != approval['testClubs']:
        raise ValueError('catalogueOnly: invalid TEST club list')
    admin = json.loads((base / 'competitions/test_clubs.json').read_text(encoding='utf-8'))
    for row in spec['newClubs']:
        key, name = row['key'], row['name']
        if not after and name not in keys:
            continue
        t = records.get(key)
        if keys.get(name) != key or not t or t['team']['team_name'] != name:
            raise ValueError('catalogueOnly: native binding mismatch: ' + name)
        if t['team']['league'] != outside or key in admin['clubs']:
            raise ValueError('catalogueOnly: club already active or administrative: ' + name)
        if after and (len(t['players']) != 16 or key not in admin.get('real_clubs_with_test_players', [])):
            raise ValueError('catalogueOnly: real club not registered: ' + name)
        if all(p['player_name'] == 'TEST' for p in t['players']):
            for p in t['players']:
                if any(p[k] for k in ('passing','velocity','heading','tackling','control','speed','finishing','price')):
                    raise ValueError('catalogueOnly: nonzero TEST attributes: ' + name)
    doc = json.loads((base / 'competitions/bottom_pools.json').read_text(encoding='utf-8'))
    for field in ('key', 'pool_id'):
        vals = [p[field] for p in doc['clubs']]
        if len(vals) != len(set(vals)):
            raise ValueError('catalogueOnly: duplicate pool ' + field)
    pool_raw = [(p['proposed_native_file'], p['proposed_native_ordinal']) for p in doc['clubs']]
    if len(pool_raw) != len(set(pool_raw)):
        raise ValueError('catalogueOnly: duplicate shared pool raw key')
    for row in spec['pools']:
        matches = [p for p in doc['clubs'] if p['key'] == row['key'] or p['pool_id'] == row['pool_id']]
        if not matches and not after:
            continue
        if len(matches) != 1:
            raise ValueError('catalogueOnly: pool missing or ambiguous: ' + row['name'])
        p = matches[0]
        if (p['key'], p['pool_id'], p['name'], p['native_name'], p['home_pyramid_division'],
            p['administrative_test']) != (row['key'], row['pool_id'], row['name'], row['native_name'],
                                         row['division'], False):
            raise ValueError('catalogueOnly: pool identity mismatch: ' + row['name'])
        if (p['proposed_native_file'], p['proposed_native_ordinal']) in raw_ids:
            raise ValueError('catalogueOnly: pool raw collision: ' + row['name'])
    # Preserve complete existing team records, not just UUIDs; caller compares
    # every pre-existing bound record after K staging.
    return {key: records[key] for key in bound if key in records}


def catalogue_only_publish(country, files, report, years, root, apply, notes, success=None, guard=None):
    """Same gate and atomic publisher, but no sporting definition is changed.
    Existing competitions must have identical reports, not merely avoid regression."""
    import publish_files
    prefix = 'data_json/worlds/2627/'
    allowed = {'competitions/team_files.json', 'competitions/test_clubs.json', 'competitions/bottom_pools.json'}
    if any(not (p == 'data_json/coaches/2627.json' or
                (p.startswith(prefix) and (p[len(prefix):] in allowed or
                 p[len(prefix):].startswith(('teams/', 'squad_extras/'))))) for p in files):
        return notes + ['ESITO %s: catalogo modifica dati sportivi, nessuna scrittura' % country]
    if Path(root).resolve() != gate.ROOT.resolve() or Path(root).resolve() != publish_files.ROOT.resolve():
        return notes + ['ESITO %s: root diverso da gate/writer, nessuna scrittura' % country]
    if not report.get('ok'):
        return notes + ['ESITO %s: GATE catalogo NON SUPERATO (%s), nessuna scrittura' % (country, report.get('error'))]
    base = gate.baseline(years)
    if not base.get('ok'):
        return notes + ['ESITO %s: BASELINE NON VALIDA, nessuna scrittura' % country]
    def competitions(rep):
        return sorted(rep.get('competitions', []), key=lambda x: x['id'])
    if not report.get('deferred') and (not competitions(base) or competitions(base) != competitions(report)
                                       or gate.regressions(base, report, set(), years)):
        return notes + ['ESITO %s: competizioni esistenti cambiate, nessuna scrittura' % country]
    if not apply:
        if success is not None:
            success.append(True)
        return notes + ['ESITO %s: catalogo verificato, sola lettura (%d file)' % (country, len(files))]
    try:
        country_operational.assert_current(root, country)
        n = publish_files.publish(files, guard=guard)
    except (OSError, ValueError) as exc:
        return notes + ['ESITO %s: ERRORE PUBBLICAZIONE catalogo (%s)' % (country, exc)]
    if success is not None:
        success.append(True)
    return notes + ['ESITO %s: CATALOGO INSERITO (%d file), nessuna competizione attivata' % (country, n)]


def approved_league_club_packets(country, approval, research, db, present, notes, match=None):
    """One existing approved-club adapter, used by C and K.

    C retains its original migration/activation route. Standalone K only
    creates clubs with an explicit approved roster and coach/kit inputs;
    migrations, pool registration and sporting membership stay with C.
    """
    packets = {}
    seen = {}
    conflicts = set()
    if match is not None:
        for comp in approval.get('competitions', {}).values():
            for club in comp.get('clubs', []):
                name = club['name']
                if name in seen and seen[name] != club:
                    conflicts.add(name)
                seen[name] = club
    for comp in approval.get('competitions', {}).values():
        for club in comp.get('clubs', []):
            if match is not None:
                name = club['name']
                if native_clubs.ascii_upper(name, 16) in present:
                    continue
                key = '2627:%s:CLUB:%s' % (country, native_clubs.file_stem(name))
                if not match(world='2627', country=country, confederation=None, key=key, name=name):
                    continue
                if name in conflicts:
                    if name not in packets:
                        notes.append('BLOCKED %s: differing approved club records; review' % name)
                    continue
                if club.get('native'):
                    continue
                if not isinstance(club.get('squad'), dict):
                    notes.append('BLOCKED %s: approved roster reference absent' % name)
                    continue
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
                if club.get('distinctName'):   # a club of this country that shares words with one of another country
                    p['distinctName'] = True
                packets[club['name']] = p
    return packets


def standalone_approved_clubs(root, db, match, country_scope, existing):
    """Project explicit country decisions into the same staged K planner."""
    import wikipedia_seasons as wps
    output, notes, conflicting = [], [], set()
    codes = country_operational.approved_countries(root)
    if country_scope:
        codes = [cc for cc in codes if cc == country_scope]
    # Explicit reviewed native packets take precedence only when there is
    # no competing generated ADD. Conflicts are reported, not overwritten.
    existing_names = {(p['identity']['country'], native_clubs.file_stem(p['identity']['name']))
                      for _, p in existing}
    for cc in codes:
        with country_operational.operation(root, cc):
            approval = load_approval(cc, root)
            if not approval or approval.get('catalogueOnly'):
                continue
            present = keys_by_name(root, wps.country_name(cc))
            def selected(**kw):
                if not match(**kw):
                    return False
                if (cc, native_clubs.file_stem(kw['name'])) in existing_names:
                    conflicting.add((cc, native_clubs.file_stem(kw['name'])))
                    notes.append('BLOCKED %s: approved ADD also has a reviewed K packet; reconcile' % kw['name'])
                    return False
                return True
            records = approved_league_club_packets(cc, approval, Research(cc, root), db, present, notes, selected)
            table = native_clubs.nationality_table()
            for p in records.values():
                drop_unknown_nationalities(p, table, notes)
                output.append((Path(country_operational.path(root, cc, '2627')), p))
            country_operational.assert_current(root, cc)
    return output, notes, conflicting


def standalone_approved_locations(root, country, staged, existing):
    """K consumes the same explicit geographic archive as C, for active native clubs only."""
    import native_updates
    root = Path(root).resolve()
    notes = []
    with country_operational.operation(root, country):
        approval = load_approval(country, root) or {}
        rel = approval.get('clubLocations')
        if not rel or approval.get('catalogueOnly'):
            return notes
        if not isinstance(rel, str) or not (rel == 'locations/2627_%s.json' % country or
                re.fullmatch(r'[A-Z_]+/%s/2627/CLUB_LOCATIONS\.json' % country, rel)):
            return ['BLOCKED %s: unsupported geographic archive path' % country]
        path = country_data.safe_path(root, 'docs/competition_research/' + rel)
        research = json.loads(path.read_bytes())
        if research.get('country', country) != country or research.get('world', '2627') != '2627':
            return ['BLOCKED %s: geographic archive scope mismatch' % country]
        targets = approved_native_squad_targets(root, root, country, research, notes)
        notes = [n.replace('BLOCCATA ROSA ', 'BLOCKED ', 1) for n in notes]
        from native_roster_scope import raw_key
        teams = {raw_key(row):row['team'] for p in (root/'data_json/worlds/2627/teams').glob('*.json')
                 for row in json.loads(p.read_bytes())['teams']}
        claims = {p['fields'].get('identity', {}).get('value', {}).get('stableClub')
                  for _, p in existing if 'stadium' in p['fields'] and
                  isinstance(p['fields'].get('identity', {}).get('value'), dict)}
        added = same = blocked = 0
        for raw, c in targets.items():
            if raw in claims:
                notes.append('BLOCKED %s: geographic archive and reviewed stadium packet both present; reconcile' % c['club'])
                blocked += 1
                continue
            source = c.get('source')
            basis = c.get('basis')
            # C already accepts approved town coordinates. Keep the explicit
            # town basis distinct from a stadium or venue observation.
            if basis is None and isinstance(c.get('town'), str) and c['town'].strip():
                basis = 'town'
            packet = {'fields':{'stadium':{'state':'V', 'value':{'lat_e6':c.get('lat_e6'),
                'lon_e6':c.get('lon_e6'), 'basis':basis}, 'sources':[{'ref':source}]}}}
            done, why = native_updates.update_location(root, teams[raw], packet, raw, staged, approved_archive=True)
            if why:
                notes.append('BLOCKED %s: %s' % (c['club'], why)); blocked += 1
            elif done:
                added += 1
            else:
                same += 1
        country_operational.assert_current(root, country)
        notes.append('GEOGRAPHY %s: archive=%d native=%d new=%d current=%d blocked=%d outside-native=%d (pool/new clubs: C)' %
                     (country,len(research['clubs']),len(targets),added,same,blocked,len(research['clubs'])-len(targets)))
    return notes


def build(country, work, root=ROOT):
    """Everything into the temporary tree `work`. -> (report lines, competitions built)."""
    import wikipedia_seasons as wps
    approval = load_approval(country, root)
    if not approval:
        return ['%s: nessuna approvazione dell\'utente (docs/competition_research/approvals/2627/%s.json)' % (country, country)], 0
    # Resolve technical expansion from the same frozen matrix used by C.
    # No approval or source file is written; explicit decisions retain priority.
    if approval.get('nativeLeagues') and not approval.get('catalogueOnly'):
        number = country_number(country, root)
        if number is None:
            raise ValueError('nativeLeagues: country not in native TEAM')
        with (root / 'data_json/worlds/2627/competitions/leagues.json').open(encoding='utf-8-sig') as source:
            leagues = json.load(source)
        frozen = country_operational.ACTIVE.get()
        if frozen is not None and frozen[:3] == (Path(root).resolve(), country, '2627'):
            rows = frozen[3]['matrix']['rows']
        else:
            rows = country_data.read_country_data(root, country, '2627')['matrix']['rows']
        approval = derive_native_divisions(approval, leagues, rows, number)
    shutil.copytree(root / 'data_json', work / 'data_json')
    research = Research(country, root)
    db = coaches.load('2627', work / 'data_json/coaches/2627.json')
    notes, packets = [], {}
    managers = archive_managers(approval, root)
    old_catalogue = catalogue_only_check(work, approval, wps.country_name(country))
    present = keys_by_name(work, wps.country_name(country))      # already in the country's files: nothing to build again
    packets.update(approved_league_club_packets(country, approval, research, db, present, notes))
    test_names = [n for n in approval.get('testClubs') or [] if native_clubs.ascii_upper(n, 16) not in present]
    for name in test_names:      # real clubs outside every league that only have TEST players (cup entrants)
        places = ['GK', 'GK', 'RB', 'LB', 'D', 'D', 'D', 'D', 'RW', 'LW', 'M', 'M', 'M', 'FW', 'FW', 'FW']
        roster = [{'no': None, 'pos': q, 'nat': country, 'name': 'TEST'} for q in places]
        detail = (approval.get('clubDetails') or {}).get(name) or {}
        p = club_packet(country, {'name': name, 'squad': {'from': 'typed'}, 'addPlayers': roster,
                                  'coachName': detail.get('coachName'), 'kits': detail.get('kits')},
                        research, db, True, notes)
        if p:      # the user's list of real clubs: only the exact name is the same club ("Cray Wanderers" is not
            p['distinctName'] = True        # the "Wanderers" already in the game)
            if any(r.get('homonym') and r['name'] == name for r in (approval.get('catalogueBindings') or {}).get('newClubs', [])):
                p['homonym'] = True         # same exact name as a club of another country: declared a different club
            packets[name] = p
    for name in [n for nd in new_divisions(approval) for n in nd['clubs']]:
        if native_clubs.ascii_upper(name, 16) not in present and name not in present and name not in packets:
            places = ['GK', 'GK', 'RB', 'LB', 'D', 'D', 'D', 'D', 'RW', 'LW', 'M', 'M', 'M', 'FW', 'FW', 'FW']
            roster = [{'no': None, 'pos': q, 'nat': country, 'name': 'TEST'} for q in places]
            detail = (approval.get('clubDetails') or {}).get(name) or {}
            p = club_packet(country, {'name': name, 'squad': {'from': 'typed'}, 'addPlayers': roster,
                                      'coachName': detail.get('coachName') or managers.get(name),
                                      'kits': detail.get('kits')}, research, db, True, notes)
            if p:      # TEST until the "clubSquads" step writes the real squad, coach and kit
                p['distinctName'] = True
                if any(name in (nd.get('homonyms') or []) for nd in new_divisions(approval)):
                    p['homonym'] = True     # same exact name as a club of another country: declared a different club
                packets[name] = p
    # "poolClubs": real clubs of a played division that are in the country's reserve pool file: moved as they are
    for club in (approval.get('leagueClubs') or []) + [{'name': n} for n in approval.get('poolClubs') or []]:
        name = club['name']
        if native_clubs.ascii_upper(name, 16) not in present:
            packets[name] = {'schema': 'swos-packet-1', 'domain': 'club', 'world': '2627', 'declaredNative': True,
                             'identity': {'key': '2627:%s:CLUB:%s' % (country, native_clubs.file_stem(name)),
                                          'country': country, 'name': name},
                             'fields': {'name': {'state': 'V', 'value': name}}}
    table = native_clubs.nationality_table()
    for p in packets.values():
        if not p.get('declaredNative'):
            drop_unknown_nationalities(p, table, notes)
    old_root, native_clubs.ROOT = native_clubs.ROOT, work
    try:
        # These packets were generated by club_packet from the existing
        # explicit approval/provisional policy, not from an untrusted K packet.
        placeholder_keys = {p['identity']['key'] for p in packets.values()
                            if str((p['fields'].get('coach', {}).get('value') or {}).get('name', '')).startswith('COACH TBD ')}
        lines, _ = native_clubs.plan_and_apply('2627', [(Path(n + '.json'), p) for n, p in packets.items()], db, True,
                                              approved_placeholder_keys=placeholder_keys)
    finally:
        native_clubs.ROOT = old_root
    notes += [l for l in lines if l.startswith(('BLOCKED', 'SKIP', 'ADD', 'MIGRATE', 'NEW', 'MANIFEST'))]
    filled_coaches = placeholder_coaches(work, country, wps.country_name(country), managers, db, notes)
    coaches.save(db, work / 'data_json/coaches/2627.json')
    keys = keys_by_name(work, wps.country_name(country))
    registered = register_test_clubs(work, approval, keys, notes)
    if approval.get('catalogueOnly'):
        for rule in approval['cataloguePools']:
            bottom_pool(work, dict(approval, bottomPool=dict(rule, registerOnly=True)), notes)
        now_catalogue = catalogue_only_check(work, approval, wps.country_name(country), after=True)
        if any(now_catalogue.get(key) != row for key, row in old_catalogue.items()):
            raise ValueError('catalogueOnly: existing roster or team metadata changed')
        n = len(approval['catalogueBindings']['newClubs']) + len(approval['catalogueBindings']['pools'])
        notes.append('CATALOGO: %d identita reali, nessuna nuova definizione sportiva' % n)
        return notes, n
    divided = new_division(work, approval, keys, notes) + filled_coaches
    league_clubs(work, approval, keys, notes)
    entries = {e['key']: e for e in candidate_registration.reviewed(
        root, lambda **k: k.get('country') == country, country, frozen=research.frozen_evidence)}
    ce_path = work / 'data_json/worlds/2627/competitions/ce_competitions.json'
    raw_ce = ce_path.read_bytes()
    doc = json.loads(raw_ce)
    actions = {}      # only the competitions this run adds or changes are rewritten: the rest stays byte-identical
    built = registered if not approval.get('catalogueOnly') else 0
    regulation_blocked = False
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
        linked = list(entry['linkedPayloads'])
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
            regulation_blocked |= any(m.startswith('regulation:') for m in missing)
            continue
        if 'match' not in definition and mine is None:
            notes.append('BLOCCATA %s: regulation: no explicit executable match rules for a new league' % entry['name'])
            regulation_blocked = True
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
    if regulation_blocked:
        # Even old non-strict approval batches must not publish a partial C
        # update after a selected league's known rules failed conversion.
        return notes + ['BLOCCATO lotto C: regolamento non convertibile, nessuna pubblicazione'], 0
    counts = [('competitions', built, len(approval['competitions']))]
    built += divided
    built += start_history(work, wps.country_name(country), approval, root)
    built += exchange_routing(work, approval, notes)
    built += retire_test_clubs(work, approval, notes)
    built += region_qualifiers(work, approval, notes)
    built += retire_exchange(work, approval, notes)
    built += promotion_playoff(work, approval, notes)
    built += winner_slot(work, approval, notes)
    built += federation_cups(work, approval, notes)
    for rule in approval.get('bottomPools') or [approval.get('bottomPool')]:      # before the cups: entrants can be pool clubs
        built += bottom_pool(work, dict(approval, bottomPool=rule), notes)
    built += apply_club_locations(work, country, wps.country_name(country), approval, root, notes)
    if native_in_build(approval):           # native family: definitions (and exchange) enter in one gate with the clubs
        import adopt
        built += adopt.native_leagues(work, country, approval, notes, root)
        # A requested native expansion and its sporting definition are one
        # operation. Reject the entire staged copy if even one native START
        # programme failed, rather than publishing its bare division.
        calendar = json.loads((work / 'data_json/worlds/2627/competitions/league_calendar.json').read_bytes())
        for spec in approval.get('nativeLeagues') or []:
            found = [r for r in calendar['leagues'] if r['id']==spec['row'] and
                     r.get('division',0)==spec.get('division',0)]
            if len(found)!=1 or not found[0].get('native_ce_definition'):
                return notes + ['BLOCCATA famiglia nativa: definizione START assente '+str(spec['row'])+
                                ' div'+str(spec.get('division',0)+1)], 0
        if approval.get('areaExchange'):
            built += adopt.area_exchange(work, country, approval, notes)
        if adopt.ce_definitions(work, country, approval, notes):
            built += 1
            raw_ce = ce_path.read_bytes()
            doc = json.loads(raw_ce)
    movement(doc, approval, entries, actions, notes)
    explicit_successors(doc, approval, actions, notes, keys)
    n = knockouts(doc, approval, entries, keys, actions, notes, work)
    counts.append(('knockouts', n, len(approval.get('cups') or {}) + len(approval.get('playoffs') or {})))
    built += n
    league_types = {}
    if strict_source_batch(approval):
        native = json.loads((work / 'data_json/worlds/2627/competitions/leagues.json').read_text(encoding='utf-8'))
        for family in native['leagues']:
            cc, comp = family['comp']['team_number'], family['comp']['comp_id']
            for dv in range(len(family['divisions'])):
                league_types[((cc+1)<<24)|(comp<<16)|((dv+1)<<8)|1] = 0
    count, _ = bracket_cups(doc, approval, keys, actions, notes, league_types)
    counts.append(('bracketCups/successors', count, len(approval.get('bracketCups') or {}) + len(approval.get('successors') or [])))
    built += count
    n, _ = postseason(work, approval, root, notes)
    counts.append(('postseason', n, int(bool(approval.get('postseason')))))
    built += n
    built += league_exchange(work, approval, notes, root)
    built += league_finals(work, approval, notes)
    built += league_rules(work, approval, notes)
    # Explicit UI metadata travels with the approval, not with sporting rules.
    for key, ui in (approval.get('viewerMetadata') or {}).items():
        matches = [c for c in doc['competitions'] if c.get('packet_key') == key]
        if len(matches) != 1:
            notes.append('MENU %s: metadata target not unique/present' % key)
            continue
        c = matches[0]
        names = ui.get('phase_names')
        alias = ui.get('viewer_native_comp_id')
        if ((names is not None and (len(names) != len(c.get('phases', [])) or
                any(not isinstance(n, str) or not n or len(n.encode('utf-8')) > 23 for n in names))) or
                (alias is not None and (type(alias) is not int or not 0 <= alias <= 255)) or
                ('viewer_button' in ui and type(ui['viewer_button']) is not bool)):
            notes.append('MENU %s: invalid viewer metadata' % key)
            continue
        before = json.dumps(c, sort_keys=True)
        for k in ('viewer_native_comp_id', 'viewer_button'):
            if k in ui:
                c[k] = ui[k]
        if names is not None:
            for phase, name in zip(c['phases'], names):
                phase['name'] = name
        if json.dumps(c, sort_keys=True) != before:
            actions[c['id']] = (actions.get(c['id'], ('UPDATED',))[0], c)
    # menu connection, automatic: a published club competition is listed in the game's menus (viewer_button)
    for c in doc['competitions']:
        if str(c.get('packet_key', '')).startswith('2627:%s:' % country) and not any(k in c for k in ('viewer_button', 'viewer_region')):
            c['viewer_button'] = True
            actions[c['id']] = (actions.get(c['id'], ('UPDATED',))[0], c)
            notes.append('MENU %s: collegata (viewer_button)' % c['name'])
    notes += apply_coaches(work, wps.country_name(country), approval, db)
    notes += apply_reserves(work, wps.country_name(country), approval, research, table)
    added_notes, added = apply_extra_squads(work, wps.country_name(country), approval, root, table)
    notes += added_notes
    built += added
    squad_notes, filled = apply_club_squads(work, wps.country_name(country), approval, root, db, table)
    notes += squad_notes
    built += filled
    notes += apply_country_menu(work, country, wps.country_name(country), approval, entries, doc['competitions'])
    coaches.save(db, work / 'data_json/coaches/2627.json')
    if strict_source_batch(approval):
        blocker = activation_blocker(notes, counts)
        if blocker:
            return notes + [blocker], 0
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


def explicit_successors(doc, approval, actions, notes, keys):
    """"nextEntrants": {competition key: [sources]} -- the participants of the later editions written one by one, for
    pyramids that movement cannot express; "competition" in a source is a competition key. Applied after movement."""
    by_key = {c.get('packet_key'): c for c in doc['competitions']}
    for key, sources in (approval.get('nextEntrants') or {}).items():
        comp = by_key.get(key)
        wanted = [s.get('competition') for s in sources if s.get('competition')]
        if not comp or any(k not in by_key for k in wanted):
            notes.append('BLOCCATE le squadre successive di %s: competizioni non costruite' % key)
            continue
        absent = [n for s in sources for n in s.get('clubs') or [] if native_clubs.ascii_upper(n, 16) not in keys and n not in keys]
        if absent:
            notes.append('BLOCCATE le squadre successive di %s: squadre non inserite: %s' % (key, ', '.join(absent)))
            continue
        sources = [dict(s, clubs=[keys.get(native_clubs.ascii_upper(n, 16)) or keys[n] for n in s['clubs']])
                   if s.get('clubs') else s for s in sources]
        sources = [dict(s, not_members_of=[by_key[k]['id'] for k in s['not_members_of']])
                   if s.get('not_members_of') else s for s in sources]
        rows = [from_season(dict(s, competition=by_key[s['competition']]['id']), by_key[s['competition']], comp)
                if s.get('competition') else dict(s) for s in sources]
        after = dict(comp, next_entrants=rows)
        if after != comp:
            doc['competitions'][doc['competitions'].index(comp)] = after
            by_key[key] = after
            prev = actions.get(after['id'])
            actions[after['id']] = (prev[0] if prev else 'UPDATED', after)


def from_season(source, other, league):
    """A source that restarts later in the year than `league` has not expired when `league` begins again: name the
    season (the year before) or the engine would take the one before that."""
    if other['expiry']['date'] > league['expiry']['date']:
        source['season_offset'] = 1
    return source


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
                   from_season({'source': 'LEAGUE_RANK', 'competition': low['id'], 'from': 1, 'to': direct}, low, up)]
            bottom = [{'source': 'LEAGUE_RANK', 'competition': low['id'], 'from': direct + 1, 'to': n_low},
                      from_season({'source': 'LEAGUE_RANK', 'competition': up['id'], 'from': n_up - direct + 1,
                                   'to': n_up}, up, low)]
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
        for s in sources:      # the season just played, not the last one expired before the play-off dates
            s['season_offset'] = 1
        cup = {'id': pid, 'packet_key': key, 'name': (up['name'][:20] + ' PLAYOFF'), 'country': up['country'], 'type': 1,
               'source': 'game rule approved by the user: upper stays at %d clubs' % n_up,
               'match': dict(up['match']), 'phases': [{'kind': 'KNOCKOUT', 'pairing': 'LISTED',
                                                     'match': {'legs': 2, 'extra_time': 1, 'penalties': 1},
                                                     'window': {'first': po['window'][0], 'last': po['window'][1],
                                                                'weekdays': 'SAT,SUN', 'rest': 3}}],
               'expiry': {'date': '06-30', 'year_offset': 0},     # played after the leagues end, closed before they restart
               'first_edition': {'year': up['first_edition']['year'] + 1, 'from_sources': True}, 'next_entrants': sources}
        upper_next = [{'source': 'LEAGUE_RANK', 'competition': up['id'], 'from': 1, 'to': n_up - direct - 1},
                      from_season({'source': 'LEAGUE_RANK', 'competition': low['id'], 'from': 1, 'to': direct}, low, up),
                      {'source': 'CUP_WINNER', 'competition': pid}]
        lower_next = [{'source': 'LEAGUE_RANK', 'competition': low['id'], 'from': direct + 2, 'to': n_low},
                      from_season({'source': 'LEAGUE_RANK', 'competition': up['id'], 'from': n_up - direct + 1,
                                   'to': n_up}, up, low),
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
                            'rest': r.get('rest', 1)}}   # the dates are the ones asked for: only a same-day clash moves them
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


def knockouts(doc, approval, entries, keys, actions, notes, work=None):
    """Cups and supercups (approval "cups") and a league's own play-off (approval "playoffs"): knockout
    competitions of the CE, built from the answers. -> how many were built."""
    by_key = {c.get('packet_key'): c for c in doc['competitions']}
    built = 0

    def publish(key, name, country, source, phases, first, next_entrants, expiry, match, yellows=0, discipline=None):
        old = by_key.get(key)
        used = {c['id'] for c in doc['competitions']}
        ident = old['id'] if old else next(i for i in ((country << 16) | (n << 8) | 2 for n in range(200, 256)) if i not in used)
        for s in next_entrants:
            if s.get('competition') == 'SELF':
                s['competition'] = ident
        cup = {'id': ident, 'packet_key': key, 'name': name[:31], 'country': country, 'type': 1, 'source': source,
               'match': dict(match, provenance=match.get('provenance', 'GAME_TEMPLATE'), discipline=0),
               'phases': phases, 'expiry': expiry, 'first_edition': first, 'next_entrants': next_entrants}
        if discipline:                # the competition's own suspension rules (approval "discipline")
            cup['match']['discipline'] = 1
            cup['player_discipline'] = discipline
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

    pool = {}      # reserve pool clubs can enter a cup by name too
    path = work / 'data_json/worlds/2627/competitions/bottom_pools.json' if work else None
    if path and path.exists():
        pool = {native_clubs.ascii_upper(c['name'], 16): c['key']
                for c in json.loads(path.read_text(encoding='utf-8'))['clubs']}
    keys = dict(pool, **keys)
    for key, c in sorted((approval.get('cups') or {}).items(), key=lambda kv: kv[1]['kind'] != 'cup'):
        entry = entries.get(key) or ({'name': c['name']} if c.get('name') else None)
        ids = [keys.get(native_clubs.ascii_upper(n, 16)) for n in c['clubs']]
        if not entry or None in ids:
            notes.append('BLOCCATA %s: %s' % (key, 'squadre non inserite: ' + ', '.join(
                n for n, i in zip(c['clubs'], ids) if not i) if entry else 'identita non revisionata'))
            continue
        league, cup = by_key.get(c.get('league')), by_key.get(c.get('cup'))
        join = {n: i for i, r in enumerate(c['rounds']) for n in r.get('enter') or []}
        following, missing = [], []
        if c['kind'] == 'supercup' and c.get('leagueCompId') is None and league and cup:
            champion = {'source': 'LEAGUE_RANK', 'competition': league['id'], 'from': 1, 'to': 1}
            winner = {'source': 'CUP_WINNER', 'competition': cup['id']}
            if c.get('double') == 'cup':      # champion v cup winner, or v the cup runner-up
                following = [champion, dict(winner, else_next=True)]
            else:                             # cup winner v champion, or v the league runner-up
                following = [winner, dict(champion, reallocate=True)]
        elif c['kind'] == 'supercup' and c.get('leagueCompId') is None:
            following = [{'source': 'LISTED', 'count': len(ids), 'clubs': ids}]
        else:
            for i, r in enumerate(c['rounds']):
                for q in r.get('next') or []:
                    if q['type'] in ('division', 'divisionRank', 'pool'):      # a league the game already has
                        ref = {'country': int(ids[0].split(':')[0]), 'comp_id': c['leagueCompId'], 'division': q['division']}
                        if q['type'] == 'division':
                            s = {'source': 'LEAGUE_MEMBERS', 'league': ref, 'skip_qualified': True}
                        elif q['type'] == 'pool':
                            s = {'source': 'LEAGUE_POOL', 'league': ref, 'count': q['count']}
                            if q.get('also'):
                                s['clubs'] = [keys[native_clubs.ascii_upper(n, 16)] for n in q['also']]
                        else:
                            s = {'source': 'LEAGUE_RANK', 'league': ref, 'from': q['from'], 'to': q['to'],
                                 'reallocate': True}
                    elif q['type'] in ('same', 'fixed'):
                        same = [keys[native_clubs.ascii_upper(n, 16)] for n in q.get('clubs') or r['enter']]
                        s = {'source': 'LISTED', 'count': q.get('count') or len(same), 'clubs': same}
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
                        elif q['type'] == 'runnerup':
                            s = {'source': 'CUP_RUNNER_UP', 'competition': source['id']}
                        else:
                            s = {'source': 'CUP_WINNER', 'competition': source['id']}
                    if q.get('rotate'):
                        s['rotate'] = q['rotate']
                    if q.get('season_offset'):      # a league that ends after the cup starts: name its season
                        s['season_offset'] = q['season_offset']
                    if i:
                        s['join_phase'] = i
                    following.append(s)
        if c['kind'] == 'cup':      # fixed places first: a table position then moves down past them
            order = ('LISTED', 'LEAGUE_POOL', 'LEAGUE_MEMBERS', 'CUP_WINNER', 'CUP_RUNNER_UP', 'LEAGUE_RANK')
            if c.get('rankFirst'):      # the positions decide the entry round, the other members follow
                order = ('LISTED', 'CUP_WINNER', 'CUP_RUNNER_UP', 'LEAGUE_RANK', 'LEAGUE_POOL', 'LEAGUE_MEMBERS')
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
                {'date': '%02d-%02d' % (month, max(1, day - 1)), 'year_offset': 1}, c['match'], c.get('yellows') or 0,
                c.get('discipline'))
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
                [{'source': 'LEAGUE_RANK', 'competition': league['id'], 'from': 1, 'to': p['teams'],
                  'season_offset': int(p['rounds'][0]['first'][:4]) - league['first_edition']['year']}],
                {'date': end.strftime('%m-%d'), 'year_offset': 0}, p['match'])
        built += 1
    return built


def validate_regional_rank(rr, league_types, country):
    """The CE consumes explicit global seeds from disjoint same-country leagues."""
    if not isinstance(rr, dict) or set(rr) != {'policy','leagues','per_group','additional','slots'}:
        raise ValueError('invalid regionalRank fields')
    leagues, each, extra, slots = rr['leagues'], rr['per_group'], rr['additional'], rr['slots']
    if (rr['policy'] != 'RANK_GD_GF' or not isinstance(leagues, list)
            or not 2 <= len(leagues) <= 16
            or any(type(i) is not int or not 0 < i <= 0xffffffff
                   or league_types.get(i) != 0 or i >> 24 != country + 1 for i in leagues)
            or len(set(leagues)) != len(leagues)
            or type(each) is not int or not 1 <= each < 128
            or type(extra) is not int or not 0 <= extra <= len(leagues)
            or len(leagues) * (each + bool(extra)) > 128
            or not isinstance(slots, list) or not slots
            or any(type(i) is not int or not 1 <= i <= len(leagues)*each+extra for i in slots)
            or slots != sorted(set(slots))):
        raise ValueError('invalid regionalRank leagues/quota/slots')
    return dict(rr, leagues=list(leagues), slots=list(slots))


def strict_source_batch(approval):
    return (any('regionalRank' in c for c in (approval.get('bracketCups') or {}).values())
            or any('nextSources' in u for u in approval.get('successors') or []))


def synthetic_gate_accepted(approval):
    """The user accepted the synthetic gate (plus the country test) in place of the missing live/witness gate,
    only for the exact regional-rank brackets listed in "syntheticGateAccepted". Anything else stays refused."""
    ok = approval.get('syntheticGateAccepted') or {}
    ranked = {c['id'] for c in (approval.get('bracketCups') or {}).values() if 'regionalRank' in c}
    return bool(ok.get('by') and ranked and ranked <= set(ok.get('competitions') or [])
                and not any('nextSources' in u for u in approval.get('successors') or []))


def exact_successor_sources(rows, definitions, club_keys):
    """Validated CE source rows for an existing competition, not new results.

    Fixed entitlements require explicit provenance and an exact list, not a
    ranked pool disguised as a LISTED source. Return fresh rows, no mutation.
    """
    from copy import deepcopy
    def integer(x, lo, hi):
        return type(x) is int and lo <= x <= hi
    def need(ok, msg):
        if not ok:
            raise ValueError(msg)
    def league_id(q):
        need(isinstance(q, dict) and set(q) == {'country','comp_id','division'}, 'invalid league selector')
        cc, co, dv = q['country'], q['comp_id'], q['division']
        need(integer(cc,0,254) and integer(co,0,255) and integer(dv,0,15), 'invalid league selector')
        return ((cc+1)<<24)|(co<<16)|((dv+1)<<8)|1
    def reference(q):
        need(('competition' in q) != ('league' in q), 'source must have exactly one reference')
        i = q['competition'] if 'competition' in q else league_id(q['league'])
        need(integer(i,1,0xffffffff) and i in definitions, 'unknown source competition')
        return definitions[i]
    need(isinstance(rows,list) and 1<=len(rows)<=16, 'invalid successor source count')
    out = []
    common = {'source','season_offset','join_phase','reallocate','skip_qualified','exclude','only_members_of'}
    for q in rows:
        need(isinstance(q,dict), 'invalid source row')
        kind = q.get('source')
        fields = {'LISTED':{'clubs','count','fixed_entitlement'},
                  'LEAGUE_RANK':{'league','competition','from','to'},
                  'LEAGUE_MEMBERS':{'league','competition','expected_count','after_closed','preserve_groups'},
                  'CUP_WINNER':{'competition','else_next'},
                  'CUP_RUNNER_UP':{'competition'}}
        need(kind in fields and set(q)<=common|fields[kind], 'unsupported successor source field')
        if 'season_offset' in q:
            need(kind not in ('LISTED','LEAGUE_MEMBERS') and integer(q['season_offset'],0,3), 'invalid exact source season')
        if 'join_phase' in q:
            need(integer(q['join_phase'],0,7), 'invalid join phase')
        for k in ('reallocate','skip_qualified','else_next','after_closed','preserve_groups'):
            need(k not in q or type(q[k]) is bool, 'invalid source flag')
        if kind == 'LISTED':
            clubs = q.get('clubs')
            why = q.get('fixed_entitlement')
            need(isinstance(why,str) and why.strip(), 'LISTED is not a documented fixed entitlement')
            need(isinstance(clubs,list) and 1<=len(clubs)<=40 and len(set(clubs))==len(clubs)
                 and all(isinstance(c,str) and c in club_keys for c in clubs) and integer(q.get('count'),len(clubs),len(clubs)), 'invalid fixed entitlement clubs')
            need(not any(k in q for k in ('reallocate','skip_qualified','exclude','only_members_of')), 'fixed entitlement cannot have fallback')
        else:
            typ = reference(q)
            if kind.startswith('LEAGUE_'):
                need(typ==0, 'not a league source')
            else:
                need(typ in (1,2), 'not a cup source')
            if kind=='LEAGUE_RANK':
                need(integer(q.get('from'),1,192) and integer(q.get('to'),q['from'],192), 'invalid rank range')
            if kind=='LEAGUE_MEMBERS':
                need(integer(q.get('expected_count'),1,192), 'membership count required')
                need(not any(k in q for k in ('exclude','reallocate')), 'unsupported membership flag')
                if q.get('preserve_groups'):
                    need(q.get('after_closed') is True, 'preserve_groups requires after_closed')
                if q.get('after_closed'):
                    need(len(rows)==1 and not q.get('join_phase') and not q.get('skip_qualified')
                         and 'only_members_of' not in q, 'paired tournament requires whole membership')
            if 'exclude' in q:
                xs=q['exclude']
                need(isinstance(xs,list) and len(xs)<=8 and len(set(xs))==len(xs) and all(isinstance(c,str) and c in club_keys for c in xs), 'unknown/duplicate exclusion')
            if 'only_members_of' in q:
                ms=q['only_members_of']
                need(isinstance(ms,list) and 1<=len(ms)<=4 and all(definitions.get(league_id(m))==0 for m in ms), 'unknown eligibility league')
        out.append({k:deepcopy(v) for k,v in q.items() if k!='fixed_entitlement'})
    return out


def exact_successor_selftest():
    from copy import deepcopy
    league={'country':44,'comp_id':88,'division':1}
    lid=((44+1)<<24)|(88<<16)|(2<<8)|1
    defs={lid:0,100:1,101:2}
    keys={'44:1','44:2','44:3'}
    rows=[{'source':'LISTED','clubs':['44:1'],'count':1,'fixed_entitlement':'reviewed foundation entitlement'},
          {'source':'LEAGUE_RANK','league':league,'from':1,'to':2,'exclude':['44:1'],'reallocate':True},
          {'source':'CUP_WINNER','competition':101,'season_offset':1}]
    original=deepcopy(rows)
    result=exact_successor_sources(rows,defs,keys)
    assert rows==original and 'fixed_entitlement' not in result[0] and result[1:]==rows[1:]
    result[0]['clubs'].append('44:3')
    assert rows==original
    for bad in ([dict(rows[0],count=2)], [dict(rows[0],fixed_entitlement='')],
                [dict(rows[0],clubs=['44:9'])], [dict(rows[1],competition=100)],
                [dict(rows[1],league=dict(league,division=2))], [dict(rows[2],competition=lid)],
                [dict(rows[2],season_offset=4)], [{'source':'LEAGUE_MEMBERS','league':league}],
                [dict(rows[1],exclude=['44:9'])], [dict(rows[0],reallocate=True)]):
        try:
            exact_successor_sources(bad,defs,keys)
        except ValueError:
            continue
        raise AssertionError('unsafe successor source accepted')
    paired={'source':'LEAGUE_MEMBERS','league':league,'expected_count':4,
            'after_closed':True,'preserve_groups':True}
    assert exact_successor_sources([paired],defs,keys)==[paired]
    for bad in ([dict(paired,after_closed=False)], [dict(paired,after_closed='yes')],
                [dict(paired,skip_qualified=True)], [dict(paired,join_phase=1)],
                [paired,rows[2]]):
        try:
            exact_successor_sources(bad,defs,keys)
        except ValueError:
            continue
        raise AssertionError('unsafe paired membership accepted')
    print('PASS exact successor sources / fixed entitlement / references / no mutation / paired membership')


def bracket_cups(doc, approval, keys, actions, notes, league_types=None):
    """Cups with a published bracket (approval "bracketCups"): clubs in seeding order with the round they enter,
    every tie of every round ("W2.3" = winner of tie 3 of round 2) and the sources of the following editions.
    "successors" only rewrites those sources for a competition already in the game (a super cup). -> (built, ids)"""
    cups = approval.get('bracketCups') or {}
    by_id = {c['id']: c for c in doc['competitions']}
    country, built, touched = None, 0, set()

    def sources(rows, own, comp_id):
        def league(division):
            return {'country': country, 'comp_id': comp_id, 'division': division}
        out = []
        for q in rows:
            if 'raw' in q:         # a source written exactly as the CE reads it (e.g. LISTED with a drawn order)
                s = dict(q['raw'])
                out.append(s)
                continue
            if 'listed' in q:      # a listed pool; with draw the order is drawn, with drawPhases each drawn club enters there
                ids = [keys.get(native_clubs.ascii_upper(n, 16)) for n in q['listed']]
                s = {'source': 'LISTED', 'count': q.get('count') or len(ids), 'clubs': ids}
                if q.get('draw'):
                    s['draw_sample'] = 1
                if q.get('drawPhases'):
                    s['draw_phases'] = [p - 1 for p in q['drawPhases']]
                if q.get('join'):
                    s['join_phase'] = q['join'] - 1
                out.append(s)
                continue
            if 'access' in q:      # every club of the member leagues, split into preliminary and first round
                a = q['access']
                out.append({'source': 'CUP_ACCESS', 'members': [league(d) for d in a['members']],
                            'upper': [league(d) for d in a['upper']], 'prelim': a['prelim'],
                            'playout_from': a['playoutFrom'], 'playout_to': a['playoutTo'],
                            'discipline': a['discipline'], 'draw_from': a['drawFrom']})
                continue
            if 'winner' in q or 'runnerUp' in q:
                if 'winner' in q and 'runnerUp' in q:
                    raise ValueError('conflicting cup result sources')
                target = q.get('winner', q.get('runnerUp'))
                s = {'source': 'CUP_WINNER' if 'winner' in q else 'CUP_RUNNER_UP',
                     'competition': own if target == 'SELF' else cups[target]['id']}
            elif 'rank' in q:
                s = {'source': 'LEAGUE_RANK', 'league': league(q['rank']), 'from': q['from'], 'to': q['to']}
            else:
                s = {'source': 'LEAGUE_MEMBERS', 'league': league(q['members']), 'skip_qualified': True}
            if q.get('reallocate'):
                s['reallocate'] = True
            if q.get('elseNext'):
                s['else_next'] = True
            if q.get('onlyDivisions'):
                s['only_members_of'] = [league(d) for d in q['onlyDivisions']]
            if 'seasonOffset' in q:
                if type(q['seasonOffset']) is not int or not 0 <= q['seasonOffset'] <= 3:
                    raise ValueError('invalid season offset')
                s['season_offset'] = q['seasonOffset']
            if q.get('join'):
                s['join_phase'] = q['join'] - 1
            out.append(s)
        return out

    def put(old, new):
        if old is None:
            doc['competitions'].append(new)
            actions[new['id']] = ('ADDED', new)
        elif old != new:
            doc['competitions'][doc['competitions'].index(old)] = new
            actions[new['id']] = ('UPDATED', new)

    for key, c in cups.items():
        names = [n for n, _ in c.get('clubs') or []]      # none: the entrants come from the sources ("S1" = seed 1)
        ids = [keys.get(native_clubs.ascii_upper(n, 16)) for n in names]
        if None in ids or len(set(ids)) != len(ids):
            notes.append('BLOCCATA %s: squadre mancanti o ripetute: %s' % (c['name'], ', '.join(
                n for n, i in zip(names, ids) if not i)))
            continue
        country = int(ids[0].split(':')[0]) if ids else c['country']

        def side(x):
            s = re.fullmatch(r'S(\d+)', x)
            if s:
                return {'entry_seed': int(s.group(1))}
            m = re.fullmatch(r'W(\d+)\.(\d+)', x)
            return {'winner': [int(m.group(1)) - 1, int(m.group(2))]} if m else {'entry_seed': names.index(x) + 1}
        phases = []
        for r in c['rounds']:
            phase = {'kind': 'KNOCKOUT', 'pairing': 'SOURCES', 'higher_home': r['higherHome'],
                     'match': {'legs': r['legs'], 'extra_time': r['extraTime'], 'penalties': 1},
                     'window': {'first': r['first'], 'last': r['last'], 'weekdays': 'MON,TUE,WED,THU,FRI,SAT,SUN',
                                'rest': r.get('rest', 1)},
                     'ties': [{'home': side(h), 'away': side(a)} for h, a in r['ties']]}
            if r.get('drawRank'):       # level after extra time: the better placed (home) side goes on
                phase['match'].update(penalties=0, rank_tiebreak=1)
            if r.get('seedHosts'):
                phase['host_rule'] = {'type': 'ENTRY_SEED_HOSTS'}
            if r.get('tieDays'):        # a partly played round: one full date per tie (and leg), historical or still to play
                if len(r['tieDays']) != len(r['ties']) * r['legs']:
                    raise ValueError('tieDays: one date per tie and leg')
                phase['first_edition_tie_days'] = list(r['tieDays'])
            phases.append(phase)
        entrants = []
        for ident, (_, join) in zip(ids, c.get('clubs') or []):
            e = {'club': ident, 'source': 'VERIFIED'}
            if join > 1:
                e['join_phase'] = join - 1
            entrants.append(e)
        old = by_id.get(c['id'])
        cup = {'id': c['id'], 'packet_key': key, 'name': c['name'][:31], 'country': country,
               'viewer_button': old.get('viewer_button', True) if old else True, 'type': 1, 'seeded_bracket': True,
               'source': c['source'], 'match': c['match'], 'phases': phases, 'expiry': c['expiry'],
               'first_edition': ({'year': c['firstYear'], 'entrants': entrants} if entrants
                                 else {'year': c['firstYear'], 'from_sources': True}),
               'next_entrants': sources(c['next'], c['id'], c['leagueCompId'])}
        if 'successorSeedOrder' in c:
            order = c['successorSeedOrder']
            expected = len(entrants)
            if (not isinstance(order, list) or not expected or len(order) != expected or
                    any(type(x) is not int for x in order) or sorted(order) != list(range(1, expected + 1))):
                notes.append('BLOCCATA %s: successorSeedOrder non è una permutazione del tabellone' % c['name'])
                continue
            cup['successor_seed_order'] = order
        if c.get('history'):    # the real results of the first edition already played before the cutoff
            hist = []
            for h in c['history']:
                hm = keys.get(native_clubs.ascii_upper(h['home'], 16))
                am = keys.get(native_clubs.ascii_upper(h['away'], 16))
                if not hm or not am or hm == am:
                    notes.append('BLOCCATA %s: risultato storico con squadre mancanti (%s-%s)' % (
                        c['name'], h['home'], h['away']))
                    continue
                e = {'club_start': True, 'year': c['firstYear'], 'phase': h['round'], 'tie': h['tie'],
                     'date': h['date'], 'home': hm, 'away': am, 'hg': h['hg'], 'ag': h['ag'], 'pre_start': True}
                if h.get('et'):
                    e['et'] = True
                if h.get('pens'):
                    e['pens'] = h['pens']
                hist.append(e)
            if hist:
                cup['historical'] = hist
        if c.get('orderByRegionalRank'):
            cup['order_by_regional_rank'] = True
        if 'regionalRank' in c:
            rr = c['regionalRank']
            try:
                if names or c['next']:
                    raise ValueError('regionalRank conflicts with listed entrants or next sources')
                cup['regional_rank'] = validate_regional_rank(rr, league_types or {}, country)
            except (TypeError, KeyError, ValueError) as exc:
                notes.append('BLOCCATA %s: %s' % (c['name'], exc))
                continue
        put(old, cup)
        built += 1
        touched.add(c['id'])
        notes.append('COMPETIZIONE %s: id %d, %d squadre, %d turni' % (cup['name'], cup['id'], len(ids), len(phases)))
    for u in approval.get('successors') or []:
        old = next((x for x in doc['competitions'] if x['id']==u['id']), None)
        if not old:
            notes.append('BLOCCATA successione id %d: competizione non presente' % u['id'])
            continue
        if 'nextSources' in u:
            # Update an adopted competition in place; no need to create a new bracket first.
            # An explicitly listed first edition remains byte-equivalent as a JSON object.
            try:
                if ('next' in u or not isinstance(u.get('packetKey'), str) or not u['packetKey']
                        or u['packetKey'] != old.get('packet_key')):
                    raise ValueError('missing/mismatched adopted competition identity')
                definitions = dict(league_types or {})
                definitions.update({x['id']:x['type'] for x in doc['competitions']})
                following = exact_successor_sources(u['nextSources'], definitions, set(keys.values()))
                if any(q.get('after_closed') or q.get('preserve_groups') for q in following):
                    if old.get('type')!=0 or any(q.get('competition')==old['id'] for q in following):
                        raise ValueError('paired membership requires a distinct league source')
            except (TypeError, KeyError, ValueError) as exc:
                notes.append('BLOCCATA successione id %d: %s' % (u['id'], exc))
                continue
        else:
            # Existing approval format (Italy etc.), preserve same compiler.
            if country is None or country != old['country']:
                notes.append('BLOCCATA successione id %d: paese incoerente' % u['id'])
                continue
            following = sources(u['next'], u['id'], u['leagueCompId'])
        put(old, dict(old, next_entrants=following))
        built += 1
        touched.add(u['id'])
    return built, touched


def postseason(work, approval, root, notes):
    """A league's postseason (approval "postseason"): the definition kept in the research card, completed with the
    rules and dates the user approved, written with its promotion link into league_calendar.json. -> (built, id)"""
    p = approval.get('postseason')
    if not p:
        return 0, None
    card = json.loads((root / 'docs/competition_research' / p['card']).read_text(encoding='utf-8'))
    defn = card['familyCompilerInput']['fields'][p['field']]['definition']
    cup = (approval.get('bracketCups') or {}).get(p['wildcardCup'])
    if not cup:
        notes.append('BLOCCATO playoff: coppa della wildcard non dichiarata')
        return 0, None
    defn['ranked_playoff']['wildcard']['competition'] = cup['id']
    defn['ranked_playoff']['after_leagues_end'] = {'days': p['afterLeaguesEnd']}
    for i, phase in enumerate(defn['phases']):
        phase['match']['legs'] = int(phase['match']['legs'])
        phase['window'] = p['window']
        if i:
            phase['after_phase_end'] = {'phase': 0, 'days': p['afterFirstPhase'][i - 1]}
    defn['match'] = p['match']
    if p.get('discipline'):
        defn['player_discipline'] = p['discipline']
    path = work / 'data_json/worlds/2627/competitions/league_calendar.json'
    path.write_bytes(compile_ce.postseason_calendar(path.read_bytes(), defn, p['upperDivision']))
    notes.append('PLAYOFF %s: id %d, %d turni, la vincitrice sale di divisione' % (
        defn['name'], defn['id'], len(defn['phases'])))
    return 1, defn['id']


def league_finals(work, approval, notes):
    """Play-off played inside a league (approval "leagueFinals", one block or a list): finals block, optional match
    rules and calendar fields on every listed division of league_calendar.json. A country with a single family row
    gets one row per division first. The champion stays the winner of the regular table. -> divisions"""
    blocks = approval.get('leagueFinals')
    if not blocks:
        return 0
    changed = 0
    for f in blocks if isinstance(blocks, list) else [blocks]:
        division_rows(work, f['country'], f['compId'], notes)
        extra = dict(f.get('calendar') or {}, finals=f['finals'])
        if f.get('match'):
            extra['match_override'] = f['match']
        count = set_rows(work, f['country'], f['compId'], f['divisions'], extra)
        if count:
            notes.append('PLAYOFF DI CAMPIONATO: %d gironi, %d turni' % (count, len(f['finals']['phases'])))
        changed += count
    return changed


def league_rules(work, approval, notes):
    """Real calendar, substitutions, table tiebreak and suspensions of league divisions (approval "leagueRules":
    {country, compId, divisions, fields{row fields}}). -> rows changed"""
    changed = 0
    for r in approval.get('leagueRules') or []:
        division_rows(work, r['country'], r['compId'], notes)
        changed += set_rows(work, r['country'], r['compId'], r['divisions'], r['fields'])
    if changed:
        notes.append('REGOLE DI CAMPIONATO: %d divisioni aggiornate' % changed)
    return changed


def set_rows(work, country, comp_id, divisions, extra):
    """Sets the fields on the calendar rows of the listed divisions. -> rows changed"""
    import definition_publish as dp
    path = work / 'data_json/worlds/2627/competitions/league_calendar.json'
    raw = path.read_bytes()
    cal = json.loads(raw)
    staged = {}
    for row in cal['leagues']:
        if (row.get('team_number'), row.get('comp_id')) == (country, comp_id) and row.get('division') in divisions:
            new = dict(row, **extra)
            if new != row:
                staged[dp.selector(new)] = new
    if staged:
        path.write_bytes(dp.render_array_update(raw, cal, staged, dp.selector))
    return len(staged)


def division_rows(work, country, comp_id, notes):
    """A family-wide calendar row (no "division") becomes one identical row per division of leagues.json."""
    base = work / 'data_json/worlds/2627/competitions'
    path = base / 'league_calendar.json'
    data = json.loads(path.read_bytes())
    rows = [x for x in data['leagues'] if (x.get('team_number'), x.get('comp_id')) == (country, comp_id)]
    if len(rows) != 1 or 'division' in rows[0]:
        return
    leagues = json.loads((base / 'leagues.json').read_text(encoding='utf-8'))['leagues']
    count = next(len(x['divisions']) for x in leagues
                 if (x['comp']['team_number'], x['comp']['comp_id']) == (country, comp_id))
    text = path.read_bytes().decode('utf-8')
    decoder, found = json.JSONDecoder(), None
    for i, ch in enumerate(text):
        if ch == '{':
            try:
                obj, end = decoder.raw_decode(text, i)
            except ValueError:
                continue
            if obj == rows[0]:
                found = (i, end)
                break
    start, end = found
    indent = ' ' * (start - (text.rfind(chr(10), 0, start) + 1))
    eol = chr(13) + chr(10) if chr(13) in text else chr(10)
    copies = [json.dumps(dict(rows[0], division=d), ensure_ascii=False, indent=2).replace(chr(10), eol + indent)
              for d in range(count)]
    text = text[:start] + (',' + eol + indent).join(copies) + text[end:]
    total = data['count']
    old = '"count": %d' % total
    if text.count(old) != 1:
        raise ValueError('league_calendar.json: campo count non trovato')
    path.write_bytes(text.replace(old, '"count": %d' % (total + count - 1)).encode('utf-8'))
    notes.append('CALENDARIO: riga unica divisa in %d divisioni' % count)


def bottom_pool(work, approval, notes):
    """Reserve pool under the bottom division (approval "bottomPool"): real club names with TEST players in the shared
    pool of bottom_pools.json, and "pool" on the division's calendar row. At every edition change the last "direct"
    clubs swap with as many pool clubs. -> clubs added"""
    rule = approval.get('bottomPool')
    if not rule:
        return 0
    country, comp_id, division = rule['country'], rule['compId'], rule['division']
    # "nativeClubs": pool clubs that are ordinary team records ("testClubs"), for when the shared pool is full
    from pools import MAX_POOL_CLUBS
    if not (1 <= rule['direct'] <= 15 and
            rule['direct'] <= len(rule['clubs']) + len(rule.get('nativeClubs') or []) <= MAX_POOL_CLUBS):
        raise ValueError('bottomPool: direct 1..15, reserve capacity %d' % MAX_POOL_CLUBS)
    register_only = rule.get('registerOnly', False)
    # TEST roster coverage can never authorize a controlled sporting result.
    if rule.get('administrativeResults', False) is not False:
        raise ValueError('bottomPool: administrative results forbidden')
    if register_only and rule.get('administrativeResults') is not False:
        raise ValueError('catalogue pool: explicit non-administrative approval required')
    if not register_only:
        division_rows(work, country, comp_id, notes)
    base = work / 'data_json/worlds/2627'
    path = base / 'competitions/bottom_pools.json'
    doc = json.loads(path.read_text(encoding='utf-8'))
    own = [c for c in doc['clubs'] if c['country'] == country and c['home_pyramid_division'] == division]
    end = max(t['team']['team_ordinal'] + 1 for f in (base / 'teams').glob('*.json') if not f.name.endswith('_POOL.json')
              for t in json.loads(f.read_text(encoding='utf-8')).get('teams', []) if t['team']['country_number'] == country)
    end = max([end] + [c['proposed_native_ordinal'] + 1 for c in doc['clubs'] if c['proposed_native_file'] == country])
    if register_only:
        end = max(end, rule['firstOrdinal'])
    added = 0
    for name in rule['clubs']:
        native = (rule.get('nativeNames') or {}).get(name) or native_clubs.ascii_upper(name, 17)
        if not native or len(native) > 16 or native_clubs.ascii_upper(native, 16) != native:
            if register_only:
                raise ValueError('catalogue pool: invalid native name ' + name)
        if any(c['native_name'] == native for c in own):
            continue
        if end > 255:
            raise ValueError('bottomPool: nessun posto libero nel file del paese')
        pool_id = doc['storage']['next_pool_id']
        doc['clubs'].append({'key': '%d:%d' % (country, end + 1), 'proposed_native_file': country,
                             'proposed_native_ordinal': end, 'name': name, 'native_name': native,
                             'home_pyramid_division': division, 'identity_status': 'REAL_NAME_TEST_PLAYERS',
                             'administrative_test': False,
                             'roster': {'template': 'TEST_ZERO', 'base_slots': 16},
                             'pool_id': pool_id, 'country': country, 'storage': 'SHARED_WORLD_POOL',
                             'native_mapping_status': 'TAIL_SLOT_FROM_POOL_ID_PREPARED',
                             'provenance': rule['provenance']})
        detail = (approval.get('clubDetails') or {}).get(native) or {}     # real coach and kits, when approved
        if detail.get('coachName'):
            doc['clubs'][-1]['roster']['coach'] = native_clubs.ascii_upper(detail['coachName'], 22)
        if detail.get('kits'):
            doc['clubs'][-1]['roster']['kit'] = [[detail['kits'][side][k] for k in
                                                  ('shirt_type', 'stripes', 'basic', 'shorts', 'socks')]
                                                 for side in ('primary', 'secondary')]
        doc['storage']['next_pool_id'] = pool_id + 1
        end += 1
        added += 1
    if register_only:
        if added:
            import publish_files
            path.write_bytes(publish_files.encode(doc))
        notes.append('POOL CATALOGO: %d nuove identita, nessun movimento attivato' % added)
        return added
    keys = [c['key'] for c in doc['clubs'] if c['country'] == country and c['home_pyramid_division'] == division]
    keys += rule.get('nativeClubs') or []       # a pool identity that already is a team record
    entry = next((c for c in doc['countries'] if c.get('country') == country), None)
    if entry is None:
        entry = {'country': country, 'code': approval['country'], 'pyramids': []}
        doc['countries'].append(entry)
    pyramid = next((p for p in entry['pyramids'] if (p.get('comp_id'), p.get('division')) == (comp_id, division)), None)
    added += len(set(keys) - set((pyramid or {}).get('pool_keys') or [])) if rule.get('nativeClubs') else 0
    if pyramid is None:
        entry['pyramids'].append({'comp_id': comp_id, 'division': division, 'pool_keys': keys})
    else:
        pyramid['pool_keys'] = keys
    if rule.get('nativeClubs'):
        next(p for p in entry['pyramids']
             if (p.get('comp_id'), p.get('division')) == (comp_id, division))['native_pool'] = True
    if added:
        import publish_files
        path.write_bytes(publish_files.encode(doc))
    rows = set_rows(work, country, comp_id, [division],
                    {'pool': dict({'direct': rule['direct'], 'playoff': 0, 'provenance': rule['provenance']},
                                  **({'first_listed': True} if rule.get('firstListed') else {}),
                                  **({'regions': rule['regions']} if rule.get('regions') else {}))})
    if added or rows:
        notes.append('POOL: %d squadre aggiunte, %d retrocessioni nel pool' % (added, rule['direct']))
    return added + rows


def gazetteer(root, code):
    """Comune records of a GeoNames country dump (tools/data_compiler/.cache/geonames/<CC>.txt) -> {name: [(lat, lon)]}"""
    path = root / 'tools/data_compiler/.cache/geonames' / (code + '.txt')
    out = {}
    if path.exists():
        for line in path.read_text(encoding='utf-8').splitlines():
            f = line.split(chr(9))
            if len(f) > 7 and f[7] == 'ADM3':
                for name in {_fold(f[1]), _fold(f[2])}:
                    out.setdefault(name, []).append((round(float(f[4]), 4), round(float(f[5]), 4)))
    return out


def apply_club_locations(work, country, country_name, approval, root, notes):
    """Verified club positions of a country (approval "clubLocations": research list under docs/competition_research
    with club name and lat_e6/lon_e6) added to club_locations.json as the engine reads them (state V, integers).
    Rows of other countries are kept. -> clubs added or changed"""
    rel = approval.get('clubLocations')
    if not rel:
        return 0
    research = json.loads((root / 'docs/competition_research' / rel).read_text(encoding='utf-8'))
    keys = keys_by_name(work, country_name)
    pools = json.loads((work / 'data_json/worlds/2627/competitions/bottom_pools.json').read_text(encoding='utf-8'))
    pool = {native_clubs.ascii_upper(c['name'], 16): c['key'] for c in pools.get('clubs', [])
            if c['key'] in {k for e in pools.get('countries', []) if e.get('code') == country
                            for y in e['pyramids'] for k in y['pool_keys']}}
    path = work / 'data_json/worlds/2627/competitions/club_locations.json'
    doc = json.loads(path.read_text(encoding='utf-8')) if path.exists() else {'schema': 1, 'world': '2627', 'clubs': []}
    have = {r['club']: r for r in doc['clubs']}
    changed, unknown = 0, []
    for c in research['clubs']:
        name = native_clubs.ascii_upper(c['club'], 16)
        key = keys.get(name) or pool.get(name)
        if not key:
            unknown.append(c['club'])
            continue
        row = {'club': key, 'name': name, 'state': 'V', 'lat_e6': c['lat_e6'], 'lon_e6': c['lon_e6'],
               'source': c['source']}
        if have.get(key) != row:
            have[key] = row
            changed += 1
    if unknown:
        notes.append('POSIZIONI senza club nel gioco: %s' % ', '.join(unknown))
    if changed:
        doc['clubs'] = list(have.values())
        write_locations(path, doc)
        notes.append('POSIZIONI DEI CLUB: %d inserite' % changed)
    return changed


def location_rows(rows):
    """The game's JSON reader has no fractions: one decimal number makes the whole file unreadable for the engine,
    so the town coordinates of the exchange research are written as text."""
    return [dict(r, **{k: str(r[k]) for k in ('lat', 'lon') if isinstance(r.get(k), float)}) for r in rows]


def write_locations(path, doc):
    nl = chr(10)
    head = [' %s: %s,' % (json.dumps(k), json.dumps(v, ensure_ascii=False)) for k, v in doc.items() if k != 'clubs']
    clubs = (',' + nl).join('  ' + json.dumps(c, ensure_ascii=False) for c in location_rows(doc['clubs']))
    path.write_bytes(nl.join(['{'] + head + [' "clubs": [', clubs, ' ]', '}', '']).encode('utf-8'))


def club_locations(work, approval, root, notes):
    """Writes competitions/<locations> from the research list "towns" (club name, home town, "pool" for the shared
    pool, coordinates; coordinates left out are read from the GeoNames dump). Keys and divisions come from the team
    files. -> False if a club or a town cannot be resolved (nothing written)."""
    geo = approval.get('geographicExchange') or {}
    if not geo.get('towns'):
        return True
    research = json.loads((root / 'docs/competition_research' / geo['towns']).read_text(encoding='utf-8'))
    teams = work / 'data_json/worlds/2627/teams'
    name_of = approval['country']
    country_name = next(json.loads(f.read_text(encoding='utf-8'))['country_name'] for f in sorted(teams.glob('*.json'))
                        if json.loads(f.read_text(encoding='utf-8'))['teams'][0]['team']['country_number'] == geo['country'])
    keys = keys_by_name(work, country_name)
    divisions = {}
    for f in sorted(teams.glob('*.json')):
        for t in json.loads(f.read_text(encoding='utf-8'))['teams']:
            divisions.setdefault((native_clubs.norm_country(country_name), t['team']['team_name']), t['team']['league'])
    pool = {}
    pool_file = teams / ('%s_POOL.json' % country_name.upper().replace(' ', '_'))
    if pool_file.exists():
        for t in json.loads(pool_file.read_text(encoding='utf-8'))['teams']:
            pool[t['team']['team_name']] = '%d:%d' % (t['team']['country_number'], t['team']['team_ordinal'] + 1)
    places = gazetteer(root, research.get('geonames', ''))
    out, bad = [], []
    for c in research['clubs']:
        key = (pool if c.get('pool') else keys).get(c['name'])
        point = (c['lat'], c['lon']) if 'lat' in c else None
        if point is None:
            found = places.get(_fold(c['town']), [])
            point = found[0] if len(found) == 1 else None
        if key is None or point is None:
            bad.append(c['name'])
            continue
        row = {'club': key, 'name': c['name']}
        if c.get('pool'):
            row['pool'] = True
        else:
            row['division'] = divisions[(native_clubs.norm_country(country_name), c['name'])]
        row.update(town=c['town'], lat=point[0], lon=point[1])
        out.append(row)
    if bad:
        notes.append('BLOCCATE CITTA: %s' % ', '.join(bad))
        return False
    head = [('schema', 1), ('world', '2627'), ('country', geo['country']), ('provenance', research['provenance'])]
    nl = chr(10)
    lines = [' %s: %s,' % (json.dumps(k), json.dumps(v, ensure_ascii=False)) for k, v in head]
    clubs = (',' + nl).join('  ' + json.dumps(c, ensure_ascii=False) for c in out)
    text = nl.join(['{'] + lines + [' "clubs": [', clubs, ' ]', '}', ''])
    path = work / 'data_json/worlds/2627/competitions' / geo['locations']
    new = json.loads(text)
    new['clubs'] = location_rows(new['clubs'])
    if path.exists():       # rows other countries added in the engine's format (state, lat_e6) are kept
        new['clubs'] += [r for r in json.loads(path.read_text(encoding='utf-8'))['clubs']
                         if 'lat_e6' in r and r['club'] not in {c['club'] for c in new['clubs']}]
    if not path.exists() or json.loads(path.read_text(encoding='utf-8')) != new:
        write_locations(path, new)
        notes.append('CITTA DEI CLUB: %d' % len(out))
    return True


def league_exchange(work, approval, notes, root=ROOT):
    """Play-outs of listed divisions (approval "leaguePlayouts") and the exchange between two tiers of parallel
    groups redrawn by geography every season (approval "geographicExchange", club places in "locations").
    Group anchors = the mean position of the group's clubs in the starting season. -> rows changed"""
    plays, geo = approval.get('leaguePlayouts'), approval.get('geographicExchange')
    if not plays and not geo:
        return 0
    import definition_publish as dp
    base = work / 'data_json/worlds/2627'
    path = base / 'competitions/league_calendar.json'
    raw = path.read_bytes()
    cal = json.loads(raw)
    places = {}
    if geo and not club_locations(work, approval, root, notes):
        return 0
    if geo:
        loc = json.loads((base / 'competitions' / geo['locations']).read_text(encoding='utf-8'))
        places = {c['club']: dict(c, lat=float(c['lat']), lon=float(c['lon'])) for c in loc['clubs'] if 'lat' in c}
    staged = {}
    for row in cal['leagues']:
        new = dict(row)
        for rule in (plays, geo):
            if not rule or (row.get('team_number'), row.get('comp_id')) != (rule['country'], rule['compId']):
                continue
            if rule is plays and row.get('division') in rule['divisions']:
                new['playout'] = rule['playout']
            if rule is geo and row.get('division') in (geo.get('bottomExchange') or {}).get('divisions', []):
                new['playout'] = geo['bottomExchange']['playout']
            if rule is geo and row.get('division') == 0:
                def point(lat, lon):
                    # integers: the game's JSON reader has no decimals
                    return {'x': int(round(lon * 10 * geo['lonWeight'])), 'y': int(round(lat * 10000))}
                anchors = []
                for group in geo['upperGroups'] + geo['lowerGroups']:
                    own = [c for c in places.values() if c.get('division') == group]
                    anchors.append(dict(group=group, **point(sum(c['lat'] for c in own) / len(own),
                                                             sum(c['lon'] for c in own) / len(own))))
                new['regional_exchange'] = {
                    'routing_policy': 'GEOGRAPHIC', 'upper_groups': geo['upperGroups'],
                    'lower_groups': geo['lowerGroups'], 'provenance': geo['provenance'], 'anchors': anchors,
                    'routing': [dict(club=k, **point(c['lat'], c['lon'])) for k, c in places.items()]}
        if new != row:
            staged[dp.selector(new)] = new
    if geo and geo.get('bottomExchange'):
        bottom_exchange(work, geo, notes)
    if staged:
        path.write_bytes(dp.render_array_update(raw, cal, staged, dp.selector))
        notes.append('PLAYOUT E SCAMBIO: %d righe di calendario aggiornate' % len(staged))
    return len(staged)


def bottom_exchange(work, geo, notes):
    """Clubs relegated out of every lower group (leagues.json): the same number comes up from the group's pool."""
    import definition_publish as dp
    path = work / 'data_json/worlds/2627/competitions/leagues.json'
    raw = path.read_bytes()
    data = json.loads(raw)
    def family(x):
        return (x['comp']['team_number'], x['comp']['comp_id'])
    row = next(x for x in data['leagues'] if family(x) == (geo['country'], geo['compId']))
    down = geo['bottomExchange']['relegated']
    new = dict(row, divisions=[dict(d, relegated=down) if i in geo['lowerGroups'] else d
                               for i, d in enumerate(row['divisions'])])
    if new != row:
        path.write_bytes(dp.render_array_update(raw, data, {family(row): new}, family))
        notes.append('RETROCESSIONI: %d per girone verso il pool' % down)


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


def approved_native_squad_targets(work, root, country, research, notes, *, report_missing=False, owners=None):
    """Resolve existing approved archive labels against unique active country rows.

    Return raw native keys, never segment arithmetic or guest alias copies.
    Approval authorizes the archive; this does not certify new observations.
    """
    from collections import defaultdict
    import sys
    sys.path.insert(0, str(ROOT / 'SWOS_Roster_Research'))
    from native_roster_scope import raw_key, active_rows, national_scope
    base = work / 'data_json/worlds/2627'
    def load(folder):
        return {p.name: json.loads(p.read_bytes()) for p in (base / folder).glob('*.json')}
    teams, extras = load('teams'), load('squad_extras')
    manifest = json.loads((base / 'competitions/team_files.json').read_bytes())
    records = json.loads((root / 'docs/NATIONAL_ROSTER_SOURCE_MAP_2627.json').read_bytes())['records']
    _, associations = national_scope(records, manifest)
    skipped = active_rows(teams, extras, manifest)
    labels = defaultdict(set)
    overlays = {raw_key(row): row for doc in extras.values() for row in doc['teams']}
    for doc in teams.values():
        for row in doc['teams']:
            raw = raw_key(row)
            if raw in skipped or row['team']['country_number'] in range(80, 86):
                continue
            if associations.get(row['team']['country_number']) == {country}:
                labels[row['team']['team_name']].add(raw)
            if owners is not None:
                for player in row['players'] + overlays.get(raw, {}).get('extra_players', []):
                    if player['player_name'] != 'TEST':
                        owners.setdefault(person(player['player_name']), set()).add(raw)
    if owners is not None:
        from verified_extra_batch import packed_pool_names
        pool = base / 'competitions/bottom_pools.json'
        if pool.is_file():
            for row in json.loads(pool.read_bytes())['clubs']:
                for name in packed_pool_names({'clubs':[row]}):
                    owners.setdefault(person(name), set()).add('POOL:'+str(row['pool_id']))
    claims = defaultdict(list)
    for club in research['clubs']:
        name = club['club']
        matches = labels[name] | labels[native_clubs.ascii_upper(name, 16)]
        if len(matches) == 1:
            claims[next(iter(matches))].append(club)
        elif matches or report_missing:
            notes.append('BLOCCATA ROSA %s: %s' % (name, 'identita nativa ambigua' if matches else 'club nativo non risolto'))
    result = {}
    for raw, rows in claims.items():
        if any(row != rows[0] for row in rows[1:]):
            notes.append('BLOCCATA ROSA %s: archivi approvati discordanti' % raw)
        else:
            result[raw] = rows[0]
    return result


def approved_squad_delta(team, overlay, players, table, owners, raw, archive, *, full=False):
    """Existing approved archive: fill only genuinely missing players or exact TEST slots.

    Use the native builder, retain old slot UUIDs and the base checksum contract.
    No alias or transfer inference; ambiguous names and full-list disagreements
    are review items. The archived approval is not a new provider/cutoff proof.
    """
    from copy import deepcopy
    base = team['players']; head = team['team']
    old = overlay.get('extra_players', []) if overlay else []
    if (len(base) != 16 or len(old) > 14 or native_clubs.checksum(base) != team['checksum'] or
            (overlay and (overlay['checksum'] != team['checksum'] or
             any(overlay['team'].get(k) != head[k] for k in ('country_number','team_ordinal','team_name'))))):
        return None, ['overlay o checksum non valido']
    squad = deepcopy(base + old)
    from collections import Counter
    labels = [person(native_clubs.ascii_upper(p['name'], 22)) for p in players]
    actual = {person(p['player_name']) for p in squad if p['player_name'] != 'TEST'}
    counts = Counter(labels)
    notes, rest = [], []
    for p,label in zip(players,labels):
        if label == {'TEST'}:
            continue  # explicit archival placeholder, never a real player
        if not label or counts[label]>1:
            notes.append('nome archivio ambiguo/non rappresentabile: '+p['name']); continue
        if label not in actual:
            rest.append((p,label))
    if not rest:
        return None, notes
    if (full or len(players) >= 16) and not actual <= set(labels):
        return None, notes+['lista completa discordante con giocatori reali: riconciliare identita prima di aggiungere']
    added = 0
    for p,label in rest:
        if owners.get(label, set()) - {raw} or any(label < n or n < label for n in actual):
            notes.append('identita/omonimia da verificare: ' + p['name']); continue
        role = native_clubs.POS.get(p['pos'])
        if role is None or native_clubs.nat_index(table, p['nat']) is None:
            notes.append('ruolo/nazionalita non rappresentabile: ' + p['name']); continue
        eligible = [i for i,x in enumerate(squad) if x['player_name']=='TEST' and x['position']==role]
        slot = min(eligible, key=lambda i:(i>=16, squad[i]['shirt_number']!=p.get('no'),i)) if eligible else None
        if slot is None and len(squad) >= 30:
            # A real player always replaces a remaining TEST, whatever its role;
            # keep at least two goalkeepers in the squad.
            keepers = sum(x['position'] == 0 for x in squad)
            spare = [i for i,x in enumerate(squad) if x['player_name']=='TEST' and (x['position'] or keepers>2)]
            if not spare:
                notes.append('rosa piena: ' + p['name']); continue
            roles = Counter(squad[i]['position'] for i in spare)
            slot = min(spare, key=lambda i:(-roles[squad[i]['position']], i>=16, i))
        taken = {x['shirt_number'] for i,x in enumerate(squad) if i!=slot}
        proposed = dict(p)
        if slot is not None and not proposed.get('no'):
            proposed['no'] = squad[slot]['shirt_number']
        built, why = native_clubs.build_extras(uuid.UUID(team['uuid']), [proposed], taken, table, 1)
        if not built:
            notes.extend(why); continue
        player = built[0]
        player['uuid'] = (squad[slot]['uuid'] if slot is not None else
                          str(uuid.uuid5(uuid.UUID(team['uuid']), 'extra/%d' % (len(squad)-16))))
        if any(x['uuid']==player['uuid'] for i,x in enumerate(squad) if i!=slot):
            notes.append('slot UUID gia presente: ' + p['name']); continue
        player['research'] = {'status':'APPROVED_ARCHIVE', 'archive':archive, 'full_name':p['name']}
        if slot is None:
            squad.append(player)
        else:
            squad[slot] = player
        actual.add(label); owners.setdefault(label,set()).add(raw); added += 1
    if not added:
        return None, notes
    return (squad[:16], squad[16:], added), notes


def approved_squad_delta_selftest():
    from copy import deepcopy
    uid = uuid.uuid4()
    def player(i, name, role):
        return {'uuid':str(uuid.uuid5(uid,str(i))), 'player_name':name, 'position':role,
                'shirt_number':i+1, **dict.fromkeys(('passing','velocity','heading','tackling','control','speed','finishing','price'),0)}
    base = [player(i,'REAL '+str(i),6) for i in range(16)]
    base[0]['player_name'] = 'TEST'
    row = {'uuid':str(uid),'checksum':native_clubs.checksum(base),'players':base,
           'team':{'country_number':8,'team_ordinal':0,'team_name':'TEST CLUB'}}
    overlay = {'uuid':str(uid),'checksum':row['checksum'],'team':row['team'],'extra_players':[player(16,'TEST',6)]}
    archive = [{'name':n,'no':None,'nat':'ENG','pos':'CM'} for n in ('NEW ONE','NEW TWO','NEW THREE')]
    before = deepcopy((row,overlay,archive))
    # full 30-man squad whose only TEST records have other roles: still replaced
    full = [player(i,'TEST' if i in (3,20,29) else 'REAL '+str(i),1 if i in (3,20,29) else 0 if i<2 else 6) for i in range(30)]
    frow = dict(row,players=full[:16],checksum=native_clubs.checksum(full[:16]))
    fover = dict(overlay,checksum=frow['checksum'],extra_players=full[16:])
    res,fnotes = approved_squad_delta(frow,fover,archive,{'ENG':8},{},'8:1','synthetic')
    assert not fnotes and res[2]==3 and len(res[0])+len(res[1])==30
    assert not [x for x in res[0]+res[1] if x['player_name']=='TEST']
    result,notes = approved_squad_delta(row,overlay,archive,{'ENG':8},{},'8:1','synthetic')
    a,b,count = result
    assert not notes and count==3 and a[1:]==base[1:] and a[0]['uuid']==base[0]['uuid']
    assert b[0]['uuid']==overlay['extra_players'][0]['uuid'] and len(b)==2
    assert (row,overlay,archive)==before
    done = dict(row,players=a,checksum=native_clubs.checksum(a))
    assert approved_squad_delta(done,dict(overlay,checksum=done['checksum'],extra_players=b),archive,{'ENG':8},{},'8:1','synthetic')==(None,[])
    assert approved_squad_delta(row,overlay,archive,{'ENG':8},{person('NEW ONE'):{'9:1'}},'8:1','synthetic')[0][2]==2
    assert approved_squad_delta(row,overlay,archive,{'ENG':8},{},'8:1','synthetic',full=True)[0] is None
    mixed = archive+[dict(archive[0],name='TEST'),dict(archive[0]),dict(archive[0],name='NEW FOUR')]
    delta,gaps=approved_squad_delta(row,overlay,mixed,{'ENG':8},{},'8:1','synthetic')
    assert delta[2]==3 and len(gaps)==2 and all('NEW ONE' in gap for gap in gaps)
    print('PASS approved archive delta: TEST/EXTRA append, preserved UUID/real records, no-op, foreign identity and full-list conflict')


def apply_extra_squads(work, country_name, approval, root, table):
    """Players added to the extras (places 17..30) of clubs already in the game (approval "extraSquads": research list
    under docs/competition_research with name, position, nationality, shirt). Existing players are never touched, a
    name already in the club is not added twice, skills and price stay 0. -> (notes, players added)"""
    rel = approval.get('extraSquads')
    if not rel:
        return [], 0
    research = country_operational.approved_squad(root, approval, 'extraSquads')
    notes, total = [], 0
    owners = {}
    wanted = approved_native_squad_targets(work, root, approval['country'], research, notes, report_missing=True, owners=owners)
    for f in sorted((work / 'data_json/worlds/2627/teams').glob('*.json')):
        doc = json.loads(f.read_text(encoding='utf-8'))
        xp = work / 'data_json/worlds/2627/squad_extras' / f.name
        have = {e['uuid']: e for e in json.loads(xp.read_text(encoding='utf-8'))['teams']} if xp.exists() else {}
        entries, team_changed = [], False
        for t in doc.get('teams', []):
            number, ordinal = t['team']['country_number'], t['team']['team_ordinal']
            players = (wanted.get('%d:%d' % (number, ordinal + 1)) or {}).get('players')
            if not players:
                continue
            raw = '%d:%d' % (number, ordinal + 1)
            result, gaps = approved_squad_delta(t, have.get(t['uuid']), players, table, owners, raw, rel)
            notes.extend('BLOCCATA ROSA %s: %s' % (t['team']['team_name'], gap) for gap in gaps)
            if result:
                base, extra, added = result
                if base != t['players']:
                    t['players'], t['checksum'] = base, native_clubs.checksum(base)
                    team_changed = True
                entries.append({'uuid': t['uuid'], 'checksum': t['checksum'], 'team': {
                    'country_number': number, 'team_ordinal': ordinal,
                    'team_name': t['team']['team_name']}, 'extra_players': extra})
                total += added
        if team_changed:
            f.write_bytes(native_clubs.encode(doc))
        if entries:
            path, xdoc = native_clubs.upsert_extras('2627', f, doc, entries, work / 'data_json/worlds/2627/squad_extras')
            compact = path.exists() and path.read_bytes().count(b'\n') <= 1     # a minified file stays minified
            path.write_bytes(json.dumps(xdoc, ensure_ascii=False, separators=(',', ':')).encode('utf-8') if compact
                             else native_clubs.encode(xdoc))
    if total:
        notes.append('EXTRA: %d giocatori aggiunti alle rose' % total)
    return notes, total


def apply_club_squads(work, country_name, approval, root, db, table, *, roster_only=False, include_pool=True):
    """Approved full clubSquads: complete gaps, preserve every real player.

    The established C all-TEST builder remains available for a complete safe
    lineup. Mixed/incomplete squads and R-only use the shared archive delta.
    R-only never changes a club's coach or kit. -> (notes, clubs filled)
    """
    rel = approval.get('clubSquads')
    if not rel:
        return [], 0
    research = country_operational.approved_squad(root, approval, 'clubSquads')
    notes, filled = [], 0
    owners = {}
    wanted = approved_native_squad_targets(work, root, approval['country'], research, notes, owners=owners)
    manifest = json.loads((work / 'data_json/worlds/2627/competitions/team_files.json').read_text(encoding='utf-8'))
    segments = {e['number']: e['country'] for e in manifest.get('files', []) if 'country' in e}
    for f in sorted((work / 'data_json/worlds/2627/teams').glob('*.json')):
        doc = json.loads(f.read_text(encoding='utf-8'))
        entries, changed = [], False
        xp = work / 'data_json/worlds/2627/squad_extras' / f.name
        old_extras = {r['uuid']:r for r in json.loads(xp.read_text(encoding='utf-8'))['teams']} if xp.is_file() else {}
        for t in doc.get('teams', []):
            number, ordinal = t['team']['country_number'], t['team']['team_ordinal']
            key = '%d:%d' % ((segments[number], 257 + ordinal) if number in segments else (number, ordinal + 1))
            raw = '%d:%d' % (number, ordinal + 1)
            club = wanted.get(raw)
            if not club:
                continue
            old = old_extras.get(t['uuid'])
            if old and (old.get('checksum') != t['checksum'] or any(old['team'].get(k) != t['team'][k] for k in ('country_number','team_ordinal','team_name'))):
                notes.append('BLOCCATA ROSA %s: overlay non associato al TEAM' % club['club'])
                continue
            previous_extra = old['extra_players'] if old else []
            players = [p for p in club['players'] if native_clubs.nat_index(table, p['nat']) is not None]
            slots, why = native_clubs.assign_slots(players)
            labels = [person(native_clubs.ascii_upper(p['name'],22)) for p in club['players']]
            all_test = all(p['player_name']=='TEST' for p in t['players']+previous_extra)
            safe_full = (len(players)==len(club['players']) and len(set(labels))==len(labels) and
                         all(label and label!={'TEST'} and not owners.get(label,set())-{raw} for label in labels))
            if roster_only or not all_test or not slots or not safe_full:
                result,gaps = approved_squad_delta(t,old,club['players'],table,owners,raw,rel,full=True)
                notes.extend('BLOCCATA ROSA %s: %s' % (club['club'],gap) for gap in gaps)
                if result:
                    base,extra,added = result
                    t['players'],t['checksum'] = base,native_clubs.checksum(base)
                    entries.append({'uuid':t['uuid'],'checksum':t['checksum'],'team':{
                        k:t['team'][k] for k in ('country_number','team_ordinal','team_name')},'extra_players':extra})
                    changed,filled = True,filled+1
                    notes.append('ROSA %s: %d lacune completate' % (club['club'],added))
                continue
            # a source without colours or manager keeps what the club already has (EFEM publishes no kits)
            kit = club.get('kit') or {side: {k: t['team']['%s_%s%s' % (side, k, '' if k == 'shirt_type' else '_color')] for k in
                                             ('basic', 'stripes', 'shirt_type', 'shorts', 'socks')}
                                      for side in ('primary', 'secondary')}
            coach = club.get('coach') or t['team']['coach_name']
            built, _ = native_clubs.build_team('2627', number, ordinal, t['team']['team_name'], coach,
                                               t['team']['tactics'], kit['primary'], kit['secondary'], slots, table, None)
            for before, after in zip(t['players'], built['players']):
                after['uuid'] = before['uuid']
            t['players'], t['checksum'] = built['players'], built['checksum']
            for field, value in built['team'].items():
                if field == 'coach_name' or field.startswith(('primary_', 'secondary_')):
                    t['team'][field] = value
            used = {s['player']['name'] for s in slots}
            extra, _ = native_clubs.build_extras(uuid.UUID(t['uuid']), [p for p in players if p['name'] not in used],
                                                 {p['shirt_number'] for p in t['players']}, table)
            for before, after in zip(previous_extra, extra):
                after['uuid'] = before['uuid']
            entries.append({'uuid': t['uuid'], 'checksum': t['checksum'], 'team': {
                'country_number': number, 'team_ordinal': ordinal, 'team_name': t['team']['team_name']},
                'extra_players': extra})
            if club.get('coach'):
                rec, _ = coaches.ensure(db, club['coach'], None, club_key=key)
                if (rec.get('current') or {}).get('club') != key:
                    coaches.set_current(rec, key, None, [{'ref': 'approved by the user'}], 'EMPLOYED', 'V')
            for label in labels:
                owners.setdefault(label,set()).add(raw)
            changed, filled = True, filled + 1
        if changed:
            f.write_bytes(native_clubs.encode(doc))
            path, xdoc = native_clubs.upsert_extras('2627', f, doc, entries, work / 'data_json/worlds/2627/squad_extras')
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(native_clubs.encode(xdoc))
    if include_pool:
        pool_research = research if not roster_only else dict(research,clubs=[c for c in research['clubs'] if c not in wanted.values()])
        filled += pool_squads(work, pool_research, db, table, notes, country_number(approval['country'], work),
                             roster_only=roster_only, owners=owners if roster_only else None)
    if filled:
        notes.append('ROSE REALI: %d squadre TEST completate' % filled)
    return notes, filled


def plan_approved_rosters(root, country, staged):
    """Standalone R: stage existing approved archive readers with reviewed R.

    Use a private copy and the same TEAM/EXTRA writer as C. Return one combined
    file plan to the existing publisher; no writes to live input or sporting
    membership. Catalogue-only approvals retain their original C boundary.
    """
    import publish_files
    root = Path(root).resolve()
    with country_operational.operation(root, country):
        approval = load_approval(country, root)
        if not approval or approval.get('catalogueOnly') or not any(approval.get(k) for k in ('extraSquads','clubSquads')):
            return staged, []
        with tempfile.TemporaryDirectory(prefix='swos_approved_rosters_') as td:
            work = Path(td)
            prefix = Path('data_json/worlds/2627')
            for name in ('teams','squad_extras','competitions'):
                shutil.copytree(root / prefix / name, work / prefix / name)
            for rel, data in staged.items():
                path = Path(rel)
                if path.parent not in (prefix/'teams', prefix/'squad_extras') or path.suffix!='.json':
                    raise ValueError('Unexpected staged R file: '+str(path))
                (work/path).write_bytes(data if isinstance(data,bytes) else publish_files.encode(data))
            table = native_clubs.nationality_table()
            db = coaches.load('2627', root/'data_json/coaches/2627.json')
            notes, added = apply_extra_squads(work, country, approval, root, table)
            more, filled = apply_club_squads(work, country, approval, root, db, table, roster_only=True, include_pool=True)
            notes += more
            country_operational.assert_current(root, country)
            docs = changed_files(work, root)
            pool_path = prefix/'competitions/bottom_pools.json'
            if any(Path(k).parent not in (prefix/'teams',prefix/'squad_extras') and Path(k)!=pool_path for k in docs):
                raise ValueError('Unexpected approved R change outside TEAM/EXTRA/pool')
            notes.append('RESULT ROSE ARCHIVI APPROVATI | giocatori delta=%d | clubSquads aggiornati=%d | file piano=%d' % (added,filled,len(docs)))
            return docs, notes


def approved_rosters_integration_selftest():
    """Positive complete preview -> shared writer -> exact no-op, isolated data."""
    import publish_files
    with tempfile.TemporaryDirectory(prefix='swos_approved_R_test_') as td:
        root=Path(td); prefix=Path('data_json/worlds/2627')
        def put(rel,value):
            path=root/rel; path.parent.mkdir(parents=True,exist_ok=True)
            path.write_bytes(publish_files.encode(value)); return path
        put(country_data.MATRIX,{'rows':[{'row':1,'world':'2627','technicalIdentity':{'country':'ENG'}}],'ceOnlyEntries':[]})
        put('docs/NATIONAL_ROSTER_SOURCE_MAP_2627.json',{'records':[{'fifa':'ENG','expanded':{'nationality':8},'source':{'team_file':8}}]})
        put(prefix/'competitions/team_files.json',{'files':[],'aliases':[]})
        def fact(name,no=None):return {'name':name,'pos':'CM','nat':'ENG','no':no}
        slots=[{'player':fact('TEST' if i==0 else 'BASE '+str(i),i+1),'position':6,'derived':False} for i in range(16)]
        kit={'shirt_type':0,'stripes':1,'basic':1,'shorts':1,'socks':1}
        row,_=native_clubs.build_team('2627',8,0,'EXAMPLE','REAL COACH',0,kit,kit,slots,{'ENG':8},None)
        team_path=prefix/'teams/ENGLAND.json'; extra_path=prefix/'squad_extras/ENGLAND.json'
        put(team_path,{'type':'team','country':8,'country_name':'ENGLAND','count':1,'teams':[row]})
        put(extra_path,{'type':'squad_extras','world':'2627','country':8,'teams':[]})
        def packed(name,i):return (bytes([8,0,i+1])+name.encode('ascii').ljust(23,bytes(1))+bytes([6<<5])).ljust(38,bytes(1)).hex()
        base=[{'slot':i,'record':packed('POOL '+str(i),i)} for i in range(16)]
        pool={'key':'8:99','pool_id':4,'country':8,'name':'POOL CLUB','native_name':'POOL CLUB','administrative_test':False,
              'identity_status':'REAL_NAME_REAL_PLAYERS','roster':{'real_players':base,'coach':'POOL COACH'}}
        pool_path=prefix/'competitions/bottom_pools.json'
        put(pool_path,{'clubs':[pool],'countries':[]})
        put('docs/competition_research/squads/2627/ENG_extras.json',{'clubs':[{'club':'EXAMPLE','players':[fact('NEW ONE'),fact('NEW TWO'),fact('TEST')]}]})
        put('docs/competition_research/squads/2627/ENG_clubs.json',{'clubs':[{'club':'POOL CLUB','coach':'NOT TO BE WRITTEN',
            'players':[fact('POOL '+str(i),i+1) for i in range(16)]+[fact('POOL NEW',22),fact('TEST')]}]})
        put(country_data.section_path('ENG','2627','approval'),{'schema':SCHEMA,'country':'ENG','world':'2627','approvedBy':'synthetic approval',
            'competitions':{},'extraSquads':'squads/2627/ENG_extras.json','clubSquads':'squads/2627/ENG_clubs.json'})
        before={p:p.read_bytes() for p in root.rglob('*.json')}
        docs,notes=plan_approved_rosters(root,'ENG',{})
        assert set(docs)=={p.as_posix() for p in (team_path,extra_path,pool_path)},notes
        assert before=={p:p.read_bytes() for p in root.rglob('*.json')}
        assert not any(n.startswith('BLOCCATA') for n in notes),notes
        updated=json.loads(docs[team_path.as_posix()])['teams'][0]
        assert updated['team']==row['team'] and updated['players'][1:]==row['players'][1:]
        assert updated['players'][0]['uuid']==row['players'][0]['uuid'] and updated['players'][0]['player_name']=='NEW ONE'
        x=json.loads(docs[extra_path.as_posix()])['teams'][0]
        assert x['checksum']==updated['checksum'] and x['extra_players'][0]['player_name']=='NEW TWO'
        new_pool=json.loads(docs[pool_path.as_posix()]); assert new_pool['countries']==[]
        after=new_pool['clubs'][0];assert after['key']==pool['key'] and after['roster']['real_players']==base and after['roster']['coach']=='POOL COACH'
        assert len(after['roster']['extra_players'])==1
        assert publish_files.publish(docs,root)==3
        assert not plan_approved_rosters(root,'ENG',{})[0]
    print('PASS approved R integration: real TEAM/EXTRA/pool writer, preview, UUID/metadata preservation, repeat no-op (synthetic)')


def pool_extras(row, club, table):
    """Complete approved pool EXTRA without replacing existing real records.

    This is the existing approval/CE-gated writer. An explicit TEST slot may
    be replaced by a player of the same role; never remove a real player or
    infer a missing base identity. Append only within the existing 30 limit.
    """
    roster = row['roster']
    if roster.get('nativeBinding') is not None:
        return 0  # preserve continuing UUID/hash metadata; annual reviewed writer handles moves
    base = [bytes.fromhex(p['record']) for p in roster['real_players']]
    extra = [bytes.fromhex(p) for p in roster.get('extra_players', [])]
    if len(base) != 16 or len(extra) > 14 or any(len(p) != 38 for p in base + extra):
        return 0
    def name(record):
        return record[3:26].split(bytes(1))[0].decode('ascii')
    names = {name(r) for r in base}
    real_extra = [name(r) for r in extra if name(r) != 'TEST']
    all_real = names | set(real_extra)
    if len(names) != 16 or len(all_real) != 16 + len(real_extra) or 'TEST' in names or '' in all_real:
        return 0
    incoming = [native_clubs.ascii_upper(p['name'], 22) for p in club['players']]
    if len(set(incoming)) != len(incoming) or not names <= set(incoming) or '' in incoming or 'TEST' in incoming:
        return 0
    changed = False
    for p, label in zip(club['players'], incoming):
        if label in all_real:
            continue
        role = native_clubs.POS.get(p['pos'])
        if role is None or native_clubs.nat_index(table, p.get('nat')) is None:
            continue
        slot = next((i for i, record in enumerate(extra) if name(record) == 'TEST' and record[26] >> 5 == role), None)
        if slot is None and len(extra) >= 14:
            continue
        taken = {r[2] for r in base} | {r[2] for i,r in enumerate(extra) if i != slot}
        players, _ = native_clubs.build_extras(uuid.UUID(int=0), [p], taken, table, limit=1)
        if not players:
            continue
        pl = players[0]
        record = (bytes([pl['nationality'], 0, pl['shirt_number']])
                  + pl['player_name'].encode('ascii').ljust(23, bytes(1))
                  + bytes([pl['position'] << 5])).ljust(38, bytes(1))
        if slot is None:
            extra.append(record)
        else:
            extra[slot] = record
        all_real.add(label)
        changed = True
    if changed:
        roster['extra_players'] = [r.hex() for r in extra]
    return int(changed)


def pool_extras_selftest():
    from copy import deepcopy
    def packed(name, shirt, role=6):
        return (bytes([8,0,shirt])+name.encode('ascii').ljust(23,bytes(1))+bytes([role<<5])).ljust(38,bytes(1)).hex()
    base = [{'slot':i,'record':packed('BASE '+str(i),i+1)} for i in range(16)]
    old = [packed('REAL EXTRA',17),packed('TEST',18),packed('TEST',19,0)]
    row={'key':'8:99','pool_id':4,'roster':{'real_players':base,'extra_players':old}}
    club={'players':[{'name':'BASE '+str(i),'no':i+1,'pos':'CM','nat':'ENG'} for i in range(16)] +
                    [{'name':'New Player','no':18,'pos':'CM','nat':'ENG'}, {'name':'Second Player','no':20,'pos':'CM','nat':'ENG'}]}
    before=deepcopy(row)
    assert pool_extras(row,club,{'ENG':8})==1
    extra=row['roster']['extra_players']
    assert extra[0]==old[0] and extra[2]==old[2] and len(extra)==4
    assert bytes.fromhex(extra[1])[3:26].split(b'\0')[0]==b'NEW PLAYER'
    assert bytes.fromhex(extra[3])[3:26].split(b'\0')[0]==b'SECOND PLAYER'
    assert row['roster']['real_players']==before['roster']['real_players'] and row['key']==before['key'] and row['pool_id']==before['pool_id']
    saved=deepcopy(row)
    assert pool_extras(row,club,{'ENG':8})==0 and row==saved
    dup=deepcopy(club);dup['players'].append(dup['players'][-1])
    assert pool_extras(row,dup,{'ENG':8})==0 and row==saved
    partial=deepcopy(before);partial['roster']['real_players']=base[:-1]
    assert pool_extras(partial,club,{'ENG':8})==0
    print('PASS pool EXTRA: exact TEST replacement, real records preserved, append and no-op')


def pool_squads(work, research, db, table, notes, country, *, roster_only=False, owners=None):
    """The same research for reserve pool clubs (no team file): 16 players, coach and kits go into the club's
    "roster" in bottom_pools.json. A club that already has real players is never touched. -> clubs filled"""
    path = work / 'data_json/worlds/2627/competitions/bottom_pools.json'
    if not path.is_file():
        return 0
    doc = json.loads(path.read_text(encoding='utf-8'))
    if country is None:
        notes.append('POOL ROSE: paese nativo non risolto, nessuna scrittura')
        return 0
    filled = 0
    for row in doc['clubs']:
        if row.get('country') != country or row.get('administrative_test') is not False or row.get('identity_status') not in ('REAL_NAME_REAL_PLAYERS','REAL_NAME_TEST_PLAYERS'):
            continue
        matches = [c for c in research['clubs'] if c['club'] == row['name'] or native_clubs.ascii_upper(c['club'],17) == row['native_name']]
        if len(matches) != 1:
            if matches:
                notes.append('BLOCCATA ROSA POOL %s: identita ambigua' % row['name'])
            continue
        club = matches[0]
        if row['roster'].get('nativeBinding') is not None:
            from verified_extra_batch import packed_pool_names
            current={person(n) for n in packed_pool_names({'clubs':[row]})}
            incoming={person(native_clubs.ascii_upper(p['name'],22)) for p in club['players']} - {frozenset({'TEST'})}
            if incoming-current:
                notes.append('BLOCCATA ROSA POOL %s: aggiornamento identita annuale revisionato richiesto' % row['name'])
            continue
        if roster_only:
            club = dict(club,players=[p for p in club['players'] if person(p['name'])!={'TEST'}])
            from verified_extra_batch import packed_pool_names
            target = 'POOL:'+str(row['pool_id'])
            same = [r for r in doc['clubs'] if r.get('country')==country and
                    (club['club']==r['name'] or native_clubs.ascii_upper(club['club'],17)==r['native_name'])]
            current = {person(n) for n in packed_pool_names({'clubs':[row]})}
            labels = [person(native_clubs.ascii_upper(p['name'],22)) for p in club['players']]
            incoming = set(labels)
            if len(same)!=1 or len(incoming)!=len(labels) or not all(incoming) or frozenset({'TEST'}) in incoming:
                notes.append('BLOCCATA ROSA POOL %s: identita/nomi ambigui' % row['name']); continue
            if not current <= incoming and incoming-current:
                notes.append('BLOCCATA ROSA POOL %s: lista completa discordante' % row['name']); continue
            if owners is not None and any(owners.get(label,set())-{target} for label in incoming-current):
                notes.append('BLOCCATA ROSA POOL %s: giocatore gia presente in altra rosa' % row['name']); continue
        if row['roster'].get('real_players'):
            n = pool_extras(row, club, table)
            filled += n
            if roster_only and owners is not None and n:
                for name in packed_pool_names({'clubs':[row]}):
                    owners.setdefault(person(name),set()).add(target)
            continue
        slots, why = native_clubs.assign_slots(
            [p for p in club['players'] if native_clubs.nat_index(table, p['nat']) is not None])
        if not slots:
            notes.append('POOL TEST %s: rosa non completa (%s)' % (club['club'], why))
            continue
        used, records = set(), []
        for index, s in enumerate(slots):
            p = s['player']
            number = p['no'] if p['no'] and 1 <= p['no'] <= 99 and p['no'] not in used else None
            if number is None:
                number = next(n for n in range(1, 100) if n not in used)
            used.add(number)
            name = native_clubs.ascii_upper(p['name'], 22).encode('ascii')
            record = bytes([native_clubs.nat_index(table, p['nat']), 0, number]) + name.ljust(23, bytes(1))
            records.append({'slot': index, 'record': (record + bytes([s['position'] << 5])).ljust(38, bytes(1)).hex()})
        row['roster']['real_players'] = records
        row['identity_status'] = 'REAL_NAME_REAL_PLAYERS'
        kit = club.get('kit')
        if kit and not roster_only:
            row['roster']['kit'] = [[kit[k][f] for f in ('shirt_type', 'stripes', 'basic', 'shorts', 'socks')]
                                    for k in ('primary', 'secondary')]
        if club.get('coach') and not roster_only:
            row['roster']['coach'] = native_clubs.ascii_upper(club['coach'], 22)
            rec, _ = coaches.ensure(db, club['coach'], None, club_key=row['key'])
            if (rec.get('current') or {}).get('club') != row['key']:
                coaches.set_current(rec, row['key'], None, [{'ref': 'approved by the user'}], 'EMPLOYED', 'V')
        pool_extras(row, club, table)
        if roster_only and owners is not None:
            for name in packed_pool_names({'clubs':[row]}):
                owners.setdefault(person(name),set()).add(target)
        filled += 1
    if filled:
        import publish_files
        path.write_bytes(publish_files.encode(doc))
    return filled


def exchange_routing(work, approval, notes):
    """approval "exchangeRouting": clubs of a league exchange that return to another region division."""
    import definition_publish as dp
    spec = approval.get('exchangeRouting')
    if not spec:
        return 0
    path = work / 'data_json/worlds/2627/competitions/league_calendar.json'
    raw = path.read_bytes()
    cal = json.loads(raw)
    row = next(x for x in cal['leagues'] if (x.get('team_number'), x.get('comp_id'), x.get('division'))
               == (spec['country'], spec['compId'], spec['division']))
    routing = {g['division']: list(g['clubs']) for g in row['exchange']['routing']}
    moved = 0
    for key, division in spec['clubs'].items():
        old = next(d for d, clubs in routing.items() if key in clubs)
        if old != division:
            routing[old].remove(key)
            routing.setdefault(division, []).append(key)
            moved += 1
    if not moved:
        return 0
    exchange = dict(row['exchange'], routing=[{'division': d, 'clubs': routing[d]} for d in sorted(routing)],
                    provenance=row['exchange']['provenance'] + '; ' + spec['provenance'])
    new = dict(row, exchange=exchange)
    path.write_bytes(dp.render_array_update(raw, cal, {dp.selector(new): new}, dp.selector))
    notes.append('SCAMBIO: %d club instradati nella loro regione' % moved)
    return moved


def retire_test_clubs(work, approval, notes):
    """test_clubs.json rule: a club leaves the administrative list when its real roster is inserted; a league member
    still made of TEST players plays like every other club (real_clubs_with_test_players)."""
    nds = new_divisions(approval)
    if not nds:
        return 0
    outside = max(nd['division'] for nd in nds) + 1
    path = work / 'data_json/worlds/2627/competitions/test_clubs.json'
    raw = path.read_bytes().decode('utf-8')
    data = json.loads(raw)
    admin, real = list(data['clubs']), list(data.get('real_clubs_with_test_players') or [])
    gone, member = [], []
    for f in sorted((work / 'data_json/worlds/2627/teams').glob('*.json')):
        for t in json.loads(f.read_text(encoding='utf-8')).get('teams', []):
            key = '%d:%d' % (t['team']['country_number'], t['team']['team_ordinal'] + 1)
            if t['team']['country_number'] != nds[0]['country'] or key not in admin:
                continue
            if any(p['player_name'] != 'TEST' for p in t['players']):
                gone.append(key)
            elif t['team']['league'] < outside:
                member.append(key)
    if not gone and not member:
        return 0
    for name, value in (('clubs', [k for k in admin if k not in gone + member]),
                        ('real_clubs_with_test_players', real + [k for k in member if k not in real])):
        raw, n = re.subn(r'("%s"\s*:\s*)\[[^\]]*\]' % name, lambda m: m.group(1) + json.dumps(value), raw)
        if n != 1:
            notes.append('BLOCCATO test_clubs.json: elenco %s non trovato' % name)
            return 0
    path.write_bytes(raw.encode('utf-8'))
    notes.append('SQUADRE TEST: %d hanno una rosa vera (%s), %d di campionato giocano le partite (%s)'
                 % (len(gone), ', '.join(gone), len(member), ', '.join(member)))
    return len(gone) + len(member)


def region_qualifiers(work, approval, notes):
    """approval "regionQualifiers": clubs that were a fixed list in a competition's next entrants now qualify as
    rank 1 of their region league (reallocated past the excluded clubs)."""
    spec = approval.get('regionQualifiers')
    if not spec:
        return 0
    path = work / 'data_json/worlds/2627/competitions/ce_competitions.json'
    text = path.read_bytes().decode('utf-8')
    comp = next(c for c in json.loads(text)['competitions'] if c['id'] == spec['competition'])
    have = {g['league']['division'] for g in comp['next_entrants'] if g['source'] == 'LEAGUE_RANK'}
    add = [g for g in spec['leagues'] if g['division'] not in have]
    if not add:
        return 0
    old = comp['next_entrants']
    last = old[-1]
    kept = [k for k in last['clubs'] if k not in spec['replaced']]
    if last['source'] != 'LISTED' or len(last['clubs']) - len(kept) != len(add):
        notes.append('BLOCCATO qualificate regionali: elenco fisso diverso da quello approvato')
        return 0
    new = old[:-1] + [{'source': 'LEAGUE_RANK', 'league': {'country': spec['country'], 'comp_id': spec['compId'],
                       'division': g['division']}, 'from': 1, 'to': 1, 'reallocate': True,
                       'exclude': g['exclude']} for g in add]
    new.append(dict(last, count=len(kept), clubs=kept))
    decoder = json.JSONDecoder()
    start = text.index('"next_entrants"', text.index('"id": %d' % spec['competition']))
    start = text.index('[', start)
    end = decoder.raw_decode(text, start)[1]
    indent = ' ' * 12
    block = json.dumps(new, indent=2).replace(chr(10), (chr(13) + chr(10) if chr(13) in text else chr(10)) + indent)
    path.write_bytes((text[:start] + block + text[end:]).encode('utf-8'))
    notes.append('QUALIFICATE REGIONALI: %d posti ora per classifica' % len(add))
    return len(add)


def retire_exchange(work, approval, notes):
    """approval "retireExchange": a league no longer takes a cup winner in place of its last club."""
    spec = approval.get('retireExchange')
    if not spec:
        return 0
    import definition_publish as dp
    path = work / 'data_json/worlds/2627/competitions/league_calendar.json'
    raw = path.read_bytes()
    cal = json.loads(raw)
    row = next(x for x in cal['leagues'] if (x.get('team_number'), x.get('comp_id'), x.get('division'))
               == (spec['country'], spec['compId'], spec['division']))
    if 'exchange' not in row or 'playoff_competition' in row['exchange']:
        return 0
    new = {k: v for k, v in row.items() if k != 'exchange'}
    path.write_bytes(dp.render_array_update(raw, cal, {dp.selector(new): new}, dp.selector))
    notes.append('SCAMBIO CON LA COPPA TOLTO')
    return 1


def promotion_playoff(work, approval, notes):
    """approval "promotionPlayoff": the top league goes down by rank and by play-off, the brackets and the
    play-off decide who goes up; its first season is composed after the play-offs (previous final table)."""
    spec = approval.get('promotionPlayoff')
    if not spec:
        return 0
    import definition_publish as dp
    path = work / 'data_json/worlds/2627/competitions/league_calendar.json'
    raw = path.read_bytes()
    cal = json.loads(raw)
    row = next(x for x in cal['leagues'] if (x.get('team_number'), x.get('comp_id'), x.get('division'))
               == (spec['country'], spec['compId'], spec['division']))
    cups = approval.get('bracketCups') or {}
    ids = [cups[k]['id'] for k in spec['brackets'] + [spec['playoff']]]
    exchange = {'bracket_a': ids[0], 'bracket_b': ids[1], 'playoff_competition': ids[2],
                'relegate_from': spec['relegateFrom'], 'previous': list(spec['previous']),
                'routing': [{'division': int(d), 'clubs': spec['routing'][d]} for d in sorted(spec['routing'])],
                'provenance': spec['provenance']}
    new = dict(row, exchange=exchange, deferred_first_edition=True)
    if new == row:
        return 0
    path.write_bytes(dp.render_array_update(raw, cal, {dp.selector(new): new}, dp.selector))
    notes.append('SPAREGGI PROMOZIONE: retrocessioni dal %do posto, prima stagione composta dopo gli spareggi'
                 % spec['relegateFrom'])
    return 1


def winner_slot(work, approval, notes):
    """approval "winnerSlot": the cup place that follows the winner of ANOTHER competition."""
    spec = approval.get('winnerSlot')
    if not spec:
        return 0
    path = work / 'data_json/worlds/2627/competitions/ce_competitions.json'
    text = path.read_bytes().decode('utf-8')
    start = text.index('[', text.index('"next_entrants"', text.index('"id": %d' % spec['competition'])))
    end = json.JSONDecoder().raw_decode(text, start)[1]
    block, n = re.subn(r'("CUP_WINNER"\s*,\s*"competition"\s*:\s*)%d(?![0-9])' % spec['from'],
                       lambda m: m.group(1) + str(spec['to']), text[start:end])
    if not n:
        return 0
    path.write_bytes((text[:start] + block + text[end:]).encode('utf-8'))
    notes.append('POSTO DEL CAMPIONE: id %d ora da %d' % (spec['competition'], spec['to']))
    return 1


def federation_cups(work, approval, notes):
    """approval "federationCups": one knockout per federation, closing with as many ties as it has places; its
    winners enter the national cups (CUP_WINNER with from/to) in place of the old fixed list."""
    spec = approval.get('federationCups')
    if not spec:
        return 0
    path = work / 'data_json/worlds/2627/competitions/ce_competitions.json'
    text = path.read_bytes().decode('utf-8')
    doc = json.loads(text)
    have = {c['id'] for c in doc['competitions']}
    nl = chr(13) + chr(10) if chr(13) in text else chr(10)
    new = []
    for cup in spec['cups']:
        if cup['id'] in have:
            continue
        n, quota, phases = len(cup['clubs']), cup['places'], []
        rounds = 1
        while quota << rounds < n:
            rounds += 1
        for r in range(rounds):
            entrants = n if r == 0 else quota << (rounds - r)
            ties = entrants - (quota << (rounds - r - 1))
            phase = {'kind': 'KNOCKOUT', 'pairing': 'DRAW', 'higher_home': 1, 'match': spec['phaseMatch'],
                     'window': spec['windows'][r]}
            if entrants - 2 * ties:
                phase['byes'] = entrants - 2 * ties
            phases.append(phase)
        new.append({'id': cup['id'], 'packet_key': '2627:%s:PRELIM:%s' % (spec['code'], cup['name']),
                    'name': cup['name'], 'country': spec['country'], 'type': 1, 'viewer_button': False,
                    'source': spec['provenance'], 'match': spec['match'], 'expiry': spec['expiry'],
                    'next_entrants': [{'source': 'LISTED', 'count': n, 'clubs': cup['clubs']}],
                    'first_edition': {'year': spec['firstYear'], 'from_sources': True}, 'phases': phases})
    if not new:
        return 0
    end = text.rindex(']')
    block = (',' + nl).join('    ' + json.dumps(c, indent=2).replace(chr(10), nl + '    ') for c in new)
    text = text[:end].rstrip() + ',' + nl + block + nl + '  ' + text[end:]
    for target in spec['targets']:
        comp = next(c for c in json.loads(text)['competitions'] if c['id'] == target['competition'])
        rows = list(comp['next_entrants'])
        if rows[-1]['source'] == 'LISTED':      # only the closing list is the one being replaced
            rows.pop()
        for cup_id, places, *founders in target['from']:
            row = {'source': 'CUP_WINNER', 'competition': cup_id, 'from': 1, 'to': places, 'reallocate': True}
            if founders:                    # holds the place in the editions before the qualifying cup exists
                row['clubs'] = founders[0]
            rows.append(row)
        at = text.index('[', text.index('"next_entrants"', text.index('"id": %d' % target['competition'])))
        stop = json.JSONDecoder().raw_decode(text, at)[1]
        text = text[:at] + json.dumps(rows, indent=2).replace(chr(10), nl + '      ') + text[stop:]
    json.loads(text)
    path.write_bytes(text.encode('utf-8'))
    notes.append('PRELIMINARI FEDERALI: %d competizioni' % len(new))
    return len(new)


def start_history(work, country_name, approval, root):
    """Results played before the career starts (approval "startHistory": research list with club names, round dates and
    scores before 1 July) into league_start_history.json; one row per league and year. -> rows added or changed"""
    rel = approval.get('startHistory')
    if not rel:
        return 0
    research = json.loads((root / 'docs/competition_research' / rel).read_text(encoding='utf-8'))
    keys = keys_by_name(work, country_name)

    def ident(name):
        key = keys.get(native_clubs.ascii_upper(name, 16)) or keys[name]
        number, slot = (int(v) for v in key.split(':'))
        return (number << 16) | slot

    path = work / 'data_json/worlds/2627/competitions/league_start_history.json'
    raw = path.read_bytes()
    doc = json.loads(raw)
    changed = 0
    for league in research['leagues']:
        row = dict(league, played=[dict(g, home=ident(g['home']), away=ident(g['away'])) for g in league['played']],
                   history_date_kind='OBSERVED_PRE_CUTOFF')
        what = ('country', 'comp_id', 'division', 'year')
        old = next((r for r in doc['leagues'] if all(r[k] == row[k] for k in what)), None)
        if old == row:
            continue
        if old is None:
            doc['leagues'].append(row)
        else:
            doc['leagues'][doc['leagues'].index(old)] = row
        changed += 1
    if changed:
        text = json.dumps(doc, ensure_ascii=False, indent=2) + chr(10)
        path.write_bytes(text.replace(chr(10), chr(13) + chr(10)).encode() if bytes([13, 10]) in raw else text.encode())
    return changed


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
        division_row = {'name': (comp.get('menuName') or ' '.join(words))[:23], 'clubs': len(comp['clubs'])}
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


def _same_json(a, b):
    """Only the layout differs: not a change, the file in the game stays as it is."""
    try:
        return json.loads(a.read_text(encoding='utf-8-sig')) == json.loads(b.read_text(encoding='utf-8-sig'))
    except ValueError:
        return False


def changed_files(work, root=ROOT):
    out = {}
    for f in (work / 'data_json').rglob('*.json'):
        rel = f.relative_to(work)
        if '.compiler_backups' in rel.parts:
            continue
        real = root / rel
        if not real.exists() or (real.read_bytes() != f.read_bytes() and not _same_json(real, f)):
            out[rel.as_posix()] = f.read_bytes()
    return out


def country_number(country, root=ROOT):
    """The logical team number of a country, from its team files."""
    import wikipedia_seasons as wps
    world = root / 'data_json/worlds/2627'
    manifest = json.loads((world / 'competitions/team_files.json').read_text(encoding='utf-8-sig'))
    segment = {e['number']: e['country'] for e in manifest.get('files', []) if 'country' in e}
    keys = keys_by_name(root, wps.country_name(country))
    numbers = [int(str(k).split(':')[0]) for k in keys.values() if ':' in str(k)]
    return segment.get(numbers[0], numbers[0]) if numbers else None


def approval_read_guard(root, country, apply):
    """Freeze the actual data copied for each phase, not across both phases."""
    if not apply:
        return None
    import publish_files
    check = publish_files.snapshot_guard(root, publish_files.CE_READ_SET + (
        'data_json/**/*.json',
    ))
    def guard():
        check()
        country_operational.assert_current(root, country)
    return guard


def structure_run(country, apply=False, years=2, root=ROOT, success=None):
    """Second step of every country (08/12/2026): what its structure file has and the game lacks (leagues,
    calendars, CE competitions, play-off buttons, files, pools), the internal league list of the game and
    TEST reserves up to 30 for every club with TEST players. Same gate and atomic publisher."""
    import adopt
    import publish_files
    approval = load_approval(country, root) or {}
    if not approval and not adopt.structure_path(country, root).is_file():
        return []
    guard = approval_read_guard(root, country, apply)
    number = adopt.definition_number(country, root)
    if number is None:
        return ['STRUTTURA %s: paese non ancora presente nei file squadre' % country]
    notes = []
    with tempfile.TemporaryDirectory(prefix='swos_structure_') as td:
        work = Path(td)
        shutil.copytree(root / 'data_json', work / 'data_json')
        added = adopt.apply_structure(work, country, notes, root)
        if not approval and not added:
            if success is not None:
                success.append(True)
            return notes + ['ESITO %s struttura: gia completa dalle definizioni, nessuna modifica' % country]
        added += adopt.viewer_links(work, country, approval, notes)
        if not native_in_build(approval):     # a native family with new clubs enters with them
            added += adopt.native_leagues(work, country, approval, notes, root)
            added += adopt.ce_definitions(work, country, approval, notes)
        limits_added = adopt.squad_limits(work, country, approval, notes)
        added += limits_added
        clubs, players = adopt.fill_test_squads(
            work, {number}, {number} if approval.get('completeSquads') else ())
        if clubs:
            notes.append('ROSE TEST %s: %d club portati a %d giocatori (+%d TEST)' % (country, clubs, adopt.SQUAD_TARGET, players))
        if guard is not None:
            guard()
        files = changed_files(work, root)
        if files:
            world = {k[len('data_json/worlds/2627/'):]: v for k, v in files.items() if k.startswith('data_json/worlds/2627/')}
            report = gate.run(world, years=years)
            if not report.get('ok'):
                return notes + ['ESITO %s struttura: VERIFICA NON SUPERATA (%s), nessuna scrittura' % (country, report.get('error'))]
            base = gate.baseline(years)
            ce = json.loads((work / 'data_json/worlds/2627/competitions/ce_competitions.json').read_bytes())
            old = json.loads((root / 'data_json/worlds/2627/competitions/ce_competitions.json').read_bytes())
            # a qualification register is never played, so it is not expected to complete
            new_ids = ({c['id'] for c in ce['competitions'] if not c.get('register_only')}
                       - {c['id'] for c in old['competitions']}) if added else set()
            if limits_added:new_ids |= gate.league_changed_ids(root, world)
            if not base.get('ok') or gate.regressions(base, report, new_ids, years):
                return notes + ['ESITO %s struttura: REGRESSIONI o baseline non valida, nessuna scrittura' % country]
            if not apply:
                notes.append('ESITO %s struttura: verificata, sola lettura (%d file cambierebbero)' % (country, len(files)))
            elif Path(root).resolve() != publish_files.ROOT.resolve() or Path(root).resolve() != gate.ROOT.resolve():
                return notes + ['ESITO %s struttura: root diverso, nessuna scrittura' % country]
            else:
                country_operational.assert_current(root, country)
                notes.append('ESITO %s struttura: INSERITA (%d file)' % (country, publish_files.publish(files, guard=guard)))
        else:
            notes.append('ESITO %s struttura: gia completa, nessuna modifica' % country)
    src = adopt.structure_path(country, root)
    ce_owns = src.is_file() and json.loads(src.read_text(encoding='utf-8-sig')).get('ceOwnsCompetitions') is True
    if apply:
        country_operational.assert_current(root, country)
    notes += adopt.sync_internal(number, root, apply=apply, ce_owns=ce_owns)
    if success is not None:
        success.append(True)
    return notes


def run(country, apply=False, years=2, root=ROOT, outcome=None):
    """One frozen country input; do not activate structure after a failed gate."""
    if outcome is not None:
        outcome['ok'] = False
    with country_operational.operation(root, country, persist=apply) as document:
        approval = country_operational.generate_approval(document)
        if not approval:
            # competitions described by a definition file need no decision: they are built from it
            second = []
            out = structure_run(country, apply=apply, years=years, root=root, success=second)
            if outcome is not None:
                outcome['ok'] = bool(second)
            return out or ['ESITO %s: nessuna decisione ne definizione, nessuna pubblicazione' % country]
        first = []
        out = run_approval(country, apply=apply, years=years, root=root, success=first)
        if not first:
            return out + ['STRUTTURA %s: non avviata dopo blocco approvazione/gate' % country]
        if approval.get('catalogueOnly'):
            if outcome is not None:
                outcome['ok'] = True
            return out
        second = []
        out += structure_run(country, apply=apply, years=years, root=root, success=second)
        if outcome is not None:
            outcome['ok'] = bool(second)
        return out


def catalogue_activated(country, root=ROOT, success=None):
    """A catalogue-only approval whose league family has since been activated: its job is done. Only the
    identities are checked; the live family is described by the country structure. -> report lines or None"""
    import wikipedia_seasons as wps
    approval = load_approval(country, root) or {}
    if not approval.get('catalogueOnly'):
        return None
    base = root / 'data_json/worlds/2627'
    fam = approval['catalogueFamily']
    leagues = json.loads((base / 'competitions/leagues.json').read_text(encoding='utf-8-sig'))['leagues']
    sizes = [[d['teams'] for d in x['divisions']] for x in leagues
             if (x['comp']['team_number'], x['comp']['comp_id']) == (fam['country'], fam['compId'])]
    import adopt
    if sizes == [fam['divisions']] or not adopt.structure_path(country, root).is_file():
        return None
    keys = keys_by_name(root, wps.country_name(country))
    pools = json.loads((base / 'competitions/bottom_pools.json').read_text(encoding='utf-8-sig'))['clubs']
    spec = approval['catalogueBindings']
    lost = [r['name'] for r in spec['newClubs'] if r['name'] not in keys]
    lost += [r['name'] for r in spec['pools'] if r['key'] not in {p['key'] for p in pools}]
    if not lost and success is not None:
        success.append(True)
    return ['CATALOGO %s: gia attivato in un campionato (%d identita controllate, %d mancanti%s)' % (
        country, len(spec['newClubs']) + len(spec['pools']), len(lost), (': ' + ', '.join(lost[:5])) if lost else '')]


def stage_compiled_family(work, root, country, plan):
    """Use the existing native writers in the existing publisher staging tree."""
    import adopt
    import definition_publish as dp
    shutil.copytree(root/'data_json',work/'data_json')
    notes=[]
    number,cid=plan['familySelector']
    keys=adopt.country_clubs(work,number)
    for nd in plan['newDivisions']:
        one_division(work,nd,plan,keys,notes)
    division_rows(work,number,cid,notes)
    base=work/'data_json/worlds/2627/competitions'
    path=base/'leagues.json'
    raw=path.read_bytes(); doc=json.loads(raw)
    selector=lambda x:(x['comp']['team_number'],x['comp']['comp_id'])
    family=next(x for x in doc['leagues'] if selector(x)==(number,cid))
    divisions=family['divisions']
    if len(divisions)!=len(plan['familyMovement']):
        raise ValueError('compiled family: native division count differs')
    new=dict(family,divisions=[dict(d,promoted=up,relegated=down)
                               for d,(up,down) in zip(divisions,plan['familyMovement'])])
    if new!=family:
        path.write_bytes(dp.render_array_update(raw,doc,{(number,cid):new},selector))
    path=base/'league_calendar.json'
    calendar=json.loads(path.read_bytes())
    for spec in plan['nativeLeagues']:
        hits=[r for r in calendar['leagues'] if r['id']==spec['row'] and
              r.get('division',0)==spec['division']]
        if len(hits)!=1:
            raise ValueError('compiled family: native calendar row missing')
        row=hits[0]
        if any(k in row for k in ('pyramid_exchange','area_exchange','semester_exchange','finals','playout')):
            raise ValueError('compiled family: existing conditional exchange must be preserved')
        existing=row.get('native_ce_definition')
        if existing:
            wanted=dict(spec['definition'],id=((number+1)<<24)|(cid<<16)|((spec['division']+1)<<8)|1,
                        country=number,type=0,first_edition={'year':spec['start']['year'],'entrants':[
                            dict({'club':k,'source':'VERIFIED'},**({'group':g} if g else {}))
                            for k,g in spec['start']['entries']]})
            if spec['start'].get('history'):
                wanted['table_start_history']=spec['start']['history']
            if existing!=wanted or any(row.get(k)!=v for k,v in spec['calendar'].items()):
                raise ValueError('compiled family: existing native definition differs; no overwrite')
    adopt.native_leagues(work,country,plan,notes,root)
    calendar=json.loads(path.read_bytes())
    if not all(any(r['id']==s['row'] and r.get('division',0)==s['division'] and r.get('native_ce_definition')
                   for r in calendar['leagues']) for s in plan['nativeLeagues']):
        raise ValueError('compiled family: incomplete CE START definitions')
    limits=[s['squadLimits'] for s in plan['nativeLeagues'] if s.get('squadLimits')]
    if limits:
        adopt.squad_limits(work,country,{'squadLimits':limits},notes)
    if plan.get('bottomPool'):
        bottom_pool(work,plan,notes)
    return notes,len(plan['nativeLeagues'])


def run_compiled_family(country, rows, apply=False, years=2, root=ROOT, success=None):
    """Exact-country automatic conversion, never an approval file or another writer."""
    import legacy_dossier
    with country_operational.operation(root,country,persist=False):
        if load_approval(country,root):
            return []
        plan=legacy_dossier.compile_native_family(root,country,rows)
        if plan is None:
            return []
        return run_approval(country,apply=apply,years=years,root=root,success=success,compiled_family=plan)


def run_approval(country, apply=False, years=2, root=ROOT, success=None, compiled_family=None):
    """-> report lines. apply=True copies into the repository only after the CE gate accepts the new definitions."""
    def passed(lines):
        if success is not None:
            success.append(True)
        return lines
    guard = approval_read_guard(root, country, apply)
    done = catalogue_activated(country, root, success) if compiled_family is None else None
    if done:
        return done
    with tempfile.TemporaryDirectory(prefix='swos_evidence_') as td:
        work = Path(td)
        try:
            notes, built = (build(country, work, root) if compiled_family is None else
                            stage_compiled_family(work, root, country, compiled_family))
        except (ValueError, KeyError, TypeError, OSError) as exc:
            if (load_approval(country, root) or {}).get('catalogueOnly'):
                return ['ESITO %s: catalogo non costruito (%s), nessuna scrittura' % (country, exc)]
            raise
        if not built:
            return notes + ['ESITO %s: nessuna competizione costruita, nessuna scrittura' % country]
        if guard is not None:
            guard()
        files = changed_files(work, root)
        approval = compiled_family if compiled_family is not None else (load_approval(country, root) or {})
        try:
            required = gate.completed_year_requirements(approval)
        except ValueError as exc:
            return notes + ['ESITO %s: attese gate non valide (%s), nessuna scrittura' % (country, exc)]
        if not files and not required:
            return passed(notes + ['ESITO %s: gia inserito, nessuna modifica' % country])
        world = {k[len('data_json/worlds/2627/'):]: v for k, v in files.items() if k.startswith('data_json/worlds/2627/')}
        report = gate.run(world, years=years) if files else gate.baseline(years)
        if approval.get('catalogueOnly'):
            return catalogue_only_publish(country, files, report, years, root, apply, notes, success, guard=guard)
        ce = world.get('competitions/ce_competitions.json') or (root / 'data_json/worlds/2627/competitions/ce_competitions.json').read_bytes()
        ids = {c['id'] for c in json.loads(ce)['competitions']
               if str(c.get('packet_key', '')).startswith('2627:%s:' % country)}
        approval = compiled_family if compiled_family is not None else (load_approval(country, root) or {})
        ids |= {u['id'] for u in approval.get('successors') or []}
        ids |= {t['competition'] for t in (approval.get('federationCups') or {}).get('targets', [])}
        if approval.get('postseason'):
            card = json.loads((root / 'docs/competition_research' / approval['postseason']['card']).read_text(encoding='utf-8'))
            ids.add(card['familyCompilerInput']['fields'][approval['postseason']['field']]['definition']['id'])
        strict = strict_source_batch(approval)
        if not strict:
            before = {c['id']: c for c in json.loads((root / 'data_json/worlds/2627/competitions/ce_competitions.json').read_bytes())['competitions']}
            after = {c['id']: c for c in json.loads(ce)['competitions']}
            ids |= {i for i in before.keys() | after.keys() if before.get(i) != after.get(i)}
            if set(world) & {'competitions/leagues.json', 'competitions/league_calendar.json'}:
                ids |= gate.league_changed_ids(root, world)
        if strict:
            try:
                old_ce = json.loads((root / 'data_json/worlds/2627/competitions/ce_competitions.json').read_bytes())
                selected, changed = activation_ids(approval, old_ce, json.loads(ce))
                ids |= selected | changed
                if set(world) & {'competitions/leagues.json', 'competitions/league_calendar.json'}:
                    ids |= gate.league_changed_ids(root, world)
                if not ids:
                    raise ValueError('empty CE verification set')
            except (ValueError, KeyError, TypeError, OSError) as exc:
                return notes + ['ESITO %s: BINDING NON VALIDO (%s), nessuna scrittura' % (country, exc)]
        # Explicit expected years also verify already-published native leagues when there is no data diff.
        ids |= set(required)
        if compiled_family is not None:
            number,cid=compiled_family['familySelector']
            ids |= {((number+1)<<24)|(cid<<16)|((s['division']+1)<<8)|1 for s in compiled_family['nativeLeagues']}
        # a qualification register is never played, so it is not expected to complete
        registers = {c['id'] for c in json.loads(ce)['competitions'] if c.get('register_only')}
        if registers & set(required):
            return notes + ['ESITO %s: attese gate incompatibili con registro qualificazioni, nessuna scrittura' % country]
        ids -= registers
        # new clubs alone (no competition record changes): the engine still has to load them, nothing to replay
        clubs_only = bool(approval.get('testClubs')) and not any(
            'competitions/%s.json' % n in world for n in ('ce_competitions', 'leagues', 'league_calendar', 'bottom_pools'))
        if not ids and not clubs_only:
            return notes + ['ESITO %s: insieme CE da verificare vuoto, nessuna scrittura' % country]
        if report.get('ok'):
            failed_routes = gate.viewer_failures(report, ids)
            if failed_routes:
                return notes + ['COLLEGAMENTO id %d: %s' % item for item in failed_routes] + [
                    'ESITO %s: collegamento CE non verificato, nessuna scrittura' % country]
            notes.append('GATE menu: resolver e contenuto viewer verificati; callback SDL/gameplay NON PROVATI')
        # Annual cups already in the 2026 world must actually schedule a successor, not merely create it.
        # Nonannual/ceased/later-first-year cups need their own declared expected years.
        annual = {c['id'] for c in json.loads(ce)['competitions']
                  if c.get('type') == 1 and c.get('cycle_years', 1) <= 1
                  and c.get('first_edition', {}).get('year', 2026) <= 2026
                  and c.get('last_year', 9999) >= 2027}
        verdicts = {i: gate.verdict(report, i, years, required_years=required.get(i, ()),
                                   min_started=2 if years >= 2 and i in annual else 0)
                    for i in ids} if report.get('ok') else {}
        notes += ['VERIFICA MOTORE id %d: %s' % kv for kv in sorted(verdicts.items())]
        if not report.get('ok') or any(not v.startswith('CE_PASS') for v in verdicts.values()):
            notes += ['EDIZIONE NON VERIFICATA id %d: %s' % (i, v)
                      for i, v in sorted(verdicts.items()) if v.startswith('NOT_')]
            return notes + ['ESITO %s: VERIFICA NON SUPERATA (%s), nessuna scrittura' % (country, report.get('error') or 'competizione non accettata')]
        if not files:
            return passed(notes + ['ESITO %s: gia inserito e verificato per le edizioni attese, nessuna modifica' % country])
        if Path(root).resolve() != gate.ROOT.resolve():
            return notes + ['ESITO %s: root diverso da quello di gate, nessuna scrittura' % country]
        base = gate.baseline(years)
        if not base.get('ok'):
            return notes + ['ESITO %s: BASELINE NON VALIDA, nessuna scrittura' % country]
        worse = gate.regressions(base, report, ids, years)
        if worse:
            return notes + ['REGRESSIONE id %d: %s' % pair for pair in worse] + ['ESITO %s: REGRESSIONI, nessuna scrittura' % country]
        if strict:
            import publish_files
            if Path(root).resolve() != publish_files.ROOT.resolve():
                return notes + ['ESITO %s: root diverso da quello di writer, nessuna scrittura' % country]
            if not apply:
                return passed(notes + ['ESITO %s: verificato, sola lettura (%d file cambierebbero)' % (country, len(files))])
            # The stronger live-dispatch/witness gate is still pending. Never publish
            # this new source batch with the old synthetic gate alone.
            if synthetic_gate_accepted(approval):
                notes.append('GATE live/witness NON ESEGUITO: accettato il controllo motore (%s)'
                             % approval['syntheticGateAccepted']['by'])
            elif not callable(getattr(gate, 'valid_report', None)) or not gate.valid_report(base, years) or not gate.valid_report(report, years):
                return notes + ['ESITO %s: gate live/witness non disponibile o incompleto, nessuna scrittura' % country]
            try:
                country_operational.assert_current(root, country)
                n = publish_files.publish(files, guard=guard)
            except (OSError, ValueError) as exc:
                return notes + ['ESITO %s: ERRORE PUBBLICAZIONE (%s), controllare rollback e log' % (country, exc)]
            return passed(notes + ['ESITO %s: INSERITO (%d file scritti)' % (country, n)])
        if not apply:
            return passed(notes + ['ESITO %s: verificato, sola lettura (%d file cambierebbero)' % (country, len(files))])
        import publish_files
        if Path(root).resolve() != publish_files.ROOT.resolve():
            return notes + ['ESITO %s: root diverso da quello di writer, nessuna scrittura' % country]
        try:
            country_operational.assert_current(root, country)
            n = publish_files.publish(files, guard=guard)
        except (OSError, ValueError) as exc:
            return notes + ['ESITO %s: ERRORE PUBBLICAZIONE (%s), controllare rollback e log' % (country, exc)]
        return passed(notes + ['ESITO %s: INSERITO (%d file scritti)' % (country, n)])


def catalogue_only_selftest():
    """Real helper / shared pool writer on an isolated miniature world."""
    with tempfile.TemporaryDirectory(prefix='swos_catalogue_test_') as td:
        root = Path(td)
        base = root / 'data_json/worlds/2627'
        comp, teams = base / 'competitions', base / 'teams'
        comp.mkdir(parents=True)
        teams.mkdir()
        def write(p, value):
            p.write_text(json.dumps(value), encoding='utf-8')
        def team(file, ordinal, name, league, uid):
            return {'uuid': uid, 'team': {'country_number': file, 'team_ordinal': ordinal,
                    'team_name': name, 'league': league},
                    'players': [dict(player_name='TEST', **{k:0 for k in
                    ('passing','velocity','heading','tackling','control','speed','finishing','price')})
                    for _ in range(16)]}
        approval = {'schema': SCHEMA, 'world':'2627', 'country':'TST',
                    'approvedBy':'test', 'competitions':{}, 'catalogueOnly':True,
                    'catalogueFamily':{'country':43,'compId':87,'divisions':[1]},
                    'catalogueBindings':{'existing':[{'key':'43:1','uuid':'existing'}],
                       'newClubs':[{'key':'43:257','name':'REAL CLUB'}],
                       'pools':[{'key':'43:126','pool_id':62,'name':'Reserve FC',
                                 'native_name':'RESERVE FC','division':2}]},
                    'testClubs':['REAL CLUB'], 'cataloguePools':[]}
        write(comp/'leagues.json', {'leagues':[{'comp':{'team_number':43,'comp_id':87},
              'divisions':[{'teams':1}]}]})
        write(comp/'team_files.json', {'files':[], 'aliases':[]})
        first = team(43,0,'EXISTING',0,'existing')
        write(teams/'TESTLAND.json', {'country':43,'country_name':'TESTLAND','teams':[first]})
        write(comp/'test_clubs.json', {'clubs':[], 'real_clubs_with_test_players':[]})
        write(comp/'bottom_pools.json', {'clubs':[], 'storage':{'next_pool_id':62}})
        old = catalogue_only_check(root, approval, 'TESTLAND')
        assert old == {'43:1':first}
        write(comp/'team_files.json', {'files':[{'number':104,'country':43}], 'aliases':[]})
        new = team(104,0,'REAL CLUB',0,'new')
        write(teams/'TESTLAND_2.json', {'country':104,'country_name':'TESTLAND','teams':[new]})
        notes = []
        register_test_clubs(root, approval, keys_by_name(root, 'TESTLAND'), notes)
        rule = {'country':43,'compId':87,'division':2,'direct':1,'clubs':['Reserve FC'],
                'firstOrdinal':125,'administrativeResults':False,'registerOnly':True,'provenance':'test'}
        before_pool = (comp/'bottom_pools.json').read_bytes()
        for register_only in (True, False):
            forbidden = dict(rule, administrativeResults=True, registerOnly=register_only)
            try:
                bottom_pool(root, dict(approval,bottomPool=forbidden), notes)
            except ValueError:
                pass
            else:
                raise AssertionError('administrative result approval accepted')
            assert (comp/'bottom_pools.json').read_bytes() == before_pool
        assert bottom_pool(root, dict(approval,bottomPool=rule), notes) == 1
        assert bottom_pool(root, dict(approval,bottomPool=rule), notes) == 0
        after = catalogue_only_check(root, approval, 'TESTLAND', after=True)
        assert after['43:1'] == old['43:1'] and after['43:257']['team']['league'] == 4
        assert json.loads((comp/'test_clubs.json').read_text()) == {
            'clubs':[], 'real_clubs_with_test_players':['43:257']}
        pool = json.loads((comp/'bottom_pools.json').read_text())
        assert pool['clubs'][0]['administrative_test'] is False
        assert pool['clubs'][0]['key'] == '43:126' and pool['storage']['next_pool_id'] == 63
        assert 'countries' not in pool  # never attaches to the old native league
        for bad in (dict(approval, competitions={'league':{}}),
                    dict(approval, catalogueFamily={'country':43,'compId':87,'divisions':[2]})):
            try:
                catalogue_only_check(root,bad,'TESTLAND',after=True)
            except ValueError:
                continue
            raise AssertionError('unsafe catalogue accepted')
        pool['clubs'][0]['administrative_test'] = True
        write(comp/'bottom_pools.json',pool)
        try:
            catalogue_only_check(root,approval,'TESTLAND',after=True)
        except ValueError:
            pass
        else:
            raise AssertionError('administrative pool accepted')
    print('PASS real TEST catalogue binding / preservation / pool idempotence / no sporting activation')


def approved_league_club_selftest():
    from unittest.mock import patch
    from copy import deepcopy
    first = {'name':'NEW CLUB','squad':{'from':'typed'},'addPlayers':[{'name':'P'}]}
    existing = dict(first, name='EXISTING')
    native = dict(first, name='GUEST', native=True)
    conflict = dict(first, name='CONFLICT')
    different = dict(conflict, addPlayers=[{'name':'Other'}])
    approval = {'competitions':{'one':{'clubs':[first,existing,native,conflict]},
                                'two':{'clubs':[deepcopy(first),different]}}}
    before = deepcopy(approval)
    calls = []
    def build_packet(country, club, research, db, provisional, notes):
        calls.append(club['name'])
        return {'identity':{'key':club['name']},'fields':{}}
    with patch(__name__+'.club_packet',side_effect=build_packet):
        notes = []
        selected = approved_league_club_packets('JOR',approval,None,{}, {'EXISTING':'1:1'},notes,lambda **kw:True)
        assert list(selected)==['NEW CLUB'] and calls==['NEW CLUB']
        assert any('differing approved club records' in line for line in notes)
        assert approval==before
        calls.clear()
        selected = approved_league_club_packets('JOR',approval,None,{}, {'EXISTING':'1:1'},[],lambda **kw:False)
        assert not selected and not calls
        legacy = approved_league_club_packets('JOR',approval,None,{}, {'EXISTING':'1:1'},[])
        assert list(legacy)==['NEW CLUB','GUEST','CONFLICT'] and legacy['GUEST']['declaredNative']
    print('PASS approved K projection scope, no duplicate, conflict and legacy migration parity')


def derived_divisions_selftest():
    from copy import deepcopy
    for cc,number in [('AAA',64),('BBB',49)]:
        def row(d,p,r):
            tid={'world':'2627','country':cc,'category':'LEAGUE_DIVISION','id':'_league','detail':'div'+str(d+1)}
            return {'world':'2627','technicalIdentity':tid,'name':'Division '+str(d+1),
                    'operationalFields':{'name':'V','participants':'V','movement':'V'},
                    'sportCompilerInput':{'schema':1,'world':'2627','identity':tid,
                         'scope':'REVIEWED_CE_SPORT_FIELDS','selector':{'country':number,'compId':99,'division':d},
                         'verification':{'movement':'V'},'sources':{'movement':'https://example.org/rules'},
                         'fields':{'movement':{'promoted':p,'relegated':r}}}}
        leagues={'leagues':[{'id':'_league','comp':{'team_number':number,'comp_id':99,'type':0},
                             'divisions':[{'teams':4}]}]}
        rows=[row(0,0,2),row(1,2,1),row(2,1,0)]
        def spec(d):
            return {'row':'_league','division':d,'start':{'year':2026,'cutoff':'2026-07-01',
                       'names':{str(i):str(i)+' CLUB '+str(d) for i in range(4)},
                       'results':{'file':'original.json','path':['ledger']},'roundDates':{'file':'original.json','path':['dates']}},
                    'definition':{'match':{},'table':{},'phases':[{'kind':'TABLE'}],'expiry':{}},
                    'calendar':{'first_match':'02-01','last_match':'12-01','last_match_year_offset':0,
                       'match_weekdays':'SAT','extra_weekdays':'WED','min_rest_days':2}}
        approval={'country':cc,'nativeLeagues':[spec(2),spec(1)],'competitions':{},'approvedBy':'test'}
        before=deepcopy(approval)
        got=derive_native_divisions(approval,leagues,rows,number)
        assert [x['division'] for x in got['newDivisions']]==[1,2]
        assert [x['promoted'] for x in got['newDivisions']]==[2,1]
        assert got['nativeLeagues']==approval['nativeLeagues'] and approval==before
        assert derive_native_divisions(got,leagues,rows,number)==got
        for bad in ('movement','destination','gap','foreign','duplicate','cutoff'):
            a=deepcopy(approval); rr=deepcopy(rows)
            if bad=='movement': rr[1]['sportCompilerInput']['verification']['movement']='P'
            elif bad=='destination': rr[2]['sportCompilerInput']['fields']['movement']['relegated']=1
            elif bad=='gap': a['nativeLeagues']=a['nativeLeagues'][:1]
            elif bad=='foreign': rr[1]['technicalIdentity']['country']='CCC'
            elif bad=='duplicate': a['nativeLeagues'][0]['start']['names']['0']=a['nativeLeagues'][1]['start']['names']['0']
            else: a['nativeLeagues'][0]['start']['cutoff']='2027-07-01'
            try: derive_native_divisions(a,leagues,rr,number)
            except ValueError: pass
            else: raise AssertionError('unsafe expansion '+bad)
    print('PASS native division derivation, two countries, contiguous expansion, history references, negative guards')


def selftest():
    derived_divisions_selftest()
    approved_league_club_selftest()
    catalogue_only_selftest()
    pool_extras_selftest()
    approved_squad_delta_selftest()
    approved_rosters_integration_selftest()
    a = {'id': 1, 'packet_key': 'a', 'viewer_button': True}
    b = {'id': 2, 'packet_key': 'b', 'viewer_button': True}
    p = {'id': 3, 'packet_key': 'a:TITLE_PLAYOFF', 'viewer_button': True}
    old = {'competitions': [a]}
    new = {'competitions': [a,b,p]}
    approval = {'competitions': {'a': {}}, 'bracketCups': {'b': {'id': 2}}, 'playoffs': {'a': {}},
                'successors': [{'id': 1}]}
    assert activation_ids(approval, old, new) == ({1,2,3}, {2,3})
    assert activation_blocker([], [('brackets', 2, 2)]) is None
    assert activation_blocker([], [('brackets', 1, 2)])
    assert activation_blocker(['BLOCCATE CITTA: test'], [])
    for bad in ({'competitions':[a,p]}, {'competitions':[a,b,dict(b,id=4),p]}, {'competitions':[b,p]}):
        try:
            activation_ids(approval, old, bad)
        except ValueError:
            continue
        raise AssertionError('invalid binding accepted')
    exact_successor_selftest()
    country = 44
    lids = [((country+1)<<24)|(88<<16)|(d<<8)|1 for d in (2,3)]
    rr = {'policy':'RANK_GD_GF','leagues':lids,'per_group':1,'additional':2,'slots':[1,4]}
    types = {i:0 for i in lids}
    assert validate_regional_rank(rr, types, country)==rr
    assert validate_regional_rank(rr, types, country)['slots'] is not rr['slots']
    for bad in (dict(rr,slots=[4,1]), dict(rr,slots=[1,5]), dict(rr,leagues=[lids[0]]*2),
                dict(rr,leagues=[lids[0],lids[1]+65536]), dict(rr,policy='PPG'), dict(rr,unexpected=True)):
        try:
            validate_regional_rank(bad, types, country)
        except ValueError:
            continue
        raise AssertionError('unsafe regionalRank accepted')
    assert not strict_source_batch({})
    bc = {'bracketCups': {'a': {'id': 5, 'regionalRank': {}}}}
    assert not synthetic_gate_accepted(bc)
    assert synthetic_gate_accepted(dict(bc, syntheticGateAccepted={'by': 'user', 'competitions': [5]}))
    assert not synthetic_gate_accepted(dict(bc, syntheticGateAccepted={'by': 'user', 'competitions': [6]}))
    assert strict_source_batch({'successors':[{'nextSources':[]}]})
    print('PASS approval batch / exact bracket and successor IDs / regional rank / no partial publication')
