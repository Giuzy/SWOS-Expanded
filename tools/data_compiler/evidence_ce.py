"""Generic conversion: a reviewed LEAGUE identity (any country) -> a CE competition definition, or the exact list of
what is missing. No country, competition or name is special; nothing is invented; nothing is published here.

For a league that has no native OG league, the CE runs it as a competition of type 0: one TABLE phase, the first
edition's clubs listed (team-file number:ordinal+1), later editions = the same clubs by their final rank.

Requirements: participants, format, roundDates, competitionDays closed (V/NA) -- or P explicitly approved by the user
(approved=...), which is recorded in the definition's "source". Anything the definition cannot express (a second
stage, a split) is returned as missing, never dropped.
"""
from datetime import date
from normalize import match_limit_values, match_limit_invariants, REGULATION_METADATA

NEEDED = ('participants', 'format', 'roundDates', 'competitionDays')
DAYS = ('MON', 'TUE', 'WED', 'THU', 'FRI', 'SAT', 'SUN')


def _sections(entry, linked):
    """The competition's own audits first, then the linked dossier sections (later ones override)."""
    return list(entry.get('auditPayloads') or []) + list(linked or [])


def _pick(sections, paths):
    """The LAST value found at any of the key paths."""
    found = None
    for s in sections:
        for path in paths:
            v = s
            for k in path.split('.'):
                v = v.get(k) if isinstance(v, dict) else None
            if v is not None:
                found = v
    return found


def _iso(value):
    try:
        return date.fromisoformat(str(value)[:10])
    except ValueError:
        return None


def _weekdays(sections):
    dates = []
    for s in sections:
        for block in (s.get('competitionDays'), s):
            if not isinstance(block, dict):
                continue
            for rnd in block.get('rounds') or []:
                if isinstance(rnd, dict):
                    dates += [d[0] if isinstance(d, list) else d for d in rnd.get('dates') or []]
        rd = s.get('roundDates')                              # published round windows: [label, from, to]
        for win in (rd.get('sampleWindows') or []) if isinstance(rd, dict) else []:
            if isinstance(win, list) and len(win) >= 2:
                a, b = _iso(win[-2]), _iso(win[-1])
                if a and b and 0 <= (b - a).days <= 6:
                    dates += [str(date.fromordinal(a.toordinal() + i)) for i in range((b - a).days + 1)]
    seen = []
    for d in dates:
        day = _iso(d)
        if day and DAYS[day.weekday()] not in seen:
            seen.append(DAYS[day.weekday()])
    for s in sections:
        w = s.get('weekdays')
        if isinstance(w, dict):                               # counts per day: a day with 0 matches is not a match day
            w = [k for k, n in w.items() if n]
        if isinstance(w, list):
            seen += [x for x in w if x in DAYS and x not in seen]
    return [d for d in DAYS if d in seen]


def _split(sections, teams):
    """A second stage that cuts the table by rank into groups. The generic form is format.stage2.groups: a list of
    {clubs, meetings} (2..6 groups, any sizes); the older top/bottom pair is read as two groups. -> (split, missing)."""
    if not _pick(sections, ('format.stage2', 'format.splitStage')):
        return None, []
    groups = _pick(sections, ('format.stage2.groups',))
    if groups is None:
        top = _pick(sections, ('format.stage2.top',))
        bottom = _pick(sections, ('format.stage2.bottom',))
        if not isinstance(top, dict) or not isinstance(bottom, dict):
            return None, ['format: seconda fase presente ma senza i gironi']
        groups = [top, bottom]
    if not isinstance(groups, list) or not 2 <= len(groups) <= 6 or not all(isinstance(g, dict) for g in groups):
        return None, ['format: gironi della seconda fase mancanti o non validi']
    sizes = [g.get('clubs', g.get('teams')) for g in groups]
    meetings = [g.get('meetings') for g in groups]
    carry = _pick(sections, ('format.stage2.carryStage1Results',))
    missing = []
    if not all(isinstance(x, int) and x >= 2 for x in sizes) or (isinstance(teams, int) and all(
            isinstance(x, int) for x in sizes) and sum(sizes) != teams):
        missing.append('format: le squadre dei gironi della seconda fase non tornano')
    if len(set(meetings)) != 1 or not isinstance(meetings[0], int):
        missing.append('format: incontri della seconda fase assenti o diversi fra i gironi')
    if not isinstance(carry, bool):
        missing.append('format: non e indicato se i punti della prima fase si portano nella seconda')
    return (None, missing) if missing else ({'sizes': sizes, 'meetings': meetings[0], 'carry': carry}, [])


