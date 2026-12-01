#!/usr/bin/env python3
"""Verified club positions for the geographic mechanisms of the CE (world data, never code).

Source: Wikidata, queried by club name; a position is accepted ONLY when the identity is certain:
  exactly one candidate that is an association football club, whose country matches the club's
  country, and that carries coordinates of the club itself, its home venue (P115) or its
  headquarters (P159)  -> state V;
  several equally good candidates, or only a coarse place (P131 territory) -> state P (review);
  nothing found -> state ? (no row).
Written files (both worlds, same code):
  data_json/worlds/<world>/competitions/club_locations.json     only V rows (what the CE loads)
  docs/competition_research/locations/<world>_candidates.json    P rows + not found, with evidence
Integers only (micro-degrees): the game JSON reader has no fractions. Re-running changes nothing
when the data did not change (atomic write, byte-identical output). No guess, no fallback.
"""
import json
import os
import sys
import unicodedata
import urllib.parse
import urllib.request
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / 'SWOS_Roster_Research'))

API = 'https://www.wikidata.org/w/api.php'
FOOTBALL_CLUB = 'Q476028'


def norm(s):
    s = unicodedata.normalize('NFKD', s or '').encode('ascii', 'ignore').decode().lower()
    return ''.join(c for c in s if c.isalnum())


def e6(x):
    return int(round(float(x) * 1e6))


def claim_ids(ent, prop):
    out = []
    for c in ent.get('claims', {}).get(prop, []):
        v = (c.get('mainsnak', {}).get('datavalue') or {}).get('value')
        if isinstance(v, dict) and 'id' in v:
            out.append(v['id'])
    return out


def claim_coord(ent):
    for c in ent.get('claims', {}).get('P625', []):
        v = (c.get('mainsnak', {}).get('datavalue') or {}).get('value')
        if isinstance(v, dict) and 'latitude' in v and 'longitude' in v:
            return e6(v['latitude']), e6(v['longitude'])
    return None


def default_fetch(params):
    from http_retry import fetch
    url = API + '?' + urllib.parse.urlencode(dict(params, format='json'))
    req = urllib.request.Request(url, headers={'User-Agent': 'SWOS-Expanded-research/1.0'})
    return json.loads(fetch(req, timeout=40).decode('utf-8'))


def entities(ids, fetch):
    out = {}
    ids = sorted(set(ids))
    for i in range(0, len(ids), 40):
        d = fetch({'action': 'wbgetentities', 'ids': '|'.join(ids[i:i + 40]), 'props': 'claims|labels', 'languages': 'en'})
        out.update(d.get('entities', {}))
    return out


def position(ent, ents, fetch):
    """(lat_e6, lon_e6, basis) or None. Club / venue / headquarters = precise; territory = coarse."""
    c = claim_coord(ent)
    if c:
        return c + ('club',)
    need = claim_ids(ent, 'P115') + claim_ids(ent, 'P159')
    more = entities([x for x in need if x not in ents], fetch)
    ents.update(more)
    for q in need:
        c = claim_coord(ents.get(q, {}))
        if c:
            return c + ('venue-or-headquarters',)
    return None


def resolve(name, country_name, fetch=default_fetch):
    """-> {'state': 'V'|'P'|'?', 'lat_e6','lon_e6','source','candidates'}"""
    hits = fetch({'action': 'wbsearchentities', 'search': name, 'language': 'en', 'type': 'item', 'limit': 7}).get('search', [])
    ids = [h['id'] for h in hits]
    if not ids:
        return {'state': '?', 'reason': 'no Wikidata entity'}
    ents = entities(ids, fetch)
    countries = entities({x for q in ids for x in claim_ids(ents.get(q, {}), 'P17')}, fetch)
    good = []
    for q in ids:
        e = ents.get(q, {})
        if FOOTBALL_CLUB not in claim_ids(e, 'P31'):
            continue
        cl = [norm(countries.get(x, {}).get('labels', {}).get('en', {}).get('value', '')) for x in claim_ids(e, 'P17')]
        if norm(country_name) not in cl:
            continue
        good.append(q)
    if not good:
        return {'state': '?', 'reason': 'no football club of that country among the candidates', 'candidates': ids}
    precise = []
    for q in good:
        pos = position(ents[q], ents, fetch)
        if pos:
            precise.append((q, pos))
    if len(good) == 1 and len(precise) == 1:
        q, (la, lo, basis) = precise[0]
        return {'state': 'V', 'lat_e6': la, 'lon_e6': lo, 'source': 'https://www.wikidata.org/wiki/' + q, 'basis': basis}
    return {'state': 'P', 'reason': '%d candidates, %d with coordinates' % (len(good), len(precise)),
            'candidates': [{'id': q, 'lat_e6': p[0], 'lon_e6': p[1]} for q, p in precise] or good}


