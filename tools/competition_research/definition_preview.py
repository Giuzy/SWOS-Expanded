#!/usr/bin/env python3
"""CE importer v1: verified research -> candidate league definition; never publishes."""
import argparse
import copy
import json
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
            'blockers': ['CE has no weighted ordinary/midweek weekday reader yet; fixed day_profile is not equivalent.',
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


def main():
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
    for rid in dict.fromkeys(args.rows or [186, 187]):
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


if __name__ == '__main__':
    raise SystemExit(main())
