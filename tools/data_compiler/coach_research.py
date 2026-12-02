#!/usr/bin/env python3
"""Coach research from the English Wikipedia (person page) into the independent coaches database.

Reads, from the infobox football biography and the "Manager" honours section of the person's page:
  birth date, birth place, nationality (from the category "<Demonym> football managers", mapped to FIFA codes by the
  same country matcher the season reader uses), the managerial career (`manager_years N` / `manager_clubs N`),
  and the trophies WON as manager (winners only: everything after "runner-up" is ignored).
Everything is state P with the page revision as the source; the person is created/matched by coaches.ensure
(name + birth date; a homonym without a birth date is never merged). Preferred tactics are not on those pages: left empty.
A field that is not on the page stays empty (state ?): nothing is invented, and a missing field never discards another.
"""
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / 'tools/competition_research'))
sys.path.insert(0, str(HERE))
import coaches  # noqa: E402

CAT_MANAGERS = r"(?:Category:)?(?!Expatriate)[A-Z][A-Za-z' .-]+ football managers"
DASH = '[–—-]'
SEASON = re.compile(r'(\d{4}(?:%s\d{2,4})?)' % DASH)


def strip_links(v):
    v = re.sub(r'<ref[^>]*?/>|<ref.*?</ref>', '', v or '', flags=re.S)
    v = re.sub(r'\{\{[^{}]*\}\}', '', v)
    v = re.sub(r"\[\[(?:[^\]|]*\|)?([^\]]+)\]\]", r'\1', v)
    return re.sub(r"'''?|<[^>]+>", '', v).strip()


def birth_date(value):
    m = re.search(r'\{\{\s*(?:birth date(?: and age)?|bda|dob)\s*\|\s*(?:mf=\w+\|\s*)?(\d{4})\s*\|\s*(\d{1,2})\s*\|\s*(\d{1,2})', value or '', re.I)
    return '%04d-%02d-%02d' % tuple(int(x) for x in m.groups()) if m else None


def career(p):
    out, n = [], 1
    while ('manager_clubs%d' % n) in p:
        club = strip_links(p['manager_clubs%d' % n])
        yrs = re.findall(r'\d{4}', p.get('manager_years%d' % n, ''))
        present = bool(re.search(r'present|current', p.get('manager_years%d' % n, ''), re.I))
        if club:
            out.append({'club': club, 'clubKey': None, 'from': yrs[0] if yrs else None,
                        'to': None if present or not yrs else yrs[-1], 'role': 'head coach'})
        n += 1
    return out


def manager_honours(text):
    """[(club, competition, season)] won as manager, from the '===Manager===' block of the honours section."""
    m = re.search(r'(?m)^(={3,4})\s*Manager\s*\1\s*$', text)
    if not m:
        return []
    block = text[m.end():]
    nxt = re.search(r'(?m)^={2,4}[^=\n]+={2,4}\s*$', block)
    block = block[:nxt.start()] if nxt else block
    out, club = [], None
    for line in block.splitlines():
        line = line.strip()
        mc = re.fullmatch(r"'''([^']+)'''(?:<ref.*)?", re.sub(r'<ref.*?</ref>|<ref[^>]*/>', '', line))
        if mc:
            club = strip_links(mc.group(1))
            continue
        if line.startswith('*') and club and ':' in line:
            body = re.sub(r'<ref.*?</ref>|<ref[^>]*/>', '', line.lstrip('* '), flags=re.S)
            comp, rest = body.split(':', 1)
            comp = strip_links(comp)
            if re.search(r'runner-up', comp, re.I):
                continue
            won = re.split(r'runner[- ]?up', rest, flags=re.I)[0]
            for s in SEASON.findall(strip_links(won)):
                out.append((club, comp, s))
    return out


def parse_person(page, wps):
    """-> dict (name, birth, place, nationality[], career[], honours[]) or None when it is not a footballer/manager page."""
    text = page['text']
    m = re.search(r'\{\{\s*Infobox football biography', text, re.I)
    if not m:
        return None
    p = wps.template_params(text, m.start())
    name = strip_links(p.get('fullname') or p.get('name') or page['title'])
    # only "<Demonym> football managers": never "Expatriate football managers in X" (that names the country worked in)
    cats = [c for c in page.get('categories', []) if re.fullmatch(CAT_MANAGERS, c)]
    nat = []
    if cats:
        wps.country_name('ITA')          # loads the code -> name table of the game's ranking seed
        fake = {'title': '', 'categories': cats}
        nat = [code for code, nm in wps.FIFA_NAMES.items() if wps.country_matches(nm, fake)]
        nat = nat if len(nat) == 1 else []     # an ambiguous demonym is not a nationality
    return {'name': name, 'page': page['title'], 'birth': birth_date(p.get('birth_date')),
            'place': strip_links(p.get('birth_place')) or None, 'nationality': nat, 'career': career(p),
            'honours': manager_honours(text), 'isManager': bool(cats) or bool(career(p))}


