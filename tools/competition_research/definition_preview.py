#!/usr/bin/env python3
"""Universal CE selection, read-only audit and reviewed calendar publication."""
import argparse
import copy
import json
import re
from collections import Counter
from datetime import date
from pathlib import Path

DAYS = ('MON', 'TUE', 'WED', 'THU', 'FRI', 'SAT', 'SUN')
REQUIRED = ('identity', 'participants', 'format', 'roundDates', 'competitionDays')


def require(ok, message):
    if not ok:
        raise ValueError(message)


def unique(items, predicate, label):
    matches = [x for x in items if predicate(x)]
    require(len(matches) == 1, 'missing or ambiguous ' + label)
    return matches[0]


def weights(counts):
    require(set(counts) <= set(DAYS) and all(type(n) is int and n >= 0 for n in counts.values()), 'invalid weekday counts')
    total = sum(counts.values())
    require(total > 0, 'no weekday observations')
    return {'sampleMatches': total, 'weights': {d: counts[d] for d in DAYS if counts.get(d, 0) > 0}}


def profiles(evidence, midweek, games_per_round):
    """Use explicit turn classifications; no inference from individual weekday alone."""
    audit = evidence.get('roundProfileAudit')
    if audit:
        regular, extra, seen = Counter(), Counter(), set()
        for rnd in audit['rounds']:
            r = rnd['round']
            require(type(r) is int and r > 0 and r not in seen, 'invalid/duplicate sample round')
            seen.add(r)
            counts = Counter()
            for day in rnd['days']:
                d = date.fromisoformat(day['date'])
                k, n = day['weekday'], day['count']
                require(k == DAYS[d.weekday()] and type(n) is int and n > 0, 'invalid sample day')
                counts[k] += n
            require(sum(counts.values()) == games_per_round, 'incomplete sample round')
            (extra if r in midweek else regular).update(counts)
        require(len(seen) == audit['publishedRounds'] and sum(regular.values()) + sum(extra.values()) == audit['publishedMatches'], 'sample totals mismatch')
        require(regular + extra == Counter(audit['publishedWeekdays']), 'weekday aggregate mismatch')
        basis = 'published round profile, not a normative rule'
    else:
        # Explicit reconciled split in a verified evidence sheet, not generic guessed labels.
        splits = [v for v in evidence.values() if isinstance(v, dict) and 'weekendOnlyCounts' in v and 'midweekR9' in v and 'correctedCounts' in v]
        require(len(splits) == 1, 'separate weekday evidence unavailable')
        split, order = splits[0], evidence['order']
        require(len(order) == 7 and set(order) == set(DAYS), 'invalid weekday order')
        require(all(len(split[k]) == 7 for k in ('weekendOnlyCounts', 'midweekR9', 'correctedCounts')), 'invalid split size')
        regular = Counter(dict(zip(order, split['weekendOnlyCounts'])))
        extra = Counter(dict(zip(order, split['midweekR9'])))
        require(all(regular[d] + extra[d] == n for d, n in zip(order, split['correctedCounts'])) and sum(regular.values()) + sum(extra.values()) == evidence['first12ScheduledMatches'], 'split totals mismatch')
        require(sum(regular.values()) % games_per_round == 0 and sum(extra.values()) % games_per_round == 0, 'incomplete split')
        basis = 'reconciled published sample, not a normative rule'
    return {'basis': basis, 'ordinary': weights(regular), 'midweek': weights(extra), 'all': weights(regular + extra)}


