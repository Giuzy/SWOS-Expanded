#!/usr/bin/env python3
"""Draft club packets (kit, coach, tactics) for clubs of the league candidates that are not native yet.

Everything here is a DRAFT: state P, to be confirmed one club at a time in the "Rivedi bozze" menu
(review.py). Nothing creates a native club; the native record needs a person's approval.

Sources: the English Wikipedia club page (infobox football club):
  kit  : `body1/leftarm1/rightarm1/shorts1/socks1` (hex) and `pattern_b1/pattern_la1` of the home kit (1)
         and the away kit (2). The SWOS palette has 10 named colours (grey, white, black, orange, red,
         blue, brown, light blue, green, yellow): each hex colour is mapped to the NEAREST one by a fixed
         rule and the distance is recorded; a far colour is flagged. Shirt type: hoops=3, stripes=2,
         sleeves of another colour=1, otherwise plain=0.
  coach: `manager` / `head coach` of the infobox (a name, never guessed). Empty when absent.
  tactics: the infobox `formation` when it is one of the 8 SWOS tactics (index of the slot order 4-4-2, 5-4-1, 4-5-1,
           5-3-2, 3-5-2, 4-3-3, 4-2-4, 3-4-3); otherwise 0, the value every guest club of the native files carries, with the reason.
Club identity (name, country) must match: the page must belong to the country by its categories.
No value is invented: a missing colour leaves the kit field absent and the draft says why.
"""
import json
import os
import re
import sys
import unicodedata
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / 'tools/competition_research'))
sys.path.insert(0, str(HERE))
import packets  # noqa: E402

# SWOS tactics (docs/GAMEPLAY.md section 17: formation slots in order; the native files use 0..7)
TACTICS = {'4-4-2': 0, '5-4-1': 1, '4-5-1': 2, '5-3-2': 3, '3-5-2': 4, '4-3-3': 5, '4-2-4': 6, '3-4-3': 7}


def tactic_of(params):
    """(index, basis): the infobox formation when it is one of the 8 SWOS tactics, else 0 with the reason."""
    raw = (params.get('formation') or params.get('tactics') or params.get('system') or '').strip()
    m = re.search(r'\d(?:\s*[-–]\s*\d)+', raw)
    if not m:
        return 0, 'native convention (no formation stated)'
    f = re.sub(r'\s*[-–]\s*', '-', m.group(0))
    if f in TACTICS:
        return TACTICS[f], 'infobox formation %s' % f
    return 0, 'formation %s is not a SWOS tactic: native convention 0' % f


# SWOS palette (docs/CUSTOM_TEAMS.md): index -> name; reference RGB are the standard colours of those names
PALETTE = (('grey', (128, 128, 128)), ('white', (255, 255, 255)), ('black', (0, 0, 0)), ('orange', (255, 128, 0)),
           ('red', (220, 0, 0)), ('blue', (0, 0, 220)), ('brown', (128, 64, 0)), ('light blue', (110, 190, 255)),
           ('green', (0, 160, 0)), ('yellow', (255, 235, 0)))
FAR = 3000   # squared RGB distance above which the colour is flagged as approximate
WORD = {'white': 1, 'black': 2, 'orange': 3, 'red': 4, 'blue': 5, 'brown': 6, 'green': 8, 'yellow': 9,
        'grey': 0, 'gray': 0, 'sky': 7}


def hex_rgb(v):
    m = re.fullmatch(r'#?([0-9a-fA-F]{6})', (v or '').strip())
    if not m:
        return None
    h = m.group(1)
    return int(h[0:2], 16), int(h[2:4], 16), int(h[4:6], 16)


def nearest(rgb):
    best = min(range(len(PALETTE)), key=lambda i: (sum((a - b) ** 2 for a, b in zip(rgb, PALETTE[i][1])), i))
    return best, sum((a - b) ** 2 for a, b in zip(rgb, PALETTE[best][1]))


def word_color(pattern):
    for w, i in WORD.items():
        if w in (pattern or '').lower():
            return i
    return None


def kit(params, n):
    """home (n=1) or away (n=2) kit of an infobox -> ({shirt_type, stripes, basic, shorts, socks}, notes) or (None, why)."""
    body, shorts, socks = (hex_rgb(params.get(k + str(n))) for k in ('body', 'shorts', 'socks'))
    if not (body and shorts and socks):
        return None, 'kit %d: body/shorts/socks colours not given as hex' % n
    notes = []
    out = {}
    for key, rgb in (('basic', body), ('shorts', shorts), ('socks', socks)):
        idx, dist = nearest(rgb)
        out[key] = idx
        if dist > FAR:
            notes.append('%s approximated to %s (distance %d)' % (key, PALETTE[idx][0], dist))
    pb = (params.get('pattern_b%d' % n) or '').lower()
    la, ra = hex_rgb(params.get('leftarm%d' % n)), hex_rgb(params.get('rightarm%d' % n))
    if 'hoop' in pb or 'band' in pb:
        out['shirt_type'] = 3
    elif 'stripe' in pb:
        out['shirt_type'] = 2
    elif la and ra and (nearest(la)[0] != out['basic'] or nearest(ra)[0] != out['basic']):
        out['shirt_type'] = 1
    else:
        out['shirt_type'] = 0
    second = word_color(pb)
    if second is None and la:
        second = nearest(la)[0]
    out['stripes'] = out['basic'] if second is None else second
    return out, notes


