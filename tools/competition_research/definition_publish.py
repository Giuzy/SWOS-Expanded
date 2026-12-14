#!/usr/bin/env python3
"""Compile reviewed field packets to the existing CE league calendar, atomically.

Only reviewed calendarCompilerInput and sportCompilerInput packets publish.
The existing native/CE JSON definitions are written by this one publisher.
No result, roster, matrix or CAR writer. Native movement counts are changed
only for complete balanced simple families; unsupported dependencies stay pending.
"""
import copy
import json
import os
import tempfile
from collections import Counter
from datetime import date, timedelta
from pathlib import Path
from squad_limit_profile import validate_squad_limits, validate_catalog, reader_supports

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


# Field-level sporting compiler for the existing CE league reader. A reviewed
# packet is not an arbitrary JSON patch: only the supported keys below are
# accepted, and existing divergent sporting rules are never silently replaced.
SPORT_FIELDS = ('tableOverride', 'matchOverride', 'squadLimits', 'movement', 'parallelLevel', 'finals', 'playout',
                'qualification')
SPORT_KEYS = {'tableOverride':'table_override', 'matchOverride':'match_override', 'squadLimits':'squad_limits', 'parallelLevel':'parallel_level',
              'finals':'finals', 'playout':'playout'}
SPORT_CAPS = {
    'tableOverride':'ExpCe_LoadLeagueTableOverrides(',
    'matchOverride':'ExpCe_LoadLeagueMatchOverrides(',
    'squadLimits':'ExpCe_LoadLeagueSquadLimits(',
    'parallelLevel':'ExpCe_LoadParallelLevels(',
    'finals':'ExpCe_LoadLeagueFinals(',
    'playout':'ExpCe_LoadLeaguePlayouts(',
}


def integer(x, lo, hi):
    return type(x) is int and lo <= x <= hi


def semantics(x):
    # Descriptive provenance is not sporting behaviour. Preserve existing
    # source labels for semantically identical definitions.
    if isinstance(x, dict):
        return {k:semantics(v) for k,v in x.items() if k not in ('source','provenance')}
    if isinstance(x,list):
        return [semantics(v) for v in x]
    return x


def ce_source(root):
    try:
        source = (root/'sorgenti/src/expanded_ce_engine.c').read_text(encoding='utf-8')
    except (OSError, UnicodeError):
        return ''
    # Older isolated fixtures only provide engine.c. Missing optional rule
    # source must not disable unrelated capabilities.
    for p in ('sorgenti/include/expanded_ce_rules.h', 'sorgenti/src/expanded_ce_rules.c',
              'sorgenti/src/expanded_ce_table.c'):
        try:
            source += '\n' + (root/p).read_text(encoding='utf-8')
        except (OSError, UnicodeError):
            pass
    return source


def check_ko(ph, rest):
    allowed = {'kind','pairing','higher_home','byes','match','after_phase_end','provenance'}
    need(set(ph)<=allowed and ph.get('kind')=='KNOCKOUT', 'Unsupported KO phase')
    need(ph.get('pairing') in ('LISTED','RESEED_TABLE','SEEDED','BRACKET'), 'Unsupported KO pairing')
    m=ph['match']
    need(set(m)=={'legs','extra_time','penalties','rank_tiebreak','away_goals'} and
         integer(m['legs'],1,2) and all(integer(m[k],0,1) for k in ('extra_time','penalties','away_goals')) and
         integer(m['rank_tiebreak'],0,2) and (bool(m['rank_tiebreak']) != bool(m['penalties'])) and
         (not m['away_goals'] or m['legs']==2), 'Unsupported KO match rules')
    need(integer(ph.get('higher_home'),1,m['legs']), 'Invalid decisive home leg')
    days=ph['after_phase_end']
    need(set(days)=={'phase','days'} and days['phase']==0 and len(days['days'])==m['legs'] and
         all(integer(v,1,365) for v in days['days']) and
         all(b-a>=rest for a,b in zip(days['days'],days['days'][1:])), 'Invalid postseason dates')
    return days['days']


def check_finals(obj,n,promoted,rest):
    need(set(obj)<={'qualify','qualify_from','promotion_playoff','skip_if_gap','phases','provenance'},
         'Unsupported finals fields')
    a,b=obj.get('qualify_from',1),obj['qualify']
    need(integer(a,1,n) and integer(b,a+1,min(n,64)) and type(obj.get('promotion_playoff')) is bool,
         'Invalid finals entrant ranks')
    if obj['promotion_playoff']:
        need(promoted>=1 and a==promoted, 'Finals do not decide exactly the last promotion')
    if 'skip_if_gap' in obj:
        g=obj['skip_if_gap']
        need(set(g)=={'hi_rank','lo_rank','points_greater_than'} and g['hi_rank']==a and
             g['lo_rank']==a+1 and integer(g['points_greater_than'],1,99), 'Invalid finals gap')
    count=b-a+1; last=0
    phases=obj['phases']
    need(1<=len(phases)<=6, 'Unsupported finals phase count')
    for i,ph in enumerate(phases):
        days=check_ko(ph,rest)
        need(days[0]-last>=rest, 'Finals phases collide or violate rest')
        last=days[-1]
        bye=ph.get('byes',0)
        need(integer(bye,0,count-2) and (count-bye)%2==0 and
             (ph['pairing']=='RESEED_TABLE' or i>0 and ph['pairing'] in ('SEEDED','BRACKET')),
             'Unsupported finals bracket arithmetic')
        count=bye+(count-bye)//2
    need(count==1,'Finals must produce one winner')


def check_playout(obj,n,relegated,rest,source):
    allowed={'rank_hi','rank_lo','relegated_total','additional_pairs','skip_if_gap_points_greater_than'}
    need(set(obj)<=allowed|{'kind','pairing','higher_home','match','after_phase_end','provenance'},
         'Unsupported playout fields')
    need(obj.get('pairing')=='LISTED' and obj['relegated_total']==relegated and
         integer(relegated,1,min(n-1,15)), 'Playout movement count mismatch')
    pairs=[(obj['rank_hi'],obj['rank_lo'])]
    extra=obj.get('additional_pairs',[])
    need(isinstance(extra,list) and len(extra)<=7, 'Unsupported playout pair count')
    for pair in extra:
        need(set(pair)=={'rank_hi','rank_lo'}, 'Invalid additional pair')
        pairs.append((pair['rank_hi'],pair['rank_lo']))
    need(len(pairs)<=relegated, 'More ties than relegations')
    direct=relegated-len(pairs)
    used=set()
    for hi,lo in pairs:
        need(integer(hi,1,n) and integer(lo,hi+1,n-direct) and not ({hi,lo}&used),
             'Overlapping or directly relegated playout rank')
        used.update((hi,lo))
    if 'skip_if_gap_points_greater_than' in obj:
        need(integer(obj['skip_if_gap_points_greater_than'],1,99), 'Invalid playout gap')
    check_ko({k:v for k,v in obj.items() if k not in allowed},rest)
    return not extra or ('$.additional_pairs' in source and 'playout_losers(' in source)


def check_match_override(obj):
    keys={'bench','subs','windows','halftime_free','et_extra_subs','et_extra_windows'}
    need(set(obj)<=keys|{'source','provenance'} and keys<=set(obj), 'Unsupported substitution fields')
    need(all(integer(obj[k],0,15) for k in keys) and
         obj['subs']+obj['et_extra_subs']<=obj['bench'] and
         obj['windows']<=obj['subs'] and obj['halftime_free']<=1 and
         (obj['windows'] or not (obj['halftime_free'] or obj['et_extra_windows'])),
         'Invalid bench/substitution rule')


