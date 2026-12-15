"""Shape-based legacy dossier intake. No country or competition-name branches.

Only typed, edition-scoped claims enter the existing audit vocabulary. A
collection key or a count is not a native identity, nor proof of playable scope.
"""
from copy import deepcopy
from collections import Counter
import re
import unicodedata

from normalize import MATCH_LIMIT_ALIASES, match_limit_values

FIELDS = ('name','identity','participants','format','regulation','movement',
          'qualification','july1','roundDates','competitionDays','evolution','seasonChange')
STATES = {'V','P','I','NA','?'}
CATEGORIES = {'LEAGUE_DIVISION','NATIONAL_CUP','LEAGUE_CUP',
              'SUPERCUP_OR_INTERCONTINENTAL','PROMOTION_PLAYOFF','REGIONAL_STATE_LEAGUE',
              'REGIONAL_SELECTION_TOURNAMENT'}
COLLECTIONS = ('pyramid','leagues','cups')
SCHEMA = 'SWOS_DOMESTIC_COMPETITION_CANDIDATES_1'


def norm(value):
    return ' '.join(unicodedata.normalize('NFKC',value).casefold().split())


def urls(value):
    if isinstance(value,dict):
        for v in value.values():
            yield from urls(v)
    elif isinstance(value,list):
        for v in value:
            yield from urls(v)
    elif isinstance(value,str) and value.startswith(('https://','http://')) and not any(c.isspace() for c in value):
        yield value


def edition(record, block):
    """No season inferred from a publication date, historical score or URL."""
    values=[]
    for obj in (record,block):
        for key in ('edition','season'):
            v=obj.get(key)
            if type(v) is int:
                v=str(v)
            if v in ('2026','2026/27','2026-27'):
                values.append(v.replace('-','/'))
            elif v is not None:
                return '?'
    if values:
        return values[0] if len(set(values))==1 else '?'
    # Explicit fixture windows in one calendar year are edition evidence only
    # when the source explicitly states a calendar-year edition elsewhere.
    return '?'


def assessment(block,label,record):
    """Accept an exact key within the same block, never pair lists by order."""
    out=[]
    explicit=record.get('fields')
    if isinstance(explicit,dict):
        out.append(explicit)
    for k in ('matrix','candidateMatrix','researchMatrix'):
        m=block.get(k)
        if not isinstance(m,dict):
            continue
        rows=m.get('rows',m)
        if isinstance(rows,dict):
            keys=[x for x in (record.get('matrixKey'),record.get('name'),label) if isinstance(x,str)]
            hits={x:rows[x] for x in keys if x in rows}
            if len(hits)!=1:
                continue
            v=next(iter(hits.values()))
            fields=m.get('fields',block.get('matrixFields'))
            if isinstance(v,list) and isinstance(fields,list) and len(v)==len(fields) and len(set(fields))==len(fields):
                out.append(dict(zip(fields,v)))
            elif isinstance(v,dict) and isinstance(v.get('fields'),dict):
                out.append(v['fields'])
        elif isinstance(rows,list):
            matches=[x for x in rows if isinstance(x,dict) and
                     ((type(record.get('matrixRow')) is int and x.get('row')==record['matrixRow']) or
                      (isinstance(record.get('name'),str) and (x.get('name') or x.get('competition'))==record['name']))]
            if len(matches)==1 and isinstance(matches[0].get('fields'),dict):
                out.append(matches[0]['fields'])
    fields={}
    for k in FIELDS:
        vals={x[k] for x in out if isinstance(x.get(k),str) and x[k] in STATES}
        if len(vals)==1:
            fields[k]=vals.pop()
        elif vals:
            fields[k]='?'
    return fields


def put(obj,key,value):
    if key not in obj:
        obj[key]=deepcopy(value)
    elif obj[key]!=value:
        raise ValueError('Conflicting structured field: '+key)