def find_person(name, club_name, wps, cache=None):
    d = wps.api({'action': 'query', 'list': 'search', 'srsearch': '"%s" football manager' % name, 'srlimit': 5}, cache)
    for h in d.get('query', {}).get('search', []):
        if wps.norm(h['title'])[:8] != wps.norm(name)[:8] and wps.norm(name)[:8] not in wps.norm(h['title']):
            continue
        page = wps.wikitext(h['title'], cache)
        if not page:
            continue
        info = parse_person(page, wps)
        if info and info['isManager']:
            return page, info
    return None, None


def ingest(db, info, page, club_key, club_name=None, since=None):
    """Write what the page says into the person's record. Returns the record. Idempotent."""
    src = [{'url': page['url'], 'ref': 'wikipedia revision %s' % page['revid']}]
    rec, _ = coaches.ensure(db, info['name'], info['birth'], club_key=club_key)
    if info['birth'] and rec['birth'].get('date') in (None, info['birth']) and not rec['birth']['sources']:
        rec['birth'].update(date=info['birth'], state='P', sources=src)
        rec['identity']['key'] = coaches.identity_key(rec)
        rec['identity']['status'] = 'CERTAIN' if rec['identity']['status'] == 'UNVERIFIED' else rec['identity']['status']
    if info['place'] and not rec['birth'].get('place'):
        rec['birth']['place'] = info['place']
        rec['birth']['sources'] = rec['birth']['sources'] or src
    if info['nationality'] and not rec['nationality']['value']:
        rec['nationality'] = {'value': info['nationality'], 'state': 'P', 'sources': src}
    known = {(coaches.norm(c['club'] or ''), c['from']) for c in rec['career'] if c.get('club')}
    for c in info['career']:
        if (coaches.norm(c['club']), c['from']) not in known:
            rec['career'].append(dict(c, sources=src))
    for club, comp, season in info['honours']:
        coaches.add_honour(rec, club, comp, season, src)
    if club_key:
        coaches.set_current(rec, club_key, since, src, 'EMPLOYED', 'P')
    return rec


def selftest():
    import wikipedia_seasons as wps
    text = """{{Infobox football biography
| name = Antonio Conte
| birth_date = {{birth date and age|1969|7|31|df=y}}<ref>x</ref>
| birth_place = [[Lecce]], Italy
| manager_years1 = 2006 | manager_clubs1 = [[SS Arezzo|Arezzo]]
| manager_years2 = 2011–2014 | manager_clubs2 = [[Juventus F.C.|Juventus]]
| manager_years3 = 2024–present | manager_clubs3 = [[SSC Napoli|Napoli]]
}}
==Honours==
===Player===
'''Juventus'''
* Serie A: 1994–95
===Manager===
'''Juventus'''<ref name="UEFA"/>
* Serie A: [[2011–12 Serie A|2011–12]], [[2012–13 Serie A|2012–13]]
* Supercoppa Italiana: [[2012 Supercoppa Italiana|2012]]
'''Chelsea'''
* [[FA Cup]]: [[2017–18 FA Cup|2017–18]];<ref>x</ref> runner-up: [[2016–17 FA Cup|2016–17]]
* UEFA Europa League runner-up: [[2019–20 UEFA Europa League|2019–20]]
===Individual===
* Not a manager honour: 2013
"""
    page = {'title': 'Antonio Conte', 'text': text, 'revid': 9, 'url': 'https://en.wikipedia.org/w/index.php?oldid=9',
            'categories': ['Category:1969 births', 'Category:Italian football managers']}
    info = parse_person(page, wps)
    assert info['birth'] == '1969-07-31' and info['place'] == 'Lecce, Italy' and info['nationality'] == ['ITA']
    assert [c['club'] for c in info['career']] == ['Arezzo', 'Juventus', 'Napoli'] and info['career'][2]['to'] is None
    assert info['honours'] == [('Juventus', 'Serie A', '2011–12'), ('Juventus', 'Serie A', '2012–13'),
                               ('Juventus', 'Supercoppa Italiana', '2012'), ('Chelsea', 'FA Cup', '2017–18')]
    db = coaches.empty('2627')
    r1 = ingest(db, info, page, '20:9', since='2024-06')
    snap = coaches.encode(db)
    r2 = ingest(db, info, page, '20:9', since='2024-06')          # second run: nothing changes
    assert r1 is r2 and coaches.encode(db) == snap and len(db['coaches']) == 1
    assert len(r1['honours']) == 4 and r1['current']['club'] == '20:9' and r1['birth']['state'] == 'P'
    coaches.validate(db, '2627')
    assert parse_person({'title': 'X', 'text': 'no infobox', 'categories': []}, wps) is None
    print('PASS coach_research: birth, nationality, career, winners-only manager honours; second ingest changes nothing')


if __name__ == '__main__':
    selftest()