def compile_sport(root,row,new,native,calendar,source=None):
    """Prepare reviewed supported sports fields independently of calendar.
    Movement counts are native ABI inputs; do not silently change them or
    pretend a missing cross-division exchange is implemented.
    """
    packet=row.get('sportCompilerInput')
    if not packet:
        return {}, {}, []
    actions,links,notes={}, {}, []
    need(packet['schema']==1 and packet['world']==row['world']=='2627' and
         packet['identity']==row['technicalIdentity'] and
         packet['selector']==row['calendarCompilerInput']['selector'], 'Sport identity mismatch')
    need(packet['scope']=='REVIEWED_CE_SPORT_FIELDS' and
         set(packet['fields'])<=set(SPORT_FIELDS), 'Unsupported sport packet')
    source=ce_source(root) if source is None else source
    c,comp,d=selector(new)
    divisions=native['divisions']; n=divisions[d]['teams']
    rest=max(1,new['min_rest_days'])
    fields=packet['fields']; reviewed=packet['verification']; refs=packet['sources']
    current=divisions[d]
    promoted=current.get('promoted',0); relegated=current.get('relegated',0)
    # A true connection requires a balanced supported route, not just numbers.
    def native_chain(i):
        return 0<=i<len(divisions)-1 and divisions[i].get('relegated',0)==divisions[i+1].get('promoted',0)
    family_rows=[x for x in calendar['leagues'] if selector(x)[:2]==(c,comp)]
    def parallel_valid(obj):
        gs=obj['groups']; per=obj['promoted_per_group']; ex=obj['extra_promoted']
        need(set(obj)<={'groups','promoted_per_group','extra_promoted','extra_winner_competition','provenance'} and
             isinstance(gs,list) and 1<=len(gs)<=8 and len(set(gs))==len(gs) and
             all(integer(g,d+1,len(divisions)-1) for g in gs) and
             integer(per,1,4) and integer(ex,0,4) and
             all(divisions[g].get('promoted')==per for g in gs) and
             len(gs)*per+ex<=min(15,n-1), 'Invalid parallel movement')
        if 'extra_winner_competition' in obj:
            need(ex==1 and integer(obj['extra_winner_competition'],1,4294967295), 'Invalid winner source')
            # This route requires a reviewed same-year competition definition
            # and lifecycle/qualification proof, not merely a numeric ID.
            return False
        return len(gs)*per+ex==relegated
    # Match the CE's simple chain or its supported nonempty prefix ending
    # at a single parallel lower level. A local count match is insufficient.
    prefix=1
    while prefix<len(divisions) and divisions[prefix-1].get('relegated',0)>0 and native_chain(prefix-1):
        prefix+=1
    simple=(divisions[0].get('promoted',0)==0 and
            all(native_chain(i) for i in range(len(divisions)-1)) and divisions[-1].get('relegated',0)==0)
    def parallel_route(obj,upper):
        groups=obj.get('groups',[])
        return (prefix>=2 and prefix<len(divisions) and upper==prefix-1 and
                isinstance(groups,list) and bool(groups) and all(integer(g,prefix,len(divisions)-1) for g in groups))
    par=new.get('parallel_level')
    proposed=fields.get('parallelLevel')
    if not par and reviewed.get('parallelLevel')=='V' and proposed:
        # Validate a compatible companion field before deriving the down route.
        par=proposed
    down_ok=False
    if par:
        try: down_ok=parallel_valid(par) and parallel_route(par,d)
        except (ValueError,TypeError,KeyError): down_ok=False
    elif relegated==0:
        down_ok=True
    elif simple or d+1<prefix:
        down_ok=True
    up_ok=(promoted==0 or d>0 and (simple or d<prefix) and native_chain(d-1))
    # A lower group can promote directly through the upper parallel route.
    for x in family_rows:
        px=x.get('parallel_level',{})
        if (d in px.get('groups',[]) and px.get('promoted_per_group')==promoted and
                parallel_route(px,selector(x)[2])):
            up_ok=True
    for field in SPORT_FIELDS:
        if field not in fields:
            continue
        if reviewed.get(field) not in ('V','P','I','NA','?') or not isinstance(refs.get(field),str) or not refs[field]:
            actions[field]='MATCHING ERROR';notes.append(field+': missing field provenance');continue
        if reviewed[field]=='NA':
            # Explicit, sourced inapplicability only. An absent packet is not NA.
            # Do not hide a contradictory configured rule or a supplied value.
            key=SPORT_KEYS.get(field)
            conflict=fields[field] is not None or (key is not None and key in new)
            if field=='movement':
                conflict=conflict or bool(promoted or relegated or current.get('promoted_po',0) or current.get('relegated_po',0) or new.get('parallel_level') or new.get('exchange') or new.get('pool'))
            actions[field]='MATCHING ERROR' if conflict else 'NOT APPLICABLE'
            if conflict: notes.append(field+': NA conflicts with supplied or configured rule')
            continue
        if reviewed[field]!='V':
            actions[field]='NOT CONNECTED' if reviewed[field]=='P' else 'NO DATA'
            notes.append(field+': field evidence not verified ('+reviewed[field]+')')
            continue
        obj=fields[field]
        if field=='qualification':
            actions[field]='NOT CONNECTED'
            notes.append(field+': separate CE entrant compiler required');continue
        if field=='movement':
            try:
                need(set(obj)=={'promoted','relegated'} and integer(obj['promoted'],0,n-1) and
                     integer(obj['relegated'],0,n-1) and obj['promoted']+obj['relegated']<n, 'Invalid native movement')
                need(not current.get('promoted_po',0) and not current.get('relegated_po',0), 'Unsupported native playoff movement counters')
                if (obj['promoted'],obj['relegated'])!=(promoted,relegated):
                    actions[field]='NOT CONNECTED'
                    notes.append('movement: full verified simple family required, or special exchange dependency unresolved; not overwritten')
                elif up_ok and down_ok:
                    actions[field]='ALREADY PRESENT'
                else:
                    actions[field]='NOT CONNECTED'
                    notes.append('movement: native counts present; full exchange route not implemented')
            except (ValueError,KeyError,TypeError) as exc:
                actions[field]='MATCHING ERROR';notes.append(field+': '+str(exc))
            continue
        key=SPORT_KEYS[field]
        try:
            if field=='tableOverride':
                need(isinstance(obj,dict) and set(obj)<={'tiebreak','provenance','source'} and
                     obj.get('provenance') in ('VERIFIED','GAME_TEMPLATE'), 'Invalid table override')
                tb=obj['tiebreak']
                known={'POINTS','GOAL_DIFF','GOALS_FOR','WINS','AWAY_GOALS_FOR','H2H_POINTS',
                       'H2H_GOAL_DIFF','H2H_GOALS_FOR','H2H_AWAY_GOALS','NAME','LOT',
                       'H2H_REAPPLY','H2H_GROUP_GOAL_DIFF','AWAY_WINS','DISCIPLINE',
                       'ACCESS_LIST','OPP_POINTS','OPP_GOAL_DIFF','OPP_GOALS_FOR',
                       'FIFA_RANK','MATCH_PENALTIES','INTERIM_RANK'}
                terminal={'NAME','LOT','ACCESS_LIST','FIFA_RANK','INTERIM_RANK'}
                h2h={'H2H_POINTS','H2H_GOAL_DIFF','H2H_GOALS_FOR','H2H_AWAY_GOALS'}
                need(isinstance(tb,list) and 1<=len(tb)<=16 and
                     all(isinstance(x,str) and x in known for x in tb) and
                     len(set(tb))==len(tb) and tb[-1] in terminal and
                     not terminal.intersection(tb[:-1]), 'Invalid table tiebreak order')
                need('H2H_GROUP_GOAL_DIFF' not in tb or tb[:3]==
                     ['POINTS','H2H_POINTS','H2H_GROUP_GOAL_DIFF'], 'Invalid fixed H2H group')
                need('H2H_REAPPLY' not in tb or (tb.index('H2H_REAPPLY')>0 and
                     tb[tb.index('H2H_REAPPLY')-1] in h2h), 'Invalid H2H reapplication')
                supported=not set(tb).intersection({'ACCESS_LIST','FIFA_RANK','INTERIM_RANK','DISCIPLINE','MATCH_PENALTIES'})
                if 'H2H_GROUP_GOAL_DIFF' in tb:
                    supported=supported and 'EXP_CE_TB_H2H_GROUP_GOAL_DIFF' in source
            elif field=='matchOverride': check_match_override(obj); supported=True
            elif field=='squadLimits':
                validate_squad_limits(obj); supported=reader_supports(source,obj)
            elif field=='parallelLevel': supported=parallel_valid(obj) and parallel_route(obj,d)
            elif field=='finals':
                check_finals(obj,n,promoted,rest); supported=up_ok
            else:
                # The companion parallel route must actually be present in
                # the staged definition, never just proposed or rejected.
                actual_par=new.get('parallel_level')
                if actual_par:
                    route=parallel_valid(actual_par) and parallel_route(actual_par,d)
                else:
                    route=simple or d+1<prefix
                supported=check_playout(obj,n,relegated,rest,source) and route
            if SPORT_CAPS[field] not in source or not supported:
                actions[field]='NOT CONNECTED'
                notes.append(field+': reader or movement dependency not certified')
                continue
            existing=new.get(key)
            if existing is not None:
                if semantics(existing)!=semantics(obj):
                    actions[field]='MATCHING ERROR'
                    notes.append(field+': existing sporting definition differs; preserved')
                    continue
                actions[field]='ALREADY PRESENT'
            else:
                new[key]=copy.deepcopy(obj)
                actions[field]='READY'
            links[field]=True
        except (ValueError,KeyError,TypeError,IndexError) as exc:
            actions[field]='MATCHING ERROR';notes.append(field+': '+str(exc))
    return actions,links,notes


