"""Manual, explicit assignment of clubs to a competition edition (first season), persistent and validated.

  docs/competition_research/bindings/<world>/<CC>.json
  {"schema": "SWOS_PARTICIPANT_BINDINGS_1", "world": "2627", "country": "CAM", "competitions": {
      "<identity key>": {"season": "2026/27", "clubs": [
          {"stableClub": "187:3", "uuid": "...", "teamName": "...", "origin": "MANUAL"}]}}}

A binding is an ASSIGNMENT BY THE USER, never a qualification and never a promotion of evidence: it names an existing
club record (team-file number:ordinal+1, its uuid) of the same world. Later seasons are filled by results and rules in
the CE. Nothing is guessed from names: the user searches and picks the record.
"""
import json
import os
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SCHEMA = 'SWOS_PARTICIPANT_BINDINGS_1'


def path(country, world='2627', root=None):
    return Path(root or ROOT) / 'docs/competition_research/bindings' / world / (country + '.json')


def team_index(world='2627', root=None):
    """stableClub -> {uuid, name, file} of every club record of the world."""
    out = {}
    for f in sorted((Path(root or ROOT) / 'data_json/worlds' / world / 'teams').glob('*.json')):
        for t in json.loads(f.read_text(encoding='utf-8')).get('teams', []):
            key = '%d:%d' % (t['team']['country_number'], t['team']['team_ordinal'] + 1)
            out[key] = {'uuid': t.get('uuid'), 'name': t['team'].get('team_name') or '', 'file': f.name}
    return out


def search(index, text):
    q = (text or '').strip().upper()
    return sorted(((k, v) for k, v in index.items() if q and q in v['name'].upper()), key=lambda kv: kv[1]['name'])


def load(country, world='2627', root=None):
    p = path(country, world, root)
    if not p.exists():
        return {'schema': SCHEMA, 'world': world, 'country': country, 'competitions': {}}
    d = json.loads(p.read_text(encoding='utf-8'))
    if d.get('schema') != SCHEMA or d.get('world') != world or d.get('country') != country:
        raise ValueError('invalid binding file: %s' % p)
    return d


def problems(doc, index):
    """[(identity key, reason)]: empty when every assigned record exists, is the same record and appears once."""
    out = []
    for key, comp in doc['competitions'].items():
        if not key.startswith('%s:%s:' % (doc['world'], doc['country'])):
            out.append((key, 'identita di un altro mondo o paese'))
        seen = set()
        for c in comp.get('clubs', []):
            rec = index.get(c.get('stableClub'))
            if rec is None:
                out.append((key, 'squadra mancante: %s (%s)' % (c.get('teamName'), c.get('stableClub'))))
            elif rec['uuid'] != c.get('uuid'):
                out.append((key, 'il record %s non e piu la stessa squadra (%s)' % (c.get('stableClub'), c.get('teamName'))))
            for mark in (c.get('stableClub'), c.get('uuid')):
                if mark in seen:
                    out.append((key, 'duplicato: %s' % c.get('teamName')))
                    break
            seen.update((c.get('stableClub'), c.get('uuid')))
    return out


def assign(doc, index, key, season, stable_club):
    """Add one club. Returns True when added, False when it is already there; refuses anything else."""
    rec = index.get(stable_club)
    if rec is None or not rec['uuid']:
        raise ValueError('squadra inesistente: %s' % stable_club)
    comp = doc['competitions'].setdefault(key, {'season': season, 'clubs': []})
    if comp['season'] != season:
        raise ValueError('edizione diversa: %s ha %s' % (key, comp['season']))
    if any(c['stableClub'] == stable_club or c['uuid'] == rec['uuid'] for c in comp['clubs']):
        return False
    comp['clubs'].append({'stableClub': stable_club, 'uuid': rec['uuid'], 'teamName': rec['name'], 'origin': 'MANUAL'})
    return True


def remove(doc, key, stable_club):
    comp = doc['competitions'].get(key)
    if not comp:
        return False
    before = len(comp['clubs'])
    comp['clubs'] = [c for c in comp['clubs'] if c['stableClub'] != stable_club]
    return len(comp['clubs']) != before


def save(doc, index, root=None):
    bad = problems(doc, index)
    if bad:
        raise ValueError('assegnazioni non valide: ' + '; '.join('%s: %s' % b for b in bad[:5]))
    p = path(doc['country'], doc['world'], root)
    p.parent.mkdir(parents=True, exist_ok=True)
    tmp = p.with_suffix('.tmp')
    tmp.write_text(json.dumps(doc, ensure_ascii=False, indent=1) + '\n', encoding='utf-8')
    os.replace(tmp, p)
    return p


def status(entry, root=None, index=None):
    """One report line for a reviewed identity: how many clubs are assigned against the declared count."""
    doc = load(entry['country'], root=root)
    comp = doc['competitions'].get(entry['key']) or {'clubs': []}
    declared = None
    for a in entry.get('auditPayloads', []):
        part = a.get('participants')
        if isinstance(part, dict):
            for k in ('officialClubCount', 'count', 'nominalClubCount'):
                if isinstance(part.get(k), int):
                    declared = declared or part[k]
    bad = [r for k, r in problems(doc, index if index is not None else team_index(root=root)) if k == entry['key']]
    return 'PARTECIPANTI ASSEGNATI A MANO %d/%s%s' % (len(comp['clubs']), declared or '?',
                                                      (' | ERRORI: ' + '; '.join(bad[:3])) if bad else '')


def selftest():
    from tempfile import TemporaryDirectory
    with TemporaryDirectory() as td:
        root = Path(td)
        tdir = root / 'data_json/worlds/2627/teams'
        tdir.mkdir(parents=True)
        (tdir / 'X.json').write_text(json.dumps({'teams': [
            {'uuid': 'u1', 'team': {'country_number': 99, 'team_ordinal': 0, 'team_name': 'ALPHA'}},
            {'uuid': 'u2', 'team': {'country_number': 99, 'team_ordinal': 1, 'team_name': 'ALPHA CITY'}}]}), encoding='utf-8')
        key = '2627:AAA:LEAGUE_DIVISION:premier league'
        entry = {'country': 'AAA', 'key': key, 'name': 'Premier League', 'season': '2026/27',
                 'auditPayloads': [{'participants': {'officialClubCount': 2}}]}
        index = team_index(root=root)
        doc = load('AAA', root=root)
        assert [k for k, _ in search(index, 'alpha')] == ['99:1', '99:2']
        assert assign(doc, index, key, '2026/27', '99:1') and assign(doc, index, key, '2026/27', '99:2')
        save(doc, index, root)
        doc = load('AAA', root=root)
        assert [c['stableClub'] for c in doc['competitions'][key]['clubs']] == ['99:1', '99:2']
        assert status(entry, root, index) == 'PARTECIPANTI ASSEGNATI A MANO 2/2'
        assert not assign(doc, index, key, '2026/27', '99:1')                     # no duplicate
        for bad in (('99:9', '2026/27'), ('99:1', '2025/26')):
            try:
                assign(doc, index, key, bad[1], bad[0])
            except ValueError:
                pass
            else:
                raise AssertionError('accepted %r' % (bad,))
        index['99:1']['uuid'] = 'changed'
        assert problems(doc, index) and 'ERRORI' in status(entry, root, index)
        try:
            save(doc, index, root)
        except ValueError:
            pass
        else:
            raise AssertionError('saved a stale binding')
    print('PASS bindings: manual assignment persistent, same record, no duplicates, stale record refused')


if __name__ == '__main__':
    selftest()
