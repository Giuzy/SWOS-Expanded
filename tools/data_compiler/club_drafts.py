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


# The 11 native SWOS colours (index -> name): 0 grey, 1 white, 2 black, 3 orange, 4 red, 5 blue, 6 brown/maroon,
# 7 light blue, 8 green, 9 yellow, 10 purple. Reference RGB are the standard colours of those names; brown/maroon has
# two references (brown and bordeaux), both index 6.
NAMES = ('grey', 'white', 'black', 'orange', 'red', 'blue', 'brown/maroon', 'light blue', 'green', 'yellow', 'purple')
REFS = ((0, (128, 128, 128)), (1, (255, 255, 255)), (2, (0, 0, 0)), (3, (255, 128, 0)), (4, (220, 0, 0)),
        (5, (0, 0, 220)), (6, (128, 64, 0)), (6, (128, 0, 32)), (7, (110, 190, 255)), (8, (0, 160, 0)),
        (9, (255, 235, 0)), (10, (128, 0, 160)))
FAR = 3000   # squared RGB distance above which the colour is flagged as approximate
WORD = {'white': 1, 'black': 2, 'orange': 3, 'red': 4, 'blue': 5, 'brown': 6, 'maroon': 6, 'claret': 6, 'burgundy': 6,
        'green': 8, 'yellow': 9, 'gold': 9, 'purple': 10, 'violet': 10, 'grey': 0, 'gray': 0, 'sky': 7}


def hex_rgb(v):
    m = re.fullmatch(r'#?([0-9a-fA-F]{6})', (v or '').strip())
    if not m:
        return None
    h = m.group(1)
    return int(h[0:2], 16), int(h[2:4], 16), int(h[4:6], 16)


def nearest(rgb):
    best = min(REFS, key=lambda r: (sum((x - y) ** 2 for x, y in zip(rgb, r[1])), r[0]))
    return best[0], sum((x - y) ** 2 for x, y in zip(rgb, best[1]))


def word_color(pattern):
    for w, i in WORD.items():
        if w in (pattern or '').lower():
            return i
    return None


def kit(params, n):
    """home (n=1) or away (n=2) kit of an infobox -> ({shirt_type, stripes, basic, shorts, socks}, notes).
    Rules (user, 02/12): shorts and socks take the MAIN colour of the same shirt (not researched separately);
    shirt types: 0 plain, 1 coloured sleeves, 2 vertical stripes, 3 horizontal stripes; complex patterns are
    approximated to the nearest of these and the approximation is noted. Colours: the 11 native ones.
    Returns (None, why) only when the shirt colour itself is absent."""
    body = hex_rgb(params.get('body%d' % n))
    if not body:
        return None, 'kit %d: body colour not given as hex' % n
    notes = []
    basic, dist = nearest(body)
    if dist > FAR:
        notes.append('kit %d: shirt colour approximated to %s (distance %d)' % (n, NAMES[basic], dist))
    pb = (params.get('pattern_b%d' % n) or '').lower()
    la, ra = hex_rgb(params.get('leftarm%d' % n)), hex_rgb(params.get('rightarm%d' % n))
    sleeves = bool(la and ra and (nearest(la)[0] != basic or nearest(ra)[0] != basic))
    if 'hoop' in pb or 'band' in pb or 'horizontal' in pb:
        shirt = 3
    elif 'stripe' in pb:
        shirt = 2
    elif sleeves:
        shirt = 1
    else:
        shirt = 0
        if pb.strip('_ ') and not re.fullmatch(r'[0-9a-f]{6}', pb.strip('_ ')) and not re.search(r'collar|neck|trim|cuff|logo', pb):
            notes.append("kit %d: pattern '%s' approximated to plain" % (n, pb.strip('_ ')))
    second = word_color(pb)
    if second is None and sleeves:
        second = nearest(la)[0]
    return {'shirt_type': shirt, 'stripes': basic if second is None else second, 'basic': basic,
            'shorts': basic, 'socks': basic}, notes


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
    import native_clubs, wikipedia_seasons as _w
    out = {'name': p.get('clubname') or p.get('name') or '', 'coach': coach or None, 'notes': [], 'tactics': tac, 'tacticsBasis': basis,
           'squad': native_clubs.squad_players(text, _w)}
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


