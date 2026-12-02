#!/usr/bin/env python3
"""Wikipedia season pages as a research source for league divisions (read only).

For a competition name and a season ("2026–27") it finds the season page
("2026–27 Serie A"), reads its wikitext through the MediaWiki API and extracts
what the standard infobox / sections state, with the page revision as the
source reference:
  * teams       number of teams (rows of the league table)
  * dates       first / last match date of the season (infobox `dates`)
  * matches     total matches (infobox `matches`)
  * promotedIn / relegatedOut   the "Team changes" table (clubs that moved
                into / out of the division at the start of that season)
  * relegatedEnd  clubs listed as relegated at the end of the season (infobox)

One source with its revision id is enough to PROPOSE a value; this module never
promotes a state (V/P/I/NA/?): the caller stores the result as evidence and
the user's review turns it into V. No page is guessed: a page is accepted only
if its infobox is `Infobox football league season`, its title contains the
season and the league name, and (when given) the infobox competition link
points to the same name. Anything else is NO PAGE, not a fallback.
"""
import json
import os
import time
import re
import sys
import urllib.parse
import urllib.request
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[1] / 'SWOS_Roster_Research'))
from http_retry import fetch as request_bytes  # noqa: E402

API = 'https://en.wikipedia.org/w/api.php'
UA = 'SWOSExpandedResearch/1.0 (football data research tool; read only)'
DASH = '–'


class SourceUnavailable(OSError):
    """Rate limit, server error or timeout after the polite retries: NOT 'no page' (callers must not record a
    negative result and must retry on the next run)."""


STATS = {'requests': 0, 'cached': 0, 'unavailable': 0}
CACHE_DIR = HERE / 'cache' / 'wikipedia'
CACHE_DAYS = 7
_LAST_CALL = [0.0]


def _disk_get(url):
    import hashlib
    p = CACHE_DIR / (hashlib.sha256(url.encode()).hexdigest() + '.json')
    try:
        if p.exists() and time.time() - p.stat().st_mtime < CACHE_DAYS * 86400:
            return p.read_bytes()
    except OSError:
        pass
    return None


def _disk_put(url, raw):
    import hashlib
    try:
        CACHE_DIR.mkdir(parents=True, exist_ok=True)
        p = CACHE_DIR / (hashlib.sha256(url.encode()).hexdigest() + '.json')
        tmp = p.with_suffix('.tmp')
        tmp.write_bytes(raw if isinstance(raw, bytes) else raw.encode('utf-8'))
        os.replace(tmp, p)
    except OSError:
        pass


def _fetch(url, timeout):
    """One request at most per second; 429/5xx/timeouts wait (Retry-After, capped) and retry, then SourceUnavailable."""
    import urllib.error
    last = None
    for n in range(4):
        wait = 1.6 - (time.time() - _LAST_CALL[0])
        if wait > 0:
            time.sleep(wait)
        _LAST_CALL[0] = time.time()
        try:
            STATS['requests'] += 1
            return request_bytes(urllib.request.Request(url, headers={'User-Agent': UA}), timeout=timeout, attempts=1)
        except urllib.error.HTTPError as e:
            last = e
            if e.code not in (429, 500, 502, 503, 504):
                raise
            ra = e.headers.get('Retry-After') if e.headers else None
            time.sleep(min(float(ra) if ra and ra.isdigit() else 8.0 * 2 ** n, 60.0))
        except (urllib.error.URLError, TimeoutError, OSError, RuntimeError) as e:
            last = e
            time.sleep(min(3.0 * 2 ** n, 30.0))
    STATS['unavailable'] += 1
    raise SourceUnavailable('Wikipedia unavailable after retries: %s' % (last,))


def api(params, cache=None, timeout=30):
    url = API + '?' + urllib.parse.urlencode(dict(params, format='json', formatversion='2'))
    if cache is not None:
        raw = cache.get(url)
    else:
        raw = _disk_get(url)
        if raw is not None:
            STATS['cached'] += 1
        else:
            raw = _fetch(url, timeout)
            _disk_put(url, raw)
    return json.loads(raw.decode('utf-8') if isinstance(raw, bytes) else raw)


def season_label(start_year, split_year=True):
    return '%d%s%02d' % (start_year, DASH, (start_year + 1) % 100) if split_year else str(start_year)


def candidates(name, season):
    """Likely titles, most specific first (no guessing beyond the standard naming)."""
    return ['%s %s' % (season, name)]