def native_selector(x):
    return x['comp']['team_number'],x['comp']['comp_id'],x['comp']['type']


def plan_native_movement(root,rows,leagues,calendar,windows,source):
    """The native counts are shared by the OG catalogue and CE.
    Write only a fully reviewed, balanced simple family. No special movement
    coupling (finals, playouts, pools, parallel groups, exchanges) is changed
    in the same family. This makes the two JSON replacements independent even
    if interrupted between files. No native records/IDs are created.
    """
    if 'ExpCe_LeagueDefinition(' not in source:
        return {},set()
    proposals={}
    for row in rows:
        # A family graph owns all of its coupled movement fields.
        if 'familyCompilerInput' in row:
            continue
        try:
            p=row['sportCompilerInput']; cp=row['calendarCompilerInput']
            if p.get('verification',{}).get('movement')!='V':
                continue
            need(p['schema']==1 and p['scope']=='REVIEWED_CE_SPORT_FIELDS' and
                 p['world']==row['world']=='2627' and p['identity']==row['technicalIdentity'] and
                 p['selector']==cp['selector'] and isinstance(p['sources']['movement'],str) and
                 bool(p['sources']['movement']), 'Native movement identity')
            # Validate the current DB and full selector before using the proposal.
            new=compile_row(root,row,leagues,calendar,windows)
            sel=selector(new)
            native=one(leagues['leagues'],lambda x:native_selector(x)==(sel[0],sel[1],0),'native family')
            d=sel[2]; n=native['divisions'][d]['teams']; m=p['fields']['movement']
            need(set(m)=={'promoted','relegated'} and integer(m['promoted'],0,min(15,n-1)) and
                 integer(m['relegated'],0,min(15,n-1)) and m['promoted']+m['relegated']<n,'Native movement count')
            proposals.setdefault((sel[0],sel[1],0),[]).append((d,m,row))
        except (ValueError,KeyError,TypeError,IndexError,AttributeError,OSError):
            continue
    replacements={}; changed=set()
    for family,items in proposals.items():
        native=one(leagues['leagues'],lambda x:native_selector(x)==family,'native family')
        ds=native['divisions']
        if not any(any(ds[d].get(k)!=m[k] for k in m) for d,m,_ in items):
            continue
        if not 1<=len(ds)<=16 or len(items)!=len(ds) or {d for d,_,_ in items}!=set(range(len(ds))):
            continue
        # A special transition must be handled as one sporting dependency
        # graph, not by altering the base counts independently.
        if any(set(row['sportCompilerInput']['fields'])-{'movement','matchOverride','tableOverride','squadLimits'} for _,_,row in items):
            continue
        if any(any(x.get(k) for k in ('finals','playout','parallel_level','pool','exchange','regional_exchange','ranked_playoff_definition'))
               for x in calendar['leagues'] if selector(x)[:2]==family[:2]):
            continue
        if any(x.get('promoted_po',0) or x.get('relegated_po',0) for x in ds):
            continue
        nx=copy.deepcopy(native)
        for d,m,_ in items:
            nx['divisions'][d].update(m)
        nd=nx['divisions']
        if nd[0]['promoted'] or nd[-1]['relegated'] or any(
                a['relegated']!=b['promoted'] for a,b in zip(nd,nd[1:])):
            continue
        replacements[family]=nx
        for d,m,row in items:
            if any(ds[d].get(k)!=m[k] for k in m):
                changed.add(row['row'])
    return replacements,changed



FAMILY_FIELDS = ('nationalPlayoff','regionalExchange','familyPlayout')


def family_id(c, comp, d):
    return ((c+1)<<24)|(comp<<16)|((d+1)<<8)|1