def typed(record):
    """Normalize structural facts, preserving distinctions and unknown rules."""
    values={}
    fmt={}
    if isinstance(record.get('format'),dict):
        fmt=deepcopy(record['format'])
    elif isinstance(record.get('format'),str):
        fmt['description']=record['format']
    for k in ('clubs','teams','nominalTeams','clubsNominal','clubsTotal','nationalClubs',
              'rounds','regularRounds','groups','groupSizes','finalGroups','groupSize',
              'byePerRound','meetings','legs','nominalMatches','nominalFixtures',
              'regularPerShortTournament','shortTournaments','stages','phases','regular'):
        v=record.get(k)
        if type(v) is int and v>=0 or isinstance(v,(dict,list)):
            put(fmt,{'clubs':'teams','clubsNominal':'nominalTeams','clubsTotal':'totalTeams'}.get(k,k),v)
    if fmt:
        values['format']=fmt
    part=record.get('participants')
    if isinstance(part,list) and part and all(isinstance(x,str) and x.strip() for x in part):
        values['participants']={'names':deepcopy(part)}
    elif isinstance(part,dict):
        values['participants']=deepcopy(part)
    elif type(part) is int and part>0:
        values['participants']={'count':part}
    for k in ('entry','participantsByTier','distribution'):
        if isinstance(record.get(k),dict):
            put(values.setdefault('participants',{}),k,record[k])
    reg={}
    for key in ('regulation','matchRules','rules'):
        src=record.get(key)
        if not isinstance(src,dict):
            continue
        match=src.get('match',src)
        if not isinstance(match,dict):
            continue
        recognized={n for names in MATCH_LIMIT_ALIASES.values() for n in names}
        selected={k:v for k,v in match.items() if k in recognized}
        if selected:
            safe,gaps=match_limit_values(selected)
            if not gaps:
                for k,v in safe.items():
                    put(reg.setdefault('match',{}),k,v)
        # Preserve unsupported fields explicitly; never simplify a regulation.
        rest={k:v for k,v in match.items() if k not in recognized}
        if rest:
            reg.setdefault('unmappedRules',{})[key]=deepcopy(rest)
        if selected and gaps:
            reg.setdefault('unmappedRules',{})[key+'Conflict']=deepcopy(selected)
        if match is not src:
            other={k:v for k,v in src.items() if k!='match'}
            if other:
                reg.setdefault('unmappedRules',{})[key+'Other']=deepcopy(other)
    if reg:
        values['regulation']=reg
    movement={}
    if isinstance(record.get('movement'),dict):
        movement=deepcopy(record['movement'])
    for k,dest in (('up','promoted'),('down','relegated'),('promoted','promoted'),('relegated','relegated')):
        if type(record.get(k)) is int and record[k]>=0:
            put(movement,dest,record[k])
    for k in ('upPath','downCriteria','downCriterion','promotion','relegation','up2026','down2026'):
        if k in record:
            put(movement,k,record[k])
    if movement:
        values['movement']=movement
    if isinstance(record.get('qualification'),(str,dict,list)):
        values['qualification']=deepcopy(record['qualification'])
    dates={}
    for k in ('baseDates','roundDates','phase2Dates','firstMatch','lastMatch','start','dateAnnounced','announcedStart'):
        v=record.get(k)
        if isinstance(v,(str,list,dict)):
            dates[k]=deepcopy(v)
    if dates:
        values['roundDates']=dates
    if isinstance(record.get('competitionDays'),(dict,list,str)):
        values['competitionDays']=deepcopy(record['competitionDays'])
    # Do not import generic scores, winners or post-cutoff fixture membership.
    # Their original source is preserved at the source locator.
    return values


def category(record,collection):
    cat=record.get('category')
    if cat in CATEGORIES:
        return cat
    if collection=='leagues' or (collection=='pyramid' and type(record.get('level')) is int):
        return 'LEAGUE_DIVISION'
    return 'UNRESOLVED'


def bind(record,cat,rows,season):
    # A source matrix row is an explicit crosswalk; a label is not.
    if season=='?':
        return None
    explicit=record.get('matrixRow')
    name=record.get('name')
    if type(explicit) is int:
        hits=[r for r in rows if r['row']==explicit]
    elif isinstance(name,str) and name.strip():
        hits=[r for r in rows if isinstance(r.get('name'),str) and norm(r['name'])==norm(name)]
    else:
        return None
    hits=[r for r in hits if r['technicalIdentity'].get('category') in CATEGORIES and
          (cat=='UNRESOLVED' or r['technicalIdentity']['category']==cat)]
    return hits[0] if len(hits)==1 else None