def draft_packet(world, country_code, club_name, facts, url, revid, coach_id=None):
    """One field per kind of data, each with its own state: a missing field never discards another."""
    src = [{'url': url, 'ref': 'wikipedia revision %s' % revid}]
    key = '%s:%s:CLUB:%s' % (world, country_code, re.sub(r'[^A-Z0-9]+', '_', swos_name(club_name)))
    facts = facts or {}
    fields = {'name': {'state': 'P', 'value': swos_name(club_name), 'sources': src},
              'identity': {'state': 'P', 'value': {'country': country_code, 'name': swos_name(club_name), 'displayName': club_name}, 'sources': src}}
    home, away = facts.get('home'), facts.get('away')
    if home or away:
        fields['kit'] = {'state': 'P', 'value': {'primary': home, 'secondary': away, 'notes': facts.get('notes') or []},
                         'sources': src}
        if not (home and away):
            fields['kit']['unmapped'] = ['only the %s kit is on the page' % ('home' if home else 'away')]
    else:
        fields['kit'] = {'state': '?', 'unmapped': facts.get('notes') or ['no infobox found']}
    if facts.get('squad'):
        fields['roster'] = {'state': 'P', 'value': {'players': facts['squad']}, 'sources': src}
        if len(facts['squad']) < 16:
            fields['roster']['unmapped'] = ['squad on the page has %d players, a native team needs 16' % len(facts['squad'])]
    else:
        fields['roster'] = {'state': '?', 'unmapped': ['no squad table on the page']}
    if facts.get('coach'):
        fields['coach'] = {'state': 'P', 'value': {'name': facts['coach'], 'coachId': coach_id}, 'sources': src}
    else:
        fields['coach'] = {'state': '?', 'unmapped': ['no manager in the infobox']}
    if facts:
        fields['tactics'] = {'state': 'P' if facts.get('tacticsBasis', '').startswith('infobox') else 'I',
                             'value': {'tactics': facts.get('tactics', 0), 'basis': facts.get('tacticsBasis')}, 'sources': src}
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


def research_coach(db, coach_name, club_ref, club_page, wps, cache=None):
    """The person of the club's manager: researched from his own page when found, otherwise a record from the
    club page alone (name + this club). Always a record, never a duplicate person. Returns the permanent id."""
    import coach_research
    page, info = coach_research.find_person(coach_name, None, wps, cache)
    if page and info:
        return coach_research.ingest(db, info, page, club_ref)['id']
    src = [{'url': club_page['url'], 'ref': 'wikipedia revision %s (club infobox)' % club_page['revid']}]
    import coaches
    rec, _ = coaches.ensure(db, coach_name, None, club_key=club_ref)
    coaches.set_current(rec, club_ref, None, src, 'EMPLOYED', 'P')
    return rec['id']


GENERIC = {'fc', 'club', 'sc', 'cf', 'afc', 'football'}


def name_tokens(n):
    s = unicodedata.normalize('NFKD', n or '').encode('ascii', 'ignore').decode().lower()
    return [t for t in re.findall(r'[a-z0-9]+', s) if t not in GENERIC]


def similar_names(a, b):
    """Two spellings that may be the same club: nearly the same text, or all words of one inside the other.
    Never decides: it only flags (a person confirms)."""
    import difflib
    ta, tb = name_tokens(a), name_tokens(b)
    if not ta or not tb:
        return False
    if difflib.SequenceMatcher(None, ' '.join(ta), ' '.join(tb)).ratio() >= 0.85:
        return True
    sa, sb = set(ta), set(tb)
    return sa < sb or sb < sa


def link_variants(out_dir):
    """Flag draft packets of the same country whose names may be the same club (written only when it changes)."""
    changed = 0
    for cdir in sorted(Path(out_dir).glob('*')):
        files = sorted(cdir.glob('*.json')) if cdir.is_dir() else []
        recs = []
        for f in files:
            p = json.loads(f.read_text(encoding='utf-8'))
            recs.append((f, p))
        for f, p in recs:
            mine = p['fields']['identity']['value'].get('displayName') or p['identity']['name']
            same = sorted(q['identity']['key'] for g, q in recs if g != f and
                          similar_names(mine, q['fields']['identity']['value'].get('displayName') or q['identity']['name']))
            cur = p['fields']['identity']['value'].get('possibleSameAs')
            if (same or None) != (cur or None):
                if same:
                    p['fields']['identity']['value']['possibleSameAs'] = same
                else:
                    p['fields']['identity']['value'].pop('possibleSameAs', None)
                tmp = f.with_suffix('.tmp')
                tmp.write_text(json.dumps(p, ensure_ascii=False, indent=1), encoding='utf-8')
                os.replace(tmp, f)
                changed += 1
    return changed