def _stage_end(sections):
    """Last published date of the first stage (dated rows of the regular stage), or None."""
    days = []
    for path in ('regularStage.dates', 'premierLeague.regularStage.dates'):
        rows = _pick(sections, (path,))
        days += [_iso(x.get('date')) for x in rows or [] if isinstance(x, dict)]
    days = [d for d in days if d]
    return max(days) if days else None


def convert(entry, entrants, comp_id, linked=(), approved=()):
    """-> (definition or None, [missing or unsupported, each one precise])."""
    missing = []
    if entry.get('category') != 'LEAGUE_DIVISION':
        return None, ['categoria %s: questa conversione copre i campionati' % entry.get('category')]
    for f in NEEDED:
        state = entry['fields'].get(f, '?')
        if state not in ('V', 'NA') and not (state == 'P' and f in approved):
            missing.append('%s=%s (serve V, oppure P approvato dall\'utente)' % (f, state))
    sections = _sections(entry, linked)
    teams = _pick(sections, ('format.stage1.teams', 'format.regularStage.teams', 'format.teams', 'format.clubs'))
    meetings = _pick(sections, ('format.stage1.meetings', 'format.regularStage.meetings', 'format.meetings'))
    rounds = _pick(sections, ('format.rounds', 'format.stage1.rounds'))
    if meetings is None and isinstance(teams, int) and isinstance(rounds, int) and teams > 1:
        per = teams if teams % 2 else teams - 1               # rounds of one full cycle
        if rounds % per == 0:
            meetings = rounds // per                          # arithmetic of the stated rounds, nothing assumed
    if not isinstance(teams, int) or not 2 <= teams <= 64:
        missing.append('format: numero di squadre non indicato')
    if not isinstance(meetings, int) or not 1 <= meetings <= 4:
        missing.append('format: numero di incontri fra le squadre non indicato')
    split, why = _split(sections, teams)
    missing += why
    if _pick(sections, ('format.stages', 'format.playoff')) and not _pick(sections, ('playoffAsCup',)):
        missing.append('format: fase ulteriore (playoff) presente, non ancora convertibile (nessuna fase viene tagliata)')
    # groups then a knockout between the best of each group (format.groups + format.knockout)
    groups = _pick(sections, ('format.groups',))
    knockout = _pick(sections, ('format.knockout',))
    if bool(groups) != bool(knockout) or (knockout and (groups != 2 or not isinstance(knockout, dict)
                                                        or not knockout.get('rounds'))):
        missing.append('format: gironi e fase finale non convertibili (servono due gironi e i turni della fase finale)')
    entrants = list(entrants)
    if isinstance(teams, int) and len(entrants) != teams:
        missing.append('participants: squadre collegate ai record del gioco %d su %d' % (len(entrants), teams))
    if len(set(entrants)) != len(entrants):
        missing.append('participants: squadre duplicate')
    first = _iso(_pick(sections, ('roundDates.firstMatch', 'firstDate', 'roundDates.firstDate', 'roundDates.start')))
    last = _iso(_pick(sections, ('roundDates.lastMatch', 'roundDates.lastDate', 'lastPublishedDate', 'roundDates.lastPublishedDate', 'roundDates.end')))
    if not first:
        missing.append('roundDates: data della prima partita assente')
    if not last or (first and last <= first):
        missing.append('roundDates: data dell\'ultima partita assente o non successiva alla prima')
    days = _weekdays(sections)
    if not days:
        missing.append('competitionDays: giorni di gara non ricavabili')
    end1 = _stage_end(sections) if split else None
    if split and not (end1 and first and last and first < end1 < last):
        missing.append('roundDates: manca l\'ultima data della prima fase (serve per far partire la seconda)')
    if missing:
        return None, missing
    country = int(entrants[0].split(':')[0])
    used = [f for f in NEEDED if entry['fields'].get(f) == 'P']
    definition = {
        'id': comp_id, 'packet_key': entry['key'], 'name': entry['name'].upper(), 'country': country, 'type': 0,
        'source': 'evidence_ce: %s %s%s' % (entry['key'], entry.get('season'),
                                            '; P approved by the user: ' + ', '.join(used) if used else ''),
        'phases': [{'kind': 'TABLE', 'meetings': meetings,
                    'window': {'first': first.strftime('%m-%d'), 'last': last.strftime('%m-%d'),
                               'weekdays': ','.join(days), 'rest': 3}}],
        'expiry': {'date': '%02d-%02d' % (first.month, max(1, first.day - 1)), 'year_offset': 1},
        'first_edition': {'year': first.year, 'entrants': [{'club': k, 'source': 'VERIFIED'} for k in entrants]},
        'next_entrants': [{'source': 'LEAGUE_RANK', 'competition': comp_id, 'from': 1, 'to': teams}],
    }
    if split:
        definition['phases'][0]['window']['last'] = end1.strftime('%m-%d')
        definition['phases'].append({'kind': 'TABLE', 'meetings': split['meetings'],
                                     'split': {'sizes': split['sizes'], 'carry': split['carry']},
                                     'window': {'first': date.fromordinal(end1.toordinal() + 1).strftime('%m-%d'),
                                                'last': last.strftime('%m-%d'), 'weekdays': ','.join(days), 'rest': 3}})
    if knockout:
        definition['type'] = 2
        definition['phases'] = [{'kind': 'TABLE', 'groups': groups, 'meetings': meetings, 'qualify': 2, 'pairing': 'POTS',
                                 'window': {'first': first.strftime('%m-%d'), 'last': knockout['groupsLast'],
                                            'weekdays': ','.join(days), 'rest': 3}}]
        for index, r in enumerate(knockout['rounds']):
            phase = {'kind': 'KNOCKOUT', 'pairing': 'BRACKET', 'higher_home': 1,
                     'match': {'legs': r['legs'], 'extra_time': 1, 'penalties': 1},
                     'window': {'first': r['first'], 'last': r['last'], 'weekdays': r['weekdays'], 'rest': 3}}
            if not index:           # A1 v B2 and B1 v A2, the group winner at home last
                phase.update(pairing='GROUP_TABLE', pairs=[[1, 1, 2, 2], [2, 1, 1, 2]])
            definition['phases'].append(phase)
    points = _pick(sections, ('format.points', 'table.points'))
    if isinstance(points, list) and len(points) == 3 and all(isinstance(x, int) for x in points):
        definition['table'] = {'points': points, 'provenance': 'VERIFIED' if entry['fields'].get('format') == 'V' else 'USER_APPROVED'}
    state = entry['fields'].get('regulation')
    if state == 'V' or 'regulation' in approved:
        match, gaps = {}, []
        # Linked sections and explicit approval overrides retain their existing
        # precedence. Invalid/conflicting aliases within a source never pass.
        for section in sections:
            regulation = section.get('regulation')
            for block in (section.get('match'), regulation.get('match') if isinstance(regulation, dict) else None):
                if block is None:
                    continue
                vals, issues = match_limit_values(block, combined=False)
                match.update(vals)
                gaps.extend(issues)
            if isinstance(regulation, dict):
                gaps.extend('unmapped regulation rule: ' + key for key in sorted(set(regulation) - REGULATION_METADATA))
        gaps.extend(match_limit_invariants(match))
        if state == 'V':
            gaps.extend('missing exact match limit: ' + key for key in ('bench', 'subs', 'windows') if key not in match)
        if gaps:
            return None, ['regulation: ' + reason for reason in dict.fromkeys(gaps)]
        if match:
            definition['match'] = dict(match, provenance='VERIFIED' if state == 'V' else 'USER_APPROVED')
    return definition, []