def discover(country,dossier,rows,covered=()):
    """The same adapters run for every country. Explicit old crosswalks are optional."""
    if dossier.get('schema')!=SCHEMA:
        return {}
    if dossier.get('country')!=country or dossier.get('world')!='2627':
        raise ValueError('Legacy dossier scope mismatch')
    if any(r.get('world')!='2627' or r['technicalIdentity'].get('country')!=country for r in rows):
        raise ValueError('Legacy matrix scope mismatch')
    from verified_inputs import value_digest
    output={}
    for block_key,block in dossier.items():
        if not isinstance(block,dict) or block.get('world','2627')!='2627' or block.get('country',country)!=country:
            continue
        for collection in COLLECTIONS:
            group=block.get(collection)
            if isinstance(group,list):
                items=enumerate(group)
            elif isinstance(group,dict):
                items=group.items()
            else:
                continue
            for key,record in items:
                path=[block_key,collection,key]
                if not isinstance(record,dict) or any(p[:len(path)]==path for p in covered):
                    continue
                try:
                    values=typed(record)
                except ValueError as exc:
                    values={}
                    conflict=str(exc)
                else:
                    conflict=None
                if not values and not conflict:
                    continue
                label=record.get('name') or (key if isinstance(key,str) else None)
                if not isinstance(label,str) or not label.strip():
                    continue
                source=set(urls(record.get('source')))|set(urls(record.get('sources')))|set(urls(record.get('ruleSource')))
                # Block-level URLs are leads, not proof for every individual field.
                leads=set(urls(block.get('sources')))|set(urls(block.get('sourceLeads')))
                season=edition(record,block)
                cat=category(record,collection)
                row=bind(record,cat,rows,season)
                if row:
                    cat=row['technicalIdentity']['category']
                original=assessment(block,str(key),record)
                fields=dict.fromkeys(FIELDS,'?')
                fields.update({k:'P' for k in values if k in fields})
                fields.update(original)
                # A scope inventory or a nominal label is not reviewed identity.
                fields['identity']='P' if row else '?'
                if fields['name']=='?':
                    fields['name']='P'
                target='legacy:'+ '/'.join(str(k).replace('~','~0').replace('/','~1') for k in path)
                audit={'name':row['name'] if row else label,'country':country,'world':'2627',
                       'season':season,'category':cat,'scope':'RESEARCH_ONLY_NOT_RUNTIME_OR_JULY1_MEMBERSHIP',
                       'legacyConversionId':target,'fields':fields,'legacySourcePointers':{
                           'record':{'path':path,'sha256':value_digest(record)}},
                       'sources':sorted(source),'legacySourceLeads':sorted(leads),
                       'legacySourceAssessment':original,'legacySourceLabel':label,
                       'legacyBindingStatus':'EXACT_ROW_RESEARCH_ONLY' if row else 'SCOPE_EDITION_OR_IDENTITY_REVIEW'}
                audit.update(values)
                if conflict:
                    audit['legacyConversionConflict']=conflict
                output[target]=(row['row'] if row else None,audit)
    # Multiple snapshots must not compete to replace a single reviewed row.
    claims=Counter(rid for rid,_ in output.values() if rid is not None)
    for key,(rid,audit) in list(output.items()):
        if rid is not None and claims[rid]>1:
            audit['legacyBindingStatus']='MULTIPLE_SOURCE_RECORDS_RECONCILE'
            output[key]=(None,audit)
    return output


def selftest():
    from copy import deepcopy
    for cc in ('AAA','BBB'):
        row={'row':1,'name':'Example League','world':'2627',
             'technicalIdentity':{'country':cc,'category':'LEAGUE_DIVISION'}}
        source={'schema':SCHEMA,'country':cc,'world':'2627',
                'research':{'edition':2026,'leagues':[{'name':'Example League','participants':['A','B'],
                    'regular':{'rounds':2,'legs':2},'rules':{'bench':7,'substitutions':5,'windows':3},
                    'source':'https://example.org/rules'}],
                    'cups':{'Cup':{'clubs':8,'format':'knockout','source':'https://example.org/cup'}}}}
        before=deepcopy(source)
        result=discover(cc,source,[row])
        assert source==before and len(result)==2
        rid,a=next(v for v in result.values() if v[0]==1)
        assert a['format']['regular']['rounds']==2 and a['regulation']['match']=={'bench':7,'subs':5,'windows':3}
        assert a['participants']['names']==['A','B'] and a['fields']['regulation']=='P'
        assert a['fields']['identity']=='P'
        assert discover(cc,source,[row])==result
        assert discover(cc,source,[row],covered=[['research','leagues',0,'regular']]).keys()=={'legacy:research/cups/Cup'}
        source['research']['edition']=2025
        assert all(rid is None for rid,_ in discover(cc,source,[row]).values())
        try:
            discover('ZZZ',source,[row])
        except ValueError:
            pass
        else:
            raise AssertionError('foreign dossier accepted')
    print('PASS general legacy dossier shape adapter: two countries, list/map, exact identity, edition and repeat')