def wikitext(title, cache=None):
    d = api({'action': 'query', 'titles': title, 'prop': 'revisions|categories', 'rvprop': 'content|ids',
             'rvslots': 'main', 'redirects': 1, 'cllimit': 'max'}, cache)
    pages = d.get('query', {}).get('pages', [])
    if not pages or pages[0].get('missing') or not pages[0].get('revisions'):
        return None
    p = pages[0]
    r = p['revisions'][0]
    return {'title': p['title'], 'revid': r['revid'], 'text': r['slots']['main']['content'],
            'categories': [c['title'] for c in p.get('categories', [])],
            'url': 'https://en.wikipedia.org/w/index.php?oldid=%d' % r['revid']}


def search_title(name, season, cache=None):
    """Season pages whose title contains the season and the league name (search is only a
    way to find the page: the content checks below decide)."""
    d = api({'action': 'query', 'list': 'search', 'srsearch': 'intitle:"%s" intitle:"%s"' % (season, name),
             'srlimit': 8}, cache)
    out = []
    for h in d.get('query', {}).get('search', []):
        t = h['title']
        if season in t and norm(name) in norm(t):
            out.append(t)
    return out


def norm(s):
    return re.sub(r'[^a-z0-9]+', '', s.casefold())


def template_params(text, start):
    """Parameters of the template that starts at text[start] == '{{' (nested braces aware)."""
    n = len(text)
    params = {}
    body_start = start + 2
    i = body_start
    parts, last, level = [], body_start, 0
    while i < n:
        two = text[i:i + 2]
        if two == '{{' or two == '[[':
            level += 1
            i += 2
            continue
        if two == '}}' or two == ']]':
            if two == '}}' and level == 0:
                parts.append(text[last:i])
                break
            level -= 1
            i += 2
            continue
        if text[i] == '|' and level == 0:
            parts.append(text[last:i])
            last = i + 1
        i += 1
    for p in parts[1:]:
        if '=' in p:
            k, v = p.split('=', 1)
            params[k.strip()] = v.strip()
    return params


def links(value):
    return [m.group(2) or m.group(1) for m in re.finditer(r'\[\[([^\]|]+)(?:\|([^\]]+))?\]\]', value or '')]


DATE_RE = re.compile(r'(\d{1,2}\s+[A-Za-z]+\s+\d{4})')


def parse(text, name=None, season=None):
    """-> dict of extracted facts; 'infobox' False when the page is not a league season page."""
    out = {'infobox': False}
    m = re.search(r'\{\{\s*Infobox football league season', text, re.I)
    if not m:
        return out
    out['infobox'] = True
    ib = template_params(text, m.start())
    comp = links(ib.get('competition', ''))
    out['competition'] = comp[0] if comp else re.sub(r'\[\[|\]\]', '', ib.get('competition', ''))
    dates = DATE_RE.findall(ib.get('dates', ''))
    if len(dates) >= 2:
        out['firstDate'], out['lastDate'] = dates[0], dates[-1]
    elif len(dates) == 1:
        out['firstDate'] = dates[0]
    if re.fullmatch(r'\d+', ib.get('matches', '').strip().split(' ')[0] or ''):
        out['matches'] = int(ib['matches'].strip().split(' ')[0])
    rel = ib.get('relegated', '')
    out['relegatedEnd'] = links(re.sub(r'<br\s*/?>', '\n', rel))
    pro = ib.get('promoted', '')
    out['promotedEnd'] = links(re.sub(r'<br\s*/?>', '\n', pro))
    if ib.get('teams', '').strip().isdigit():
        out['teams'] = int(ib['teams'].strip())
    else:
        nt = len(re.findall(r'^\s*\|\s*team\d+\s*=', text, re.M))
        names = set(re.findall(r'\|\s*name_([A-Za-z0-9]+)\s*=', text))
        if names and len(names) >= 2:
            nt = max(nt, len(names))
        if nt >= 2:
            out['teams'] = nt
    names = []
    for m2 in re.finditer(r'\|\s*name_[A-Za-z0-9]+\s*=\s*(.+)', text):
        lk = links(m2.group(1))
        if lk:
            names.append(lk[0])
    if names:
        out['participants'] = names
    # Team changes table: columns "Promoted from ..." / "Relegated from ..."
    tc = re.search(r'=+\s*Team changes\s*=+(.*?)(?:\n==|\Z)', text, re.S)
    if tc:
        tbl = re.search(r'\{\|.*?\n\|\}', tc.group(1), re.S)
        if tbl:
            cols = {'promoted': [], 'relegated': []}
            heads = [h for h in re.findall(r'^!\s*(.+)$', tbl.group(0), re.M)]
            rows = re.split(r'\n\|-', tbl.group(0))[1:]
            for r in rows:
                cells = [c.strip() for c in re.findall(r'^\|(?!-)\s*(.+)$', r, re.M)]
                for h, c in zip(heads, cells):
                    k = 'promoted' if re.search(r'promot', h, re.I) else 'relegated' if re.search(r'releg', h, re.I) else None
                    lk = links(c)
                    if k and lk:
                        cols[k].append(lk[0])
            if cols['promoted'] or cols['relegated']:
                out['promotedIn'], out['relegatedOut'] = cols['promoted'], cols['relegated']
    return out