def selftest():
    fields = {k: 'V' for k in NEEDED}
    entry = {'category': 'LEAGUE_DIVISION', 'key': '2627:AAA:LEAGUE_DIVISION:x', 'name': 'X League', 'season': '2026/27',
             'fields': dict(fields, regulation='P'),
             'auditPayloads': [{'format': {'teams': 4, 'meetings': 2, 'points': [3, 1, 0]},
                                'regulation': {'match': {'benchMaximum': 9, 'ordinarySubs': 5}},
                                'roundDates': {'firstMatch': '2026-09-05', 'lastMatch': '2027-05-29'},
                                'competitionDays': {'rounds': [{'dates': [['2026-09-05', 1], ['2026-09-06', 1]]}]}}]}
    clubs = ['99:1', '99:2', '99:3', '99:4']
    d, missing = convert(entry, clubs, 777)
    assert not missing and d['type'] == 0 and d['country'] == 99 and d['phases'][0]['window']['weekdays'] == 'SAT,SUN'
    assert 'match' not in d and d['expiry']['date'] == '09-04' and len(d['first_edition']['entrants']) == 4
    assert convert(entry, clubs, 777, approved=('regulation',))[0]['match']['subs'] == 5
    assert convert(entry, clubs[:3], 777)[1] == ['participants: squadre collegate ai record del gioco 3 su 4']
    weak = dict(entry, fields=dict(entry['fields'], format='P'))
    assert convert(weak, clubs, 777)[0] is None and convert(weak, clubs, 777, approved=('format',))[0]['source'].endswith('format')
    split = dict(entry, auditPayloads=entry['auditPayloads'] + [{'format': {'stage2': {'top': 2}}}])
    assert 'gironi' in convert(split, clubs, 777)[1][0]
    two = {'format': {'teams': 4, 'stage2': {'carryStage1Results': True, 'top': {'clubs': 2, 'meetings': 2},
                                             'bottom': {'clubs': 2, 'meetings': 2}}}}
    split = dict(entry, auditPayloads=entry['auditPayloads'] + [two])
    assert 'prima fase' in convert(split, clubs, 777)[1][0]
    three = {'format': {'stage2': {'carryStage1Results': True,
                                   'groups': [{'clubs': 2, 'meetings': 2}] * 3}}}
    assert _split([three], 6)[0] == {'sizes': [2, 2, 2], 'meetings': 2, 'carry': True}
    assert _split([dict(three, format={'stage2': {'carryStage1Results': True, 'groups': [{'clubs': 3, 'meetings': 2},
                                                                                         {'clubs': 2, 'meetings': 1}]}})],
                  6)[1]
    split['auditPayloads'].append({'regularStage': {'dates': [{'date': '2027-03-01'}]}})
    d3 = convert(split, clubs, 777)[0]
    assert d3['phases'][1]['split'] == {'sizes': [2, 2], 'carry': True} and d3['phases'][0]['window']['last'] == '03-01'
    assert _weekdays([{'weekdays': {'SAT': 19, 'MON': 0, 'SUN': 21}}]) == ['SAT', 'SUN']
    assert d3['phases'][1]['window'] == {'first': '03-02', 'last': '05-29', 'weekdays': 'SAT,SUN', 'rest': 3}
    assert convert(dict(entry, category='NATIONAL_CUP'), clubs, 777)[0] is None
    other = dict(entry, auditPayloads=[{'format': {'teams': 4, 'rounds': 6},
                                        'roundDates': {'start': '2026-09-04', 'end': '2027-05-30',
                                                       'sampleWindows': [['1', '2026-09-04', '2026-09-06']]}}])
    d2 = convert(other, clubs, 778)[0]
    assert d2['phases'][0]['meetings'] == 2 and d2['phases'][0]['window']['weekdays'] == 'FRI,SAT,SUN'
    from copy import deepcopy
    exact = deepcopy(entry)
    exact['fields']['regulation'] = 'V'
    exact['auditPayloads'][0]['regulation']['match'].update(ordinaryWindows=3,
        extraTimeAdditionalSub=1, extraTimeAdditionalWindow=1, halfTimeFree=False)
    got, why = convert(exact, clubs, 777)
    assert not why and got['match'] == {'bench':9,'subs':5,'windows':3,'et_extra_subs':1,
        'et_extra_windows':1,'halftime_free':0,'provenance':'VERIFIED'}
    got, why = convert(exact, clubs, 777, linked=[{'match':{'bench':10,'halftime_free':1}}])
    assert not why and got['match']['bench']==10 and got['match']['halftime_free']==1
    for change in ({'topFourExtraSub':1}, {'foreignOnPitchMaximum':5},
                   {'extraTimeAdditionalSubs':2}, {'ordinaryWindows':True}, {'benchMaximum':5}):
        bad=deepcopy(exact);bad['auditPayloads'][0]['regulation']['match'].update(change)
        assert convert(bad, clubs, 777)[0] is None
        bad['fields']['regulation']='P'
        assert convert(bad, clubs, 777, approved=('regulation',))[0] is None
    missing_windows=deepcopy(exact)
    del missing_windows['auditPayloads'][0]['regulation']['match']['ordinaryWindows']
    assert convert(missing_windows, clubs, 777)[0] is None
    print('PASS evidence_ce: generic league conversion, P only when approved, precise missing list, nothing dropped')


if __name__ == '__main__':
    selftest()