def club_facts(text):
    """Infobox football club of a wikitext -> {'name','coach','home','away','notes'} or None."""
    import wikipedia_seasons as wps
    m = re.search(r'\{\{\s*Infobox (?:football club|football team)', text, re.I)
    if not m:
        return None
    p = wps.template_params(text, m.start())
    coach = re.sub(r"\[\[([^\]|]+)(?:\|([^\]]+))?\]\]", lambda x: x.group(2) or x.group(1), p.get('manager') or p.get('coach') or '')
    coach = re.sub(r"<[^>]+>|\{\{[^}]*\}\}|'''?|\(.*?\)", '', coach).strip()
    tac, basis = tactic_of(p)
    out = {'name': p.get('clubname') or p.get('name') or '', 'coach': coach or None, 'notes': [], 'tactics': tac, 'tacticsBasis': basis}
    for label, n in (('home', 1), ('away', 2)):
        k, why = kit(p, n)
        if k is None:
            out['notes'].append(why)
        else:
            out['notes'] += why
        out[label] = k
    return out


def swos_name(name):
    s = unicodedata.normalize('NFKD', name or '').encode('ascii', 'ignore').decode().upper()
    s = re.sub(r"[^A-Z0-9 .'-]", '', s)
    s = re.sub(r'\b(FOOTBALL CLUB|FC|CLUB)\b', '', s).strip()
    return re.sub(r'\s+', ' ', s)[:16].strip()


def draft_packet(world, country_code, club_name, facts, url, revid):
    src = [{'url': url, 'ref': 'wikipedia revision %s' % revid}]
    key = '%s:%s:CLUB:%s' % (world, country_code, re.sub(r'[^A-Z0-9]+', '_', swos_name(club_name)))
    fields = {'name': {'state': 'P', 'value': swos_name(club_name), 'sources': src},
              'identity': {'state': 'P', 'value': {'country': country_code, 'name': swos_name(club_name)}, 'sources': src}}
    if facts and facts.get('home') and facts.get('away'):
        v = {'primary': facts['home'], 'secondary': facts['away'], 'tactics': facts.get('tactics', 0), 'tacticsBasis': facts.get('tacticsBasis', 'native convention'),
             'coach': facts.get('coach'), 'notes': facts.get('notes') or []}
        fields['kit'] = {'state': 'P', 'value': v, 'sources': src}
    else:
        fields['kit'] = {'state': '?', 'unmapped': (facts or {}).get('notes') or ['no infobox found']}
    return {'schema': packets.SCHEMA, 'domain': 'club', 'world': world, 'season': '2026-27',
            'identity': {'key': key, 'country': country_code, 'name': swos_name(club_name)},
            'fields': fields, 'provenance': {'producer': 'club_drafts.py', 'created': '2026-12-02'}}


CANDIDATES = ROOT / 'SWOS_Roster_Research/results_2627/competition_candidates'
OUT = ROOT / 'docs/competition_research/packets'


def native_names(world):
    names = set()
    for f in (ROOT / 'data_json/worlds' / world / 'teams').glob('*.json'):
        try:
            d = json.loads(f.read_text(encoding='utf-8'))
        except (OSError, ValueError):
            continue
        for t in d.get('teams', []):
            n = (t.get('team') or {}).get('team_name')
            if n:
                names.add(re.sub(r'[^a-z0-9]+', '', n.lower()))
    return names


def is_native(name, native):
    k = re.sub(r'[^a-z0-9]+', '', name.lower())
    return k in native or (len(k) >= 6 and any(k in n or (len(n) >= 6 and n in k) for n in native))


def find_page(name, country_name, wps, cache=None):
    """The club page: a search result whose infobox is a football club of that country (categories) -> page or None."""
    d = wps.api({'action': 'query', 'list': 'search', 'srsearch': '"%s" football club %s' % (name, country_name), 'srlimit': 5}, cache)
    for h in d.get('query', {}).get('search', []):
        page = wps.wikitext(h['title'], cache)
        if page and wps.country_matches(country_name, page) and club_facts(page['text']) and                 wps.norm(name)[:6] in wps.norm(page['title'] + ' ' + (club_facts(page['text']) or {}).get('name', '')):
            return page
    return None