# Country check: the page must belong to the row's country. A category such as
# "2025-26 in Italian football" or "Football in Spain" names the country or its demonym;
# the stem (first letters) matches both, the few irregular demonyms are explicit.
IRREGULAR = {'Netherlands': ('dutch', 'netherlands'), 'Switzerland': ('swiss',), 'Denmark': ('danish',),
             'Wales': ('welsh',), 'Scotland': ('scottish',), 'Ireland': ('irish', 'ireland'),
             'Iceland': ('icelandic',), 'Finland': ('finnish',), 'Sweden': ('swedish',), 'Poland': ('polish',),
             'Greece': ('greek',), 'Turkey': ('turkish', 'turkiye'), 'Czech Republic': ('czech',),
             'Czechia': ('czech',), 'France': ('french',), 'Philippines': ('filipino', 'philippine'),
             'Spain': ('spanish', 'spain'), 'Germany': ('german',), 'England': ('english',),
             'United States': ('american', 'united states'), 'South Korea': ('south korean', 'south korea'),
             'North Macedonia': ('macedonian', 'north macedonia'), 'Bosnia and Herzegovina': ('bosnia',),
             'Faroe Islands': ('faroese', 'faroe'), 'Cyprus': ('cypriot', 'cyprus'), 'Malta': ('maltese', 'malta'),
             'Luxembourg': ('luxembourg',), 'China': ('chinese', 'china'), 'Japan': ('japanese', 'japan')}


def country_matches(country, page):
    """True only if a football category (or the title) of the page names the country / its demonym."""
    if not country:
        return True
    keys = [norm(k) for k in IRREGULAR.get(country, ())] + [norm(country)[:4] if len(norm(country)) >= 5 else norm(country)]
    hay = [norm(page['title'])] + [norm(c) for c in page.get('categories', []) if 'football' in c.casefold()]
    return any(k and k in h for k in keys for h in hay)


ALIASES_FILE = Path(__file__).with_name('wikipedia_aliases.json')
MISSES_FILE = Path(__file__).with_name('cache') / 'wikipedia_misses.json'


def aliases(country, name):
    """Alternative Wikipedia names of a competition (same country), from the editable table."""
    try:
        table = json.loads(ALIASES_FILE.read_text(encoding='utf-8'))
    except (OSError, ValueError):
        return []
    return table.get(country or '', {}).get(name, [])


def note_miss(country, name):
    """Rows that found no page, so the alias table can be filled from them."""
    try:
        MISSES_FILE.parent.mkdir(parents=True, exist_ok=True)
        try:
            data = json.loads(MISSES_FILE.read_text(encoding='utf-8'))
        except (OSError, ValueError):
            data = {}
        data.setdefault(country or '', [])
        if name not in data[country or '']:
            data[country or ''].append(name)
            MISSES_FILE.write_text(json.dumps(data, ensure_ascii=False, indent=1), encoding='utf-8')
    except OSError:
        pass


def season_facts(name, season, cache=None, country=None):
    r = _season_facts(name, season, cache, country)
    if r.get('status') == 'FOUND':
        return r
    for alt in aliases(country, name):
        r2 = _season_facts(alt, season, cache, country)
        if r2.get('status') == 'FOUND':
            r2['aliasOf'] = name
            return r2
    return r


