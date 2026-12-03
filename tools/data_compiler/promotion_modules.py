"""Compile reviewed promotion-path graphs, without writing sporting state.

This is an offline module of the existing importer. The CE owns rank tables,
fixtures, OG results, movement and persistence. A graph is not a CE definition.
No country-specific algorithms, no implicit seed, match, routing or result.
"""
import json
from datetime import date
from pathlib import Path


SCHEMA = 'swos-promotion-paths-1'
DIRECT = 'DIRECT_PATH_WINNER'
PLAYOFF = 'LOSING_FINALIST_PLAYOFF'
RANKING = ('FINAL_REGULAR_LEAGUE_POSITION', 'HEAD_TO_HEAD_IF_APPLICABLE',
           'GOAL_DIFFERENCE', 'GOALS_FOR')


def need(ok, message):
    if not ok:
        raise ValueError(message)


def integer(value, low, high):
    return type(value) is int and low <= value <= high


def graph(spec):
    """Compile a generic power-of-two path graph, with symbolic entry slots.

    An upper seed and a lower seed never share a namespace. A path has no
    overall final against another path. Edges consume previous OG witnesses,
    never scores computed here. Missing sporting details remain explicit.
    """
    need(spec.get('schema') == SCHEMA and spec.get('world') == '2627',
         'invalid promotion module schema/world')
    regions = spec['regions']
    names = [r['region'] for r in regions]
    need(len(names) >= 2 and len(names) == len(set(names)) and
         all(isinstance(n, str) and n for n in names), 'duplicate/invalid region')
    need(all(integer(r['teams'], 2, 128) and integer(r['poolCandidates'], 0, 256)
             for r in regions), 'invalid regional cardinality')
    sel = spec['selection']
    each, extra = sel['perRegion'], sel['additional']
    need(integer(each, 1, 16) and integer(extra, 0, len(regions)) and
         sel['additionalRank'] == each + 1 and
         all(r['teams'] >= sel['additionalRank'] for r in regions),
         'invalid qualification quotas')
    order = sel['ranking']
    need(isinstance(order, list) and order and order[0] == RANKING[0] and
         len(set(order)) == len(order) and set(order) <= set(RANKING) and
         sel['normalizePerGame'] is False, 'unapproved ranking')
    fmt = spec['paths']
    count, size = fmt['count'], fmt['size']
    need(integer(count, 1, 8) and integer(size, 2, 16) and not size & (size - 1)
         and fmt['legs'] == 1 and fmt['playoffLegs'] == 1,
         'invalid path shape or legs')
    total = len(regions) * each + extra
    need(total == count * size, 'qualification/path cardinality mismatch')
    upper = spec['upper']
    n = upper['teams']
    ranks = upper['playoffRanks']
    need(integer(n, 2, 128) and isinstance(ranks, list) and
         len(ranks) == count and len(set(ranks)) == count and
         all(integer(r, 1, n-count) for r in ranks) and
         upper['directRelegations'] == count and
         sorted(ranks) == list(range(n-2*count+1, n-count+1)),
         'upper movement cardinality mismatch')
    days = [date.fromisoformat(s) for s in spec['calendar']['dates']]
    rest = spec['calendar']['minimumRestDays']
    opening = date.fromisoformat(spec['calendar']['upperOpening'])
    levels = size.bit_length() - 1
    need(integer(rest, 1, 365) and len(days) == levels+1 and
         all((b-a).days >= rest for a, b in zip(days, days[1:])) and
         (opening-days[-1]).days >= rest, 'invalid dates/rest')
    need(all(x.year == opening.year for x in days), 'exchange not before same-year opening')
    # Optional explicitly reviewed assignment: no guess for unresolved seeds.
    seeds = fmt.get('pathSeeds')
    if seeds is not None:
        need(len(seeds) == count and all(len(p) == size for p in seeds)
             and sorted(s for p in seeds for s in p) == list(range(1,total+1)),
             'invalid/duplicate path seed')
    playoff_ranks = fmt.get('pathPlayoffRanks')
    if playoff_ranks is not None:
        need(len(playoff_ranks) == count and sorted(playoff_ranks) == sorted(ranks),
             'invalid playoff assignment')
    rounds = [[] for _ in days]
    direct = []
    for p in range(count):
        entrants = [{'lowerSeed': s} for s in seeds[p]] if seeds is not None else [
            {'pathSlot': [p+1,s+1]} for s in range(size)]
        for r in range(levels):
            next_ = []
            for t in range(0,len(entrants),2):
                key = 'P%dR%dT%d' % (p+1,r+1,t//2+1)
                rounds[r].append({'id': key, 'sources': entrants[t:t+2]})
                next_.append({'winner': key})
            entrants = next_
        final = entrants[0]['winner']
        direct.append({'winner': final, 'outcome': DIRECT})
        rounds[-1].append({'id': 'X%d' % (p+1), 'sources': [
            {'loser': final},
            {'upperRank': playoff_ranks[p]} if playoff_ranks is not None else
            {'upperPlayoffSlot': p+1}], 'outcome': PLAYOFF})
    fixtures = sum(map(len,rounds))
    need(fixtures == count*size, 'graph count mismatch')
    return {'entrants': total, 'rounds': [
        {'date': str(day), 'ties': ties} for day,ties in zip(days,rounds)],
        'direct': direct, 'matches': fixtures, 'minPromoted': count,
        'maxPromoted': count*2, 'seedAssignmentResolved': seeds is not None,
        'playoffAssignmentResolved': playoff_ranks is not None}


def inspect(spec):
    """The graph may compile while its CE publication remains blocked."""
    g = graph(spec)
    missing = list(spec['unresolved'])
    if not g['seedAssignmentResolved']:
        missing.append('path seed assignment')
    if not g['playoffAssignmentResolved']:
        missing.append('upper-rank playoff assignment')
    # A parsed reader name or an existing simple exchange is not proof of
    # semantic support. Only a connected publisher + real CE gate can publish.
    capabilities = ('REGIONAL_RANK_SELECTION', 'PARALLEL_PROMOTION_PATHS',
                    'ATOMIC_MULTI_REGION_EXCHANGE', 'HISTORICAL_UPPER_SEED')
    return {'graph': g, 'capabilities': capabilities, 'missing': missing,
            'status': 'NOT_CONNECTED', 'published': False}


def catalogue_check(spec, native, reserved):
    """Verify reviewed bindings, never infer identity from a display name."""
    cat = spec['catalogue']
    rows = cat['rows']
    teams = native['teams']
    by_key = {'%d:%d' % (t['team']['country_number'], t['team']['team_ordinal'] + 1): t for t in teams}
    need(len(by_key) == len(teams), 'duplicate native keys')
    reserves = reserved['clubs']
    by_reserve = {t['key']: t for t in reserves}
    need(len(by_reserve) == len(reserves), 'duplicate reserve keys')
    counts = dict(newLeagueMembers=0, poolCandidates=0, nativeBindings=0, reservedBindings=0, unbound=0)
    names, keys, uuids = set(), set(), set()
    test_rosters = 0
    for row in rows:
        role, name = row['role'], row['name']
        need(role in ('NEW_LEAGUE_MEMBER', 'REGIONAL_POOL_CANDIDATE', 'CUP_ONLY_POOL_CANDIDATE'), 'invalid catalogue role')
        need(isinstance(name, str) and name and name not in names, 'duplicate/invalid candidate name')
        names.add(name)
        counts['newLeagueMembers' if role == 'NEW_LEAGUE_MEMBER' else 'poolCandidates'] += 1
        binding = row['binding']
        kind = binding['kind']
        if kind == 'UNBOUND':
            need(set(binding) == {'kind'}, 'unbound candidate carries a key')
            counts['unbound'] += 1
            continue
        key = binding['key']
        need(key not in keys, 'duplicate planned key: ' + key)
        keys.add(key)
        if kind == 'NATIVE':
            t = by_key.get(key)
            need(t is not None and t['uuid'] == binding['uuid'] and t['team']['team_name'] == binding['nativeName'], 'stale native binding: ' + name)
            need(t['uuid'] not in uuids, 'duplicate native identity')
            uuids.add(t['uuid'])
            need(t['team']['league'] not in cat['preserveExistingLeagueDivisions'], 'candidate would move a protected league member')
            counts['nativeBindings'] += 1
            if t['players'] and all(p['player_name'] == 'TEST' for p in t['players']):
                test_rosters += 1
        elif kind == 'RESERVED':
            t = by_reserve.get(key)
            need(t is not None and t['name'] == binding['reservedName'] and t.get('identity_status') == 'RESERVED_NOT_REGISTERED', 'stale reservation: ' + name)
            need(key not in by_key, 'reserved key occupied: ' + key)
            counts['reservedBindings'] += 1
        else:
            raise ValueError('invalid binding kind')
    need(counts == cat['expected'], 'catalogue count mismatch')
    return counts, test_rosters


def catalogue_selftest():
    from copy import deepcopy
    native = {'teams':[{'uuid':'u', 'team':{'country_number':7,'team_ordinal':1,'team_name':'A','league':4}, 'players':[{'player_name':'TEST'}]}]}
    reserved = {'clubs':[{'key':'7:3','name':'B','identity_status':'RESERVED_NOT_REGISTERED'}]}
    spec = {'catalogue':{'preserveExistingLeagueDivisions':[0,1,2,3], 'expected':{'newLeagueMembers':1,'poolCandidates':2,'nativeBindings':1,'reservedBindings':1,'unbound':1}, 'rows':[
        {'name':'A','role':'NEW_LEAGUE_MEMBER','binding':{'kind':'NATIVE','key':'7:2','uuid':'u','nativeName':'A'}},
        {'name':'B','role':'REGIONAL_POOL_CANDIDATE','binding':{'kind':'RESERVED','key':'7:3','reservedName':'B'}},
        {'name':'C','role':'CUP_ONLY_POOL_CANDIDATE','binding':{'kind':'UNBOUND'}}]}}
    assert catalogue_check(spec,native,reserved) == (spec['catalogue']['expected'],1)
    for mutate in (lambda s,n,r: s['catalogue']['rows'][0]['binding'].update(uuid='wrong'),
                   lambda s,n,r: n['teams'][0]['team'].update(league=0),
                   lambda s,n,r: n['teams'].append(dict(n['teams'][0],team=dict(n['teams'][0]['team'],team_ordinal=2))),
                   lambda s,n,r: s['catalogue']['rows'][2].update(name='A'),
                   lambda s,n,r: r['clubs'][0].update(identity_status='REGISTERED')):
        s,n,r = deepcopy(spec),deepcopy(native),deepcopy(reserved)
        mutate(s,n,r)
        try:
            catalogue_check(s,n,r)
        except ValueError:
            continue
        raise AssertionError('unsafe catalogue accepted')
    print('PASS explicit catalogue bindings / reservations / protected divisions / no duplicate')


def report(root, match):
    """Importer C: discover generic module cards, not country-specific code."""
    folder = Path(root) / 'docs/competition_research/modules/2627'
    out = []
    for path in sorted(folder.glob('*.json')):
        doc = json.loads(path.read_text(encoding='utf-8'))
        if doc.get('schema') != SCHEMA:
            continue
        if not match(world=doc['world'], country=doc['country'],
                     confederation='NATIONAL', key=doc['key'], name=doc['name']):
            continue
        # The source approval must still exist. Paths cannot escape research.
        base = (Path(root)/'docs/competition_research').resolve()
        source = (base/doc['approval']['path']).resolve()
        need(source.is_relative_to(base) and source.suffix == '.json',
             'invalid module approval path')
        a = json.loads(source.read_text(encoding='utf-8'))
        for part in doc['approval']['section']:
            a = a[part]
        need(a.get('status') == 'USER_APPROVED_DESIGN_NOT_RUNTIME',
             'module approval missing or changed')
        r = inspect(doc)
        g = r['graph']
        out.append('MODULO %s: %s | %d entranti, %d partite, %d-%d promozioni' %
                   (doc['name'],r['status'],g['entrants'],g['matches'],
                    g['minPromoted'],g['maxPromoted']))
        out.append('    CAPACITA CE: ' + ', '.join(r['capabilities']))
        out.append('    DIPENDENZE: ' + '; '.join(r['missing']))
        if doc.get('catalogue'):
            cat = doc['catalogue']
            world = (Path(root)/'data_json/worlds'/doc['world']).resolve()
            def read_world(rel):
                path = (world/rel).resolve()
                need(path.is_relative_to(world) and path.suffix == '.json', 'invalid catalogue source path')
                return json.loads(path.read_text(encoding='utf-8'))
            try:
                counts, tests = catalogue_check(doc, read_world(cat['nativeFile']), read_world(cat['reserveFile']))
                out.append('    CATALOGO: %d club NPL, %d pool; %d nativi (%d rose TEST), %d riservati, %d non collegati' %
                           (counts['newLeagueMembers'],counts['poolCandidates'],counts['nativeBindings'],tests,
                            counts['reservedBindings'],counts['unbound']))
            except (OSError, ValueError, KeyError, TypeError) as exc:
                out.append('    BLOCCATO CATALOGO: ' + str(exc))
    return out


def selftest():
    from copy import deepcopy
    p = {'schema': SCHEMA,'world':'2627',
         'regions':[{'region':str(i),'teams':10+i,'poolCandidates':3} for i in range(6)],
         'selection':{'perRegion':1,'additional':2,'additionalRank':2,
                      'ranking':list(RANKING),'normalizePerGame':False},
         'paths':{'count':2,'size':4,'legs':1,'playoffLegs':1},
         'upper':{'teams':12,'playoffRanks':[9,10],'directRelegations':2},
         'calendar':{'dates':['2026-09-23','2026-09-27','2026-09-30'],
                     'minimumRestDays':3,'upperOpening':'2026-10-16'},
         'unresolved':[]}
    g = graph(p)
    assert [len(r['ties']) for r in g['rounds']] == [4,2,2]
    assert g['matches'] == 8 and g['minPromoted'] == 2 and g['maxPromoted'] == 4
    assert {t['sources'][0]['loser'] for t in g['rounds'][-1]['ties']} == {
        t['winner'] for t in g['direct']}
    assert not g['seedAssignmentResolved'] and inspect(p)['status'] == 'NOT_CONNECTED'
    q = deepcopy(p)
    q['paths'].update(pathSeeds=[[1,8,4,5],[2,7,3,6]],pathPlayoffRanks=[10,9])
    assert graph(q)['seedAssignmentResolved'] and graph(q)['playoffAssignmentResolved']
    for mutate in (lambda x: x['regions'][1].update(region='0'),
                   lambda x: x['selection'].update(normalizePerGame=True),
                   lambda x: x['paths'].update(size=3),
                   lambda x: x['paths'].update(pathSeeds=[[1,1,4,5],[2,7,3,6]]),
                   lambda x: x['upper'].update(playoffRanks=[9,9]),
                   lambda x: x['calendar'].update(dates=['2026-09-23','2026-09-24','2026-09-30'])):
        q = deepcopy(p)
        mutate(q)
        try:
            graph(q)
        except ValueError:
            continue
        raise AssertionError('invalid promotion graph accepted')
    catalogue_selftest()
    print('PASS promotion modules: paths / symbolic sources / quotas / dates / no publication')


if __name__ == '__main__':
    selftest()