def compile_family_graph(root,row,native,calendar,source):
    """Compile a whole reviewed dependency graph into the SAME CE calendar.
    No publication of partial sporting paths or implicit geographic routes.
    The input is attached to a matrix row; identity does not depend on names.
    """
    packet=row['familyCompilerInput']
    k=packet['selector']; c,comp,d=k['country'],k['compId'],k['division']
    need(packet['schema']==1 and packet['scope']=='REVIEWED_CE_FAMILY_GRAPH' and
         packet['world']==row['world']=='2627' and packet['identity']==row['technicalIdentity'] and
         k==row['calendarCompilerInput']['selector'], 'Family packet identity mismatch')
    fields=packet['fields']; reviewed=packet['verification']; refs=packet['sources']
    need(set(fields)==set(FAMILY_FIELDS), 'Incomplete family graph packet')
    need(all(reviewed.get(x) in ('V','P','I','?') for x in FAMILY_FIELDS), 'Invalid family field status')
    actions={x:'NOT CONNECTED' if fields[x] is not None else 'NO DATA' for x in FAMILY_FIELDS}
    if not all(reviewed[x]=='V' and isinstance(refs.get(x),str) and refs[x].strip() for x in FAMILY_FIELDS):
        return {},actions,['Family graph not fully reviewed: '+', '.join(x for x in FAMILY_FIELDS if reviewed[x]!='V')]
    if not all(x in source for x in ('ExpCe_LoadLeaguePostseasons(', 'ExpCe_ValidatePostseasonLinks(',
                                     'regional_plan(', 'resolve_ranked_playoff(', 'playout_losers(')):
        return {},actions,['Missing CE family graph readers']
    divs=native['divisions']; nd=len(divs)
    need(native['id']==packet['identity']['id'] and native['comp']['team_number']==c and
         native['comp']['comp_id']==comp and native['comp']['type']==0 and 3<=nd<=16, 'Native family mismatch')
    rr=fields['regionalExchange']; pp=fields['nationalPlayoff']; pl=fields['familyPlayout']
    upper=rr['upper_groups']; lower=rr['lower_groups']; up=pp['upperDivision']
    need(integer(up,0,nd-2) and d in upper and isinstance(upper,list) and isinstance(lower,list) and
         bool(upper) and bool(lower) and all(integer(x,up+1,nd-1) for x in upper+lower) and
         len(set(upper+lower))==len(upper+lower) and set(upper+lower)==set(range(up+1,nd)),
         'Family group coverage mismatch')
    need(rr['routing_policy']=='UNIQUE' and set(rr)=={'upper_groups','lower_groups','routing_policy','routing'},
         'Unsupported regional routing policy')
    need(all(divs[x].get('promoted',0)>0 and divs[x].get('relegated',0)>0 for x in upper) and
         all(divs[x].get('promoted',0)>0 and divs[x].get('relegated',0)==0 for x in lower) and
         sum(divs[x]['relegated'] for x in upper)==sum(divs[x]['promoted'] for x in lower),
         'Unbalanced regional exchange')
    family={}
    for i in range(nd):
        old=one(calendar['leagues'],lambda x:selector(x)==(c,comp,i),'family calendar division')
        need(old['id']==native['id'],'Family calendar identity mismatch')
        family[i]=copy.deepcopy(old)
    par=family[up].get('parallel_level',{})
    need(set(par.get('groups',[]))==set(upper) and par.get('extra_promoted')==1 and
         all(divs[x]['promoted']==par.get('promoted_per_group') for x in upper) and
         divs[up]['relegated']==sum(divs[x]['promoted'] for x in upper)+1,
         'Higher parallel route mismatch')
    # Exact current TEAM identities and CE keys. Multi-file countries require
    # a verified native file adapter; never infer a slot from an ordinal of
    # an unverified second file.
    dbpath=(root/row['calendarCompilerInput']['nativeDbPath']).resolve()
    need(dbpath.parent==(root/'data_json/worlds/2627/teams').resolve(),'Invalid native DB path')
    db=read(dbpath); need(db['country']==c,'Family TEAM country mismatch')
    current={}
    for x in db['teams']:
        t=x['team']; i=t['league']
        if not integer(i,0,nd-1): continue
        need(t['country_number']==c and integer(t['team_ordinal'],0,255),'Unsupported native file/slot')
        key=f"{c}:{t['team_ordinal']+1}"
        need(key not in current,'Duplicate native CE key')
        current[key]=(x['uuid'],i)
    need(len(current)==sum(x['teams'] for x in divs) and
         all(sum(i==d for _,i in current.values())==divs[d]['teams'] for d in range(nd)),
         'Incomplete native family membership')
    routes=rr['routing']; need(isinstance(routes,list) and len(routes)==len(current),'Incomplete geographic route table')
    seen=set(); clean=[]
    for route in routes:
        key=route['club']
        need(set(route)=={'club','uuid','upper','lower'} and key in current and
             current[key][0]==route['uuid'] and key not in seen,'Route club identity mismatch')
        seen.add(key)
        for side,groups in (('upper',upper),('lower',lower)):
            g=route[side]
            need(isinstance(g,list) and bool(g) and len(set(g))==len(g) and set(g)<=set(groups),
                 'Invalid geographic destinations')
        clean.append({x:copy.deepcopy(route[x]) for x in ('club','upper','lower')})
    definition=pp['definition']; rd=definition['ranked_playoff']; pid=family_id(c,comp,0)+1
    need(definition['id']==pid and definition['country']==c and definition['type'] in (1,2) and
         definition.get('first_edition')=={'year':2026,'from_sources':True} and
         not definition.get('missing') and not definition.get('next_entrants') and
         rd['leagues']==[family_id(c,comp,x) for x in upper],
         'National playoff definition identity mismatch')
    phases=definition['phases']; modes=rd['phase_modes']; entries=rd['entry_by_rank']
    need(1<=len(phases)<=8 and len(modes)==len(phases) and integer(rd['rank_from'],2,127) and
         integer(rd['rank_to'],rd['rank_from'],127) and
         all(rd['rank_to']<divs[x]['teams'] for x in upper) and
         len(entries)==rd['rank_to']-rd['rank_from']+1 and
         all(integer(x,0,len(phases)-1) for x in entries) and rd['start_year_offset']==1,
         'Invalid ranked playoff qualification')
    wild=rd.get('wildcard'); need(wild is not None or pp.get('wildcardNotApplicable') is True,'Unresolved wildcard applicability'); joins=[entries.count(i)*len(upper) for i in range(len(phases))]
    if wild is not None:
        need(integer(wild.get('competition'),1,4294967295) and
             integer(wild['join_phase'],0,len(phases)-1) and
             integer(wild['eligible_from'],1,127) and
             integer(wild['eligible_to'],wild['eligible_from'],min(divs[x]['teams'] for x in upper)) and
             integer(wild['fallback_rank'],wild['eligible_from'],wild['eligible_to']),
             'Invalid or missing cup wildcard')
        cups=read(root/'data_json/worlds/2627/competitions/ce_competitions.json')['competitions']
        cup=one(cups,lambda x:x['id']==wild['competition'],'cup wildcard CE definition')
        need(cup['country']==c and cup['name']==pp['wildcardName'] and cup['type'] in (1,2) and
             not cup.get('missing') and cup['phases'][-1]['kind']=='KNOCKOUT','Cup wildcard identity/closure mismatch')
        joins[wild['join_phase']]+=1
    need(sum(joins)<=128,'Ranked playoff participant capacity')
    previous=0; group_previous=0; group_path=True; last=None
    for i,(ph,mode) in enumerate(zip(phases,modes)):
        n=previous+joins[i]; kind=mode['mode']; best=mode['best_previous']; m=ph['match']
        need(ph['kind']=='KNOCKOUT' and n>=2 and n%2==0 and
             integer(best,0,previous) and m['legs'] in (1,2) and
             all(integer(m[x],0,1) for x in ('extra_time','penalties','rank_tiebreak','away_goals')) and
             not m['away_goals'],'Ranked playoff phase arithmetic/rules')
        if kind=='GROUP_RESEED':
            gn=group_previous+entries.count(i)
            need(group_path and gn>=2 and gn%2==0 and n==gn*len(upper) and not best and
                 ph['pairing']=='LISTED' and ph['higher_home']==1 and m=={'legs':1,'extra_time':0,'penalties':0,'rank_tiebreak':1,'away_goals':0},
                 'Invalid group reseed phase')
            group_previous=gn//2
        elif kind=='JOIN_PLUS_BEST_POTS':
            need(joins[i]+best==n//2 and ph['pairing']=='POT_PAIRS' and ph['higher_home']==2 and
                 m=={'legs':2,'extra_time':0,'penalties':0,'rank_tiebreak':1,'away_goals':0},'Invalid national seeded phase')
            group_path=False
        else:
            need(kind=='GENERIC' and not joins[i] and not best and ph['pairing'] in ('DRAW','BRACKET') and
                 m['extra_time']==m['penalties']==1 and not m['rank_tiebreak'] and ph['higher_home'] in (1,2),
                 'Invalid final phase')
            group_path=False
        win=ph['window']; a=date.fromisoformat('2027-'+win['first']); b=date.fromisoformat('2027-'+win['last'])
        rest=win['rest']; days=win['weekdays'].split(',')
        need(integer(rest,1,14) and a<=b and b<=date(2027,6,30) and
             (last is None or (a-last).days>=rest) and (b-a).days>=rest*(m['legs']-1) and
             bool(days) and len(set(days))==len(days) and set(days)<=set(DAYS), 'Invalid reviewed postseason calendar')
        last=b; previous=n//2
    need(previous==1,'Postseason does not produce one winner')
    need(isinstance(pl,list) and len(pl)==len(upper) and {x['division'] for x in pl}==set(upper),
         'Missing regional playout phases')
    for item in pl:
        i=item['division']; obj=item['definition']
        need(check_playout(obj,divs[i]['teams'],divs[i]['relegated'],max(1,family[i]['min_rest_days']),source),
             'Missing multi-playout reader')
    # Reject divergent existing definitions. Only the already approved
    # provisional parallel winner rule is superseded by this reviewed graph.
    changes={}
    def put(i,key,value):
        old=family[i].get(key)
        need(old is None or semantics(old)==semantics(value),'Existing family field differs: '+key)
        if old is None:
            family[i][key]=copy.deepcopy(value);changes[(c,comp,i)]=family[i]
    put(0,'ranked_playoff_definition',definition)
    put(0,'regional_exchange',dict(rr,routing=clean))
    old_id=par.get('extra_winner_competition')
    need(old_id is None or old_id==pid,'Existing playoff winner link differs')
    if old_id is None:
        family[up]['parallel_level']=dict(par,extra_winner_competition=pid)
        changes[(c,comp,up)]=family[up]
    for item in pl: put(item['division'],'playout',item['definition'])
    actions['nationalPlayoff']='READY' if any((c,comp,i) in changes for i in (0,up)) else 'ALREADY PRESENT'
    actions['regionalExchange']='READY' if (c,comp,0) in changes else 'ALREADY PRESENT'
    actions['familyPlayout']='READY' if any((c,comp,i) in changes for i in upper) else 'ALREADY PRESENT'
    # Field statuses are calculated against their individual prior values.
    old0=one(calendar['leagues'],lambda x:selector(x)==(c,comp,0),'family root')
    actions['nationalPlayoff']='READY' if 'ranked_playoff_definition' not in old0 or old_id is None else 'ALREADY PRESENT'
    actions['regionalExchange']='READY' if 'regional_exchange' not in old0 else 'ALREADY PRESENT'
    actions['familyPlayout']='READY' if any('playout' not in one(calendar['leagues'],lambda x:selector(x)==(c,comp,i),'playout row') for i in upper) else 'ALREADY PRESENT'
    return changes,actions,['Atomic family graph: '+str(len(changes))+' changed calendar rows; runtime NOT TESTED']


