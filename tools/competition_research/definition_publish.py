#!/usr/bin/env python3
"""Compile reviewed field packets to the existing CE league calendar, atomically.

No result, team, sporting movement, matrix or CAR writer. Unsupported fields
stay pending. This module is used by the universal insertion menu, not by the
research collector. Only typed, reviewed calendarCompilerInput packets publish.
"""
import copy
import json
import os
import tempfile
from collections import Counter
from datetime import date
from pathlib import Path

DAYS = ('MON', 'TUE', 'WED', 'THU', 'FRI', 'SAT', 'SUN')
REVIEW = ('identity', 'nativeMembership', 'window', 'roundTemplate',
          'sampleCounts', 'internationalBreaks')


def need(ok, msg):
    if not ok:
        raise ValueError(msg)


def one(items, pred, name):
    found = [x for x in items if pred(x)]
    need(len(found) == 1, 'Missing/ambiguous ' + name)
    return found[0]


def read(path):
    return json.loads(path.read_bytes())


def selector(x):
    return x['team_number'], x['comp_id'], x.get('division')


def compile_row(root, row, leagues, calendar, windows):
    """Return a new calendar row; never mutate source dictionaries."""
    p = row['calendarCompilerInput']
    need(p['schema'] == 1 and p['world'] == row['world'] == '2627', 'Unsupported packet/world')
    need(p['scope'] == 'VERIFIED_CALENDAR_FIELDS_ONLY_NOT_FULL_SPORTING_CLOSURE', 'Unreviewed packet scope')
    need(p['identity'] == row['technicalIdentity'] and p['identity']['category'] == 'LEAGUE_DIVISION', 'Packet identity mismatch')
    need(all(p['verification'].get(k) == 'V' for k in REVIEW), 'Unverified calendar fields')
    k = p['selector']; c, comp, d = k['country'], k['compId'], k['division']
    need(all(type(v) is int and v >= 0 for v in (c, comp, d)) and c <= 255 and comp <= 255 and d < 16, 'Invalid native selector')
    need(p['identity']['detail'] == 'div' + str(d+1), 'Division mismatch')
    native = one(leagues['leagues'], lambda x: x['id'] == p['identity']['id'] and x['comp']['team_number'] == c and x['comp']['comp_id'] == comp and x['comp']['type'] == 0, 'native league')
    fmt = p['format']; n, legs, nr = fmt['teams'], fmt['meetings'], fmt['rounds']
    need(type(n) is int and 2 <= n <= 128 and type(legs) is int and 1 <= legs <= 4 and type(nr) is int and nr == (n if n % 2 else n-1)*legs and nr <= 128, 'Unsupported round format')
    need(native['rounds'] == legs and native['divisions'][d]['teams'] == n, 'Native format mismatch')
    team_root = (root / 'data_json/worlds/2627/teams').resolve()
    db_path = (root / p['nativeDbPath']).resolve()
    need(db_path.parent == team_root and db_path.suffix == '.json', 'Invalid team DB path')
    db = read(db_path)
    need(db['country'] == c, 'Team DB country mismatch')
    actual = [x['uuid'] for x in db['teams'] if x['team']['league'] == d and x['team']['country_number'] == c]
    need(len(actual) == n and len(set(actual)) == n and sorted(actual) == sorted(p['participantUuids']), 'Current native participant identities differ')
    first, last = date.fromisoformat(p['firstMatch']), date.fromisoformat(p['lastMatch'])
    need(date(2026, 7, 1) <= first <= last <= date(2027, 6, 30), 'Invalid GAME_TEMPLATE_2026 window')
    old = one(calendar['leagues'], lambda x: selector(x) == (c, comp, d), 'calendar division')
    need(old['id'] == native['id'] and not any(selector(x) == (c, comp, None) for x in calendar['leagues']), 'Calendar selector overlaps')
    rest = max(1, old['min_rest_days'])
    rounds = p['rounds']; anchors = [date.fromisoformat(x['date']) for x in rounds]
    need(len(anchors) == nr and all(type(x['midweek']) is bool for x in rounds) and all(first <= x <= last for x in anchors) and all((b-a).days >= rest for a,b in zip(anchors, anchors[1:])), 'Invalid round template or rest')
    profiles = {}
    for key in ('ordinary', 'midweek'):
        prof = p['weekdayWeights'][key]; counts = prof['weights']; total = prof['sampleMatches']
        need(type(total) is int and total > 0 and bool(counts) and set(counts) <= set(DAYS) and all(type(v) is int and 1 <= v <= 65535 for v in counts.values()) and sum(counts.values()) == total, 'Invalid weekday sample')
        need(total % (n//2) == 0 and total // (n//2) <= sum(x['midweek'] == (key == 'midweek') for x in rounds), 'Incomplete or excessive sample')
        profiles[key] = [{'day': day, 'weight': counts[day]} for day in DAYS if day in counts]
    breaks = p['localBreaks']; need(isinstance(breaks, list) and len(breaks) <= 8, 'Invalid breaks')
    blocked = []
    for b in breaks:
        need(set(b) <= {'from', 'to', 'season'} and ('season' not in b or b['season'] == first.year), 'Invalid local break scope')
        def md_on_or_after(s, start):
            v = date.fromisoformat(f'{start.year}-{s}')
            return v if v >= start else date.fromisoformat(f'{start.year+1}-{s}')
        a = md_on_or_after(b['from'], first); z = md_on_or_after(b['to'], a)
        need(first <= a <= z <= last, 'Local break outside season window')
        blocked.append((a,z))
    intl = p['internationalBreaks']; types = intl.split(',') if intl else []
    need(len(types) == len(set(types)) and set(types) <= {'FIFA','UEFA','AFC','CAF','CONCACAF','CONMEBOL','OFC'}, 'Invalid international break policy')
    blocked.extend((date.fromisoformat(x['from']),date.fromisoformat(x['to'])) for x in windows['windows'] if x['type'] in types)
    need(not any(a <= day <= b for a,b in blocked for day in anchors), 'Round intersects a declared break')
    # Round anchors come from representative dates, not the most frequent
    # individual-match weekday. The distributions below are separate.
    anchor = {k: Counter(DAYS[day.weekday()] for day, rnd in zip(anchors, rounds) if rnd['midweek'] == (k == 'midweek')).most_common(1)[0][0] for k in ('ordinary','midweek')}
    new = copy.deepcopy(old)
    new.update(first_match=first.strftime('%m-%d'), last_match=last.strftime('%m-%d'), last_match_year_offset=last.year-first.year,
               match_weekdays=anchor['ordinary'], extra_weekdays=anchor['midweek'],
               breaks=copy.deepcopy(breaks), international_breaks=intl)
    rules = new.setdefault('calendar_rules', {})
    rules.pop('day_profile', None)  # replaced by independently reviewed weighted observations
    rules.update(weekday_weights=profiles, round_template={'year':first.year,'rounds':copy.deepcopy(rounds)})
    rules['research_calendar_source'] = p['source']
    new['template_scope'] = 'GAME_TEMPLATE_2026; verified calendar fields only; sporting rules unchanged'
    # Check all non-calendar sporting fields were preserved, including extra rounds.
    edited = {'first_match','last_match','last_match_year_offset','match_weekdays','extra_weekdays','breaks','international_breaks','calendar_rules','template_scope'}
    need(all(new[k] == v for k,v in old.items() if k not in edited), 'Non-calendar field changed')
    return new


def publish(root, rows, apply=False):
    """Stage every compatible row; commit the single JSON file once, or no-op.

    Return per-row status. A blocked row cannot prevent other verified fields
    from being imported. A batch identity/IO error aborts the whole write.
    """
    base = root / 'data_json/worlds/2627/competitions'
    path = base / 'league_calendar.json'
    original = path.read_bytes(); calendar = json.loads(original)
    leagues, windows = read(base/'leagues.json'), read(base/'international_windows.json')
    out, seen, staged = [], set(), {}
    for row in rows:
        rid = row['row']
        try:
            new = compile_row(root,row,leagues,calendar,windows)
            sel = selector(new)
            need(sel not in seen,'Duplicate batch selector')
            seen.add(sel)
            old = one(calendar['leagues'],lambda x:selector(x)==sel,'calendar division')
            changed = old != new
            if changed:
                staged[sel] = new
            out.append({'row':rid,'selector':list(sel),'status':'READY' if changed else 'ALREADY_CURRENT','published':False,'limits':row['calendarCompilerInput']['limits']})
        except (ValueError, KeyError, TypeError, IndexError, AttributeError, OSError) as exc:
            out.append({'row':rid,'status':'BLOCKED','published':False,'reason':str(exc)})
    if not apply or not staged:
        return out
    # Replace only the objects in the leagues array, preserving unrelated bytes.
    # JSONDecoder supplies object boundaries, not a regex on nested structures.
    text = original.decode('utf-8'); decoder = json.JSONDecoder()
    # Root JSON shape is checked: one unique top-level leagues array.
    pos = 0
    def ws(i):
        while i < len(text) and text[i].isspace(): i += 1
        return i
    pos=ws(pos); need(text[pos]=='{','Invalid root object'); pos=ws(pos+1); start=None
    while text[pos]!='}':
        key,end=decoder.raw_decode(text,pos); pos=ws(end); need(text[pos]==':','Invalid root field'); pos=ws(pos+1)
        if key=='leagues':
            need(start is None and text[pos]=='[','Duplicate/invalid leagues array'); start=pos
        _,end=decoder.raw_decode(text,pos); pos=ws(end)
        if text[pos]=='}': break
        need(text[pos]==',','Invalid root separator'); pos=ws(pos+1)
    need(start is not None,'Missing leagues array')
    edits=[]; pos=ws(start+1)
    while text[pos]!=']':
        obj,end=decoder.raw_decode(text,pos); sel=selector(obj)
        if sel in staged:
            indent=' '*(pos-(text.rfind('\n',0,pos)+1))
            replacement=json.dumps(staged[sel],ensure_ascii=False,indent=2).replace('\n','\n'+indent)
            edits.append((pos,end,replacement))
        pos=ws(end)
        if text[pos]==']': break
        need(text[pos]==',','Invalid league separator'); pos=ws(pos+1)
    need(len(edits)==len(staged),'Staged selector missing or duplicated')
    for a,b,s in reversed(edits): text=text[:a]+s+text[b:]
    data=text.encode('utf-8'); result=json.loads(data)
    expected=copy.deepcopy(calendar); expected['leagues']=[staged.get(selector(x),x) for x in calendar['leagues']]
    need(result==expected,'JSON publication differs from staged changes')
    fd,tmp=tempfile.mkstemp(prefix='.league_calendar.',suffix='.tmp',dir=path.parent)
    try:
        with os.fdopen(fd,'wb') as fp:
            fp.write(data); fp.flush(); os.fsync(fp.fileno())
        need(path.read_bytes()==original,'Calendar changed concurrently; no publication')
        os.chmod(tmp,path.stat().st_mode)
        os.replace(tmp,path)
        need(path.read_bytes()==data,'Calendar readback mismatch')
    finally:
        if os.path.exists(tmp): os.unlink(tmp)
    for item in out:
        if item['status']=='READY': item.update(status='PUBLISHED_CALENDAR_FIELDS',published=True)
    return out


def selftest():
    from tempfile import TemporaryDirectory
    with TemporaryDirectory() as td:
        root=Path(td); base=root/'data_json/worlds/2627/competitions';base.mkdir(parents=True)
        db=base.parent/'teams/TEST.json';db.parent.mkdir()
        def dump(p,x): p.write_text(json.dumps(x,indent=2)+'\n',encoding='utf-8')
        teams=[{'uuid':str(i),'team':{'country_number':20,'league':1}} for i in range(4)]
        dump(db,{'country':20,'teams':teams})
        dump(base/'leagues.json',{'leagues':[{'id':'L','comp':{'team_number':20,'comp_id':61,'type':0},'rounds':2,'divisions':[{}, {'teams':4}]}]})
        dump(base/'international_windows.json',{'windows':[]})
        cal={'schema':1,'leagues':[{'id':'L','team_number':20,'comp_id':61,'division':1,'min_rest_days':3,'match_override':{'bench':12},'parallel_level':{'extra_promoted':1},'calendar_rules':{'min_return_gap':2,'day_profile':[{'day':'SAT','matches':2}]}},{'id':'X','team_number':21,'comp_id':62,'division':0}]}
        pth=base/'league_calendar.json';dump(pth,cal);before=pth.read_bytes()
        ident={'category':'LEAGUE_DIVISION','id':'L','detail':'div2','country':'TST','world':'2627'}
        row={'row':1,'world':'2627','technicalIdentity':ident,'calendarCompilerInput':{'schema':1,'scope':'VERIFIED_CALENDAR_FIELDS_ONLY_NOT_FULL_SPORTING_CLOSURE','world':'2627','identity':ident,'selector':{'country':20,'compId':61,'division':1},'nativeDbPath':str(db.relative_to(root)),'participantUuids':[str(i) for i in range(4)],'format':{'teams':4,'meetings':2,'rounds':6},'firstMatch':'2026-08-21','lastMatch':'2026-09-20','rounds':[{'date':s,'midweek':i==2} for i,s in enumerate(['2026-08-22','2026-08-29','2026-09-01','2026-09-05','2026-09-12','2026-09-19'])],'weekdayWeights':{'ordinary':{'sampleMatches':4,'weights':{'SAT':3,'SUN':1}},'midweek':{'sampleMatches':2,'weights':{'TUE':2}}},'localBreaks':[],'internationalBreaks':'','source':'test','verification':dict.fromkeys(REVIEW,'V'),'limits':['calendar only']}}
        bad=copy.deepcopy(row);bad['row']=2;bad['calendarCompilerInput']['participantUuids'][0]='wrong'
        assert publish(root,[row,bad],False)[0]['status']=='READY' and pth.read_bytes()==before
        res=publish(root,[bad,row],True);assert res[0]['status']=='BLOCKED' and res[1]['published']
        got=read(pth);assert got['leagues'][1]==cal['leagues'][1] and got['leagues'][0]['parallel_level']==cal['leagues'][0]['parallel_level']
        assert got['leagues'][0]['calendar_rules']['min_return_gap']==2 and 'day_profile' not in got['leagues'][0]['calendar_rules']
        current=pth.read_bytes();assert publish(root,[row],True)[0]['status']=='ALREADY_CURRENT' and pth.read_bytes()==current
        assert not list(base.glob('*.tmp'))
    print('PASS definition_publish staged atomic write / no-op / identity mismatch')


if __name__ == '__main__':
    selftest()
