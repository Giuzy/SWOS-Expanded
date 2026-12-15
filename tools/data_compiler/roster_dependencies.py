"""Read-only native roster preflight for first competition activation.

No name matching or automatic allocation of missing club identities. The same
verified EXTRA planner is used for joint publication and the standalone R path.
"""
import json
import re
from collections import defaultdict


class NativeRosters:
    def __init__(self, world):
        self.by_key = {}
        self.by_uuid = defaultdict(list)
        self.aliases = {}
        self.leagues = {}
        self.world = world
        for path in sorted((world / 'teams').glob('*.json')):
            d = json.loads(path.read_text(encoding='utf-8-sig'))
            for rec in d.get('teams', []):
                team = rec['team']
                c, o = team['country_number'], team['team_ordinal']
                national = 80 <= c <= 85
                key = ('nation:' if national else 'club:') + '%d:%d' % (c, o if national else o+1)
                if key in self.by_key:
                    raise ValueError('duplicate native team key ' + key)
                self.by_key[key] = rec
                self.by_uuid[rec['uuid']].append(key)
        manifest = world / 'competitions/team_files.json'
        files = []
        if manifest.exists():
            m = json.loads(manifest.read_text(encoding='utf-8-sig'))
            self.aliases = {'club:' + a['from']: 'club:' + a['to'] for a in m.get('aliases', [])}
            files = m.get('files', [])
        self.logical_country = {f['number']: f.get('country', f['number']) for f in files}
        test_path=world/'competitions/test_clubs.json'
        test_data=json.loads(test_path.read_bytes()) if test_path.is_file() else {}
        self.real_test_clubs=set(test_data.get('real_clubs_with_test_players',[]))-set(test_data.get('clubs',[]))
        # CE logical club slots use the declared second TEAM segment at
        # slot 257+, exactly as adopt.country_clubs/evidence_publish do.
        # Keep raw keys for storage, and never choose between collisions.
        self.logical_slots = defaultdict(list)
        for key, rec in self.by_key.items():
            if not key.startswith('club:'):
                continue
            t = rec['team']
            number, ordinal = t['country_number'], t['team_ordinal']
            parent = self.logical_country.get(number, number)
            logical = 'club:%d:%d' % (parent, ordinal + 1 + (256 if parent != number else 0))
            self.logical_slots[logical].append(key)
        league_file = world / 'competitions/leagues.json'
        if league_file.exists():
            for league in json.loads(league_file.read_text(encoding='utf-8-sig'))['leagues']:
                comp = league['comp']
                for div, row in enumerate(league['divisions']):
                    key = (comp['team_number'], comp['comp_id'], div)
                    if key in self.leagues:
                        raise ValueError('duplicate native league ' + str(key))
                    self.leagues[key] = row['teams']

    def resolve(self, key):
        seen = set()
        while True:
            if key in seen:
                raise ValueError('native alias cycle ' + key)
            seen.add(key)
            if key in self.aliases:
                key = self.aliases[key]
                continue
            hits = self.logical_slots.get(key, [])
            if len(hits) > 1 or (hits and key in self.by_key and hits[0] != key):
                raise ValueError('ambiguous logical club slot ' + key)
            if hits and hits[0] != key:
                key = hits[0]
                continue
            return key

    def ce_key(self, key):
        """Canonical storage key -> one verified logical CE club key."""
        raw = self.resolve(key)
        rec = self.by_key.get(raw)
        if rec is None or not raw.startswith('club:'):
            raise ValueError('club not native: ' + key)
        t = rec['team']
        number = t['country_number']
        parent = self.logical_country.get(number, number)
        logical = 'club:%d:%d' % (parent, t['team_ordinal'] + 1 + (256 if parent != number else 0))
        if self.resolve(logical) != raw:
            raise ValueError('logical club slot mismatch ' + logical)
        return logical

    def check(self, key):
        key = self.resolve(key)
        rec = self.by_key.get(key)
        if rec is None:
            raise ValueError('club/nation not native: ' + key)
        players = rec.get('players') or []
        allowed_test=key.startswith('club:') and self.ce_key(key)[5:] in self.real_test_clubs
        def invalid(p):
            label=str(p.get('player_name') or '')
            if not p.get('uuid') or not label.strip():return True
            if not re.match(r'^(TEST|RESERVE)(?:\s|$)',label,re.I):return False
            return not (allowed_test and label=='TEST' and all(p.get(k)==0 for k in
                ('passing','velocity','heading','tackling','control','speed','finishing','price')))
        if (len(players) != 16 or len({p.get('uuid') for p in players}) != 16 or any(invalid(p) for p in players)):
            raise ValueError('native roster incomplete or placeholder: ' + key)
        return rec['uuid'] if key.startswith('club:') else None

    def league_keys(self, league):
        k = tuple(league.get(x) for x in ('country', 'comp_id', 'division'))
        if k not in self.leagues:
            raise ValueError('unresolved native league source ' + str(k))
        country, _, div = k
        keys = set()
        for key, rec in self.by_key.items():
            team = rec['team']
            if (key.startswith('club:') and
                    self.logical_country.get(team['country_number'], team['country_number']) == country and
                    team.get('league') == div):
                keys.add(self.resolve(key))
        if len(keys) != self.leagues[k]:
            raise ValueError('native league roster/member count mismatch ' + str(k))
        return keys

    def first_keys(self, definition, definitions, seen=()):
        """Conservative superset for qualification-driven first editions.
        Unknown source types block only an unactivated definition; no guessed club.
        """
        did = definition['id']
        if did in seen:
            raise ValueError('first-edition dependency cycle ' + str(did))
        first = definition.get('first_edition') or {}
        keys = set()
        for entry in first.get('entrants') or []:
            kind = 'club' if 'club' in entry else 'nation' if 'nation' in entry else None
            if kind is None or entry.get('source') != 'VERIFIED':
                raise ValueError('unverified first-edition participant')
            keys.add(kind + ':' + entry[kind])
        if first.get('from_sources'):
            for src in definition.get('next_entrants') or []:
                kind = src.get('source')
                if kind == 'LISTED':
                    keys.update('club:' + k for k in src.get('clubs', []))
                    keys.update('nation:' + k for k in src.get('nations', []))
                elif kind == 'LEAGUE_RANK' and 'league' in src:
                    keys.update(self.league_keys(src['league']))
                elif src.get('competition') in definitions:
                    keys.update(self.first_keys(definitions[src['competition']], definitions, seen + (did,)))
                else:
                    raise ValueError('unresolved first-edition source ' + str(kind))
        if not keys:
            raise ValueError('first-edition participants not resolved')
        return keys

    def first_rosters(self, definition, definitions):
        return {uid for key in self.first_keys(definition, definitions)
                if (uid := self.check(key)) is not None}

    def exact_uuids(self, uuids):
        """Existing league compiler has verified exact participant UUIDs."""
        for uid in uuids:
            keys = {self.resolve(k) for k in self.by_uuid.get(uid, []) if k.startswith('club:')}
            if len(keys) != 1 or self.check(next(iter(keys))) != uid:
                raise ValueError('unresolved or invalid league roster UUID ' + str(uid))
        return set(uuids)