def run(world='2627', countries=None, limit=60, wps=None, out_dir=None):
    """Draft packets for the candidate clubs that are not native and have no draft yet (never overwritten)."""
    if wps is None:
        import wikipedia_seasons as wps
    out_dir = Path(out_dir or OUT / world / 'clubs')
    native = native_names(world)
    made = skipped = 0
    for f in sorted(CANDIDATES.glob('*.json')):
        try:
            d = json.loads(f.read_text(encoding='utf-8'))
        except (OSError, ValueError):
            continue
        code = d.get('country')
        if countries and code not in countries:
            continue
        cname = wps.country_name(code) if hasattr(wps, 'country_name') else None
        for o in d.get('observations', []):
            if o.get('kind') != 'LEAGUE_DIVISION':
                continue
            for p in o.get('participants', []):
                name = p['name']
                path = out_dir / code / (re.sub(r'[^A-Z0-9]+', '_', swos_name(name)) + '.json')
                if is_native(name, native) or path.exists():
                    skipped += 1
                    continue
                if limit is not None and made >= limit:
                    return {'drafted': made, 'skipped': skipped, 'limit': True}
                page = find_page(name, cname, wps) if cname else None
                pk = draft_packet(world, code, name, club_facts(page['text']) if page else None,
                                  page['url'] if page else 'https://en.wikipedia.org/wiki/Special:Search?search=' + name.replace(' ', '+'),
                                  page['revid'] if page else 0)
                path.parent.mkdir(parents=True, exist_ok=True)
                tmp = path.with_suffix('.tmp')
                tmp.write_text(json.dumps(pk, ensure_ascii=False, indent=1), encoding='utf-8')
                os.replace(tmp, path)
                made += 1
    return {'drafted': made, 'skipped': skipped, 'limit': False}


def main(argv):
    selftest()
    if '--run' in argv:
        limit = int(argv[argv.index('--limit') + 1]) if '--limit' in argv else 60
        print('BOZZE CLUB (divise, allenatore, tattica 0; stato P, da confermare in Rivedi bozze): %s' % run(limit=limit), flush=True)
    return 0


def selftest():
    text = """{{Infobox football club
| clubname = Test Rieng
| manager = [[Jane Coach|Jane Coach]]
| pattern_b1 = _hoops | body1 = FFFFFF | leftarm1 = FFFFFF | rightarm1 = FFFFFF | shorts1 = 0000FF | socks1 = FFFFFF
| pattern_b2 = | body2 = CC0000 | leftarm2 = FFFFFF | rightarm2 = FFFFFF | shorts2 = CC0000 | socks2 = CC0000
}}"""
    f = club_facts(text)
    assert f['tactics'] == 0 and 'native' in f['tacticsBasis']
    g = club_facts(text.replace('| clubname','| formation = 4-3-3 | clubname'))
    assert g['tactics'] == 5 and club_facts(text.replace('| clubname','| formation = 4-2-3-1 | clubname'))['tactics'] == 0
    assert f['coach'] == 'Jane Coach' and f['home']['shirt_type'] == 3 and f['home']['basic'] == 1
    assert f['home']['shorts'] == 5 and f['away']['basic'] == 4 and f['away']['shirt_type'] == 1   # white sleeves on a red shirt
    assert nearest((128, 128, 128)) == (0, 0) and nearest((250, 250, 250))[0] == 1
    p = draft_packet('2627', 'CAM', 'Test Rieng FC', f, 'https://en.wikipedia.org/w/index.php?oldid=1', 1)
    packets.validate(p)
    assert p['fields']['kit']['state'] == 'P' and p['fields']['kit']['value']['tactics'] == 0 and p['fields']['kit']['value']['coach'] == 'Jane Coach'
    p2 = draft_packet('2627', 'CAM', 'No Page', club_facts('no infobox'), 'https://x', 0)
    assert p2['fields']['kit']['state'] == '?'
    assert hex_rgb('xyz') is None and club_facts('{{Infobox football club | clubname = X | body1 = FFF}}')['home'] is None
    import tempfile

    class FakeWps:
        @staticmethod
        def country_name(c):
            return 'Cambodia'

        @staticmethod
        def api(params, cache=None):
            return {'query': {'search': [{'title': 'Test Rieng FC'}]}}

        @staticmethod
        def wikitext(title, cache=None):
            return {'title': title, 'text': text, 'revid': 7, 'url': 'https://en.wikipedia.org/w/index.php?oldid=7', 'categories': ['Football clubs in Cambodia']}

        @staticmethod
        def country_matches(c, page):
            return True

        @staticmethod
        def norm(s):
            return re.sub(r'[^a-z0-9]+', '', s.casefold())

        @staticmethod
        def template_params(t, start):
            import wikipedia_seasons
            return wikipedia_seasons.template_params(t, start)
    global CANDIDATES
    old = CANDIDATES
    with tempfile.TemporaryDirectory() as td:
        CANDIDATES = Path(td) / 'cand'
        CANDIDATES.mkdir()
        (CANDIDATES / 'ZZZ.json').write_text(json.dumps({'country': 'ZZZ', 'observations': [
            {'kind': 'LEAGUE_DIVISION', 'participants': [{'name': 'Test Rieng FC'}]}]}), encoding='utf-8')
        r1 = run('2627', None, 10, FakeWps, Path(td) / 'out')
        r2 = run('2627', None, 10, FakeWps, Path(td) / 'out')   # second run: nothing new, nothing overwritten
        CANDIDATES = old
        assert r1['drafted'] == 1 and r2['drafted'] == 0 and r2['skipped'] == 1
    print('PASS club_drafts: kit/coach/tactics drafts (P), nearest SWOS colour with distance, missing data stays empty')


if __name__ == '__main__':
    raise SystemExit(main(sys.argv[1:]))