def stage_family_graphs(root,rows,out,staged,native_before,native_staged,calendar,source):
    groups={}
    for row in rows:
        if 'familyCompilerInput' not in row:continue
        k=row['calendarCompilerInput']['selector']
        groups.setdefault((k['country'],k['compId']),[]).append(row)
    for (c,comp),items in groups.items():
        reports=[x for x in out if x['row'] in {r['row'] for r in items}]
        acts={k:'NOT CONNECTED' for k in FAMILY_FIELDS};notes=[];changes={}
        try:
            need(len(reports)==len(items) and all(x['status']!='BLOCKED' for x in reports),'Selected family row blocked')
            need(all(r['familyCompilerInput']['identity']==r['technicalIdentity'] and r['familyCompilerInput']['selector']==r['calendarCompilerInput']['selector'] for r in items),'Family packet identity mismatch')
            canonical=items[0]['familyCompilerInput']
            need(all(all(r['familyCompilerInput'][k]==canonical[k] for k in ('fields','verification','sources')) for r in items),
                 'Conflicting family packets')
            need(not any(k[:2]==(c,comp) for k in native_staged),'Concurrent native family count change')
            native=one(native_before['leagues'],lambda x:native_selector(x)==(c,comp,0),'family native league')
            work=copy.deepcopy(calendar)
            work['leagues']=[staged.get(selector(x),x) for x in work['leagues']]
            changes,acts,notes=compile_family_graph(root,items[0],native,work,source)
            staged.update(changes)
        except (ValueError,KeyError,TypeError,IndexError,AttributeError,OSError) as exc:
            acts={k:'MATCHING ERROR' for k in FAMILY_FIELDS};notes=[str(exc)]
        for report in reports:
            report['fieldActions'].update(acts)
            report['fieldActions']['finals']=acts['nationalPlayoff']
            report['fieldActions']['playout']=acts['familyPlayout']
            report['fieldActions']['movement']=acts['regionalExchange']
            report['fieldActions']['qualification']=acts['nationalPlayoff']
            report.setdefault('sportNotes',[]).extend(notes)
            if changes and report['status']!='BLOCKED':report['status']='READY'
            if all(v in ('READY','ALREADY PRESENT') for v in acts.values()):
                report.setdefault('sportLinks',{}).update({k:True for k in FAMILY_FIELDS})
                report['fieldActions']['movement']='READY' if changes else 'ALREADY PRESENT'
                report['fieldActions']['qualification']=acts['nationalPlayoff']


