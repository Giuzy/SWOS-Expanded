#!/usr/bin/env python3
"""EFEM.club club pages -> local research data (standard: docs/competition_research/EFEM_STANDARD.md).

  python efem_collect.py <names.json> <out.json> [<nationCode>]

names.json: {"club name": ["other spellings"...]}. One public club page holds the club, every player and the staff;
only those pages and the club sitemaps are read (robots.txt allows them; /api/ is never called). Values are stored
exactly as the site gives them (no conversion), the database version is fixed (VERSION): a page of another version
is refused. Pages are not kept. Re-running keeps the clubs already collected."""
import json
import re
import sys
import time
import unicodedata
import urllib.request
from pathlib import Path

VERSION = '27.0.0'
SITE = 'https://efem.club'
DROP = {'availableVersions', 'tags', 'pros', 'cons', 'roles', 'positions'}      # derived lists, not source values


def get(url):
    req = urllib.request.Request(url, headers={'User-Agent': 'roster-check/1.0'})
    for attempt in range(4):
        try:
            return urllib.request.urlopen(req, timeout=60).read().decode('utf-8', 'replace')
        except OSError:
            if attempt == 3:
                raise
            time.sleep(10 * (attempt + 1))


def norm(s):
    s = unicodedata.normalize('NFKD', s).encode('ascii', 'ignore').decode().lower()
    return re.sub(r'[^a-z0-9]', '', s)


def spellings(name):
    """The name, without the legal suffix, and without a trailing Town/City/... (the database often drops it)."""
    base = re.sub(r'\s*\(.*?\)|\b(A\.?F\.?C\.?|F\.?C\.?)(?=\s|$)', '', name).strip()
    short = re.sub(r'\s+(City|Town|United|Athletic|Rovers|Wanderers|County)$', '', base)
    return {norm(name), norm(base)} - {''}, {norm(short)} - {''}


def payload(page):
    parts = re.findall(r'self\.__next_f\.push\(\[1,"((?:[^"\\]|\\.)*)"\]\)', page)
    return ''.join(json.loads('"' + p + '"') for p in parts)


def values(data, key):
    dec = json.JSONDecoder()
    for m in re.finditer('"%s":' % key, data):
        try:
            yield dec.raw_decode(data, m.end())[0]
        except ValueError:
            pass


def read_club(url):
    data = payload(get(url))
    club = next((o for o in values(data, 'club') if isinstance(o, dict) and 'clubId' in o), None)
    if not club or club.get('gameVersion') != VERSION or club.get('gender') != 'Male':
        return None

    def rows(key, mark):
        found = next((o for o in values(data, key)
                      if isinstance(o, list) and o and isinstance(o[0], dict) and mark in o[0]), [])
        return [{k: v for k, v in r.items() if k not in DROP and k != 'club'} for r in found]

    return {'url': url, 'club': {k: v for k, v in club.items() if k not in DROP},
            'players': rows('players', 'dateOfBirth'), 'staff': rows('staff', 'staffId')}


def sitemap():
    out = []
    for i in range(8):
        out += re.findall(r'<loc>(%s/clubs/\d+-([^<]+))</loc>' % SITE, get('%s/clubs/sitemap/%d.xml' % (SITE, i)))
        time.sleep(1)
    return out


def find(name, others, urls, nation):
    """The men's club of that nation with the most players among the pages whose address is one of the spellings."""
    exact, short = set(), set()
    for n in [name] + others:
        e, s = spellings(n)
        exact |= e
        short |= s
    for wanted in (exact, short):
        best = None
        candidates = [u for u, slug in urls if norm(urllib.parse.unquote(slug)) in wanted]
        for url in candidates[:12]:
            got = read_club(url)
            time.sleep(1.5)
            if not got or (got['club'].get('nation') or {}).get('nationCode') not in nation.split(','):
                continue
            if best is None or len(got['players']) > len(best['players']):
                best = got
        if best:
            return best
    return None


def main(argv):
    names = json.loads(Path(argv[0]).read_text(encoding='utf-8'))
    out = Path(argv[1])
    nation = argv[2] if len(argv) > 2 else 'ENG'
    doc = json.loads(out.read_text(encoding='utf-8')) if out.exists() else {'source': SITE, 'version': VERSION,
                                                                          'clubs': {}, 'missing': []}
    urls, missing = sitemap(), []
    out.parent.mkdir(parents=True, exist_ok=True)
    for name, others in names.items():
        if name in doc['clubs']:
            continue
        got = find(name, others, urls, nation)
        if not got:
            missing.append(name)
            print('NOT FOUND', name, flush=True)
            continue
        got['collected'] = time.strftime('%Y-%m-%d')
        doc['clubs'][name] = got
        doc['missing'] = missing
        out.write_text(json.dumps(doc, ensure_ascii=False, separators=(',', ':')), encoding='utf-8')
        print(name, '|', got['url'].rsplit('/', 1)[1], '|', (got['club'].get('competition') or {}).get('name'), '|',
              len(got['players']), len(got['staff']), flush=True)
    doc['missing'] = missing
    out.write_text(json.dumps(doc, ensure_ascii=False, separators=(',', ':')), encoding='utf-8')
    print('DONE', len(doc['clubs']), 'missing', missing)


if __name__ == '__main__':
    import urllib.parse
    main(sys.argv[1:])