def run(world='2627', countries=None, limit=60, wps=None, out_dir=None, coach_db=None, cache=None, coach_path=None):
    """Draft packets for the candidate clubs that are not native and have no draft yet (never overwritten)."""
    if wps is None:
        import wikipedia_seasons as wps
    out_dir = Path(out_dir or OUT / world / 'clubs')
    native = native_names(world)
    made = skipped = 0
    pending = []

    def flush():
        """The coaches database FIRST (the ids the packets refer to), then the packets: a crash between the two can
        leave a person without a club, never a packet pointing to an id that does not exist."""
        if coach_db is not None and pending:
            import coaches
            coaches.validate(coach_db, world)
            coaches.save(coach_db, coach_path)
        for pth, pk in pending:
            pth.parent.mkdir(parents=True, exist_ok=True)
            tmp = pth.with_suffix('.tmp')
            tmp.write_text(json.dumps(pk, ensure_ascii=False, indent=1), encoding='utf-8')
            os.replace(tmp, pth)
        del pending[:]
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
                if is_native(name, native) or path.exists() or any(p0 == path for p0, _ in pending):
                    skipped += 1
                    continue
                if limit is not None and made >= limit:
                    flush()
                    return {'drafted': made, 'skipped': skipped, 'limit': True}
                try:
                    page = find_page(name, cname, wps) if cname else None
                    facts = club_facts(page['text']) if page else None
                    coach_id = None
                    if facts and facts.get('coach') and coach_db is not None:
                        coach_id = research_coach(coach_db, facts['coach'], '%s:%s:CLUB:%s' % (world, code, re.sub(r'[^A-Z0-9]+', '_', swos_name(name))),
                                                  page, wps, cache)
                except getattr(wps, 'SourceUnavailable', ()):
                    # the source is down or rate-limiting: NOT 'no page'. Nothing is recorded for this club (it is
                    # retried next run) and the drafts already written are kept.
                    flush()
                    return {'drafted': made, 'skipped': skipped, 'limit': False, 'stopped': 'SOURCE_UNAVAILABLE at ' + name}
                pk = draft_packet(world, code, name, facts,
                                  page['url'] if page else 'https://en.wikipedia.org/wiki/Special:Search?search=' + name.replace(' ', '+'),
                                  page['revid'] if page else 0, coach_id)
                pending.append((path, pk))
                made += 1
                if len(pending) >= 10:
                    flush()
    flush()
    return {'drafted': made, 'skipped': skipped, 'limit': False, 'flaggedVariants': link_variants(out_dir)}


def main(argv):
    selftest()
    if '--run' in argv:
        limit = int(argv[argv.index('--limit') + 1]) if '--limit' in argv else 60
        import coaches
        db = coaches.load('2627')
        r = run(limit=limit, coach_db=db)
        coaches.validate(db, '2627')
        print('BOZZE CLUB (divise, allenatore, tattica; stato P, da confermare in Rivedi bozze): %s | allenatori totale=%d' % (r, len(db['coaches'])), flush=True)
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
    assert f['home']['shorts'] == 1 and f['home']['socks'] == 1          # shorts and socks = the shirt's main colour
    assert f['away']['basic'] == 4 and f['away']['shirt_type'] == 1 and f['away']['shorts'] == 4   # white sleeves on a red shirt
    assert nearest((128, 128, 128)) == (0, 0) and nearest((250, 250, 250))[0] == 1
    assert nearest((120, 0, 150))[0] == 10 and nearest((110, 10, 40))[0] == 6 and nearest((120, 60, 10))[0] == 6   # purple, maroon, brown
    for pat, want in (('_hoops', 3), ('_stripes', 2), ('_thinstripes', 2), ('_diagonal', 0), ('', 0)):
        kk, nn = kit({'body1': 'FF0000', 'pattern_b1': pat}, 1)
        assert kk['shirt_type'] == want, (pat, kk)
    assert 'approximated to plain' in ' '.join(kit({'body1': 'FF0000', 'pattern_b1': '_diagonal'}, 1)[1])
    p = draft_packet('2627', 'CAM', 'Test Rieng FC', f, 'https://en.wikipedia.org/w/index.php?oldid=1', 1)
    packets.validate(p)
    assert p['fields']['kit']['state'] == 'P' and p['fields']['tactics']['value']['tactics'] == 0 and p['fields']['coach']['value']['name'] == 'Jane Coach'
    only_coach = draft_packet('2627', 'CAM', 'Kitless FC', {'coach': 'Only Coach', 'home': None, 'away': None, 'notes': ['kit 1: x'], 'tactics': 0, 'tacticsBasis': 'native convention (no formation stated)'}, 'https://x', 1)
    assert only_coach['fields']['kit']['state'] == '?' and only_coach['fields']['coach']['state'] == 'P'   # the coach is kept without a kit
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
        import coaches
        cdb = coaches.empty('2627')
        r1 = run('2627', None, 10, FakeWps, Path(td) / 'out', cdb, None, Path(td) / 'coaches.json')
        snap = coaches.encode(cdb)
        r2 = run('2627', None, 10, FakeWps, Path(td) / 'out', cdb, None, Path(td) / 'coaches.json')   # second run: nothing new, nothing overwritten
        assert len(cdb['coaches']) == 1 and coaches.encode(cdb) == snap
        pk = json.loads(next((Path(td) / 'out').rglob('*.json')).read_text(encoding='utf-8'))
        assert pk['fields']['coach']['value']['coachId'] == cdb['coaches'][0]['id']   # the club refers to the person by id
        CANDIDATES = old
        assert r1['drafted'] == 1 and r2['drafted'] == 0 and r2['skipped'] == 1
        assert similar_names('MOI - Kompong Dewa FC', 'MOI Kampong Dewa') and similar_names('Life', 'Life Sihanoukville FC')
        assert not similar_names('Phnom Penh Crown', 'Visakha FC')
    print('PASS club_drafts: kit/coach/tactics drafts (P), nearest SWOS colour with distance, missing data stays empty')


if __name__ == '__main__':
    raise SystemExit(main(sys.argv[1:]))