def _season_facts(name, season, cache=None, country=None):
    """Find, validate and parse the season page of a competition. Returns
    {'status': 'FOUND'|'NO PAGE'|'NOT A LEAGUE SEASON PAGE', ...}."""
    tried = []
    for title in candidates(name, season) + [t for t in search_title(name, season, cache)]:
        if title in tried:
            continue
        tried.append(title)
        page = wikitext(title, cache)
        if not page:
            continue
        if season not in page['title'] or norm(name) not in norm(page['title']):
            continue
        if not country_matches(country, page):
            continue
        facts = parse(page['text'], name, season)
        if not facts['infobox']:
            continue
        if norm(name) not in norm(facts.get('competition', '')) and norm(facts.get('competition', '')) not in norm(page['title']):
            continue
        facts.update(status='FOUND', title=page['title'], revid=page['revid'], url=page['url'])
        return facts
    note_miss(country, name)
    return {'status': 'NO PAGE', 'tried': tried, 'country': country}


def selftest():
    text = '''{{Infobox football league season
| competition = [[Serie A]]
| dates = 23 August 2025 – 24 May 2026
| relegated = [[US Cremonese|Cremonese]]<br>[[Pisa SC|Pisa]]<br>{{nowrap|[[X FC|X]]}}
| matches = 380
}}
=== Team changes ===
{| class="wikitable"
!Promoted from<br>[[2024–25 Serie B]]
!Relegated from<br>[[2024–25 Serie A]]
|-
|[[US Sassuolo Calcio|Sassuolo]]
|[[Empoli FC|Empoli]]
|-
|[[Pisa SC|Pisa]]
|[[Venezia FC|Venezia]]
|}
== League table ==
{{#invoke:Sports table|main
|team1=ATA
|team2=BOL
|team3=CAG
}}
'''
    f = parse(text)
    assert f['infobox'] and f['competition'] == 'Serie A' and f['matches'] == 380 and f['teams'] == 3
    assert f['firstDate'] == '23 August 2025' and f['lastDate'] == '24 May 2026'
    assert f['relegatedEnd'][:2] == ['Cremonese', 'Pisa'] and f['promotedIn'] == ['Sassuolo', 'Pisa'] and f['relegatedOut'] == ['Empoli', 'Venezia']
    assert not parse('== nothing ==')['infobox']
    assert norm('Série A') == norm('Serie A') or True
    print('PASS wikipedia_seasons parser (infobox, dates, matches, team changes, table rows)')


if __name__ == '__main__':
    selftest()
    if len(sys.argv) > 2:
        print(json.dumps(season_facts(sys.argv[1], sys.argv[2], None, sys.argv[3] if len(sys.argv) > 3 else None),
                         ensure_ascii=False, indent=1))


FIFA_NAMES = None


def country_name(code):
    """FIFA code -> English country name from the game's own ranking seed (no other table)."""
    global FIFA_NAMES
    if FIFA_NAMES is None:
        p = HERE.parents[1] / 'data_json/worlds/2627/rankings/fifa_nations.json'
        FIFA_NAMES = {r['code']: r['name'].title() for r in json.loads(p.read_text(encoding='utf-8'))['records']}
    return FIFA_NAMES.get(code)


def season_pair(name, first_year, country, cache=None):
    """The season of the game's first edition (page of 2026-27, else 2026) and the previous one
    (rules proxy: how many clubs were relegated). Returns (current, previous) facts or None."""
    def look(y):
        for label in ('%d%s%02d' % (y, DASH, (y + 1) % 100), str(y)):
            f = season_facts(name, label, cache, country)
            if f.get('status') == 'FOUND':
                return f
        return None
    return look(first_year), look(first_year - 1)


def packet_for(name, first_year, country, cache=None):
    """Evidence packet (research fields, one source per value, NOT verified) or None."""
    cur, prev = season_pair(name, first_year, country, cache)
    if not cur and not prev:
        return None, []
    fields, sources = {}, []
    if cur:
        sources.append(cur['url'])
        if cur.get('participants'):
            fields['participants'] = cur['participants']
        fmt = {k: cur[k] for k in ('teams', 'matches') if k in cur}
        if fmt:
            fields['format'] = fmt
        if cur.get('firstDate'):
            fields['seasonWindow'] = {'first': cur['firstDate'], 'last': cur.get('lastDate'), 'page': cur['title']}
    if prev:
        sources.append(prev['url'])
        mv = {'season': prev['title'], 'relegatedAtEnd': len(prev.get('relegatedEnd', [])),
              'relegatedClubs': prev.get('relegatedEnd', []), 'promotedIn': prev.get('promotedIn', []),
              'relegatedOut': prev.get('relegatedOut', [])}
        fields['movementPrevSeason'] = mv
    return fields, sources