def publish(root, rows, apply=False, gate_fn=None, companion_fn=None, guard=None):
    """Stage every compatible row; publish verified independent JSON changes.
    A native movement family is atomic in leagues.json; the calendar writer
    only changes independent data when native counts change.
    """
    base = root / 'data_json/worlds/2627/competitions'
    path = base / 'league_calendar.json'
    original = path.read_bytes(); calendar = json.loads(original)
    native_path=base/'leagues.json'
    native_original=native_path.read_bytes(); native_before=json.loads(native_original)
    windows=read(base/'international_windows.json')
    out, seen, staged = [], set(), {}
    sport_source = ce_source(root)
    native_staged,native_changed=plan_native_movement(root,rows,native_before,calendar,windows,sport_source)
    leagues=copy.deepcopy(native_before)
    leagues['leagues']=[native_staged.get(native_selector(x),x) for x in leagues['leagues']]
    for row in rows:
        rid = row['row']
        try:
            new = compile_row(root,row,leagues,calendar,windows)
            sel = selector(new)
            need(sel not in seen,'Duplicate batch selector')
            seen.add(sel)
            old = one(calendar['leagues'],lambda x:selector(x)==sel,'calendar division')
            p = row['calendarCompilerInput']
            # Compare the exact reviewed fields, not the legacy research matrix.
            old_rules, new_rules = old.get('calendar_rules', {}), new['calendar_rules']
            native = one(leagues['leagues'], lambda x: x['id'] == new['id'] and
                         x['comp']['team_number'] == sel[0] and x['comp']['comp_id'] == sel[1], 'native league')
            sport_row=row
            if 'familyCompilerInput' in row and 'sportCompilerInput' in row:
                # Coupled movement/KO fields must be staged by the family compiler only.
                sport_row=copy.deepcopy(row)
                for key in ('movement','parallelLevel','finals','playout','qualification'):
                    sport_row['sportCompilerInput']['fields'].pop(key,None)
            sport_actions, sport_links, sport_notes = compile_sport(root,sport_row,new,native,calendar,sport_source)
            calendar_changed = old != new
            changed = calendar_changed or rid in native_changed
            if calendar_changed:
                staged[sel] = new
            if rid in native_changed:
                need(sport_actions.get('movement')=='ALREADY PRESENT','Native family movement not connected')
                sport_actions['movement']='READY'
            names = native.get('name', [])
            name_key = names[2*sel[2]] if len(names) > 2*sel[2] else ''
            def action(keys, a, b):
                return 'READY' if any(a.get(k) != b.get(k) for k in keys) else 'ALREADY PRESENT'
            fields = {
                'name': 'ALREADY PRESENT' if name_key else 'NO DATA',
                'identity': 'ALREADY PRESENT', 'participants': 'ALREADY PRESENT',
                'format': 'ALREADY PRESENT',
                'roundDates': action(('round_template',), old_rules, new_rules),
                'competitionDays': action(('weekday_weights','day_profile'), old_rules, new_rules),
                'july1': 'NOT APPLICABLE' if date.fromisoformat(p['firstMatch']) > date(2026,7,1) and
                    (row.get('operationalFields',row.get('fields',{})).get('july1')=='NA' or
                     row.get('pilotResearchAudit',{}).get('regularSeason',{}).get('noMatchesByJuly1') is True) else 'NO DATA',
                'calendar': action(('first_match','last_match','last_match_year_offset','match_weekdays',
                                    'extra_weekdays','breaks','international_breaks'), old, new),
                'seasonChange': 'NOT CONNECTED',
            }
            if 'READY' in (fields['roundDates'], fields['competitionDays']):
                fields['calendar'] = 'READY'
            # Aggregate status is conservative: a partially published regulation
            # or movement is not represented as full sporting closure.
            fields.update(sport_actions)
            if any(k in sport_actions for k in ('matchOverride','tableOverride','squadLimits')):
                # Subfields are not certification of every regulation.
                fields['regulation'] = 'MATCHING ERROR' if any(sport_actions.get(k)=='MATCHING ERROR' for k in ('matchOverride','tableOverride','squadLimits')) else 'NOT CONNECTED'
            if 'movement' in sport_actions and any(sport_actions.get(k) in ('NOT CONNECTED','MATCHING ERROR')
                                                  for k in ('parallelLevel','finals','playout','qualification')):
                fields['movement'] = 'MATCHING ERROR' if any(sport_actions.get(k)=='MATCHING ERROR' for k in ('parallelLevel','finals','playout')) else 'NOT CONNECTED'
            # Existing sporting objects are evidence of configuration only.
            # Do not equate their presence with correct sport or a connected route.
            facts = {'nativeNameKey': name_key, 'nativeClubCount': p['format']['teams'],
                     'nativeRounds': p['format']['rounds'],
                     'regularWindow': [p['firstMatch'],p['lastMatch']],
                     'openingBoundaryCandidate': str(date.fromisoformat(p['firstMatch'])-timedelta(days=1)),
                     'nativeMovement': {k:native['divisions'][sel[2]].get(k) for k in ('promoted','relegated')},
                     'configuredSport': {k: k in new for k in ('match_override','squad_limits','finals','playout','parallel_level')}}
            out.append({'row':rid,'selector':list(sel),'status':'READY' if changed else 'ALREADY_CURRENT',
                        'published':False,'fieldActions':fields,'facts':facts,
                        'sportLinks':sport_links,'sportNotes':sport_notes,
                        'limits':p['limits']+row.get('sportCompilerInput',{}).get('limits',[])})
        except (ValueError, KeyError, TypeError, IndexError, AttributeError, OSError) as exc:
            out.append({'row':rid,'status':'BLOCKED','published':False,'reason':str(exc),'fieldActions':{'identity':'MATCHING ERROR'}})
    stage_family_graphs(root,rows,out,staged,native_before,native_staged,calendar,sport_source)
    # Never publish a partial native family after a failed selected row.
    need(native_changed<={x['row'] for x in out if x['status']=='READY' and
                          x['fieldActions'].get('movement')=='READY'}, 'Native family batch validation failed')
    # Exact squad limits are a single global side table. Reject an invalid
    # requested profile or alias before any calendar, league or roster write.
    quota_rows={r['row']:r['sportCompilerInput'] for r in rows
                if 'squadLimits' in r.get('sportCompilerInput',{}).get('fields',{})}
    if quota_rows:
        try:
            for item in out:
                packet=quota_rows.get(item['row'])
                if packet and packet['verification'].get('squadLimits') in ('V','NA'):
                    need(item.get('fieldActions',{}).get('squadLimits') in
                         ('READY','ALREADY PRESENT','NOT APPLICABLE'),'squadLimits review not connected')
            final=dict(calendar,leagues=[staged.get(selector(r),r) for r in calendar['leagues']])
            if any('squad_limits' in r for r in final['leagues']):
                validate_catalog(leagues,final,read(base/'ce_competitions.json'))
        except (ValueError,KeyError,TypeError,OSError) as exc:
            for item in out:
                if item['status'] in ('READY','ALREADY_CURRENT'):
                    item.update(status='BLOCKED',published=False,reason=str(exc))
            return out
    if not (staged or native_staged):
        return out
    companions = {}
    if companion_fn is not None:
        ready_ids = {x['row'] for x in out if x['status'] == 'READY'}
        try:
            companions = companion_fn([r for r in rows if r['row'] in ready_ids])
        except (ValueError, KeyError, TypeError, OSError) as exc:
            for item in out:
                if item['status'] == 'READY':
                    item.update(status='BLOCKED', published=False, reason='ROSE: '+str(exc))
            return out
    if not apply:
        return out
    updates=[]
    if staged:
        updates.append((path,original,render_array_update(original,calendar,staged,selector)))
    if native_staged:
        updates.append((native_path,native_original,render_array_update(native_original,native_before,native_staged,native_selector)))
    for rel, data in companions.items():
        p = (root / rel).resolve()
        folders = {(base.parent / k).resolve() for k in ('teams', 'squad_extras')}
        if p.parent not in folders or p.suffix != '.json' or (p.parent.name == 'teams' and not p.is_file()):
            raise ValueError('invalid contextual TEAM/EXTRA path: '+str(rel))
        original_companion = p.read_bytes() if p.exists() else None
        if original_companion != data:
            updates.insert(0, (p, original_companion, data))
    if gate_fn is not None:
        # CE and verified roster files are tested together before any replacement.
        gate_ok, gate_msg = gate_fn({p.relative_to(base.parent.resolve()).as_posix(): new for p, _, new in updates})
        if not gate_ok:
            for item in out:
                if item['status']=='READY':
                    item.update(status='BLOCKED',published=False,reason='CE gate: '+str(gate_msg))
            return out
    replace_independent(updates, guard=guard)
    for item in out:
        if item['status']=='READY':
            item.update(status='PUBLISHED_FIELDS' if item.get('sportLinks') or item['row'] in native_changed else 'PUBLISHED_CALENDAR_FIELDS',published=True)
            item['fieldActions'] = {k: 'APPLIED' if v=='READY' else v for k,v in item['fieldActions'].items()}
    return out


def render_array_update(original,calendar,staged,select):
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
        obj,end=decoder.raw_decode(text,pos); sel=select(obj)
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
    expected=copy.deepcopy(calendar); expected['leagues']=[staged.get(select(x),x) for x in calendar['leagues']]
    need(result==expected,'JSON publication differs from staged changes')
    return data