def native_clubs(world):
    """[(club key 'country:slot', name, country name)] from the native team files."""
    out = []
    tdir = ROOT / 'data_json/worlds' / world / 'teams'
    for f in sorted(tdir.glob('*.json')):
        d = json.loads(f.read_text(encoding='utf-8'))
        if 'country_name' not in d:
            continue
        for i, t in enumerate(d['teams']):
            tm = t.get('team') or {}
            out.append(('%d:%d' % (d['country'], i + 1), tm.get('team_name', ''), d['country_name']))
    return out


def encode(doc):
    return (json.dumps(doc, ensure_ascii=False, indent=1, sort_keys=True) + '\n').encode('utf-8')


def write_atomic(path, data):
    path = Path(path)
    if path.exists() and path.read_bytes() == data:
        return False
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_suffix(path.suffix + '.tmp')
    tmp.write_bytes(data)
    os.replace(tmp, path)
    return True


def run(world, clubs, fetch=default_fetch, only=None, limit=None):
    """Resolve the clubs missing from the verified file; keep every existing V row untouched."""
    vpath = ROOT / 'data_json/worlds' / world / 'competitions/club_locations.json'
    cpath = ROOT / 'docs/competition_research/locations' / (world + '_candidates.json')
    have = {}
    if vpath.exists():
        have = {r['club']: r for r in json.loads(vpath.read_text(encoding='utf-8')).get('clubs', [])}
    cand = json.loads(cpath.read_text(encoding='utf-8')) if cpath.exists() else {}
    done = 0
    for key, name, country in clubs:
        if key in have or (only and not only(key, name, country)):
            continue
        if limit is not None and done >= limit:
            break
        r = resolve(name, country, fetch)
        done += 1
        if r['state'] == 'V':
            have[key] = {'club': key, 'name': name, 'lat_e6': r['lat_e6'], 'lon_e6': r['lon_e6'], 'state': 'V',
                         'source': r['source'], 'basis': r['basis']}
            cand.pop(key, None)
        else:
            cand[key] = dict(r, name=name, country=country)
    wv = write_atomic(vpath, encode({'schema': 1, 'clubs': [have[k] for k in sorted(have, key=lambda x: tuple(int(p) for p in x.split(':')))]}))
    wc = write_atomic(cpath, encode(cand))
    return {'resolved_now': done, 'verified_total': len(have), 'to_review_or_missing': len(cand), 'written': wv or wc}


def selftest():
    def ent(**cl):
        return {'claims': {p: [{'mainsnak': {'datavalue': {'value': v}}}] for p, v in cl.items()}, 'labels': {}}
    db = {
        'Q1': dict(ent(P31={'id': FOOTBALL_CLUB}, P17={'id': 'C1'}, P625={'latitude': 45.5, 'longitude': 9.25}), labels={}),
        'Q2': ent(P31={'id': FOOTBALL_CLUB}, P17={'id': 'C2'}, P625={'latitude': 1.0, 'longitude': 1.0}),
        'Q3': ent(P31={'id': FOOTBALL_CLUB}, P17={'id': 'C1'}, P115={'id': 'V3'}),
        'V3': ent(P625={'latitude': 41.9, 'longitude': 12.5}),
        'Q4': ent(P31={'id': FOOTBALL_CLUB}, P17={'id': 'C1'}),
        'Q5': ent(P31={'id': FOOTBALL_CLUB}, P17={'id': 'C1'}, P625={'latitude': 40.0, 'longitude': 10.0}),
        'C1': {'labels': {'en': {'value': 'Italy'}}}, 'C2': {'labels': {'en': {'value': 'France'}}},
    }
    search = {'Alpha': ['Q1', 'Q2'], 'Beta': ['Q3'], 'Gamma': ['Q4'], 'Delta': ['Q1', 'Q5'], 'Nope': []}

    def fetch(p):
        if p['action'] == 'wbsearchentities':
            return {'search': [{'id': q} for q in search[p['search']]]}
        return {'entities': {q: db[q] for q in p['ids'].split('|')}}
    a = resolve('Alpha', 'Italy', fetch)
    assert a['state'] == 'V' and (a['lat_e6'], a['lon_e6']) == (45500000, 9250000)      # the French homonym is ignored
    b = resolve('Beta', 'Italy', fetch)
    assert b['state'] == 'V' and b['basis'] == 'venue-or-headquarters'
    assert resolve('Gamma', 'Italy', fetch)['state'] == 'P'                              # no coordinates anywhere
    assert resolve('Delta', 'Italy', fetch)['state'] == 'P'                              # two Italian clubs: ambiguous
    assert resolve('Nope', 'Italy', fetch)['state'] == '?'
    print('PASS locations: V only for a unique football club of the country with precise coordinates; ambiguity -> P; none -> ?')


def main(argv):
    selftest()
    if '--run' not in argv:
        return 0
    limit = int(argv[argv.index('--limit') + 1]) if '--limit' in argv else 400
    for world in ('2627', '9697'):
        if not (ROOT / 'data_json/worlds' / world / 'teams').is_dir():
            continue
        print('POSIZIONI CLUB mondo %s: %s' % (world, run(world, native_clubs(world), limit=limit)), flush=True)
    return 0


if __name__ == '__main__':
    raise SystemExit(main(sys.argv[1:]))