def preview(row, evidence, leagues, calendar):
    require(row.get('world') == '2627', 'unsupported world')
    require(row.get('operationalStatus') == 'COMPLETA_VERIFICATA', 'unverified operational row')
    key = row['technicalIdentity']
    require(key['category'] == 'LEAGUE_DIVISION' and key['world'] == row['world'], 'unsupported identity')
    require(all(row.get('operationalFields', {}).get(k) == 'V' for k in REQUIRED), 'unverified input field')
    require((evidence.get('row'), evidence.get('world'), evidence.get('id'), evidence.get('detail'), evidence.get('country')) ==
            (row['row'], row['world'], key['id'], key['detail'], key['country']), 'evidence identity mismatch')
    audit = evidence['roundTemplateAudit']
    require(all(audit['fields'].get(k) == 'V' for k in REQUIRED), 'unverified evidence')
    ident, fmt, roster = audit['identity'], audit['format'], audit['participants']
    d = ident['slotOrdinal'] - 1
    require(type(d) is int and 0 <= d < 16 and key['detail'] == 'div' + str(d + 1), 'division mismatch')
    require(ident.get('divisionZeroBased', d) == d and ident.get('nativeLeague', ident.get('id')) == key['id'] and ident.get('type', 0) == 0, 'native identity mismatch')
    comp = ident.get('compId', ident.get('competitionId'))
    league = unique(leagues['leagues'], lambda x: x['id'] == key['id'] and x['comp']['comp_id'] == comp, 'native league')
    country = league['comp']['team_number']
    require(ident['country'] in (country, key['country']) and league['comp']['type'] == 0 and d < len(league['divisions']), 'native division mismatch')
    n = fmt['teams']
    require(type(n) is int and n >= 2 and n % 2 == 0 and fmt.get('meetings', fmt.get('cycles')) == league['rounds'] == 2, 'unsupported format')
    require(league['divisions'][d]['teams'] == roster['count'] == n, 'participant count mismatch')
    if 'entries' in roster:
        require(roster['verifiedNative'] == n, 'unverified participants')
        entries, idkey = roster['entries'], 'ceClubKey'
    else:
        require(roster['verifiedAgainstCurrentDb'] is True, 'unverified participants')
        entries, idkey = [dict(zip(roster['columns'], x)) for x in roster['mapping']], 'stableClub'
    require(len(entries) == n and all(len({x[k] for x in entries}) == n and all(x[k] for x in entries) for k in ('uuid', idkey)), 'participant identity mismatch')
    rounds, games = 2 * (n - 1), n * (n - 1)
    require(fmt.get('regularRounds', fmt.get('rounds')) == fmt['gamesPerClub'] == rounds and fmt.get('regularGames', fmt.get('matches')) == games, 'round/game count mismatch')
    dates, days = audit['roundDates'], audit['competitionDays']
    if 'regularTemplate' in dates:
        nominal = [date.fromisoformat(x) for x in dates['regularTemplate']]
        first = date.fromisoformat(dates['openDay'])
        last = date.fromisoformat(dates['lastRoundOfficialWindow'][-1])
    else:
        require([x[0] for x in dates['dates']] == list(range(1, rounds + 1)), 'round index mismatch')
        nominal = [date.fromisoformat(x[1]) for x in dates['dates']]
        first = date.fromisoformat('2026-' + audit['seasonChange']['firstMatch'])
        last = nominal[-1]
    require(len(nominal) == rounds and nominal == sorted(set(nominal)), 'round date count/order')
    require(date(2026, 7, 1) <= first <= nominal[0] <= nominal[-1] <= last <= date(2027, 6, 30), 'edition window mismatch')
    require(audit['july1'].get('status', audit['july1'].get('applicability')) == 'NA' and row['operationalFields']['july1'] == 'NA', 'started edition unsupported')
    mid = dates.get('midweekRounds', days.get('midweekRounds'))
    require(isinstance(mid, list) and len(set(mid)) == len(mid) and all(type(x) is int and 1 <= x <= rounds for x in mid), 'invalid midweek rounds')
    probability = profiles(days, set(mid), n // 2)
    old = unique(calendar['leagues'], lambda x: x['team_number'] == country and x['comp_id'] == comp and x.get('division') == d, 'explicit calendar division')
    require(not any(x['team_number'] == country and x['comp_id'] == comp and 'division' not in x for x in calendar['leagues']), 'overlapping family selector')
    candidate = copy.deepcopy(old)
    candidate.update(first_match=first.strftime('%m-%d'), last_match=last.strftime('%m-%d'), last_match_year_offset=last.year-first.year)
    for key, profile in (('match_weekdays', 'ordinary'), ('extra_weekdays', 'midweek')):
        w = probability[profile]['weights']
        candidate[key] = max(w, key=w.get)
    # Keep source pauses separate until reconciled with the global FIFA table.
    pauses = []
    for a, b in dates.get('pauses', []):
        a, b = date.fromisoformat(a), date.fromisoformat(b)
        require(first <= a <= b <= last and not any(a <= day <= b for day in nominal), 'pause conflicts with nominal round')
        pauses.append({'from': a.isoformat(), 'to': b.isoformat()})
    for day in days.get('officialTemplate', {}).get('breakDates', []):
        require(date.fromisoformat(day) not in nominal, 'pause conflicts with nominal round')
        pauses.append({'from': day, 'to': day})
    changes = {k: {'before': old.get(k), 'candidate': v} for k, v in candidate.items() if old.get(k) != v}
    return {'row': row['row'], 'world': row['world'], 'selector': [country, comp, d],
            'status': 'CANDIDATE_NOT_RUNTIME_VALIDATED', 'template': 'GAME_TEMPLATE_2026',
            'source': row['inventoryPath'], 'roundCount': rounds, 'regularGames': games,
            'ordinaryRounds': rounds-len(mid), 'midweekRounds': len(mid), 'weekdayProbabilities': probability,
            'sourcePauses': pauses, 'changes': changes, 'candidateCalendarRow': candidate,
            'blockers': ['Read-only legacy preview; no reviewed typed calendarCompilerInput publication packet.',
                         'Pause reconciliation, sporting rules, qualifications, current DB identities, collision handling and CAR compatibility require CE validation.'], 'published': False}


def selftest():
    assert weights({'SAT': 5, 'SUN': 4, 'MON': 1, 'THU': 0}) == {'sampleMatches': 10, 'weights': {'MON': 1, 'SAT': 5, 'SUN': 4}}
    assert weights({'MON': 1, 'SAT': 99})['weights']['MON'] == 1
    for bad in ({}, {'MON': 0}, {'MON': -1}, {'SAT': True}, {'BAD': 2}):
        try: weights(bad)
        except ValueError: pass
        else: raise AssertionError('accepted invalid counts')
    data = {'roundProfileAudit': {'publishedRounds': 2, 'publishedMatches': 4, 'publishedWeekdays': {'SAT': 1, 'SUN': 1, 'TUE': 2}, 'rounds': [
        {'round': 1, 'days': [{'date': '2026-08-22', 'weekday': 'SAT', 'count': 1}, {'date': '2026-08-23', 'weekday': 'SUN', 'count': 1}]},
        {'round': 2, 'days': [{'date': '2026-08-25', 'weekday': 'TUE', 'count': 2}]}]}}
    p = profiles(data, {2}, 2)
    assert p['ordinary']['weights'] == {'SAT': 1, 'SUN': 1} and p['midweek']['weights'] == {'TUE': 2}
    assert p['all']['sampleMatches'] == 4
    data['roundProfileAudit']['rounds'][1]['round'] = 1
    try: profiles(data, {2}, 2)
    except ValueError: pass
    else: raise AssertionError('accepted duplicate round')
    split = {'order': list(DAYS), 'first12ScheduledMatches': 4, 'correction': {'weekendOnlyCounts': [0,0,0,0,0,1,1], 'midweekR9': [0,1,1,0,0,0,0], 'correctedCounts': [0,1,1,0,0,1,1]}}
    assert profiles(split, {2}, 2)['midweek']['weights'] == {'TUE': 1, 'WED': 1}
    print('PASS definition_preview weights and classified samples')


def numeric_preview():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('rows', type=int, nargs='*')
    p.add_argument('--self-test', action='store_true')
    args = p.parse_args()
    if args.self_test:
        selftest()
        return 0
    from matrix_storage import raw, read_row
    root = Path(__file__).resolve().parents[2]
    docs = root / 'docs/competition_research'
    manifest = docs / 'closure/AUTOMATIC_INSERTION.json'
    data = root / 'data_json/worlds/2627/competitions'
    leagues, calendar = raw(data / 'leagues.json'), raw(data / 'league_calendar.json')
    output = []
    require(bool(args.rows), 'Select explicit row IDs or use the general menu')
    for rid in dict.fromkeys(args.rows):
        try:
            row = read_row(manifest, rid)
            path = (docs / row['inventoryPath']).resolve()
            require(path.is_relative_to(docs.resolve()) and path.suffix == '.json', 'invalid inventory path')
            evidence = unique(raw(path), lambda x: x.get('row') == rid, 'source row')
            output.append(preview(row, evidence, leagues, calendar))
        except (ValueError, KeyError, TypeError, IndexError, OSError, AttributeError) as exc:
            output.append({'row': rid, 'status': 'BLOCKED', 'reason': str(exc), 'published': False})
    print(json.dumps(output, ensure_ascii=False, indent=2))
    return int(any(x['status'] == 'BLOCKED' for x in output))


ROOT = Path(__file__).resolve().parents[2]
DOCS = ROOT / 'docs/competition_research'
MATRIX = DOCS / 'closure/AUTOMATIC_INSERTION.json'
CANDIDATES = ROOT / 'SWOS_Roster_Research/results_2627/competition_candidates'
FIELDS = ('name', 'identity', 'participants', 'format', 'regulation', 'movement',
          'qualification', 'july1', 'roundDates', 'competitionDays', 'evolution', 'seasonChange')


def field_report(fields):
    statuses = {k: fields.get(k, '?') for k in FIELDS}
    require(all(v in ('V', 'P', 'I', 'NA', '?') for v in statuses.values()), 'Invalid field status')
    gaps = {k: v for k, v in statuses.items() if v not in ('V', 'NA')}
    return {'fieldStatuses': statuses,
            'fieldCounts': {v: sum(x == v for x in statuses.values()) for v in ('V', 'P', 'I', 'NA', '?')},
            'missingFields': gaps,
            'operationalMissingFields': {k: v for k, v in gaps.items() if k != 'evolution'}}


def missing(fields):
    return field_report(fields)['missingFields']


def row_target(row):
    key = row['technicalIdentity']
    return dict(kind='row', row=row['row'], world=row['world'], country=key['country'],
                id=key['id'], detail=key['detail'], category=key.get('category'), label=row['name'] or '[' + key.get('category','SPEC') + ': ' + key['id'] + ']')


def candidate_target(obs):
    return dict(kind='candidate', country=obs['country'], source=obs['source'],
                sourceId=obs['sourceId'], season=obs['season'], category=obs['kind'], label=obs['name'])


def reviewed_candidate_target(entry):
    return dict(kind='reviewed-candidate', key=entry['key'], world='2627',
                country=entry['country'], season='2026/27', category=entry['category'],
                label=entry['name'], sourceAliases=entry.get('sourceAliases', []),
                sources=entry.get('sources', []), fields=entry['fields'])


def identity(target):
    keys = {'row': ('row', 'world', 'country', 'id', 'detail'),
            'candidate': ('country', 'source', 'sourceId', 'season', 'category'),
            'reviewed-candidate': ('key', 'world', 'country', 'season', 'category'),
            'ce-only': ('researchKey', 'world', 'country')}
    return (target['kind'], *(target[k] for k in keys[target['kind']]))


def distinct(targets):
    out = {}
    for t in targets:
        out.setdefault(identity(t), t)
    return list(out.values())


def choose(text, count):
    if text.strip().lower() == 'all':
        return list(range(count))
    numbers = list(dict.fromkeys(int(x.strip()) - 1 for x in text.split(',')))
    if not numbers or any(n < 0 or n >= count for n in numbers):
        raise ValueError('Selezione fuori intervallo')
    return numbers


def observations(country):
    from matrix_storage import raw
    if not isinstance(country, str) or not re.fullmatch('[A-Z]{3}', country):
        raise ValueError('Invalid candidate country')
    path = CANDIDATES / (country + '.json')
    if not path.is_file():
        return []
    data = raw(path)
    if data['country'] != country:
        raise ValueError('Candidate country mismatch')
    # Research dossiers need not contain the optional nominal-source list.
    # Their reviewed evidence is consumed separately by country_targets.
    rows = data.get('observations', [])
    require(isinstance(rows, list) and all(isinstance(x, dict) for x in rows),
            'Invalid candidate observations: ' + country)
    return [x for x in rows if x.get('country') == country and
            not x.get('reviewedIdentityKey') and
            all(x.get(k) for k in ('source', 'sourceId', 'season', 'kind', 'name'))]


def nominal_match(target, participants):
    # Audit the existing read-only projection; never allocate native IDs from it.
    if target['source'] != 'Transfermarkt' or target['season'] != '2026/27':
        return None
    country, source = target['country'], target['sourceId']
    if not re.fullmatch('[A-Z]{3}', country) or not re.fullmatch('[A-Za-z0-9]+', source):
        return None
    path = ROOT / 'sorgenti/include/expanded_nominal_world_2627.h'
    data = path.read_text(encoding='utf-8')
    if not re.search(r'/\* ' + country + r': source shard [0-9a-f]{40}, ' + re.escape(source) + r'\. \*/', data):
        return None
    block = re.search(r'static const ExpNominalClub expNominal_' + country + r'\[\]=\{(.*?)\n\};', data, re.S)
    if not block:
        return None
    ids = re.findall(r'^\s*\{"([^"\n]+)",', block[1], re.M)
    incoming = [p.get('sourceId') for p in participants]
    if not incoming or not all(incoming) or len(set(incoming)) != len(incoming) or len(set(ids)) != len(ids):
        return None
    return {'matchedNominalClubIds': sorted(set(ids) & set(incoming)),
            'nominalClubCount': len(ids), 'participantCount': len(incoming),
            'unmatchedParticipantIds': sorted(set(incoming) - set(ids)),
            'nativeRegistrationVerified': False}


def run_target(target, manifest, projected_row=None):
    from matrix_storage import raw, read_row
    out = {'target': target, 'status': 'BLOCKED', 'published': False}
    if target['kind'] == 'row':
        row = projected_row if projected_row is not None else read_row(MATRIX, target['row'])
        require(identity(row_target(row)) == identity(target), 'Matrix row identity changed')
        fields = row.get('operationalFields', row.get('fields', {}))
        out.update(field_report(fields))
        if 'calendarImportCandidate' in row:
            out['savedCalendarCandidate'] = row['calendarImportCandidate']
        if 'pilotResearchAudit' in row:
            out['researchAudit'] = row['pilotResearchAudit']
            import normalize
            out['normalization'] = normalize.derive(row)
        if 'calendarCompilerInput' in row:
            out['status'] = 'CALENDAR_PACKET_REVIEWED'
            out['scope'] = row['calendarCompilerInput']['scope']
            return out
        if row.get('legacyOperationalBlocker'):
            out['reason']=row['legacyOperationalBlocker']
            return out
        if row.get('candidateRegistration'):
            from candidate_registration import summarize_fields
            summary = summarize_fields(fields)
            import normalize
            audit_payloads = row.get('pilotResearchAudits')
            if not audit_payloads:
                from candidate_registration import reviewed
                registration = row['candidateRegistration']
                country = row['technicalIdentity']['country']
                entry = unique(reviewed(ROOT, lambda **k: k.get('country') == country and
                                        k.get('key') == registration.get('key'), country=country),
                               lambda x: x['key'] == registration.get('key'), 'registered reviewed audit')
                audit_payloads = entry.get('auditPayloads', [])
            normalized = normalize.derive({'pilotResearchAudits': audit_payloads,
                                           'operationalFields': fields})
            out.update(evidenceState=summary['state'], evidenceStatus=summary['label'],
                       operationalStatus=summary['operationalStatus'], normalization=normalized,
                       ceReadiness='NON REGISTRATA: normalizzazione parziale; binding partecipanti e gate CE richiesti',
                       sourceAliases=row['candidateRegistration'].get('sourceAliases', []),
                       sources=row['candidateRegistration'].get('sources', []),
                       reason='CE NON PRONTA: identità/slot nativi, binding partecipanti e gate CE richiesti')
            return out
        if row.get('operationalStatus') != 'COMPLETA_VERIFICATA':
            out['reason'] = 'Operational evidence not verified'
            return out
        if target['world'] != '2627':
            out['reason'] = 'Historical importer not implemented'
            return out
        path = (DOCS / row['inventoryPath']).resolve()
        require(path.is_relative_to(DOCS.resolve()) and path.suffix == '.json', 'Invalid inventory path')
        evidence = unique(raw(path), lambda x: x.get('row') == target['row'], 'source row')
        base = ROOT / 'data_json/worlds/2627/competitions'
        out['preview'] = preview(row, evidence, raw(base / 'leagues.json'), raw(base / 'league_calendar.json'))
        out['status'] = out['preview']['status']
        return out
    if target['kind'] == 'reviewed-candidate':
        from candidate_registration import reviewed, summarize_fields
        entries = reviewed(ROOT, lambda **k: k.get('country') == target['country'] and
                           k.get('key') == target['key'], country=target['country'])
        entry = unique(entries, lambda x: x['key'] == target['key'], 'reviewed research identity')
        require(identity(reviewed_candidate_target(entry)) == identity(target),
                'Reviewed research identity changed')
        summary = summarize_fields(entry['fields'])
        import normalize
        normalized = normalize.derive({'pilotResearchAudits': entry.get('auditPayloads', []),
                                       'operationalFields': entry['fields']})
        out.update(field_report(entry['fields']), normalization=normalized,
                   evidenceState=summary['state'], evidenceStatus=summary['label'],
                   operationalStatus=summary['operationalStatus'],
                   ceReadiness='NON REGISTRATA: normalizzazione parziale; binding partecipanti e gate CE richiesti',
                   reason='CE NON PRONTA: identità/slot nativi, binding partecipanti e gate CE richiesti',
                   sourceAliases=entry.get('sourceAliases', []), sources=entry.get('sources', []))
        return out
    if target['kind'] == 'ce-only':
        item = unique(manifest['ceOnlyEntries'], lambda x: (x['researchKey'], x['world'], x.get('country')) ==
                      (target['researchKey'], target['world'], target['country']), 'CE-only identity')
        out.update(field_report(item.get('operationalFields', {})), reason='CE-only compiler not implemented')
        return out
    require(target['kind'] == 'candidate', 'Invalid target kind')
    matches = [x for x in observations(target['country']) if identity(candidate_target(x)) == identity(target)]
    require(matches, 'Candidate identity not found')
    # Same-source conflicting packets are not merged or promoted automatically.
    facts = {(json.dumps(x.get('fields', {}), sort_keys=True), json.dumps(x.get('participants', []), sort_keys=True)) for x in matches}
    require(len(facts) == 1, 'Conflicting candidate packets')
    obs = matches[0]
    out.update(field_report(obs.get('fields', {})),
               reason='New competition registration/compiler not implemented; candidate evidence is not certified',
               nominalIdentityAudit=nominal_match(target, obs.get('participants', [])))
    return out


def country_targets(country, manifest):
    from matrix_storage import read_index, read_country
    rows = [row_target(x) for x in read_index(MATRIX, country)] if country in manifest['rowShards'] else []
    rows += [dict(kind='ce-only', researchKey=x['researchKey'], world=x['world'], country=x.get('country'), label=x['name'])
             for x in manifest.get('ceOnlyEntries', []) if x.get('country') == country or
             (not x.get('country') and country == 'GLOBAL_' + x['world'])]
    if re.fullmatch('[A-Z]{3}', country):
        from candidate_registration import reviewed
        registered = ({(r.get('candidateRegistration') or {}).get('key')
                       for r in read_country(MATRIX, country)} if country in manifest['rowShards'] else set())
        entries = reviewed(ROOT, lambda **k: k.get('country') == country, country=country)
        rows += [reviewed_candidate_target(e) for e in entries if e['key'] not in registered]
        rows += [candidate_target(x) for x in observations(country)]
    return distinct(rows)


def prompt(message):
    print(message, flush=True)
    return input().strip()


def catalogue_countries(manifest):
    ce_countries = {x.get('country') or 'GLOBAL_' + x['world']
                    for x in manifest.get('ceOnlyEntries', [])}
    return sorted(set(manifest['rowShards']) |
                  {p.stem for p in CANDIDATES.glob('*.json') if re.fullmatch('[A-Z]{3}', p.stem)} |
                  ce_countries)


def verified_targets(manifest, country=None):
    from matrix_storage import read_country
    codes = [c for c in manifest['rowShards'] if country is None or c==country]
    rows = [row_target(x) for c in codes
            for x in read_country(MATRIX, c)
            if x.get('operationalStatus') == 'COMPLETA_VERIFICATA' or 'calendarCompilerInput' in x or x.get('candidateRegistration')]
    rows += [dict(kind='ce-only', researchKey=x['researchKey'], world=x['world'],
                  country=x.get('country'), label=x['name'])
             for x in manifest.get('ceOnlyEntries', [])
             if x.get('operationalStatus') == 'COMPLETA_VERIFICATA' and (country is None or (x.get('country') or 'GLOBAL_'+x['world'])==country)]
    return distinct(rows)


def menu(manifest, with_mode=False):
    mode = prompt('1 - Importa tutti i dati verificati compatibili\n2 - Scegli paese/competizioni (inserimento)\n3 - Verifica intero catalogo e lacune (sola lettura)\n0 - Esci')
    def finish(targets):
        return (targets, mode in ('1','2')) if with_mode else targets
    if mode == '0':
        return finish([])
    if mode == '1':
        return finish(verified_targets(manifest))
    countries = catalogue_countries(manifest)
    if mode == '3':
        return finish(distinct(t for country in countries for t in country_targets(country, manifest)))
    if mode != '2':
        raise ValueError('Scelta non valida')
    print('Paesi: ' + ', '.join(countries))
    country = prompt('Codice paese (oppure GLOBAL_2627 / GLOBAL_9697):').upper()
    if country not in countries:
        raise ValueError('Paese non presente')
    targets = country_targets(country, manifest)
    for i, t in enumerate(targets, 1):
        print(f'{i} - {t["label"]} | {t.get("world", t.get("season"))} | {t.get("row", t.get("sourceId", t.get("researchKey")))} | {t["kind"]}')
    return finish([targets[i] for i in choose(prompt('Numeri separati da virgola, oppure all:'), len(targets))])


def selection_selftest():
    assert choose('2,1,2', 3) == [1, 0]
    assert choose('all', 3) == [0, 1, 2]
    for value in ('0', '4', 'x', ''):
        try: choose(value, 3)
        except ValueError: pass
        else: raise AssertionError('Invalid selection accepted')
    a = dict(kind='row', row=1, world='2627', country='ITA', id='L', detail='div1', label='A')
    assert distinct([a, dict(a, label='alias'), dict(a, row=2)]) == [a, dict(a, row=2)]
    reviewed_entry = {'key':'2627:CAM:LEAGUE_DIVISION:cambodian premier league',
                      'country':'CAM','category':'LEAGUE_DIVISION','name':'Cambodian Premier League',
                      'fields':{'name':'V','identity':'V','participants':'P','format':'P','regulation':'P',
                                'movement':'P','qualification':'P','july1':'NA','roundDates':'P',
                                'competitionDays':'P','evolution':'P','seasonChange':'P'},
                      'sourceAliases':[{'source':'Transfermarkt','sourceId':'KHM1','name':'C. Premier League',
                                        'kind':'LEAGUE_DIVISION','reviewedIdentityScope':'EDITION',
                                        'season':'2026/27','observationIndexes':[0]}],
                      'sources':['https://example.org/audit']}
    rt = reviewed_candidate_target(reviewed_entry)
    assert identity(rt) == identity(dict(rt, label='alternate display label'))
    assert identity(rt) != identity(candidate_target({'country':'CAM','source':'Transfermarkt',
                                                       'sourceId':'KHM1','season':'2026/27',
                                                       'kind':'LEAGUE_DIVISION','name':'C. Premier League'}))
    assert missing({'name': 'V', 'july1': 'NA', 'format': 'P'})['format'] == 'P'
    assert 'july1' not in missing({'july1': 'NA'})
    report = field_report({'evolution': 'P', 'july1': 'NA'})
    assert len(report['fieldStatuses']) == 12 and sum(report['fieldCounts'].values()) == 12
    assert report['missingFields']['evolution'] == 'P' and 'evolution' not in report['operationalMissingFields']
    from tempfile import TemporaryDirectory
    from unittest.mock import patch
    with TemporaryDirectory() as td, patch(__name__ + '.CANDIDATES', Path(td)):
        (Path(td) / 'CAM.json').touch()
        manifest = {'rowShards': {'ITA': 'x', 'ENG': 'y'}, 'ceOnlyEntries': [
            {'world': '9697', 'country': None, 'researchKey': 'g', 'name': 'Global',
             'operationalStatus': 'COMPLETA_VERIFICATA'}]}
        assert catalogue_countries(manifest) == ['CAM', 'ENG', 'GLOBAL_9697', 'ITA']
        from matrix_storage import encode
        raw_observations = {'country':'CAM','observations':[
            {'country':'CAM','source':'TM','sourceId':'KHM1','season':'2026/27','kind':'LEAGUE_DIVISION',
             'name':'C. Premier League','reviewedIdentityKey':reviewed_entry['key'],
             'reviewedIdentityScope':'EDITION'},
            {'country':'CAM','source':'Other','sourceId':'Unreviewed','season':'2026/27',
             'kind':'LEAGUE_DIVISION','name':'Other League'}]}
        (Path(td) / 'CAM.json').write_bytes(encode(raw_observations))
        assert [x['sourceId'] for x in observations('CAM')] == ['Unreviewed']
        # A reviewed research dossier need not contain nominal observations.
        dossier = {'schema':'COMPETITION_RESEARCH_CANDIDATE','country':'PAR','world':'2627',
                   'approvedThreePools20261209':{'state':'P'}}
        p = Path(td) / 'PAR.json'
        p.write_bytes(encode(dossier))
        before = p.read_bytes()
        assert observations('PAR') == [] and p.read_bytes() == before
        with patch('candidate_registration.reviewed', return_value=[]):
            assert country_targets('PAR', {'rowShards':{},'ceOnlyEntries':[]}) == []
        for bad in (None, {}, 'invalid', [1]):
            p.write_bytes(encode(dict(dossier, observations=bad)))
            try: observations('PAR')
            except ValueError: pass
            else: raise AssertionError('Malformed nominal observations accepted')
        p.write_bytes(encode(dict(dossier, country='ECU')))
        try: observations('PAR')
        except ValueError: pass
        else: raise AssertionError('Foreign dossier accepted')
        with patch('candidate_registration.reviewed', return_value=[reviewed_entry]):
            targets = country_targets('CAM', {'rowShards':{},'ceOnlyEntries':[]})
            assert [x['kind'] for x in targets] == ['reviewed-candidate','candidate']
            assert targets[0]['key'] == reviewed_entry['key']
            with patch('matrix_storage.read_index', return_value=[]), \
                 patch('matrix_storage.read_country', return_value=[{'candidateRegistration':{'key':reviewed_entry['key']}}]), \
                 patch('candidate_registration.reviewed', return_value=[reviewed_entry]):
                targets_registered = country_targets('CAM', {'rowShards':{'CAM':'CAM.json'},'ceOnlyEntries':[]})
                assert [x['kind'] for x in targets_registered] == ['candidate']
        with patch('candidate_registration.reviewed', return_value=[reviewed_entry]):
            preview = run_target(rt, {})
            assert preview['fieldStatuses']['participants'] == 'P'
            assert preview['evidenceStatus'] == 'PARZIALE'
            assert 'CE NON PRONTA' in preview['reason']
            assert len(preview['sourceAliases']) == 1
        complete_fields = {k:'V' for k in FIELDS}
        complete_fields['july1'] = 'NA'
        complete_entry = dict(reviewed_entry, fields=complete_fields)
        complete_target = reviewed_candidate_target(complete_entry)
        with patch('candidate_registration.reviewed', return_value=[complete_entry]):
            complete_preview = run_target(complete_target, {})
            assert complete_preview['evidenceStatus'] == 'COMPLETA'
            assert complete_preview['operationalStatus'] == 'COMPLETA_VERIFICATA'
            assert complete_preview['status'] == 'BLOCKED' and 'preview' not in complete_preview
            assert 'NON REGISTRATA' in complete_preview['ceReadiness']
        candidate_row = {'row':9, 'world':'2627', 'name':'Complete registered',
                         'fields':{k:complete_fields[k] for k in ('name','identity','participants','format',
                                                                  'regulation','movement','qualification',
                                                                  'july1','evolution')},
                         'operationalFields':complete_fields,
                         'operationalStatus':'INCOMPLETA_RESEARCH_ADVANCED',
                         'technicalIdentity':{'world':'2627','country':'CAM','category':'LEAGUE_DIVISION',
                                               'id':'reviewed:test','detail':''},
                         'candidateRegistration':{'key':complete_entry['key'],
                                                  'sourceAliases':complete_entry['sourceAliases'],
                                                  'sources':complete_entry['sources']}}
        with patch('matrix_storage.read_row', return_value=candidate_row):
            registered_preview = run_target(row_target(candidate_row), {})
            assert registered_preview['evidenceStatus'] == 'COMPLETA'
            assert registered_preview['operationalStatus'] == 'COMPLETA_VERIFICATA'
            assert registered_preview['status'] == 'BLOCKED' and 'preview' not in registered_preview
            assert 'NON REGISTRATA' in registered_preview['ceReadiness']
        verified = {'row': 1, 'world': '2627', 'name': 'A',
                    'technicalIdentity': {'country': 'ITA', 'id': 'L', 'detail': 'div1'},
                    'operationalStatus': 'COMPLETA_VERIFICATA'}
        pending = dict(verified, row=2, operationalStatus='INCOMPLETA')
        with patch('matrix_storage.read_country', return_value=[verified, pending]):
            assert [x['kind'] for x in verified_targets(manifest)] == ['row', 'ce-only']
            with patch(__name__ + '.prompt', return_value='1'):
                assert menu(manifest) == verified_targets(manifest)
        with patch(__name__ + '.country_targets', side_effect=lambda c, m: [dict(a, row=i, country=c) for i in range(2)]):
            with patch(__name__ + '.prompt', return_value='3'):
                assert len(menu(manifest)) == 8
        with patch(__name__ + '.prompt', return_value='0'):
            assert menu(manifest) == []
    sample = {'target':a,'fieldStatuses':{'roundDates':'?'},'compilerResult':{'fieldActions':{'identity':'ALREADY PRESENT','roundDates':'APPLIED'}}}
    rendered = compact_report(sample,{'Calendario':True})
    assert 'Date dei turni al 1 luglio: APPLIED' in rendered and 'Calendario: CONNECTED' in rendered
    assert 'Highest score: NOT CONNECTED' in rendered and 'Playout: NOT CONNECTED' in rendered
    assert 'Calendario: NOT CONNECTED' in compact_report({'target':a},{'Calendario':True})
    na = {'target':a,'fieldStatuses':{'july1':'NA','evolution':'NA','qualification':'?'},
          'compilerResult':{'fieldActions':{'identity':'ALREADY PRESENT','playout':'NOT APPLICABLE'}}}
    rendered=compact_report(na,{})
    assert 'Situazione al 1 luglio: NOT APPLICABLE' in rendered
    assert 'Playout dati: NOT APPLICABLE' in rendered and 'Playout: NOT APPLICABLE' in rendered
    assert 'Playoff: NOT CONNECTED' in rendered and 'Collegamento coppa: NOT CONNECTED' in rendered
    assert 'Qualificazioni: NO DATA' in rendered and 'Evoluzione 1996-2026 (priorita bassa): NO DATA' in rendered
    na['researchAudit']={'fields':{'july1':'P'}}
    assert 'Situazione al 1 luglio: NOT CONNECTED' in compact_report(na,{})
    print('PASS offline selection and identity checks; 12-field status and compact report')


# Compact per-competition report. Evidence V/P/I/NA/? is not an action.
REPORT_FIELDS = (
    ('name','Nome'), ('identity','Identita'), ('participants','Partecipanti'),
    ('format','Formato'), ('regulation','Regolamento'),
    ('movement','Promozioni e retrocessioni'), ('qualification','Qualificazioni'),
    ('july1','Situazione al 1 luglio'), ('roundDates','Date dei turni al 1 luglio'),
    ('competitionDays','Giorni di competizione'), ('evolution','Evoluzione 1996-2026 (priorita bassa)'),
    ('seasonChange','Data cambio stagione'))
REPORT_LINKS = ('Calendario','Highest score','Rules','Teams','View world','Squad','Start',
                'Playoff','Playout','Collegamento coppa')
# CONNECTED here certifies an inspected static reader route, not a played match.
# The shared native league catalogue, rules board and WORLD table have source
# anchors; other screens require separate evidence and must not be inferred.
SOURCE_ROUTES = {
    'Calendario': [('sorgenti/src/expanded_universal_world_catalog.c','cat_make_league('),
                   ('sorgenti/src/expanded_universal_world_catalog.c','cat_plan_league_days(l,'),
                   ('sorgenti/src/expanded_universal_live.c','ExpandedUniversalLive_ManagerNext(')],
    'Start': [('sorgenti/src/expanded_universal_world_catalog.c','cat_make_league(l,s)'),
              ('sorgenti/src/expanded_ce_definitions.c','ExpCe_BuildWorldDefinitions(')],
    'Rules': [('sorgenti/src/diy_competition.c','ExpCeViewer_OpenBasicRules(f->key.edition)'),
              ('sorgenti/src/expanded_ce_viewer.c','ExpCeViewer_OpenRules(')],
    'View world': [('sorgenti/src/career_status.c','ExpandedUniversal_OGBoardViewLeague(country,record,division)'),
                   ('sorgenti/src/diy_competition.c','ce_board_project(')],
    'Teams': [('sorgenti/src/diy_competition.c','ce_board_add(clubs,&n,x->home)'),
              ('sorgenti/src/diy_competition.c','ExpandedUniversalCatalog_Roster(clubs[i])'),
              ('sorgenti/src/diy_competition.c','leagueTeamIds+(size_t)i*2u')],
}


def static_routes(root):
    cache = {}
    result = {}
    for label, checks in SOURCE_ROUTES.items():
        def has(path, anchor):
            if path not in cache:
                try: cache[path]=(root/path).read_text(encoding='utf-8')
                except (OSError, UnicodeError): cache[path]=''
            return anchor in cache[path]
        result[label] = all(has(path,anchor) for path,anchor in checks)
    return result


def compact_report(result, routes):
    target = result['target']
    c = result.get('compilerResult', {})
    actions = c.get('fieldActions', {})
    evidence = result.get('fieldStatuses', {})
    review = result.get('researchAudit', {}).get('fields', {})
    sport_links = c.get('sportLinks',{})
    def status_text(s):
        return 'NOT CONNECTED (ready in audit, not applied)' if s=='READY' else s
    facts = c.get('facts', {})
    verified_native = actions.get('identity')=='ALREADY PRESENT'
    lines = [f"=== {target['label']} | {target.get('world',target.get('season','?'))} | {target.get('row',target.get('researchKey',target.get('sourceId','?')))} ==="]
    for key,label in REPORT_FIELDS:
        ev = evidence.get(key,'?')
        reviewed = review.get(key,ev)
        status = actions.get(key)
        if status is None:
            # NA in a matching matrix field is explicit applicability evidence.
            # The old evolution NA may mean deferred work, not no history.
            if reviewed=='NA' and key!='evolution':
                status='NOT APPLICABLE'
            else:
                status = 'NOT CONNECTED' if reviewed in ('V','P') or key in ('regulation','movement','qualification') and any(facts.get('configuredSport',{}).values()) else 'NO DATA'
        note = f" [matrix={ev}; reviewed={reviewed}]" if reviewed!=ev else f" [evidence={ev}]"
        if key=='july1' and status=='NOT APPLICABLE': note += ' (no pre-START edition state to import)'
        if key=='evolution' and reviewed=='NA' and status=='NO DATA':
            note += ' (legacy NA may mean deferred; not certified inapplicable)'
        if key=='regulation' and 'matchOverride' in actions:
            note += ' (match rules: '+status_text(actions['matchOverride'])+'; full regulation not certified)'
        if key=='regulation' and 'squadLimits' in actions:
            note += ' (squad limits: '+status_text(actions['squadLimits'])+'; full regulation not certified)'
        if key=='seasonChange' and 'openingBoundaryCandidate' in facts:
            note += ' target='+facts['openingBoundaryCandidate']+'; boundary reader not implemented'
        lines.append(f'{label}: {status_text(status)}{note}')
    lines.append('--- Dettaglio sportivo ---')
    for key,label in (('tableOverride','Criteri classifica e scontri diretti'),('matchOverride','Regole partita/panchina/cambi'),('squadLimits','Quote distinta/giovani/stranieri'),('parallelLevel','Scambio gruppi'),
                      ('finals','Playoff/spareggi dati'),('playout','Playout dati')):
        lines.append(f"{label}: {status_text(actions.get(key,'NO DATA'))}")
    for key,label in (('nationalPlayoff','Playoff nazionale'),('regionalExchange','Scambio regionale'),('familyPlayout','Playout collegati al grafo')):
        if key in actions: lines.append(f'{label}: {status_text(actions[key])}')
    lines.append('--- Collegamenti (source only; gameplay NOT TESTED) ---')
    for label in REPORT_LINKS:
        connected = verified_native and routes.get(label,False)
        detail = 'static reader; runtime NOT TESTED' if connected else 'not certified / unsupported route'
        if label in ('Playoff','Playout'):
            key=('nationalPlayoff' if label=='Playoff' else 'familyPlayout') if 'nationalPlayoff' in actions else ('finals' if label=='Playoff' else 'playout')
            connected=verified_native and sport_links.get(key,False) and actions.get(key) in ('ALREADY PRESENT','APPLIED')
            if connected:
                detail='verified definition + supported static CE reader; gameplay NOT TESTED'
            elif facts.get('configuredSport',{}).get(key):
                detail='definition present; activation and movement not certified by this importer'
        if label=='Teams' and connected:
            detail='native board entrant/roster projection; exact menu action NOT TESTED'
        if label=='Squad':
            detail='career Squad route not certified; STATS VIEW SQUADS projection is not the same screen'
        if label=='Highest score':
            detail='competition scorer reader not certified'
        if label=='Collegamento coppa':
            detail='qualification compiler not connected'
        link_status='CONNECTED' if connected else 'NOT CONNECTED'
        if label in ('Playoff','Playout') and actions.get('finals' if label=='Playoff' else 'playout')=='NOT APPLICABLE':
            link_status='NOT APPLICABLE';detail='explicit sourced NA for this sporting phase'
        lines.append(f"{label}: {link_status} ({detail})")
    if facts:
        lines.append('Native: '+json.dumps(facts,ensure_ascii=False,separators=(',',':')))
        lines.append('Calendario dati: '+status_text(actions.get('calendar','NO DATA')))
    for note in c.get('sportNotes',[]):
        lines.append('Sport: '+note)
    if c.get('reason') or result.get('reason'):
        lines.append('Motivo: '+str(c.get('reason') or result.get('reason')))
    for limit in c.get('limits',[]):
        lines.append('Limite: '+limit)
    return '\n'.join(lines)


def interactive_main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--self-test', action='store_true')
    p.add_argument('--menu', action='store_true')
    args = p.parse_args()
    from definition_publish import publish, selftest as publish_selftest
    selection_selftest()
    selftest()
    publish_selftest()
    if args.self_test:
        return 0
    from matrix_storage import raw, read_row
    manifest = raw(MATRIX)
    targets, apply = menu(manifest, with_mode=True)
    results, packets = [], []
    for target in targets:
        try:
            result = run_target(target, manifest)
            if result['status'] == 'CALENDAR_PACKET_REVIEWED':
                packets.append(read_row(MATRIX, target['row']))
        except (ValueError, KeyError, TypeError, IndexError, OSError, AttributeError) as exc:
            result = {'target': target, 'status': 'BLOCKED', 'reason': str(exc), 'published': False}
        results.append(result)
    if packets:
        compiled = {x['row']:x for x in publish(ROOT, packets, apply=apply)}
        for result in results:
            if result['status'] == 'CALENDAR_PACKET_REVIEWED':
                c = compiled[result['target']['row']]
                result.update(status=c['status'], published=c['published'], compilerResult=c)
    routes = static_routes(ROOT)
    for result in results:
        print(compact_report(result,routes))
    published = sum(bool(x.get('published')) for x in results)
    current = sum(x['status'] == 'ALREADY_CURRENT' for x in results)
    ready = sum(x['status'] == 'READY' for x in results)
    blocked = len(results)-published-current-ready
    sport_pending=sum(any(v in ('NO DATA','NOT CONNECTED','MATCHING ERROR')
                          for k,v in x.get('compilerResult',{}).get('fieldActions',{}).items()
                          if k in ('tableOverride','matchOverride','squadLimits','parallelLevel','finals','playout','movement','qualification','nationalPlayoff','regionalExchange','familyPlayout')) for x in results)
    matching=sum(any(v=='MATCHING ERROR' for v in x.get('compilerResult',{}).get('fieldActions',{}).values()) for x in results)
    print(f'RESULT INSERIMENTO | selected={len(targets)} | ready={ready} | blocked={blocked} | published={published} | alreadyCurrent={current} | sportPending={sport_pending} | matchingErrors={matching} | mode={"APPLY" if apply else "AUDIT"}')
    return int(blocked > 0 or matching > 0)


if __name__ == '__main__':
    try:
        import sys
        if '--menu' in sys.argv:
            raise SystemExit(interactive_main())
        if '--self-test' in sys.argv:
            selection_selftest()
            from definition_publish import selftest as publish_selftest
            publish_selftest()
        raise SystemExit(numeric_preview())
    except (ValueError, KeyError, TypeError, OSError, EOFError) as exc:
        print('ERROR INSERIMENTO:', exc)
        raise SystemExit(2)