def replace_independent(updates, *, guard=None):
    """Stage and validate all bytes before replacing any file.
    Each file is independently atomic. On ordinary IO failure, roll back
    files written by this invocation only if their bytes are still ours.
    A power failure between independent replacements cannot break a coupled
    movement: such plans are rejected above.
    """
    prepared=[]; written=[]
    def stage(path,data):
        fd,tmp=tempfile.mkstemp(prefix='.'+path.stem+'.',suffix='.tmp',dir=path.parent)
        try:
            with os.fdopen(fd,'wb') as fp:
                fp.write(data); fp.flush(); os.fsync(fp.fileno())
            if path.exists(): os.chmod(tmp,path.stat().st_mode)
            return tmp
        except BaseException:
            if os.path.exists(tmp): os.unlink(tmp)
            raise
    try:
        if guard is not None: guard()
        need(len({p.resolve() for p,_,_ in updates})==len(updates),'Duplicate publication target')
        def current(path): return path.read_bytes() if path.exists() else None
        for path,original,data in updates:
            prepared.append((path,original,data,stage(path,data)))
        if guard is not None: guard()
        for path,original,data,tmp in prepared:
            need(current(path)==original,'Definition changed concurrently; no publication: '+str(path))
        for path,original,data,tmp in prepared:
            need(current(path)==original,'Definition changed concurrently: '+str(path))
            os.replace(tmp,path); written.append((path,original,data))
            need(path.read_bytes()==data,'Definition readback mismatch: '+str(path))
    except BaseException:
        for path,original,data in reversed(written):
            need(path.read_bytes()==data,'Rollback stopped: concurrent definition change '+str(path))
            if original is None:
                path.unlink()
                continue
            tmp=stage(path,original)
            try:
                os.replace(tmp,path)
                need(path.read_bytes()==original,'Rollback readback mismatch: '+str(path))
            finally:
                if os.path.exists(tmp): os.unlink(tmp)
        raise
    finally:
        for path,original,data,tmp in prepared:
            if os.path.exists(tmp): os.unlink(tmp)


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
        preview=publish(root,[row,bad],False)
        assert preview[0]['status']=='READY' and preview[0]['fieldActions']['roundDates']=='READY' and pth.read_bytes()==before
        assert preview[1]['fieldActions']['identity']=='MATCHING ERROR'
        res=publish(root,[bad,row],True);assert res[0]['status']=='BLOCKED' and res[1]['published']
        assert res[1]['fieldActions']['roundDates']=='APPLIED' and res[1]['fieldActions']['identity']=='ALREADY PRESENT'
        got=read(pth);assert got['leagues'][1]==cal['leagues'][1] and got['leagues'][0]['parallel_level']==cal['leagues'][0]['parallel_level']
        assert got['leagues'][0]['calendar_rules']['min_return_gap']==2 and 'day_profile' not in got['leagues'][0]['calendar_rules']
        current=pth.read_bytes();again=publish(root,[row],True)[0]
        assert again['status']=='ALREADY_CURRENT' and again['fieldActions']['roundDates']=='ALREADY PRESENT' and pth.read_bytes()==current
        assert not list(base.glob('*.tmp'))
        # Use the actual runtime reader, including the static minima table.
        from squad_limit_profile import PROFILE_KEYS, reader_keys
        source=(Path(__file__).resolve().parents[2]/'sorgenti/src/expanded_ce_engine.c').read_text(encoding='utf-8')
        assert reader_keys(source)==PROFILE_KEYS
        sp=root/'sorgenti/src/expanded_ce_engine.c';sp.parent.mkdir(parents=True);sp.write_text(source,encoding='utf-8')
        dump(base/'ce_competitions.json',{'competitions':[{'id':123}]})
        quota=dict(max_foreign=3,max_over_age=255,min_young=0,home_nationality=20,young_age=20,over_age=255,
                   squad_min_young=4,squad_young_age=25,squad_min_junior=1,junior_age=21,bench_young_only=2,
                   strict_limits=1,young_birth_from=2005,young_birth_to=2008,young_red_relief=1,also=[123])
        q=copy.deepcopy(row)
        q['sportCompilerInput']={'schema':1,'world':'2627','identity':ident,'selector':row['calendarCompilerInput']['selector'],
              'scope':'REVIEWED_CE_SPORT_FIELDS','fields':{'squadLimits':quota},
              'verification':{'squadLimits':'V'},'sources':{'squadLimits':'fixture'}}
        for invalid in ({'also':[999]}, {'also':[123,123]}, {'extra_eu':3}, {'max_foreign':True}):
            bad=copy.deepcopy(q);bad['sportCompilerInput']['fields']['squadLimits'].update(invalid)
            result=publish(root,[bad],True)[0]
            assert result['status']=='BLOCKED' and pth.read_bytes()==current, result
        result=publish(root,[q],False)[0]
        assert result['fieldActions']['squadLimits']=='READY' and pth.read_bytes()==current, result
        result=publish(root,[q],True)[0]
        assert result['fieldActions']['squadLimits']=='APPLIED' and read(pth)['leagues'][0]['squad_limits']==quota, result
        current=pth.read_bytes()
        assert publish(root,[q],True)[0]['status']=='ALREADY_CURRENT'
        bad=copy.deepcopy(q);bad['sportCompilerInput']['fields']['squadLimits']['max_foreign']=2
        assert publish(root,[bad],True)[0]['status']=='BLOCKED' and pth.read_bytes()==current
        print('PASS matrix squad limits: 16 exact CE fields, aliases, preview, publication, no-op, five negative reviews')
    # Isolated sports compiler tests: actual CE field shape, no invented
    # participants or results, rejected conflicting definitions and missing routes.
    with TemporaryDirectory() as td:
        root=Path(td)
        native={'divisions':[{'teams':8,'promoted':0,'relegated':3},
                             {'teams':8,'promoted':3,'relegated':0}]}
        new={'team_number':1,'comp_id':2,'division':0,'min_rest_days':3}
        calendar={'leagues':[new]}
        ident={'world':'2627','category':'LEAGUE_DIVISION','id':'L','detail':'div1','country':'TST'}
        sel={'country':1,'compId':2,'division':0}
        po={'rank_hi':4,'rank_lo':7,'additional_pairs':[{'rank_hi':5,'rank_lo':6}],
            'relegated_total':3,'kind':'KNOCKOUT','pairing':'LISTED','higher_home':2,
            'match':{'legs':2,'extra_time':0,'penalties':0,'rank_tiebreak':1,'away_goals':0},
            'after_phase_end':{'phase':0,'days':[7,14]}}
        row={'world':'2627','technicalIdentity':ident,'calendarCompilerInput':{'selector':sel},
             'sportCompilerInput':{'schema':1,'world':'2627','identity':ident,'selector':sel,
             'scope':'REVIEWED_CE_SPORT_FIELDS','fields':{'movement':{'promoted':0,'relegated':3},'playout':po},
             'verification':{'movement':'V','playout':'V'},'sources':{'movement':'fixture','playout':'fixture'}}}
        src='ExpCe_LoadLeaguePlayouts( $.additional_pairs playout_losers('
        actions,links,_=compile_sport(root,row,new,native,calendar,src)
        assert actions=={'movement':'ALREADY PRESENT','playout':'READY'} and links['playout'] and new['playout']==po
        actions,_,_=compile_sport(root,row,new,native,calendar,src)
        assert actions['playout']=='ALREADY PRESENT'
        conflicting=copy.deepcopy(row);conflicting['sportCompilerInput']['fields']['playout']['additional_pairs'][0]['rank_hi']=4
        actions,_,_=compile_sport(root,conflicting,new,native,calendar,src)
        assert actions['playout']=='MATCHING ERROR' and new['playout']==po
        na=copy.deepcopy(row);na['sportCompilerInput']['verification']['playout']='NA'
        na['sportCompilerInput']['fields']['playout']=None
        actions,_,_=compile_sport(root,na,new,native,calendar,src)
        assert actions['playout']=='MATCHING ERROR'  # active definition contradicts NA
        absent=copy.deepcopy(new);del absent['playout']
        actions,links,_=compile_sport(root,na,absent,native,calendar,src)
        assert actions['playout']=='NOT APPLICABLE' and 'playout' not in links and 'playout' not in absent
        pending=copy.deepcopy(row);pending['sportCompilerInput']['verification']['playout']='P'
        actions,_,_=compile_sport(root,pending,new,native,calendar,src)
        assert actions['playout']=='NOT CONNECTED'
        actions,_,_=compile_sport(root,row,new,native,calendar,'ExpCe_LoadLeaguePlayouts(')
        assert actions['playout']=='NOT CONNECTED'
        # Fixed original mini-table: generic importer, idempotency, invalid order,
        # missing capability, and conflicting existing configuration.
        table={'tiebreak':['POINTS','H2H_POINTS','H2H_GROUP_GOAL_DIFF','GOAL_DIFF','GOALS_FOR','LOT'],
               'provenance':'VERIFIED'}
        tr=copy.deepcopy(row)
        tr['sportCompilerInput'].update(fields={'tableOverride':table},
                                        verification={'tableOverride':'V'},
                                        sources={'tableOverride':'fixture'})
        candidate=copy.deepcopy(new)
        cap='ExpCe_LoadLeagueTableOverrides( EXP_CE_TB_H2H_GROUP_GOAL_DIFF'
        acts,links,_=compile_sport(root,tr,candidate,native,calendar,cap)
        assert acts=={'tableOverride':'READY'} and links['tableOverride']
        assert candidate['table_override']==table
        assert compile_sport(root,tr,candidate,native,calendar,cap)[0]['tableOverride']=='ALREADY PRESENT'
        assert compile_sport(root,tr,copy.deepcopy(new),native,calendar,'ExpCe_LoadLeagueTableOverrides(')[0]['tableOverride']=='NOT CONNECTED'
        bad=copy.deepcopy(tr)
        bad['sportCompilerInput']['fields']['tableOverride']['tiebreak']=['POINTS','H2H_GROUP_GOAL_DIFF','LOT']
        assert compile_sport(root,bad,copy.deepcopy(new),native,calendar,cap)[0]['tableOverride']=='MATCHING ERROR'
        conflict=copy.deepcopy(tr)
        conflict['sportCompilerInput']['fields']['tableOverride']['tiebreak']=['POINTS','GOAL_DIFF','LOT']
        assert compile_sport(root,conflict,candidate,native,calendar,cap)[0]['tableOverride']=='MATCHING ERROR'
        assert candidate['table_override']==table
        native['divisions'][1]['promoted']=2
        actions,_,_=compile_sport(root,row,new,native,calendar,src)
        assert actions['movement']=='NOT CONNECTED' and actions['playout']=='NOT CONNECTED'
    # Full native-family publication and ordinary IO rollback, in a disposable
    # fixture only. The real DB, definitions and CAR are never touched here.
    with TemporaryDirectory() as td:
        from unittest.mock import patch
        root=Path(td);base=root/'data_json/worlds/2627/competitions';base.mkdir(parents=True)
        db=base.parent/'teams/TEST.json';db.parent.mkdir()
        (root/'sorgenti/src').mkdir(parents=True)
        (root/'sorgenti/src/expanded_ce_engine.c').write_text('ExpCe_LeagueDefinition(',encoding='utf-8')
        native={'leagues':[{'id':'L','comp':{'team_number':20,'comp_id':61,'type':0},
                'rounds':2,'divisions':[{'teams':4,'promoted':0,'relegated':1},
                                       {'teams':4,'promoted':1,'relegated':0}]}]}
        cal={'schema':1,'leagues':[{'id':'L','team_number':20,'comp_id':61,'division':d,
                                   'min_rest_days':3} for d in range(2)]}
        def dump(path,value):path.write_text(json.dumps(value,indent=2)+'\n',encoding='utf-8')
        np=base/'leagues.json';cp=base/'league_calendar.json'
        dump(np,native);dump(cp,cal);dump(base/'international_windows.json',{'windows':[]})
        dump(db,{'country':20,'teams':[{'uuid':f'{d}:{i}','team':{'country_number':20,'league':d}}
                 for d in range(2) for i in range(4)]})
        rows=[]
        for d in range(2):
            ident={'category':'LEAGUE_DIVISION','id':'L','detail':'div'+str(d+1),'country':'TST','world':'2627'}
            sel={'country':20,'compId':61,'division':d}
            packet={'schema':1,'scope':'VERIFIED_CALENDAR_FIELDS_ONLY_NOT_FULL_SPORTING_CLOSURE',
                    'world':'2627','identity':ident,'selector':sel,'nativeDbPath':str(db.relative_to(root)),
                    'participantUuids':[f'{d}:{i}' for i in range(4)],
                    'format':{'teams':4,'meetings':2,'rounds':6},'firstMatch':'2026-08-21',
                    'lastMatch':'2026-09-20','rounds':[{'date':s,'midweek':i==2} for i,s in enumerate(
                        ['2026-08-22','2026-08-29','2026-09-01','2026-09-05','2026-09-12','2026-09-19'])],
                    'weekdayWeights':{'ordinary':{'sampleMatches':4,'weights':{'SAT':3,'SUN':1}},
                                      'midweek':{'sampleMatches':2,'weights':{'TUE':2}}},
                    'localBreaks':[],'internationalBreaks':'','source':'fixture',
                    'verification':dict.fromkeys(REVIEW,'V'),'limits':[]}
            rows.append({'row':d+1,'world':'2627','technicalIdentity':ident,'calendarCompilerInput':packet,
                         'sportCompilerInput':{'schema':1,'scope':'REVIEWED_CE_SPORT_FIELDS','world':'2627',
                         'identity':ident,'selector':sel,'fields':{'movement':{'promoted':2 if d else 0,
                         'relegated':0 if d else 2}},'verification':{'movement':'V'},'sources':{'movement':'fixture'}}})
        nb,cb=np.read_bytes(),cp.read_bytes()
        partial=publish(root,rows[:1],False)
        assert partial[0]['fieldActions']['movement']=='NOT CONNECTED' and np.read_bytes()==nb
        preview=publish(root,rows,False)
        assert all(x['fieldActions']['movement']=='READY' for x in preview)
        assert np.read_bytes()==nb and cp.read_bytes()==cb
        original_replace=os.replace
        calls=[0]
        def fail_second(src,dst):
            calls[0]+=1
            if calls[0]==2:raise OSError('injected second replacement failure')
            return original_replace(src,dst)
        with patch('os.replace',side_effect=fail_second):
            try:publish(root,rows,True)
            except OSError:pass
            else:raise AssertionError('Injected failure not propagated')
        assert np.read_bytes()==nb and cp.read_bytes()==cb and not list(base.glob('*.tmp'))
        res=publish(root,rows,True)
        assert all(x['fieldActions']['movement']=='APPLIED' for x in res)
        assert read(np)['leagues'][0]['divisions']==[{'teams':4,'promoted':0,'relegated':2},
                                                    {'teams':4,'promoted':2,'relegated':0}]
        nb,cb=np.read_bytes(),cp.read_bytes()
        assert all(x['status']=='ALREADY_CURRENT' and x['fieldActions']['movement']=='ALREADY PRESENT'
                   for x in publish(root,rows,True))
        assert np.read_bytes()==nb and cp.read_bytes()==cb
    # A new overlay and existing TEAM are one rollback batch.
    with TemporaryDirectory() as td:
        root=Path(td);a=root/'TEAM.json';b=root/'EXTRA.json'
        a.write_bytes(b'old')
        def blocked():
            raise OSError('stale proof')
        try: replace_independent([(a,b'old',b'new'),(b,None,b'overlay')],guard=blocked)
        except OSError: pass
        else: raise AssertionError('stale publication accepted')
        assert a.read_bytes()==b'old' and not b.exists()
        replace_independent([(a,b'old',b'new'),(b,None,b'overlay')])
        assert a.read_bytes()==b'new' and b.read_bytes()==b'overlay'
    print('PASS definition_publish staged atomic write / no-op / identity mismatch / sport field guards / native family rollback')


if __name__ == '__main__':
    selftest()
