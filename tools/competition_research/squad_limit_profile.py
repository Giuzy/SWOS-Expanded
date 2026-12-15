"""Exact squad-nomination profiles consumed by ExpCe_LoadLeagueSquadLimits.

Shared by reviewed matrix field packets and explicit approval staging. No
translation from live, registration, citizenship or homegrown quotas.
"""
import re

# Exact profile vocabulary consumed by ExpCe_LoadLeagueSquadLimits.
# These are nomination limits, not citizenship, registration or live quota
# equivalents. Unsupported rules must not silently disappear in the CE loader.
_SQUAD_REQUIRED = {'max_foreign','max_over_age','min_young','home_nationality','young_age','over_age'}
_SQUAD_OPTIONAL = {'squad_min_young','squad_young_age','squad_min_junior','junior_age','bench_young_only','over_age_after_youth'}
_SQUAD_STRICT = {'strict_limits','young_red_relief'}
_SQUAD_YEARS = {'young_birth_from','young_birth_to'}


def validate_squad_limits(profile):
    if not isinstance(profile,dict):
        raise ValueError('squad_limits must be an object')
    unknown=set(profile)-_SQUAD_REQUIRED-_SQUAD_OPTIONAL-_SQUAD_STRICT-_SQUAD_YEARS-{'also'}
    if unknown:
        raise ValueError('unsupported squad_limits fields: '+','.join(sorted(unknown)))
    if not _SQUAD_REQUIRED <= set(profile):
        raise ValueError('missing squad_limits fields: '+','.join(sorted(_SQUAD_REQUIRED-set(profile))))
    for k,v in profile.items():
        if k=='also':
            if (not isinstance(v,list) or any(type(i) is not int or not 1<=i<=0xffffffff for i in v)
                    or len(set(v))!=len(v)):
                raise ValueError('invalid squad_limits also competition IDs')
            continue
        lo,hi=(1900,2200) if k in _SQUAD_YEARS else (0,1) if k in _SQUAD_STRICT else (0,255)
        if k=='min_young':hi=11
        if k in ('squad_min_young','squad_min_junior'):hi=26
        if k=='bench_young_only':hi=15
        if type(v) is not int or not lo<=v<=hi:
            raise ValueError('invalid squad_limits field: '+k)
    first,last=profile.get('young_birth_from'),profile.get('young_birth_to')
    if first is not None and last is not None and first>last:
        raise ValueError('invalid youth birth-year interval')
    if (first is not None or last is not None or profile.get('young_red_relief')) and profile.get('strict_limits')!=1:
        raise ValueError('birth-year or dismissal relief requires strict_limits')
    return profile



def league_id(target):
    """Same stable ID as ExpCe_LeagueCompetitionId; no name-based binding."""
    c,comp,d=target
    if any(type(v) is not int or not 0<=v<=hi for v,hi in zip(target,(254,255,15))):
        raise ValueError('invalid squad_limits league selector')
    return ((c+1)<<24)|(comp<<16)|((d+1)<<8)|1


PROFILE_KEYS=_SQUAD_REQUIRED|_SQUAD_OPTIONAL|_SQUAD_STRICT|_SQUAD_YEARS|{'also'}


def reader_keys(source):
    body=re.search(r'int ExpCe_LoadLeagueSquadLimits\([^;{}]*\)\s*\{(.*?)\nint ExpCe_SquadLimits\(',source,re.S)
    if body is None:return set()
    minima=re.search(r's_squad_minima\[\d+\]\s*=\s*\{([^}]+)\}',source)
    paths=set(re.findall(r'"\$\.([a-z_]+)"',body[1]+(minima[1] if minima else '')))
    return paths-{'leagues','squad_limits','team_number','comp_id','division'}


def reader_supports(source,profile):
    return set(profile)<=reader_keys(source)


def validate_catalog(leagues,calendar,definitions):
    """The CE side table is bounded and first-match wins; disallow collisions."""
    native={league_id((r['comp']['team_number'],r['comp']['comp_id'],d))
            for r in leagues['leagues'] if r['comp']['type']==0 and 0<=r['comp']['team_number']<=254
            for d in range(len(r['divisions']))}
    known=native|{d['id'] for d in definitions['competitions']}
    seen=set()
    for r in calendar['leagues']:
        if 'squad_limits' not in r:continue
        target=league_id((r.get('team_number'),r.get('comp_id'),r.get('division')))
        profile=validate_squad_limits(r['squad_limits'])
        if target not in native:raise ValueError('squad_limits target is not a native league: '+str(target))
        for ident in [target]+profile.get('also',[]):
            if ident not in known:raise ValueError('unknown squad_limits competition ID: '+str(ident))
            if ident in seen:raise ValueError('duplicate squad_limits competition ID: '+str(ident))
            seen.add(ident)
    if len(seen)>64:raise ValueError('squad_limits CE side table exceeds 64 profiles/aliases')
    return len(seen)