def selftest():
    from pathlib import Path
    from tempfile import TemporaryDirectory
    with TemporaryDirectory() as td:
        w = Path(td)
        (w/'teams').mkdir()
        (w/'competitions').mkdir()
        players = [{'uuid':str(i), 'player_name':'PLAYER '+str(i)} for i in range(16)]
        rec = {'uuid':'club-a', 'team':{'country_number':20,'team_ordinal':0,'league':0},'players':players}
        (w/'teams/T.json').write_text(json.dumps({'teams':[rec]}))
        (w/'competitions/leagues.json').write_text(json.dumps({'leagues':[{'comp':{'team_number':20,'comp_id':61},'divisions':[{'teams':1}]}]}))
        n = NativeRosters(w)
        d = {'id':1,'first_edition':{'entrants':[{'club':'20:1','source':'VERIFIED'}]}}
        assert n.first_rosters(d,{1:d}) == {'club-a'}
        assert n.exact_uuids(['club-a']) == {'club-a'}
        q = {'id':2,'first_edition':{'from_sources':True},'next_entrants':[{'source':'LEAGUE_RANK','league':{'country':20,'comp_id':61,'division':0}}]}
        assert n.first_rosters(q,{2:q}) == {'club-a'}
        for bad in ({'id':3,'first_edition':{'entrants':[{'club':'20:2','source':'VERIFIED'}]}},
                    {'id':4,'first_edition':{'entrants':[{'club':'20:1','source':'P'}]}},
                    {'id':5,'first_edition':{'from_sources':True},'next_entrants':[{'source':'UNKNOWN'}]}):
            try:
                n.first_rosters(bad,{})
            except ValueError:
                pass
            else:
                raise AssertionError('unverified roster accepted')
        n.by_key['club:20:1']['players'][0]['player_name'] = 'TEST 1'
        try:
            n.first_rosters(d,{1:d})
        except ValueError:
            pass
        else:
            raise AssertionError('placeholder accepted')
        n.real_test_clubs.add('20:1')
        n.by_key['club:20:1']['players'][0].update(player_name='TEST', **{k:0 for k in
            ('passing','velocity','heading','tackling','control','speed','finishing','price')})
        assert n.first_rosters(d,{1:d}) == {'club-a'}
        n.by_key['club:20:1']['players'][0]['price']=1
        try:
            n.first_rosters(d,{1:d})
        except ValueError:
            pass
        else:
            raise AssertionError('nonzero TEST accepted')
    print('PASS native first-edition roster identity / missing / placeholder guards')
