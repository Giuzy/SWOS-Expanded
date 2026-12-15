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
SCHEMAS = {SCHEMA, 'COMPETITION_RESEARCH_CANDIDATE', 'SWOS_COMPETITION_CANDIDATE_RESEARCH_V1'}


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
    if isinstance(record.get('roundDates'),dict):
        # Do not wrap an already structured calendar in another roundDates key.
        values['roundDates']=deepcopy(record['roundDates'])
    if isinstance(record.get('regulation'),dict):
        # The operational adapter needs all rules, including discipline and squad limits.
        values['regulation']=deepcopy(record['regulation'])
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
    if dossier.get('schema') not in SCHEMAS:
        return {}
    if dossier.get('country')!=country or dossier.get('world','2627')!='2627':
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
                if not (original.get('identity')=='V' and original.get('name')=='V' and
                        source and season!='?' and isinstance(record.get('name'),str) and cat in CATEGORIES):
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
                # Preserve structured executable evidence, not prose-derived defaults.
                for field in ('calendar','table','draw','july1','evolution','seasonChange'):
                    if isinstance(record.get(field),dict):
                        audit[field]=deepcopy(record[field])
                for key in ('calendarCompilerInput','sportCompilerInput','familyCompilerInput'):
                    if isinstance(record.get(key),dict):
                        audit[key]=deepcopy(record[key])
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


# Operational projection. Source facts are never written to a second store.
# This function feeds the EXISTING league and competition compilers. It must
# not generate sports decisions, infer a historical result, or allocate IDs.
def _need(condition, reason):
    if not condition:
        raise ValueError(reason)


def _refs(audit, field):
    """Field V + source witness; a TXT V can close only its own complete value."""
    state=(audit.get('fields') or {}).get(field)
    refs=[]
    for a in audit.get('gapAnswerEvidence',[]):
        if a.get('field')==field and a.get('state')=='V' and a.get('value')==audit.get(field):
            refs.extend(a['sources'])
    if state=='V':
        refs.extend({'url':u,'ref':'pilotResearchAudit:'+field} for u in urls(audit.get('sources')))
    return [s for s in refs if isinstance(s,dict) and any(isinstance(s.get(k),str) and s[k].strip() for k in ('url','ref'))]


def _country_number(root, cc):
    import json
    base=root/'data_json/worlds/2627/competitions'
    manifest=json.loads((base/'team_files.json').read_text(encoding='utf-8-sig'))
    own=[x['number'] for x in manifest['files'] if x.get('fifa')==cc and 'country' not in x]
    if len(own)==1:
        return own[0]
    _need(not own,'ambiguous country manifest')
    mapping=json.loads((root/'docs/NATIONAL_ROSTER_SOURCE_MAP_2627.json').read_text(encoding='utf-8-sig'))['records']
    matches=[r['source']['team_file'] for r in mapping if r['fifa']==cc]
    _need(len(matches)==1 and sum(r['source']['team_file']==matches[0] for r in mapping)==1,
          'country has no unique native club file')
    return matches[0]


def _members(root, cc, part, expected=None, *, coverage=None):
    """Exact scoped names or UUIDs, never truncated names or fuzzy matches.

    Explicit first-edition participation is separately verified by the source
    field. This reader cannot create clubs or infer that a pool club qualifies.
    The existing roster preflight still verifies all selected club records.
    coverage is diagnostic only: missing names are retained, never published.
    """
    import json
    from roster_dependencies import NativeRosters
    n=_country_number(root,cc)
    _need(isinstance(part,dict),'participants: structured membership missing')
    rows=part.get('entrants',part.get('names',part.get('participantNames')))
    if rows is None and isinstance(part.get('participantUuids'),list):
        rows=[{'uuid':u} for u in part['participantUuids']]
    _need(isinstance(rows,list) and rows,'participants: explicit club list missing')
    idx=NativeRosters(root/'data_json/worlds/2627')
    local={}
    for key,rec in idx.by_key.items():
        t=rec['team']
        if not key.startswith('club:') or idx.logical_country.get(t['country_number'],t['country_number'])!=n:
            continue
        if idx.resolve(key)!=key:
            continue
        logical=idx.ce_key(key)
        _need(logical not in local,'participants: ambiguous logical club slot '+logical)
        local[logical]=rec
    # Exact historical research-to-native crosswalks are already available in
    # some dossiers. Resolve by UUID and raw country/ordinal, not display-name
    # similarity, and re-check the live TEAM before using a single binding.
    bindings=part.get('nativeBindings')
    if bindings is not None:
        scope=part.get('nativeBindingsScope')
        _need(scope in (None,'EXPLICIT_SOURCE_GROUPS'),'participants: invalid crosswalk scope')
        partial=scope=='EXPLICIT_SOURCE_GROUPS'
        _need(isinstance(bindings,list) and (0<len(bindings)<=len(rows) if partial else len(bindings)==len(rows))
              and all(isinstance(r,str) for r in rows),'participants: invalid explicit binding coverage')
        by_label={}
        for b in bindings:
            _need(isinstance(b,dict) and b.get('status')=='TEAM_EXTRA_JOIN_VERIFIED_NOT_RUNTIME_CE'
                  and isinstance(b.get('club'),str) and isinstance(b.get('uuid'),str)
                  and b.get('country')==n and type(b.get('teamOrdinal')) is int
                  and b['teamOrdinal']>=0 and b['club'] not in by_label,
                  'participants: invalid reviewed native crosswalk')
            key='club:%d:%d'%(b['country'],b['teamOrdinal']+1)
            rec=local.get(key)
            _need(rec is not None and rec['uuid']==b['uuid']
                  and rec['team'].get('team_name')==b.get('nativeName'),
                  'participants: native binding changed '+b['club'])
            by_label[b['club']]={'uuid':b['uuid'],'club':key[5:]}
        _need(set(by_label)<=set(rows) if partial else set(by_label)==set(rows),
              'participants: native crosswalk label mismatch')
        rows=[by_label.get(label,label) for label in rows]
    # A verified catalogue association names the real club even if TEAM has
    # a packed/truncated display label. It is not a sporting membership claim.
    # Preserve the explicit historical crosswalk above and check current raw
    # identity, UUID, country and the same logical CE slot before using it.
    import country_operational
    catalogue = country_operational.catalogue_bindings(root,cc)
    names = {}
    for packet in catalogue.values():
        ident=packet['identity']
        val=packet['fields']['identity']['value']
        label=norm(ident['name'])
        names.setdefault(label,[]).append(val)
    result=[]
    for raw in rows:
        item={'name':raw} if isinstance(raw,str) else raw
        _need(isinstance(item,dict) and set(item)<={'name','uuid','club','join_phase','group','source'},
              'participants: unsupported entrant structure')
        uid,name,key=item.get('uuid'),item.get('name'),item.get('club')
        _need(uid or name or key,'participants: missing club identity')
        matches=[(k,r) for k,r in local.items()
                 if (uid is None or uid==r['uuid']) and
                 (name is None or isinstance(name,str) and norm(name)==norm(r['team'].get('team_name',''))) and
                 (key is None or k=='club:'+key)]
        # Never choose between direct names and a catalogue association that
        # disagrees, even if the native display name alone seems unambiguous.
        if isinstance(name,str) and norm(name) in names:
            vals=names[norm(name)]
            _need(len(vals)==1,'participants: ambiguous matrix catalogue name '+name)
            value=vals[0]
            raw_key='club:'+value['stableClub']
            current=idx.by_key.get(raw_key)
            _need(current is not None and current['uuid']==value['uuid']
                  and idx.resolve(raw_key)==raw_key,
                  'participants: stale matrix catalogue binding '+name)
            logical=idx.ce_key(raw_key)
            _need(local.get(logical) is current and
                  (uid is None or uid==current['uuid']) and
                  (key is None or logical=='club:'+key),
                  'participants: matrix catalogue scope or identity conflict '+name)
            _need(not matches or all(k==logical for k,_ in matches),
                  'participants: native name conflicts with matrix catalogue '+name)
            matches=[(logical,current)]
        if coverage is not None and len(matches)!=1:
            coverage.append(str(name or uid or key))
            continue
        _need(len(matches)==1,'participants: missing or ambiguous '+str(name or uid or key))
        k,rec=matches[0]
        entry={'club':k[5:],'source':'VERIFIED'}
        for field in ('join_phase','group'):
            if field in item:
                _need(type(item[field]) is int and item[field]>=(0 if field=='join_phase' else 1),
                      'participants: invalid '+field)
                entry[field]=item[field]
        result.append((entry,rec))
    _need(len({e['club'] for e,_ in result})==len(result) and
          len({r['uuid'] for _,r in result})==len(result),'participants: duplicate identities')
    declared=part.get('count',part.get('officialClubCount',expected))
    _need(type(declared) is int and declared==len(rows) and
          (expected is None or expected==declared),'participants: incomplete or conflicting count')
    if coverage is None:
        _need(declared==len(result),'participants: incomplete or conflicting count')
    return n,result


def _match(audit, full=True):
    from normalize import match_limit_values
    reg=audit.get('regulation') or {}
    _need(isinstance(reg,dict) and isinstance(reg.get('match'),dict),'regulation: complete match rules missing')
    m=deepcopy(reg['match'])
    discipline=m.pop('discipline',None)
    m.pop('provenance',None)
    limits=('bench','subs','windows','halftime_free','et_extra_subs','et_extra_windows')
    values,gaps=match_limit_values(m,required=limits)
    _need(not gaps,'regulation: '+'; '.join(gaps))
    if full:
        _need(type(discipline) is int and discipline in (0,1),'regulation: discipline unknown')
        values['discipline']=discipline
    values['provenance']='VERIFIED'
    return values


def _calendar_year(value):
    from datetime import date
    _need(isinstance(value,str),'calendar: exact date missing')
    return date.fromisoformat(value)


def table_stage_shape(phase, membership=None):
    """Translate a sourced table's dimensions to the existing CE TABLE core.
    Counts/rounds are arithmetic, never guessed sporting rules.
    Unequal initial groups require explicit group membership (LISTED).
    """
    phase=deepcopy(phase)
    sizes=phase.get('groups')
    if isinstance(sizes,list):
        _need(sizes and all(type(n) is int and n>=2 for n in sizes),'format: invalid group sizes')
        _need(isinstance(membership,list) and all(isinstance(e,dict) and type(e.get('group')) is int
              for e in membership),'format: group membership required for listed unequal groups')
        counts=Counter(e['group'] for e in membership)
        _need(set(counts)==set(range(1,len(sizes)+1)) and sorted(counts.values())==sorted(sizes),
              'format: group size/membership mismatch')
        _need(phase.get('pairing','LISTED')=='LISTED','format: group sizes require explicit listed groups')
        phase['groups']=len(sizes)
        phase['pairing']='LISTED'
    else:
        _need(type(sizes) is int and sizes>=1,'format: exact group count missing')
        if sizes==1:
            phase.setdefault('pairing','LISTED')
        sizes=None
    n=phase.pop('teams',None)
    clubs=phase.pop('clubs',None)
    _need(n is None or clubs is None or n==clubs,'format: conflicting team count')
    n=clubs if n is None else n
    if n is not None:
        _need(type(n) is int and n>=2,'format: invalid team count')
        if sizes:
            _need(sum(sizes)==n,'format: team/group count mismatch')
        elif phase['groups']==1:
            sizes=[n]
        else:
            _need(n%phase['groups']==0,'format: unequal groups require explicit sizes')
            sizes=[n//phase['groups']]*phase['groups']
    rounds=phase.pop('rounds',None)
    matches=phase.pop('matches',None)
    meetings=phase.get('meetings')
    if sizes:
        cycle=max(v if v%2 else v-1 for v in sizes)
        if rounds is not None:
            _need(type(rounds) is int and rounds>0 and rounds%cycle==0,'format: inconsistent table rounds')
            derived=rounds//cycle
            _need(meetings is None or meetings==derived,'format: meetings/rounds mismatch')
            meetings=derived
        if matches is not None:
            _need(type(meetings) is int and type(matches) is int and matches==sum(v*(v-1)//2 for v in sizes)*meetings,
                  'format: inconsistent match count')
    else:
        _need(rounds is None and matches is None,'format: round arithmetic requires group sizes')
    _need(type(meetings) is int and 1<=meetings<=4,'format: exact meetings missing')
    phase['meetings']=meetings
    for alias in ('top','topPerGroup'):
        if alias in phase:
            q=phase.pop(alias)
            _need(type(q) is int and q>0 and (not sizes or q<=min(sizes)) and
                  ('qualify' not in phase or phase['qualify']==q),'format: conflicting qualification count')
            phase['qualify']=q
    return phase


def standard_cup_phases(audit):
    """Select the established one-match KO template from a compact source.
    Do not copy country-specific participants, rules or dates from a model.
    The same CE composer and writer consume the result as an explicit graph.
    """
    fmt=audit.get('format') or {}
    if (not isinstance(fmt,dict) or fmt.get('teams')!=2 or
            str(fmt.get('description','')).strip().casefold()!='single match'):
        return None
    _need(set(fmt)<={'teams','description','pairing','higher_home','matchRules','legs'},
          'format: additional single-match rules not normalized')
    _need(fmt.get('legs',1)==1 and fmt.get('pairing') in ('LISTED','DRAW','SEEDED'),
          'format: exact single-match pairing/host order missing')
    home=fmt.get('higher_home')
    _need(type(home) is int and home in (1,2),'format: exact single-match home order missing')
    from normalize import cup_phase_match
    match,gaps=cup_phase_match(1,fmt.get('matchRules'))
    _need(not gaps,'regulation: '+'; '.join(gaps))
    return [{'kind':'KNOCKOUT','pairing':fmt['pairing'],'higher_home':home,'match':match}]


def compact_mixed_phases(audit):
    """Compile the sourced arithmetic into actual CE stages, with only
    reviewed pairing, match and calendar parameters supplied by the source."""
    from gap_exchange import mixed_preliminary_shape
    fmt=audit.get('format') or {}
    shape=mixed_preliminary_shape(fmt.get('phaseDetails'))
    if shape is None:
        return None
    _need(_refs(audit,'format'),'mixed format: reviewed rules missing')
    rules=fmt.get('stageRules')
    stages=shape['stages']
    _need(isinstance(rules,list) and len(rules)==len(stages)+int(shape['thirdPlace']),
          'mixed format: exact per-stage pairing/match/calendar parameters missing')
    _need(fmt.get('teams')==shape['totalEntrants'],'mixed format: entrant total differs')
    part=audit.get('participants') or {}
    entries=part.get('entrants')
    _need(isinstance(entries,list) and len(entries)==shape['totalEntrants'] and
          all(isinstance(x,dict) and type(x.get('join_phase')) is int for x in entries),
          'mixed format: exact first-edition phase membership missing')
    expected={0:stages[0]['entrants'],1:stages[1]['entrants']}
    expected.update({n:s['new_entrants'] for n,s in enumerate(stages[2:],2) if s.get('new_entrants')})
    _need(Counter(x['join_phase'] for x in entries)==expected,'mixed format: phase entry counts differ')
    group=stages[1]
    grouped=[x.get('group') for x in entries if x['join_phase']==1]
    _need(all(type(g) is int for g in grouped) and Counter(grouped)=={g:3 for g in range(1,group['groups']+1)},
          'mixed format: triangular group membership differs')
    if any(isinstance(rule,dict) and 'tieRefs' in rule for rule in rules):
        rules=bind_mixed_slots(audit,shape,rules)
    out=[]
    shape_fields={'kind','core','entrants','ties','new_entrants','groups','meetings','qualify',
                  'parallel','entry_only','qualifier_phases','source_phase','byes','qualify_best'}
    def stage(rule, derived, ties=None):
        _need(isinstance(rule,dict) and not (set(rule)&shape_fields),
              'mixed format: source parameters override derived topology')
        result=dict(deepcopy(rule),**derived)
        if ties is not None:
            _need(result.get('pairing')=='SOURCES','mixed format: medal match pairing must use semifinal sources')
            _need(result.get('match',{}).get('legs',result.get('legs'))==1,
                  'mixed format: medal match must have one leg')
            result['ties']=ties
        elif result['kind']=='TABLE':
            _need(result.get('pairing')=='LISTED','mixed format: opening triangles must use listed groups')
        else:
            _need(result.get('pairing') in ('DRAW','BRACKET','LISTED','SEEDED'),
                  'mixed format: unsupported knockout pairing')
            _need(result.get('match',{}).get('legs',result.get('legs'))==1,
                  'mixed format: source nominal counts require one-leg knockout')
        return result
    for n,s in enumerate(stages):
        derived={k:deepcopy(v) for k,v in s.items() if k not in ('entrants','ties','new_entrants')}
        if shape['thirdPlace'] and n==len(stages)-1:
            # The medal matches both refer to the semifinals (1-based CE).
            semi=n
            ties=lambda side:[{'home':{side:[semi,1]},'away':{side:[semi,2]}}]
            out.append(stage(rules[n],{'kind':'KNOCKOUT'},ties('loser')))
            out.append(stage(rules[n+1],{'kind':'KNOCKOUT'},ties('winner')))
        else:
            out.append(stage(rules[n],derived))
    return out


def _phases(audit, opening=None):
    """Translate a verified explicit graph using the existing modular composer."""
    import blocks
    from normalize import cup_phase_match, weekdays, md
    fmt=audit.get('format') or {}
    _need(isinstance(fmt,dict),'format: structured stages missing')
    phases=fmt.get('phases',fmt.get('stages'))
    standard=False
    if phases is None:
        phases=standard_cup_phases(audit)
        standard=phases is not None
    if phases is None:
        phases=compact_mixed_phases(audit)
        standard=phases is not None
    _need(isinstance(phases,list) and phases,'format: explicit phase graph missing')
    # Explicit graph is authoritative only if no extra sporting description
    # (split, carry, stage2 etc.) would be silently omitted.
    if not standard:
        _need(set(fmt)<={'phases','stages','teams','count','nominalMatches','nominalFixtures',
                        'rounds','meetings','groups','description','totalMatches','modules'},
              'format: additional structured sporting rules need conversion')
        _need('description' not in fmt or not fmt['description'],
              'format: prose rule not certified as covered by graph')
    dates=(audit.get('calendar') or audit.get('roundDates') or {})
    _need(isinstance(dates,dict),'calendar: structured phase dates missing')
    byphase=dates.get('phases',{})
    _need(isinstance(byphase,(list,dict)),'calendar: invalid phase dates')
    graph=[]
    first_dates=[]
    cal={}
    for i,src in enumerate(phases):
        _need(isinstance(src,dict),'format: invalid stage')
        phase=deepcopy(src)
        if i==0 and opening and 'first_year_pairs' in opening:
            for key in ('first_year_pairs','first_edition_tie_days'):
                _need(key not in phase or phase[key]==opening[key],
                      'history: conflicting first-edition '+key)
                phase[key]=deepcopy(opening[key])
        kind=phase.pop('kind',phase.pop('core',None))
        if kind=='TABLE':
            part=audit.get('participants') or {}
            phase=table_stage_shape(phase,part.get('entrants') if i==0 and isinstance(part,dict) else None)
        _need(kind in ('TABLE','KNOCKOUT') and isinstance(phase.get('pairing'),str),
              'format: explicit stage kind/pairing missing')
        if kind=='KNOCKOUT' and 'match' not in phase:
            legs=phase.pop('legs',None)
            rule=phase.pop('matchRules',None)
            _need(legs in (1,2),'format: knockout legs missing')
            match,gaps=cup_phase_match(legs,rule)
            _need(not gaps,'regulation: '+'; '.join(gaps))
            phase['match']=match
        observed=phase.pop('dates',None)
        published=phase.pop('publishedWindow',None)
        cd=deepcopy(byphase[i] if isinstance(byphase,list) and i<len(byphase) else
                    byphase.get(str(i),{}) if isinstance(byphase,dict) else {})
        _need(isinstance(cd,dict),'calendar: invalid phase calendar')
        if standard and not cd:
            # Compact single-match source: reuse exact date, explicit window
            # and expiry without requiring a redundant phase-indexed copy.
            day=dates.get('firstMatch')
            window=dates.get('window')
            if day is not None and isinstance(window,dict):
                cd={'first_edition_days':[day],'window':deepcopy(window)}
        for k in ('window','first_edition_days','first_edition_tie_days','first_edition_group_days',
                  'first_edition_match_days','after_phase_end','round_template'):
            if k in phase:
                _need(k not in cd or cd[k]==phase[k],'calendar: conflicting '+k)
                cd[k]=phase.pop(k)
        if (standard and fmt.get('phaseDetails') and
                'tieRefs' in fmt['stageRules'][i]):
            _need(not any(k in cd for k in ('first_edition_days','round_template',
                      'first_edition_group_days','first_edition_match_days')),
                  'calendar: competing schedule for referenced ties')
        if observed is not None:
            _need(isinstance(observed,list) and observed,'calendar: empty phase dates')
            actual=[_calendar_year(x) for x in observed]
            first_dates+=actual
            if 'window' not in cd:
                _need(isinstance(published,list) and len(published)==2 and
                      type(phase.get('rest')) is int,'calendar: exact window/rest rule missing')
                lo,hi=map(_calendar_year,published)
                _need(all(lo<=d<=hi for d in actual),'calendar: match outside published window')
                cd['window']={'first':md(published[0]),'last':md(published[1]),
                              'weekdays':weekdays(observed),'rest':phase.pop('rest')}
            if 'first_edition_days' in cd:
                _need(cd['first_edition_days']==observed,'calendar: conflicting exact dates')
            else:
                cd['first_edition_days']=observed
        for exact in ('first_edition_days','first_edition_tie_days'):
            if isinstance(cd.get(exact),list):
                first_dates.extend(_calendar_year(x) for x in cd[exact])
        _need(isinstance(cd.get('window'),dict) and
              all(k in cd['window'] for k in ('first','last','weekdays','rest')),
              'calendar: complete window missing for phase '+str(i+1))
        witness=opening.get('table_start_history') if opening else None
        if witness and witness.get('phase',0)==i:
            # The ordinary START programme is itself the exact fixture-date
            # source; the runtime refuses a competing first_edition_days lane.
            _need(not any(cd.get(k) for k in ('first_edition_days','first_edition_tie_days',
                    'first_edition_group_days','first_edition_match_days','round_template')),
                  'calendar: conflicting mixed TABLE START date programme')
            first_dates.extend(_calendar_year(m['date']) for g in witness['groups'] for m in g['fixtures'])
        else:
            _need(any(cd.get(k) for k in ('first_edition_days','first_edition_tie_days',
                    'first_edition_group_days','first_edition_match_days','round_template')),
                  'calendar: first edition dates missing for phase '+str(i+1))
        graph.append(dict(phase,core=kind))
        cal[str(i)]=cd
    expiry=dates.get('expiry')
    if expiry is None and isinstance(audit.get('seasonChange'),dict):
        expiry=audit['seasonChange'].get('expiry')
    _need(isinstance(expiry,dict) and set(expiry)>={'date','year_offset'},
          'seasonChange: explicit renewal/expiry missing')
    _need(_refs(audit,'seasonChange') or _refs(audit,'calendar'),
          'seasonChange: expiry evidence not verified')
    compiled=blocks.compose({'stages':graph,'modules':fmt.get('modules',{})},blocks.engine_vocab())
    # Pre-START results require the existing historical/approval route;
    # no retrospective simulation or import of future results.
    from datetime import date
    history=audit.get('july1')
    # The first edition can be determined by sporting results after START.
    # Require explicit NA history and exact first-edition days, not just a
    # calendar-year label or a guessed future pair of clubs.
    part=audit.get('participants') or {}
    deferred=(isinstance(part,dict) and part.get('from_sources') is True and
              (audit.get('fields') or {}).get('july1')=='NA' and first_dates and
              all(d>=date(2026,7,1) for d in first_dates) and
              all(cd.get('first_edition_days') for cd in cal.values()))
    if (audit.get('season')=='2026' and not deferred) or any(d<date(2026,7,1) for d in first_dates):
        _need(_refs(audit,'july1') and isinstance(history,dict) and
              any(k in history for k in ('historical','matches','pre_start','table_start_history')),
              'july1: verified pre-cutoff state/ledger required')
    else:
        _need((audit.get('fields') or {}).get('july1')=='NA' or _refs(audit,'july1'),
              'july1: opening applicability not verified')
    return compiled,{'phases':cal,'expiry':deepcopy(expiry)}


def opening_ko_history(audit,part,members):
    """Compile source fixtures for an already-started first DRAW/KO round.

    Uses the existing CE first_year_pairs, first_edition_tie_days and
    historical.club_start contract. No synthetic fixtures, no future scores.
    The input is the source's exact tie-indexed ledger, not CE-shaped JSON.
    Other historical shapes must keep their own independently verified route.
    """
    history=audit.get('july1')
    if not isinstance(history,dict):
        return None
    raw=history.get('historical',history.get('matches'))
    if raw is None:
        return None
    if isinstance(raw,list) and raw and all(isinstance(m,dict) and m.get('club_start') is True for m in raw):
        return None  # already verified CE-shaped witness, existing route
    _need(_refs(audit,'july1'),'july1: source fixture ledger not fully verified')
    _need(set(history)<={'cutoff','cutoffDate','matches','historical','pending'},
          'july1: extra history (e.g. group state) needs its own START module')
    _need(history.get('cutoff','2026-07-01')=='2026-07-01',
          'july1: wrong START cutoff')
    fmt=audit.get('format') or {}
    phases=fmt.get('phases',fmt.get('stages'))
    _need(isinstance(phases,list) and phases and isinstance(phases[0],dict),
          'july1: opening phase structure missing')
    phase=phases[0]
    _need(phase.get('kind',phase.get('core'))=='KNOCKOUT' and phase.get('pairing')=='DRAW' and
          not any(phase.get(k) for k in ('parallel','byes','entry_only','qualifier_phases')),
          'july1: opening DRAW/KO witness is not this phase type')
    match=phase.get('match')
    if match is None:
        from normalize import cup_phase_match
        match,gaps=cup_phase_match(phase.get('legs'),phase.get('matchRules'))
        _need(not gaps,'july1: exact KO match rules missing')
    _need(isinstance(match,dict) and match.get('legs')==1,
          'july1: source-indexed opening history currently requires single-leg ties')
    source_rows=part.get('entrants',part.get('names',part.get('participantNames')))
    if source_rows is None and isinstance(part.get('participantUuids'),list):
        source_rows=[{'uuid':u} for u in part['participantUuids']]
    _need(isinstance(source_rows,list) and len(source_rows)==len(members),
          'july1: source participant order not verified')
    labels={}
    opening_seeds=set()
    for i,(label,(entry,rec)) in enumerate(zip(source_rows,members),1):
        if entry.get('join_phase',0)!=0:
            continue
        opening_seeds.add(i)
        names=[entry['club'],rec['team'].get('team_name'),rec.get('uuid')]
        names.append(label if isinstance(label,str) else label.get('name') if isinstance(label,dict) else None)
        for name in names:
            if isinstance(name,str) and norm(name):
                labels.setdefault(norm(name),set()).add(i)
    _need(opening_seeds and len(opening_seeds)%2==0 and len(opening_seeds)<=64 and max(opening_seeds)<=255,
          'july1: opening tie cardinality exceeds existing fixed-pair reader')
    count=len(opening_seeds)//2
    fragment=historical_facts(audit)
    _need(fragment is not None and not fragment['unmapped'],
          'july1: incomplete/conflicting source fixture ledger')
    _need(fragment['results'] and len(fragment['results'])+len(fragment['pending'])==count,
          'july1: one witnessed fixture for every opening tie required')
    pairs,days,played={}, {}, []
    seen=set()
    for completed,rows in ((True,fragment['results']),(False,fragment['pending'])):
        for m in rows:
            tie=m.get('tie')
            _need(type(tie) is int and 1<=tie<=count and tie not in pairs and
                  type(m.get('phase',1)) is int and m.get('phase',1)==1,
                  'july1: exact unique opening tie index required')
            seeds=[]
            for side in ('home','away'):
                name=m.get(side)
                hits=labels.get(norm(name),set()) if isinstance(name,str) else set()
                _need(len(hits)==1,'july1: missing or ambiguous fixture club '+str(name))
                seed=next(iter(hits))
                _need(seed not in seen,'july1: opening club appears in more than one tie')
                seen.add(seed);seeds.append(seed)
            pairs[tie]=seeds
            days[tie]=m['date']
            if not completed:
                continue
            h,a=m['hg'],m['ag']
            _need(h<=31 and a<=31,'july1: historical score exceeds CE club START reader')
            out={'club_start':True,'year':2026,'phase':1,'tie':tie,'date':m['date'],
                 'home':members[seeds[0]-1][0]['club'],'away':members[seeds[1]-1][0]['club'],
                 'hg':h,'ag':a,'pre_start':True}
            et=m.get('et',m.get('extraTime',False))
            _need(type(et) is bool and ('et' not in m or 'extraTime' not in m or m['et']==m['extraTime'])
                  and (not et or match.get('extra_time')==1),'july1: conflicting/unsupported extra time')
            if et:out['et']=True
            ps=m.get('pens',m.get('penalties'))
            _need('pens' not in m or 'penalties' not in m or m['pens']==m['penalties'],
                  'july1: conflicting penalty scores')
            if ps is not None:
                _need(h==a and match.get('penalties')==1 and isinstance(ps,list) and len(ps)==2 and
                      all(type(x) is int and 0<=x<=99 for x in ps) and ps[0]!=ps[1],
                      'july1: invalid penalty score')
                out['pens']=ps
            _need(h!=a or ps is not None,'july1: opening tie not decided')
            if 'winner' in m:
                side='home' if (h>a if h!=a else ps[0]>ps[1]) else 'away'
                _need(isinstance(m['winner'],str) and labels.get(norm(m['winner']))=={seeds[0 if side=='home' else 1]},
                      'july1: declared winner differs from score')
            played.append(out)
    _need(set(pairs)==set(range(1,count+1)) and seen==opening_seeds,
          'july1: incomplete opening fixture membership')
    return {'first_year_pairs':[pairs[i] for i in range(1,count+1)],
            'first_edition_tie_days':[days[i] for i in range(1,count+1)],
            'historical':sorted(played,key=lambda m:m['tie'])}


def _numbered_slots(rows, count):
    """Keep the original reference as identity. Never use chronological position."""
    indexed={}
    prefix=None
    for m in rows:
        _need(isinstance(m,dict),'slots: invalid record')
        ref=m.get('sourceRef',m.get('ref'))
        hit=re.fullmatch(r'(.*[^0-9])([1-9][0-9]*)',ref) if isinstance(ref,str) else None
        _need(hit and m.get('ref',ref)==ref,'slots: missing or conflicting reference')
        label,index=hit[1],int(hit[2])
        _need(prefix in (None,label) and index<=count and index not in indexed,
              'slots: mixed series, duplicate or out of range')
        prefix=label
        indexed[index]=m
    _need(len(indexed)==count,'slots: incomplete numbered series')
    return [indexed[i] for i in range(1,count+1)]


def _single_branch(rows,count):
    singles=_numbered_slots(rows,count)
    winners=[]
    clubs=set()
    for i,m in enumerate(singles,1):
        _need('tie' not in m or (type(m['tie']) is int and m['tie']==i),
              'slots: tie disagrees with source reference')
        if 'home' not in m:
            continue
        for side in ('home','away'):
            key=norm(m[side])
            _need(key not in clubs,'slots: repeated opening KO entrant')
            clubs.add(key)
        if 'hg' not in m:
            continue
        x,y=m['hg'],m['ag']
        pens=m.get('penalties',m.get('pens'))
        _need(m.get('pens',pens)==pens,'slots: conflicting shootout')
        if x==y:
            _need(isinstance(pens,list) and len(pens)==2 and pens[0]!=pens[1] and
                  all(type(v) is int and 0<=v<=99 for v in pens),'slots: undecided tie')
            x,y=pens
        else:
            _need(pens is None,'slots: shootout after decisive score')
        winner=m['home' if x>y else 'away']
        _need(m.get('winner',winner)==winner,'slots: conflicting winner')
        winners.append(winner)
    return singles,winners,clubs


def _triangular_branches(rows,states,count,points):
    """Match repeated group references only through explicitly labelled results."""
    _need(isinstance(states,list) and len(states)==count,'groups: wrong table count')
    groups={}
    clubs=set()
    for state in states:
        _need(isinstance(state,dict) and isinstance(state.get('group'),str) and
              state['group'].strip() and state['group'] not in groups and
              isinstance(state.get('rows'),list) and len(state['rows'])==3,'groups: invalid group')
        expected={}
        for row in state['rows']:
            _need(isinstance(row,list) and len(row)==5 and isinstance(row[0],str) and
                  norm(row[0]) and norm(row[0]) not in clubs and
                  all(type(v) is int and v>=0 for v in row[1:]),'groups: invalid or repeated entrant')
            clubs.add(norm(row[0]))
            expected[norm(row[0])]=row[1:]
        groups[state['group']]={'expected':expected,'fixtures':[]}
    refs={}
    for m in rows:
        if 'group' in m:
            ref=m.get('sourceRef',m.get('ref'))
            _need(isinstance(ref,str) and ref.strip() and m.get('ref',ref)==ref and
                  m['group'] in groups and refs.setdefault(ref,m['group'])==m['group'],
                  'groups: ambiguous reference')
    singles=[]
    for m in rows:
        ref=m.get('sourceRef',m.get('ref'))
        if ref not in refs:
            singles.append(m)
            continue
        _need(m.get('ref',ref)==ref and ('group' in m or 'hg' not in m),
              'groups: conflicting or unlabelled result')
        groups[refs[ref]]['fixtures'].append(m)
    for group in groups.values():
        expected=group['expected']
        actual={k:[0,0,0,0] for k in expected}
        pairs=set()
        _need(len(group['fixtures'])==3,'groups: incomplete triangular programme')
        for m in group['fixtures']:
            if 'home' not in m:
                continue
            h,a=norm(m['home']),norm(m['away'])
            pair=frozenset((h,a))
            _need(pair<=expected.keys() and pair not in pairs,'groups: invalid or duplicate pair')
            pairs.add(pair)
            if 'hg' not in m:
                continue
            x,y=m['hg'],m['ag']
            _need(not any(m.get(k) for k in ('pens','penalties','et','extraTime')),
                  'groups: unsupported shootout or extra time')
            _need(m.get('winner') is None or (x!=y and m['winner']==m['home' if x>y else 'away']),
                  'groups: conflicting winner')
            for k,gf,ga in ((h,x,y),(a,y,x)):
                actual[k][0]+=1
                if points is not None:
                    actual[k][1]+=points[0 if gf>ga else 1 if gf==ga else 2]
                actual[k][2]+=gf
                actual[k][3]+=ga
        for k,v in actual.items():
            _need(v[0]==expected[k][0] and v[2:]==expected[k][2:] and
                  (points is None or v[1]==expected[k][1]),'groups: cutoff table mismatch')
    return singles,groups,clubs


def mixed_calendar(audit,shape):
    """Read the combined opening and subsequent slot series as evidence.
    Only named slot lists have an order. A date histogram is never a draw.
    """
    dates=audit.get('roundDates') or {}
    profile=dates.get('dateProfile')
    if not shape or not isinstance(profile,dict) or 'phase1' not in profile:
        return None
    stages=shape['stages']
    counts={'phase1':stages[0]['ties']+3*stages[1]['groups'],'phase2':stages[2]['ties']}
    for stage in stages[3:]:
        n=stage['entrants']
        if n==2 and shape['thirdPlace']:
            counts['thirdPlace']=1
        counts[{8:'quarterfinal',4:'semifinal',2:'final'}.get(n,'round'+str(n))]=n//2
    _need(set(profile)==set(counts),'calendar: incomplete or unknown mixed phase profile')
    last=None
    slots={}
    for key,count in counts.items():
        days=profile[key]
        _need(isinstance(days,list) and len(days)==count,'calendar: wrong slot count '+key)
        actual=[_calendar_year(d) for d in days]
        _need(all(d.year==2026 and d.isoformat()==s for d,s in zip(actual,days)) and
              (last is None or min(actual)>last),'calendar: overlapping or invalid phase '+key)
        last=max(actual)
        if key+'Slots' in dates:
            rows=dates[key+'Slots']
            _need(key!='phase1' and isinstance(rows,list) and
                  all(isinstance(m,dict) and set(m)=={'ref','date'} for m in rows),
                  'calendar: uncompiled slot fields')
            ordered=_numbered_slots(rows,count)
            _need(Counter(m['date'] for m in ordered)==Counter(days),
                  'calendar: slot dates disagree with profile '+key)
            slots[key]=ordered
    frag=historical_facts(audit)
    _need(frag and not frag['unmapped'],'calendar: missing or invalid opening ledger')
    rows=frag['results']+frag['pending']
    _need(Counter(m['date'] for m in rows)==Counter(profile['phase1']),
          'calendar: opening dates disagree with ledger')
    _need(all(m.get('phase','PHASE1')=='PHASE1' for m in rows),
          'calendar: unexpected source phase')
    points=((audit.get('regulation') or {}).get('table') or {}).get('points')
    _need(points is None or (isinstance(points,list) and len(points)==3 and
          all(type(v) is int and v>=0 for v in points)),'calendar: invalid points')
    singles,groups,table_clubs=_triangular_branches(rows,audit['july1'].get('groupStates'),
                                                    stages[1]['groups'],points)
    ordered,winners,ko_clubs=_single_branch(singles,stages[0]['ties'])
    _need(not table_clubs.intersection(ko_clubs),'calendar: entrant shared by both branches')
    return {'singles':ordered,'groups':groups,'winners':winners,'slots':slots,
            'pointsChecked':points is not None,'total':sum(counts.values()),
            'missingPairs':[m.get('ref',m.get('sourceRef')) for m in frag['pending'] if 'home' not in m],
            'sourceState':frag['sourceState']}


def bind_mixed_slots(audit,shape,rules):
    """Only an explicit reviewed CE tie order can bind a source slot to a tie."""
    _need(_refs(audit,'roundDates') and _refs(audit,'format') and _refs(audit,'july1'),
          'calendar: unverified mixed source')
    evidence=mixed_calendar(audit,shape)
    _need(evidence and not evidence['missingPairs'],'calendar: incomplete mixed programme')
    output=deepcopy(rules)
    for i,rule in enumerate(output):
        if 'tieRefs' not in rule:
            continue
        _need(2<=i<len(shape['stages']) and shape['stages'][i]['entrants']>2,
              'calendar: unsupported tie reference phase')
        n=shape['stages'][i]['entrants']
        key='phase2' if i==2 else {8:'quarterfinal',4:'semifinal'}.get(n,'round'+str(n))
        slots={m['ref']:m['date'] for m in evidence['slots'].get(key,[])}
        refs=rule.pop('tieRefs')
        _need(isinstance(refs,list) and len(refs)==n//2 and set(refs)==set(slots),
              'calendar: incomplete or foreign tie references')
        days=[slots[r] for r in refs]
        _need(rule.get('first_edition_tie_days',days)==days and
              not any(k in rule for k in ('dates','first_edition_days','round_template',
                                          'first_edition_group_days','first_edition_match_days')),
              'calendar: conflicting tie date policy')
        rule['first_edition_tie_days']=days
    return output


def mixed_entry_history(audit, part, members):
    """Project a verified mixed opening ledger through the existing KO and
    ordinary TABLE START readers. Phase numbers in source fixtures are 1-based;
    join_phase and table_start_history.phase are the existing zero-based CE
    convention. Require exact complete programmes, never reconstruct a pending
    pair from a date/ref or from a post-cutoff result.
    """
    history=audit.get('july1')
    fmt=audit.get('format') or {}
    phases=fmt.get('phases',fmt.get('stages'))
    if not isinstance(history,dict) or not isinstance(phases,list) or len(phases)<2:
        return None
    if not (phases[0].get('kind',phases[0].get('core'))=='KNOCKOUT' and
            phases[1].get('kind',phases[1].get('core'))=='TABLE' and
            phases[1].get('parallel') is True and phases[1].get('entry_only') is True):
        return None
    if 'table_start_history' in history:
        return None  # pre-normalized witness, existing verified route
    if not any(k in history for k in ('matches','historical','pending')):
        return None
    _need(_refs(audit,'july1'),'july1: mixed source ledger not fully verified')
    _need(set(history)<={'cutoff','cutoffDate','matches','historical','pending','groupStates'},
          'july1: uncompiled mixed opening history fields')
    _need(history.get('cutoff','2026-07-01')=='2026-07-01',
          'july1: wrong START cutoff')
    _need(phases[1].get('pairing')=='LISTED' and type(phases[1].get('meetings')) is int and phases[1]['meetings'] in (1,2)
          and type(phases[1].get('groups')) is int and phases[1]['groups']>0,
          'july1: independent TABLE requires exact listed groups and meetings')
    frag=historical_facts(audit)
    _need(frag is not None and not frag['unmapped'],
          'july1: incomplete/conflicting mixed source ledger')
    if fmt.get('phaseDetails') and (audit.get('roundDates') or {}).get('dateProfile'):
        from gap_exchange import mixed_preliminary_shape
        evidence=mixed_calendar(audit,mixed_preliminary_shape(fmt['phaseDetails']))
        _need(evidence and not evidence['missingPairs'] and _refs(audit,'roundDates'),
              'july1: missing opening pairs or calendar review')
        # A combined source phase covers both CE branches. Preserve explicit
        # tie and round indices; a source reference alone does not prove either.
        for m in evidence['singles']:
            m['phase']=1
        for group in evidence['groups'].values():
            for m in group['fixtures']:
                m['phase']=2
        all_rows=evidence['singles']+[m for group in evidence['groups'].values() for m in group['fixtures']]
        frag['results']=[m for m in all_rows if 'hg' in m]
        frag['pending']=[m for m in all_rows if 'hg' not in m]
    _need(all(type(m.get('phase')) is int and m['phase'] in (1,2)
              for m in frag['results']+frag['pending']),
          'july1: exact independent branch index required')
    source=part.get('entrants')
    _need(isinstance(source,list) and len(source)==len(members),
          'july1: exact mixed entrant order required')
    labels={}
    groups={g:set() for g in range(1,phases[1]['groups']+1)}
    for label,(entry,rec) in zip(source,members):
        club=entry['club']
        if entry.get('join_phase',0)!=1:
            continue
        g=entry.get('group',1 if len(groups)==1 else None)
        _need(type(g) is int and g in groups,'july1: missing independent group membership')
        groups[g].add(club)
        for name in (club,rec.get('uuid'),rec['team'].get('team_name'),label.get('name') if isinstance(label,dict) else label):
            if isinstance(name,str) and norm(name):
                labels.setdefault(norm(name),set()).add(club)
    def club(name):
        hits=labels.get(norm(name),set()) if isinstance(name,str) else set()
        _need(len(hits)==1,'july1: unknown or ambiguous TABLE club '+str(name))
        return next(iter(hits))
    ko=dict(audit,july1={'cutoffDate':'2026-07-01',
                         'historical':[m for m in frag['results'] if m['phase']==1],
                         'pending':[m for m in frag['pending'] if m['phase']==1]})
    opening=opening_ko_history(ko,part,members)
    _need(opening is not None,'july1: missing opening KO witness')
    states=history.get('groupStates')
    _need(isinstance(states,list) and len(states)==len(groups),
          'july1: verified group standings at cutoff required')
    standings={}
    for s in states:
        _need(isinstance(s,dict) and set(s)=={'group','rows'} and isinstance(s['rows'],list),
              'july1: unsupported group standings')
        mapped={}
        for row in s['rows']:
            _need(isinstance(row,list) and len(row)==5 and
                  all(type(x) is int and x>=0 for x in row[1:]),
                  'july1: invalid group standings row')
            k=club(row[0])
            _need(k not in mapped,'july1: duplicate standings club')
            mapped[k]=row[1:]
        hit=[g for g,ids in groups.items() if ids==set(mapped)]
        _need(len(hit)==1 and hit[0] not in standings,
              'july1: standings do not match exact group membership')
        standings[hit[0]]=mapped
    table=phases[1].get('table',(audit.get('regulation') or {}).get('table'))
    _need(not (phases[1].get('match') or {}).get('needs_winner'),
          'july1: ordinary TABLE cannot require a match winner')
    points=table.get('points') if isinstance(table,dict) else None
    _need(isinstance(points,list) and len(points)==3 and
          all(type(x) is int and 0<=x<=255 for x in points) and not table.get('draw_penalties') and not table.get('carry_stage'),
          'july1: ordinary TABLE scoring rule missing or unsupported')
    programme={g:[] for g in groups}
    for completed,rows in ((True,frag['results']),(False,frag['pending'])):
        for m in rows:
            if m['phase']!=2:
                continue
            h,a=club(m.get('home')),club(m.get('away'))
            hit=[g for g,ids in groups.items() if h in ids and a in ids]
            _need(len(hit)==1 and h!=a,'july1: mixed/cross-group fixture')
            _need(type(m.get('round')) is int and m['round']>=1,
                  'july1: exact source TABLE round missing')
            _need(not any(k in m and m[k] not in (False,None) for k in ('pens','penalties','et','extraTime')),
                  'july1: ordinary TABLE cannot import penalty/ET result')
            rec={'round':m['round'],'home':h,'away':a,'date':m['date']}
            if completed:
                _need(m['hg']<=31 and m['ag']<=31,'july1: TABLE score exceeds CE reader')
                rec.update(hg=m['hg'],ag=m['ag'])
                if m.get('winner') is not None:
                    _need(m['hg']!=m['ag'] and club(m['winner'])==(h if m['hg']>m['ag'] else a),
                          'july1: TABLE winner differs from score')
            programme[hit[0]].append(rec)
    witness=[]
    for g,ids in groups.items():
        n=len(ids)
        _need(n>=2,'july1: invalid independent group size')
        per=n//2
        rounds=(n if n%2 else n-1)*phases[1]['meetings']
        rows=sorted(programme[g],key=lambda m:m['round'])
        _need(len(rows)==rounds*per,'july1: incomplete TABLE programme')
        stats={k:[0,0,0,0] for k in ids}
        pairs=Counter()
        prefix=0
        for r in range(1,rounds+1):
            batch=rows[(r-1)*per:r*per]
            _need(all(m['round']==r for m in batch),'july1: missing TABLE round')
            sides=[m[k] for m in batch for k in ('home','away')]
            _need(len(set(sides))==len(sides),'july1: duplicate club in TABLE round')
            scored=['hg' in m for m in batch]
            _need(all(scored) or not any(scored),'july1: partial TABLE round needs postponed witness')
            if all(scored):
                _need(prefix==r-1,'july1: played TABLE round after pending')
                prefix=r
            for m in batch:
                h,a=m['home'],m['away']
                pair=tuple(sorted((h,a)))
                pairs[pair]+=1
                if 'hg' not in m:
                    continue
                x,y=m['hg'],m['ag']
                for k,gf,ga in ((h,x,y),(a,y,x)):
                    stats[k][0]+=1
                    stats[k][1]+=points[0 if gf>ga else 1 if gf==ga else 2]
                    stats[k][2]+=gf
                    stats[k][3]+=ga
        _need(prefix and len(pairs)==n*(n-1)//2 and
              all(v==phases[1]['meetings'] for v in pairs.values()) and
              len({(m['home'],m['away']) for m in rows})==len(rows),
              'july1: incomplete or duplicate TABLE pairing')
        # A complete verified cutoff table proves whether net points equal the
        # exact historical results. Nonzero differences require an explicit
        # sanctioned deduction witness rather than inferring a penalty.
        _need(stats==standings[g],'july1: cutoff TABLE standings mismatch or uncompiled deduction')
        witness.append({'prefix_rounds':prefix,'fixtures':rows,'deductions':[]})
    # One club/day across both independent branches, including pending slots.
    seen=set()
    # Both completed and pending KO pairs are represented in the exact
    # first-year programme; no cross-branch collision can be hidden by
    # omitting pending KO results from the historical list.
    ko_programme=[{'date':day,'home':members[pair[0]-1][0]['club'],
                  'away':members[pair[1]-1][0]['club']}
                 for pair,day in zip(opening['first_year_pairs'],opening['first_edition_tie_days'])]
    for m in ko_programme+[m for group in witness for m in group['fixtures']]:
        for side in ('home','away'):
            key=(m['date'],m[side])
            _need(key not in seen,'july1: mixed opening club/day collision')
            seen.add(key)
    opening['table_start_history']={'phase':1,'cutoff':'2026-07-01','groups':witness}
    return opening


def _cup_projection(root,row,audit):
    """Produce existing ceDefinitionCompilerInput, not a second packet format."""
    required=('name','identity','participants','format','regulation')
    for field in required:
        _need(_refs(audit,field),field+': reviewed field/value evidence missing')
    _need(_refs(audit,'calendar') or (_refs(audit,'roundDates') and _refs(audit,'competitionDays')),
          'calendar: reviewed dates/weekday evidence missing')
    fmt=audit.get('format') or {}
    part=audit.get('participants')
    if isinstance(part,list):
        part={'names':part}
    # An entry breakdown or group source list is not a phase-join graph.
    if isinstance(part,dict) and isinstance(part.get('entry'),dict) and len(part['entry'])>1:
        _need(isinstance(part.get('entrants'),list) and all(isinstance(e,dict) and 'join_phase' in e for e in part['entrants']),
              'participants: exact phase entry mapping missing')
    deferred=isinstance(part,dict) and part.get('from_sources') is True
    if deferred:
        _need(set(part)<={'from_sources','count','next_entrants'} and
              type(part.get('count')) is int and part['count']>=2 and part['count']==fmt.get('teams') and
              (audit.get('fields') or {}).get('july1')=='NA',
              'participants: exact deferred opening count / history applicability required')
        number=_country_number(root,audit['country'])
        first={'year':2026,'from_sources':True}
    else:
        number,members=_members(root,audit['country'],part,fmt.get('teams'))
        first={'year':2026,'entrants':[e for e,_ in members]}
    shape=compact_mixed_phases(audit) if fmt.get('phaseDetails') and not (fmt.get('phases') or fmt.get('stages')) else None
    history_audit=audit
    if shape is not None:
        history_audit=dict(audit,format=dict(fmt,phases=shape))
    opening=None
    if not deferred:
        opening=mixed_entry_history(history_audit,part,members)
        if opening is None:
            opening=opening_ko_history(history_audit,part,members)
    graph,calendar=_phases(audit,opening)
    reg=audit['regulation']
    _need(set(reg)<={'match','table','squad_limits','sources','ruleSource','status'},
          'regulation: additional rule not normalized')
    values={'identity':{'name':audit['name'].upper(),'country':number,
                         'type':1 if all(p['kind']=='KNOCKOUT' for p in graph['phases']) else 2},
            'format':graph,'calendar':calendar,'regulation':{'match':_match(audit)},
            'participants':{'first_edition':first}}
    if 'squad_limits' in reg:
        values['regulation']['squad_limits']=deepcopy(reg['squad_limits'])
    if 'table' in reg:
        values['table']={'table':deepcopy(reg['table'])}
    if any(p['kind']=='TABLE' for p in graph['phases']):
        _need('table' in values or _refs(audit,'table'),'table: verified ranking missing')
    # Access/movement rules must be explicit CE routes, never static future lists
    # derived from the first edition. A discontinued edition needs explicit end.
    q=audit.get('qualification') or {}
    mv=audit.get('movement') or {}
    successors=[x for x in (part.get('next_entrants'),q.get('next_entrants') if isinstance(q,dict) else None,
                            mv.get('next_entrants') if isinstance(mv,dict) else None) if x is not None]
    _need(successors and all(x==successors[0] for x in successors) and isinstance(successors[0],list)
          and successors[0],'qualification: exact successor access routes missing/conflicting')
    _need(_refs(audit,'qualification') or _refs(audit,'movement') or
          ('next_entrants' in part and _refs(audit,'participants')),
          'qualification: unverified successor access')
    _need(all(isinstance(x,dict) and isinstance(x.get('source'),str) for x in successors[0]),
          'qualification: invalid successor route')
    if deferred:
        _need(all(x.get('source')!='LISTED' for x in successors[0]),
              'qualification: deferred opening cannot use a guessed fixed list')
        _need(all(cd.get('first_edition_days') for cd in calendar['phases'].values()),
              'calendar: deferred opening needs exact first-edition days')
        from datetime import date
        _need(all(_calendar_year(day)>=date(2026,7,1)
                  for cd in calendar['phases'].values() for day in cd['first_edition_days']),
              'july1: deferred opening cannot replay a pre-START match')
    values['participants']['next_entrants']=deepcopy(successors[0])
    for field,obj in (('movement',mv),('qualification',q)):
        state=(audit.get('fields') or {}).get(field,'?')
        if obj:
            _need(_refs(audit,field) and isinstance(obj,dict) and set(obj)=={'next_entrants'},
                  field+': additional rule needs the existing CE route/module')
            # This route is merged with participants, once.
            values[field]={'next_entrants':deepcopy(obj['next_entrants'])}
        elif state!='NA':
            # For an ordinary cup a wholly absent movement field is not a
            # second sporting route. Exact verified successor access above is
            # sufficient; an asserted or partially supplied promotion rule is not.
            optional = (field=='movement' and state in ('?','I') and
                        audit.get('category') in ('NATIONAL_CUP','LEAGUE_CUP','SUPERCUP_OR_INTERCONTINENTAL'))
            _need(optional,field+': applicability or exact rule missing')
    for field in ('table','draw','evolution','july1','seasonChange'):
        obj=audit.get(field)
        if field=='seasonChange':
            if obj:
                _need(isinstance(obj,dict) and set(obj)<={'expiry','cycle_years','last_year','start_year_offset'},
                      field+': unsupported lifecycle rule')
                values[field]=deepcopy(obj)
            continue
        if obj:
            _need(_refs(audit,field) and isinstance(obj,dict),field+': reviewed structured evidence missing')
            if field=='july1' and opening is not None:
                obj={'historical':opening['historical']}
                if 'table_start_history' in opening:
                    obj['table_start_history']=opening['table_start_history']
            if field=='table' and 'table' not in obj:
                obj={'table':obj}
            if field in values:
                _need(values[field]==obj,field+': conflicting normalized rule')
            values[field]=deepcopy(obj)
    return values


def league_round_robin(fmt):
    """Translate a verified simple table shape to the existing native module.
    Round arithmetic is exact; unknown extra phases are not discarded.
    """
    _need(isinstance(fmt,dict) and set(fmt)<={'teams','meetings','rounds','nominalMatches','nominalFixtures','byePerRound'},
          'format: additional phases need the family route')
    n,rounds=fmt.get('teams'),fmt.get('rounds')
    _need(type(n) is int and 2<=n<=128 and type(rounds) is int and rounds>0,
          'format: exact teams/rounds missing')
    cycle=n if n%2 else n-1
    legs=fmt.get('meetings',rounds//cycle if rounds%cycle==0 else None)
    _need(type(legs) is int and 1<=legs<=4 and rounds==cycle*legs,
          'format: exact round-robin cardinality missing')
    _need('byePerRound' not in fmt or fmt['byePerRound']==n%2,'format: bye count differs')
    _need(all(k not in fmt or fmt[k]==n*(n-1)//2*legs for k in ('nominalMatches','nominalFixtures')),
          'format: match count differs')
    return {'teams':n,'meetings':legs,'rounds':rounds}


def native_family_target(row):
    """Research row IDs stay stable; resolve the separate native selector."""
    tid=row.get('technicalIdentity') or {}
    if tid.get('world')!='2627' or tid.get('category')!='LEAGUE_DIVISION':
        return None
    target=(row.get('candidateRegistration',{}).get('catalogueSlot') or {}).get('nativeFamily')
    if target:
        _need(tid.get('id','').startswith('reviewed:') and set(target)=={'id','division'} and
              type(target['division']) is int and 1<=target['division']<16,'native family: invalid slot')
        return target['id'],target['division']
    match=re.fullmatch(r'div([1-9][0-9]*)',tid.get('detail',''))
    return (tid['id'],int(match[1])-1) if match else None


def reviewed_match_limits(audit):
    """Join independently verified match-limit witnesses of ONE edition.

    Aggregate P does not certify its raw match fields. A verified bench
    component, substitution component and exact TXT matchLimits answers can
    together certify a full limit profile without certifying discipline,
    ranking or movement. Conflicts block; partial/unknown components do not
    supply values. Never override an existing inconsistent raw value.
    """
    from normalize import match_limit_invariants
    reg=audit.get('regulation') or {}
    _need(isinstance(reg,dict),'regulation: invalid match source')
    raw=reg.get('match',{})
    _need(isinstance(raw,dict),'regulation: invalid match source')
    limits=('bench','subs','windows','halftime_free','et_extra_subs','et_extra_windows')
    verified={}
    sources=[]
    def merge(values,refs):
        v,gaps=match_limit_values(values,combined=False)
        _need(not gaps,'regulation: '+ '; '.join(gaps))
        for k,x in v.items():
            _need(k not in verified or verified[k]==x,'conflicting verified match limit: '+k)
            verified[k]=x
        if v:
            sources.extend(refs)
    broad=_refs(audit,'regulation')
    current,gaps=match_limit_values({k:v for k,v in raw.items() if k not in ('discipline','provenance')},combined=False)
    _need(not gaps,'regulation: '+ '; '.join(gaps))
    if broad:
        merge({k:v for k,v in raw.items() if k not in ('discipline','provenance')},broad)
    general=[{'url':u,'ref':'pilotResearchAudit:regulation component'} for u in urls(audit.get('sources'))]
    for key in ('researchBench','researchSubstitutions'):
        node=reg.get(key)
        if isinstance(node,dict) and node.get('status')=='V' and general:
            merge({k:v for k,v in node.items() if k not in ('status','article','articles','sources','ruleSource')},general)
    for ans in audit.get('gapAnswerEvidence',[]):
        if not isinstance(ans,dict) or ans.get('field')!='matchLimits' or ans.get('state')!='V':
            continue
        _need(ans.get('edition')==audit.get('season'),'matchLimits: edition mismatch')
        refs=ans.get('sources')
        _need(isinstance(refs,list) and refs and all(isinstance(s,dict) and any(
            isinstance(s.get(k),str) and s[k].strip() for k in ('url','ref')) for s in refs),
            'matchLimits: source missing')
        merge(ans.get('value'),refs)
    _need(not any(k in current and current[k]!=v for k,v in verified.items()),
          'conflicting substitution source: verified limits differ from match')
    gaps=match_limit_invariants(verified)
    # A partial profile can have a dependency on another missing limit;
    # reject it only when every required field is present.
    if set(verified)!=set(limits):
        return None, []
    _need(not gaps,'regulation: '+ '; '.join(gaps))
    return dict(verified,provenance='VERIFIED'),sources


def reviewed_table_prefix(audit):
    """Translate a verified ordered table rule, preserving its terminal decision."""
    src=(audit.get('regulation') or {}).get('researchTie')
    if not isinstance(src,dict) or src.get('status')!='V':
        return None
    aliases={'H2H points':'H2H_POINTS','H2H GD':'H2H_GOAL_DIFF',
             'overall GD':'GOAL_DIFF','overall GF':'GOALS_FOR'}
    order=src.get('order')
    _need(isinstance(order,list) and order and all(k in aliases for k in order)
          and len(set(order))==len(order),'table: unmapped or repeated source criterion')
    two,multi=src.get('lastTwo'),src.get('lastMulti')
    _need(two in ('neutral extra match','draw') and multi=='draw',
          'table: uncompiled terminal decision')
    return {'prefix':['POINTS']+[aliases[k] for k in order],
            'terminal':'LOT' if two=='draw' else 'TABLE_THEN_TWO_NEUTRAL_ELSE_LOT',
            'historicalH2H':src.get('averageH2H'),
            'scope':src.get('limit')}


DEMONYMS = {'Paraguayan': 'PAR'}


def youth_minutes_rule(src, minimum, lower_division):
    """Exact dossier youth-minutes block -> CE table.youth_minutes.

    Game convention (user 16/12/2026): an eligible starter credits the whole
    per-match cap, a substitute nothing; non-additive across youths. National
    call-up credit cannot arise (no youth national fixtures in the CE).
    """
    import native_clubs
    allowed = {'status','article','nationality','birthFrom','minimumMinutes','maxPerMatch',
               'overlapNotAdditive','penaltyPoints','lowerDivisionsOlderPlayers','limit'}
    _need(isinstance(src,dict) and src.get('status')=='V' and set(src)<=allowed,
          'youth: source not verified or has unmapped fields')
    _need(src.get('overlapNotAdditive') is True, 'youth: additive minutes not supported')
    born = str(src.get('birthFrom') or '')
    _need(len(born)==10 and born.endswith('-01-01') and born[:4].isdigit(), 'youth: birth window is not a calendar year')
    per, penalty = src.get('maxPerMatch'), src.get('penaltyPoints')
    _need(all(type(v) is int and v>0 for v in (per, penalty, minimum)), 'youth: exact minutes and penalty required')
    values = src.get('minimumMinutes')
    _need(isinstance(values,dict) and minimum in values.values(), 'youth: minimum not witnessed by the source block')
    # A FIFA code works for any country; demonyms of already written dossiers are aliases.
    table = native_clubs.nationality_table()
    named = src.get('nationality')
    code = named if named in table else DEMONYMS.get(named)
    _need(code, 'youth: nationality must be a FIFA code')
    return {'minimum':minimum,'per_match':per,'penalty':penalty,'birth_from':int(born[:4]),
            'nationality':table[code]}


def older_player_limits(src, season, home):
    """Over-age cap of the match squad, raised once the youth minimum is reached."""
    older = src['lowerDivisionsOlderPlayers']
    _need(isinstance(older,dict) and set(older)=={'birthBefore','limit','afterYouthThreshold'},
          'youth: unmapped over-age fields')
    born = str(older['birthBefore'])
    _need(len(born)==10 and born.endswith('-01-01') and born[:4].isdigit() and str(season)[:4].isdigit(),
          'youth: over-age window is not a calendar year')
    limit, after = older['limit'], older['afterYouthThreshold']
    _need(type(limit) is int and type(after) is int and 0<=limit<=after<=26, 'youth: invalid over-age limits')
    return {'max_foreign':255,'max_over_age':limit,'min_young':0,'home_nationality':home,'young_age':0,
            'over_age':int(str(season)[:4])-int(born[:4]),'over_age_after_youth':after}


def family_regulation(audit, lower_division=False):
    """Compile exact source components into the native CE regulation contract.

    This is not a review upgrade: the aggregate regulation still needs V and
    every sporting clause must be represented before the family can be staged.
    """
    reg=deepcopy(audit.get('regulation'))
    _need(isinstance(reg,dict),'regulation: structured source missing')
    issues=[]
    if not _refs(audit,'regulation'):
        issues.append('review='+str((audit.get('fields') or {}).get('regulation','?')))
    if 'researchPoints' in reg:
        src=reg['researchPoints']
        if (isinstance(src,dict) and src.get('status')=='V' and
                set(src)<={'status','article','articles','sources','ruleSource','win','draw','loss'} and
                all(type(src.get(k)) is int and 0<=src[k]<=255 for k in ('win','draw','loss'))):
            points=[src[k] for k in ('win','draw','loss')]
            table=reg.setdefault('table',{})
            if not isinstance(table,dict) or ('points' in table and table['points']!=points):
                issues.append('points: conflicting source and CE table')
            else:
                table['points']=points
                reg.pop('researchPoints')
        else:
            issues.append('points: source not verified or not exactly representable')
    # Exact per-field witnesses may complete a match profile, not the
    # aggregate regulatory decision. Preserve all unrelated clauses.
    try:
        witnessed,_=reviewed_match_limits(audit)
        if witnessed is not None:
            current=reg.setdefault('match',{})
            _need(isinstance(current,dict),'regulation: invalid match structure')
            current.update({k:v for k,v in witnessed.items() if k!='provenance'})
            # A fully verified profile supersedes a gap-only placeholder,
            # never an uncompiled sporting clause or conflicting observation.
            for field in ('researchBench','researchSubstitutions'):
                raw=reg.get(field)
                if not isinstance(raw,dict):continue
                if raw.get('status') in ('P','I','?') and set(raw)<={'status','limit'}:
                    reg.pop(field)
                elif raw.get('status')=='V':
                    values,errors=match_limit_values({k:v for k,v in raw.items() if k not in
                        ('status','article','articles','sources','ruleSource')},combined=False)
                    if values and not errors and all(witnessed.get(k)==v for k,v in values.items()):
                        reg.pop(field)
    except (ValueError,TypeError,KeyError,AttributeError) as exc:
        issues.append(str(exc))
    if 'researchSubstitutions' in reg:
        src=reg['researchSubstitutions']
        if not isinstance(src,dict) or src.get('status')!='V':
            issues.append('substitutions: source not verified')
        else:
            values,gaps=match_limit_values({k:v for k,v in src.items() if k not in ('status','article')},combined=False)
            match=reg.setdefault('match',{})
            if not isinstance(match,dict):
                gaps.append('invalid match-rule structure')
            else:
                current,errors=match_limit_values({k:v for k,v in match.items() if k not in ('discipline','provenance')},combined=False)
                gaps.extend(errors)
                gaps.extend('conflicting substitution source: '+k for k in values if k in current and current[k]!=values[k])
            if gaps or not values:
                issues.extend(gaps or ['substitutions: no exact limits'])
            else:
                match.update(values)
                reg.pop('researchSubstitutions')
    try:
        _match(dict(audit,regulation=reg))
    except (ValueError,TypeError,KeyError,AttributeError) as exc:
        issues.append(str(exc))
    table=reg.get('table')
    if not isinstance(table,dict) or not isinstance(table.get('points'),list) or len(table['points'])!=3 or not all(type(v) is int and 0<=v<=255 for v in table['points']):
        issues.append('table: exact points missing')
    if not isinstance(table,dict) or not isinstance(table.get('tiebreak'),list) or not table['tiebreak']:
        issues.append('table: exact CE tiebreak missing')
    # A pure draw terminal is directly representable in the existing TABLE
    # grammar. A neutral decider needs an actual bound CE competition and
    # decisive-position policy; do not silently flatten it to LOT.
    if 'researchTie' in reg:
        try:
            tie=reviewed_table_prefix(audit)
            if tie and tie['terminal']=='LOT' and not tie['historicalH2H'] and not tie['scope'] and \
                    set(reg['researchTie'])<={'status','articles','article','order','lastTwo','lastMulti','sources'}:
                _need(isinstance(table,dict) and table.get('tiebreak')==tie['prefix']+['LOT'],
                      'table: explicit source and table order disagree')
                reg.pop('researchTie')
        except ValueError:
            pass  # uncompiled clauses remains the authoritative publication blocker
    if 'researchYouth' in reg and isinstance(table,dict):
        try:
            rule=youth_minutes_rule(reg['researchYouth'],reg.get('youthMinimumMinutes'),lower_division)
            _need(table.setdefault('youth_minutes',rule)==rule,'youth: source and CE table disagree')
            if lower_division and 'lowerDivisionsOlderPlayers' in reg['researchYouth']:
                quota=older_player_limits(reg['researchYouth'],audit.get('season'),rule['nationality'])
                _need(reg.setdefault('squad_limits',quota)==quota,'youth: conflicting squad limits')
            reg.pop('researchYouth');reg.pop('youthMinimumMinutes')
            amendment=reg.get('researchYouthAmendment')
            # The amendment only restricts national call-up credit, which this game never grants.
            if (isinstance(amendment,dict) and amendment.get('status')=='V' and
                    set(amendment)<={'status','circular','effective','article','minimumSeniorOfficialMinutesForNationalCallupCredit'} and
                    type(amendment.get('minimumSeniorOfficialMinutesForNationalCallupCredit')) is int):
                reg.pop('researchYouthAmendment')
        except ValueError as exc:
            issues.append(str(exc))
    remaining=sorted(set(reg)-{'match','table','squad_limits','sources','ruleSource','status'})
    if remaining:
        issues.append('uncompiled clauses: '+', '.join(remaining))
    _need(not issues,'regulation: '+'; '.join(issues))
    return reg


def compile_native_family(root,country,rows):
    """Build a complete, verified linear native family from source rows.
    Existing native slots, programmes, pool writer and CE gate remain authoritative.
    Never reduce a conditional/parallel/biennial exchange to simple rank counts.
    """
    import json
    from pathlib import Path
    from datetime import date
    import adopt
    import native_clubs
    root=Path(root)
    rows=[r for r in rows if (r.get('technicalIdentity') or {}).get('country')==country]
    expansion=[r for r in rows if (r.get('candidateRegistration',{}).get('catalogueSlot') or {}).get('nativeFamily')]
    if not expansion:
        return None
    targets={native_family_target(r)[0] for r in expansion}
    _need(len(targets)==1,'native family: multiple expansion targets require separate transactions')
    fid=next(iter(targets))
    number=_country_number(root,country)
    base=root/'data_json/worlds/2627/competitions'
    families=[f for f in json.loads((base/'leagues.json').read_bytes())['leagues']
              if f['id']==fid and f['comp']['team_number']==number and f['comp']['type']==0]
    _need(len(families)==1,'native family: missing or ambiguous native anchor')
    native=families[0]; cid=native['comp']['comp_id']
    slots={}
    for row in rows:
        t=native_family_target(row)
        if not t or t[0]!=fid:
            continue
        _need(t[1] not in slots and not row.get('conflicts'),'native family: duplicate/conflicted division')
        slots[t[1]]=row
    n=len(slots)
    _need(set(slots)==set(range(n)) and len(native['divisions'])<=n and n<=16,
          'native family: incomplete native division range')
    specs=[]; additions=[]; movements=[]; all_keys=set(); pool=None
    club_names=adopt.country_clubs(root,number)
    for dv in range(n):
        row=slots[dv]
        audit=row.get('pilotResearchAudit') or row.get('pilotResearchAudits')
        if isinstance(audit,list):
            _need(len(audit)==1,'native family: ambiguous audit')
            audit=audit[0]
        _need(isinstance(audit,dict) and audit.get('world')=='2627' and audit.get('country')==country and
              audit.get('category')=='LEAGUE_DIVISION' and audit.get('season') in ('2026','2026/27'),
              'native family: source scope missing')
        for field in ('name','participants','format'):
            _need(_refs(audit,field),'native family div%d: reviewed %s missing'%(dv+1,field))
        try:
            reg=family_regulation(audit,dv>0)
        except ValueError as exc:
            raise ValueError('native family div%d: %s'%(dv+1,exc)) from exc
        for field in ('movement','roundDates','competitionDays','seasonChange'):
            _need(_refs(audit,field),'native family div%d: reviewed %s missing'%(dv+1,field))
        _need((audit.get('fields') or {}).get('qualification')=='NA' and not audit.get('qualification'),
              'native family div%d: external qualification route must be separately compiled'%(dv+1))
        mv=audit.get('movement')
        _need(isinstance(mv,dict) and set(mv)<={'promoted','relegated','pool'} and
              all(type(mv.get(k)) is int and 0<=mv[k]<=15 for k in ('promoted','relegated')),
              'native family div%d: conditional movement needs a compatible CE exchange module'%(dv+1))
        up,down=mv['promoted'],mv['relegated']
        _need((dv==0 and up==0) or (dv>0 and up>0 and up==movements[-1][1]),
              'native family: unbalanced adjacent movement')
        movements.append((up,down))
        fmt=audit['format']; part=audit['participants']
        if isinstance(part,list): part={'names':part}
        _need(type(fmt.get('teams')) is int and fmt['teams']>=2,'native family: exact club count missing')
        _,members=_members(root,country,part,fmt['teams'])
        keys=[x['club'] for x,_ in members]; names=[rec['team']['team_name'] for _,rec in members]
        _need(not (set(keys)&all_keys) and len(set(names))==len(names) and up+down<len(keys),
              'native family: duplicate clubs or impossible movement')
        all_keys.update(keys)
        _need(all(club_names.get(name)==key for name,key in zip(names,keys)),
              'native family: native display binding differs')
        local=deepcopy(audit)
        if not fmt.get('phases') and not fmt.get('stages'):
            simple=league_round_robin(fmt)
            local['format']={'teams':simple['teams'],'phases':[{'kind':'TABLE','groups':1,
                              'meetings':simple['meetings'],'pairing':'LISTED'}]}
        exact=None
        if isinstance(audit.get('july1'),dict) and audit['july1'].get('pending'):
            ledger=league_ledger(audit)
            _need(ledger is not None,'native family: unsupported pending programme')
            exact=exact_table_start(audit,ledger,members,reg)
        graph,cal=_phases(local,{'table_start_history':exact} if exact else None)
        _need(set(graph)=={'phases'} and graph['phases'][0]['kind']=='TABLE',
              'native family: unsupported extra lifecycle/phase module')
        phases=[dict(ph,**cal['phases'][str(j)]) for j,ph in enumerate(graph['phases'])]
        _need(not any(x.get('join_phase',0) for x,_ in members),'native family: late entrants not supported')
        first=phases[0]; groups=first['groups']
        grouped={g:[] for g in range(1,groups+1)}
        for name,(entry,_) in zip(names,members):
            g=entry.get('group',1 if groups==1 else None)
            _need(g in grouped,'native family: missing group assignment')
            grouped[g].append(name)
        _need(all(len(v)>=2 for v in grouped.values()),'native family: empty group')
        start={'kind':'compiled','year':2026,'cutoff':'2026-07-01',
               'entries':[[k,x.get('group',0)] for k,(x,_) in zip(keys,members)],'names':names}
        if exact:
            _need(groups==len(exact['groups']) and first['meetings']==2 and
                  (groups==1 or first['pairing']=='LISTED') and not first.get('round_template'),
                  'native family: opening graph differs from exact ledger')
            start['history']=exact
        elif (audit.get('fields') or {}).get('july1')=='NA':
            _need(not audit.get('july1'),'native family: conflicting cutoff applicability')
        else:
            _need(_refs(audit,'july1'),'native family: verified cutoff ledger missing')
            fragment=native_history_candidate(root,audit)
            _need(fragment is not None and groups==1 and fragment['start']['meetings']==first['meetings'],
                  'native family: exact START programme not compiled for this phase')
            start['history']=fragment['table_start_history']
        rd=audit['roundDates']
        calendar=rd.get('nativeCalendar')
        required={'first_match','last_match','last_match_year_offset','match_weekdays','extra_weekdays','min_rest_days','breaks'}
        _need(isinstance(calendar,dict) and set(calendar)==required,
              'native family: exact native calendar parameters missing')
        _need(all(isinstance(calendar[k],str) for k in ('first_match','last_match','match_weekdays','extra_weekdays')) and
              type(calendar['last_match_year_offset']) is int and calendar['last_match_year_offset'] in (0,1) and
              type(calendar['min_rest_days']) is int and calendar['min_rest_days']>=1 and isinstance(calendar['breaks'],list),
              'native family: invalid native calendar')
        label=native_clubs.ascii_upper(audit['name'],16)
        _need(bool(label),'native family: invalid league display name')
        definition={'name':audit['name'].upper(),'match':_match(dict(audit,regulation=reg)),'table':deepcopy(reg['table']),
                    'phases':phases,'expiry':cal['expiry'],'renew_by_ranks':True}
        specs.append({'row':fid,'division':dv,'start':start,'definition':definition,'calendar':deepcopy(calendar)})
        if reg.get('squad_limits'):
            specs[-1]['squadLimits']={'team_number':number,'comp_id':cid,'division':dv,
                                      'limits':deepcopy(reg['squad_limits'])}
        if dv<len(native['divisions']):
            current=native['divisions'][dv]
            _need(current['teams']==len(names) and current['promoted']==up and
                  not current.get('promoted_po') and not current.get('relegated_po') and
                  (dv+1==len(native['divisions']) or current['relegated']==down) and
                  all(rec['team']['league']==dv for _,rec in members),
                  'native family: existing native membership or movement differs')
        else:
            additions.append({'country':number,'compId':cid,'division':dv,'clubs':names,
                              'promoted':up,'upperRelegated':movements[dv-1][1],
                              'name':[label,label],'row':deepcopy(calendar)})
        if dv<n-1:
            _need(not mv.get('pool'),'native family: intermediate pool needs explicit branch exchange')
        elif down:
            pm=mv.get('pool')
            _need(isinstance(pm,dict) and set(pm)=={'names','count'} and isinstance(pm['names'],list),
                  'native family: verified bottom pool missing')
            _,reserve=_members(root,country,pm,pm['count'])
            poolkeys=[x['club'] for x,_ in reserve]
            _need(not (set(poolkeys)&all_keys) and len(poolkeys)>=down,'native family: invalid pool membership')
            pool={'country':number,'compId':cid,'division':dv,'direct':down,'clubs':[],
                  'nativeClubs':poolkeys,'provenance':'VERIFIED','firstListed':True}
        else:
            _need(not mv.get('pool'),'native family: pool without a sporting exchange')
    return {'country':country,'derivedNativeFamily':True,'nativeLeagues':specs,'newDivisions':additions,
            'bottomPool':pool,'familyRows':[slots[dv]['row'] for dv in range(n)],
            'familyMovement':movements,'familySelector':[number,cid]}


def _league_projection(root,row,audit):
    """Build existing calendar/sport inputs; native publisher checks selectors,
    membership, balanced movement, CE capabilities and roster/gate dependencies.
    """
    import json
    from definition_publish import REVIEW, check_match_override
    tid=row['technicalIdentity']
    base=root/'data_json/worlds/2627/competitions'
    cal=row.get('calendarCompilerInput')
    refs={}
    if cal is None:
        for field in ('identity','participants','format','roundDates','competitionDays'):
            refs[field]=_refs(audit,field)
            _need(refs[field],field+': reviewed field/value evidence missing')
        fmt=league_round_robin(audit.get('format'))
        n,legs,rounds=fmt['teams'],fmt['meetings'],fmt['rounds']
        p=audit.get('participants')
        if isinstance(p,list):
            p={'names':p}
        number,members=_members(root,audit['country'],p,n)
        _need(re.fullmatch(r'div[1-9][0-9]*',tid.get('detail','')),'identity: native division unknown')
        div=int(tid['detail'][3:])-1
        lg=json.loads((base/'leagues.json').read_text(encoding='utf-8-sig'))
        hit=[l for l in lg['leagues'] if l['id']==tid['id'] and
             l['comp']['team_number']==number and l['comp']['type']==0]
        _need(len(hit)==1 and div<len(hit[0]['divisions']),'identity: native league missing')
        native=hit[0]
        _need(native['rounds']==legs and native['divisions'][div]['teams']==n,
              'format: native division must be created/updated by existing family route')
        _need(all(rec['team']['country_number']==number and rec['team']['league']==div for _,rec in members),
              'participants: native division membership differs')
        rd=audit.get('roundDates') or {}
        cd=audit.get('competitionDays') or {}
        _need(isinstance(rd,dict) and isinstance(cd,dict),'calendar: structured round dates/samples missing')
        first,last=rd.get('firstMatch'),rd.get('lastMatch')
        from datetime import date
        _need(date(2026,7,1)<=_calendar_year(first)<=_calendar_year(last)<=date(2027,6,30),
              'july1: calendar-year/pre-cutoff league needs existing native history route')
        _need(isinstance(rd.get('rounds'),list) and len(rd['rounds'])==rounds and
              all(isinstance(x,dict) and set(x)=={'date','midweek'} for x in rd['rounds']),
              'roundDates: full representative dates and midweek classification missing')
        _need(isinstance(cd.get('weekdayWeights'),dict) and isinstance(cd.get('localBreaks'),list)
              and isinstance(cd.get('internationalBreaks'),str),
              'competitionDays: explicit samples/break policies missing')
        files=list((base.parent/'teams').glob('*.json'))
        db=[p for p in files if json.loads(p.read_text(encoding='utf-8-sig')).get('country')==number]
        _need(len(db)==1,'participants: native team DB ambiguous')
        cal={'schema':1,'world':'2627','scope':'VERIFIED_CALENDAR_FIELDS_ONLY_NOT_FULL_SPORTING_CLOSURE',
             'identity':deepcopy(tid),'selector':{'country':number,'compId':native['comp']['comp_id'],'division':div},
             'verification':dict.fromkeys(REVIEW,'V'),'format':{'teams':n,'meetings':legs,'rounds':rounds},
             'nativeDbPath':db[0].relative_to(root).as_posix(),'participantUuids':[r['uuid'] for _,r in members],
             'firstMatch':first,'lastMatch':last,'rounds':deepcopy(rd['rounds']),
             'weekdayWeights':deepcopy(cd['weekdayWeights']),'localBreaks':deepcopy(cd['localBreaks']),
             'internationalBreaks':cd['internationalBreaks'],
             'source':'; '.join(sorted({s.get('url') or s['ref'] for v in refs.values() for s in v})),
             'limits':['Calendar fields only: independent sporting closure and gate required.']}
        # Validate before exposing a reviewed packet, including the native
        # calendar row and exact counts; do not manufacture a calendar selector.
        from definition_publish import compile_row
        compile_row(root,dict(row,calendarCompilerInput=cal),lg,
                    json.loads((base/'league_calendar.json').read_text(encoding='utf-8-sig')),
                    json.loads((base/'international_windows.json').read_text(encoding='utf-8-sig')))
    row['calendarCompilerInput']=deepcopy(cal)
    sport=deepcopy(row.get('sportCompilerInput') or {'schema':1,'world':'2627','identity':deepcopy(tid),
          'selector':deepcopy(cal['selector']),'scope':'REVIEWED_CE_SPORT_FIELDS','fields':{},'verification':{},'sources':{}})
    _need(sport['identity']==tid and sport['selector']==cal['selector'],'sport: selector/identity conflict')
    def put_sport(key,value,source):
        old=sport['fields'].get(key)
        _need(old is None or old==value,'sport: existing reviewed '+key+' differs')
        if old is None:
            sport['fields'][key]=deepcopy(value)
            sport['verification'][key]='V'
            sport['sources'][key]='; '.join(sorted({s.get('url') or s['ref'] for s in source}))
    # An incomplete independent match profile must not discard a valid
    # calendar, table or squad limit. Conflicting fields themselves are excluded.
    blockers=[]
    def independent(key,build):
        try:
            put_sport(key,build(),_refs(audit,'regulation'))
        except (ValueError,KeyError,TypeError,AttributeError) as exc:
            blockers.append(key+': '+str(exc))
            for mapping in ('fields','verification','sources'):
                sport[mapping].pop(key,None)
    if _refs(audit,'regulation'):
        reg=audit.get('regulation') or {}
        if 'match' in reg:
            def match_value():
                val=_match(audit,False)
                check_match_override(val)
                return val
            independent('matchOverride',match_value)
        if 'table' in reg:
            independent('tableOverride',lambda:reg['table'])
        if 'squad_limits' in reg:
            independent('squadLimits',lambda:reg['squad_limits'])
    # A complete six-field witness can be published by the existing
    # reviewed match override route even if other regulation is still P.
    # Do not silently overwrite an already reviewed differing value.
    if not _refs(audit,'regulation') and ('regulation' in audit or audit.get('gapAnswerEvidence')):
        try:
            verified,source=reviewed_match_limits(audit)
            if verified is not None:
                check_match_override(verified)
                put_sport('matchOverride',verified,source)
        except (ValueError,KeyError,TypeError,AttributeError) as exc:
            blockers.append('matchOverride: '+str(exc))
    if blockers:row['legacySportBlockers']=blockers
    movement=audit.get('movement')
    if _refs(audit,'movement') and isinstance(movement,dict):
        # Typed direct counts and explicitly normalized CE special routes only.
        # Preserve annual/biennial, average, eligibility or geographic clauses
        # as unresolved unless the corresponding full family packet exists.
        allowed={'promoted','relegated','parallelLevel','finals','playout'}
        if set(movement)<=allowed and {'promoted','relegated'}<=set(movement):
            try:
                counts={k:movement[k] for k in ('promoted','relegated')}
                _need(all(type(n) is int and n>=0 for n in counts.values()),'movement: invalid counts')
                put_sport('movement',counts,_refs(audit,'movement'))
                for key in ('parallelLevel','finals','playout'):
                    if key in movement:
                        _need(isinstance(movement[key],dict),'movement: invalid '+key)
                        put_sport(key,movement[key],_refs(audit,'movement'))
            except (ValueError,TypeError,KeyError) as exc:
                blockers.append('movement: '+str(exc))
                # Do not publish a reduced special route or a conflicting count.
                for field in ('movement','parallelLevel','finals','playout'):
                    for mapping in ('fields','verification','sources'):
                        sport[mapping].pop(field,None)
        elif not audit.get('familyCompilerInput'):
            blockers.append('movement: conditional/extra clauses require exact CE family route; not reduced to counts')
    if blockers:row['legacySportBlockers']=blockers
    if sport['fields']:
        row['sportCompilerInput']=sport
    else:
        row.pop('sportCompilerInput',None)
    # Already-reviewed native/family packets can be reused verbatim; only
    # exact identity/selector and V fields are eligible for the existing gate.
    family=audit.get('familyCompilerInput')
    if isinstance(family,dict) and _refs(audit,'movement'):
        _need(family.get('schema')==1 and family.get('world')=='2627' and
              family.get('scope')=='REVIEWED_CE_FAMILY_GRAPH' and
              family.get('identity')==tid and family.get('selector')==cal['selector'] and
              isinstance(family.get('fields'),dict) and bool(family['fields']) and
              set(family.get('verification',{}))==set(family['fields']) and
              all(v=='V' for v in family['verification'].values()) and
              all(isinstance(family.get('sources',{}).get(k),str) and family['sources'][k].strip()
                  for k in family['fields']),
              'family: scope or verified fields missing')
        _need('familyCompilerInput' not in row or row['familyCompilerInput']==family,
              'family: existing reviewed packet differs')
        row['familyCompilerInput']=deepcopy(family)
    return row


def historical_facts(audit):
    """Normalize explicitly supplied cutoff fixture facts without inventing a graph.
    Source state and exact named participants remain distinct from native binding.
    Pending fixtures never carry scores; no result on/after START is admitted.
    """
    from datetime import date
    history=audit.get('july1')
    if not isinstance(history,dict) or audit.get('world')!='2627' or audit.get('season') not in ('2026','2026/27'):
        return None
    lists=[history[k] for k in ('matches','historical') if k in history]
    if not lists and not history.get('pending'):
        return None
    _need(not lists or all(isinstance(x,list) and x==lists[0] for x in lists),'history: conflicting match lists')
    cutoff=date(2026,7,1)
    for field in ('cutoffDate','cutoff'):
        if field in history:
            _need(history[field]==cutoff.isoformat(),'history: wrong cutoff')
    out={'cutoff':cutoff.isoformat(),'sourceState':audit.get('fields',{}).get('july1','?'),
         'results':[],'pending':[],'unmapped':[]}
    seen=set()
    occupied=set()
    def reserve(m,day):
        if 'home' not in m and 'away' not in m:
            return  # date-only pending evidence, never a playable pair
        names=[m.get(k) for k in ('home','away')]
        _need(all(isinstance(x,str) and norm(x) for x in names),'invalid or partial pairing')
        keys={(day,norm(x)) for x in names}
        _need(len(keys)==2 and not occupied.intersection(keys),'duplicate fixture club/day')
        occupied.update(keys)
    for i,m in enumerate(lists[0] if lists else []):
        try:
            _need(isinstance(m,dict),'invalid fixture')
            day=date.fromisoformat(m['date'])
            _need(day<cutoff,'result on or after START')
            h,a=m['home'],m['away']
            _need(isinstance(h,str) and isinstance(a,str) and norm(h) and norm(a) and norm(h)!=norm(a),'invalid entrant names')
            scores=[]
            awarded=m.get('status') in ('WALKOVER','AWARDED')
            if 'awardedScore' in m:
                _need(awarded,'awarded score without final awarded status')
                scores.append(m['awardedScore'])
            for keys in (('homeGoals','awayGoals'),('hg','ag')):
                if any(k in m for k in keys):
                    _need(all(k in m for k in keys),'incomplete score')
                    pair=[m[k] for k in keys]
                    if awarded and 'awardedScore' in m and pair==[None,None]:
                        continue
                    scores.append(pair)
            if 'score' in m:scores.append(m['score'])
            _need(scores and all(isinstance(s,list) and len(s)==2 and all(type(x) is int and 0<=x<=255 for x in s) and s==scores[0] for s in scores),'invalid/conflicting score')
            if awarded:
                _need(not m.get('et') and not m.get('extraTime'),'awarded result with extra time')
                _need(scores[0][0]!=scores[0][1] and not m.get('penalties') and not m.get('pens'),
                      'invalid awarded result')
                winner=h if scores[0][0]>scores[0][1] else a
                _need('winner' not in m or m['winner']==winner,'awarded winner conflicts with score')
            key=(m.get('phase'),m.get('group'),m.get('round'),h,a,day)
            _need(key not in seen,'duplicate fixture')
            _need(m.get('status','COMPLETED') in ('COMPLETED','COMPLETED_RESCHEDULED','AWARDED','WALKOVER','FINAL','FINISHED','PLAYED'),'non-final fixture with score')
            reserve(m,day)
            seen.add(key)
            row={k:deepcopy(v) for k,v in m.items() if k not in ('homeGoals','awayGoals','hg','ag','score')}
            row.update(hg=scores[0][0],ag=scores[0][1])
            out['results'].append(row)
        except (ValueError,TypeError,KeyError) as exc:
            out['unmapped'].append('result %d: %s'%(i,str(exc)))
    pending=history.get('pending',[])
    if isinstance(pending,dict):pending=[pending]
    if not isinstance(pending,list):
        out['unmapped'].append('pending: unsupported structure')
        pending=[]
    for i,m in enumerate(pending):
        try:
            _need(isinstance(m,dict) and not any(k in m for k in ('homeGoals','awayGoals','hg','ag','score','awardedScore','winner','penalties','pens','et','extraTime')),'pending carries result or invalid record')
            _need(m.get('status','SCHEDULED') in ('SCHEDULED','RESCHEDULED'),'pending status not scheduled')
            day=date.fromisoformat(m['date'])
            _need(day>=cutoff,'pending date before START')
            reserve(m,day)
            out['pending'].append(deepcopy(m))
        except (ValueError,TypeError,KeyError) as exc:
            out['unmapped'].append('pending %d: %s'%(i,str(exc)))
    return out


def _table_ledger(labels,standings,rows,points,rounds):
    """Check exact source rows. Do not generate fixtures for missing rounds."""
    n=len(labels)
    _need(n>=2 and all(isinstance(k,str) and norm(k) for k in labels) and
          len({norm(k) for k in labels})==n,'ledger: invalid team list')
    stats={k:[0]*7 for k in labels}
    occupied=set()
    pairs=set()
    counts=Counter()
    fixtures=[]
    played=0
    for m in rows:
        h,a,r=m.get('home'),m.get('away'),m.get('round')
        _need(h in stats and a in stats and h!=a and type(r) is int and
              1<=r<=rounds,'ledger: unknown member or invalid round')
        _need((r,h) not in occupied and (r,a) not in occupied and (h,a) not in pairs,
              'ledger: repeated club in round or duplicate home pairing')
        occupied.update(((r,h),(r,a)))
        pairs.add((h,a))
        counts[r]+=1
        rec={k:m[k] for k in ('round','date','home','away')}
        fixtures.append(rec)
        if 'hg' not in m:
            continue
        x,y=m['hg'],m['ag']
        _need(max(x,y)<=31 and not any(m.get(k) for k in ('pens','penalties','et','extraTime'))
              and (m.get('winner') is None or (x!=y and m['winner']==(h if x>y else a))),
              'ledger: unsupported ordinary score or outcome')
        rec.update(hg=x,ag=y)
        played+=1
        for k,gf,ga in ((h,x,y),(a,y,x)):
            t=stats[k]
            result=0 if gf>ga else 1 if gf==ga else 2
            t[0]+=1
            t[1+result]+=1
            t[4]+=gf
            t[5]+=ga
            if points is not None:
                t[6]+=points[result]
    _need(played and isinstance(standings,list) and len(standings)==n,'ledger: missing standings')
    seen=set()
    for row in standings:
        if isinstance(row,dict):
            row=[row[k] for k in ('name','P','W','D','L','GF','GA','pts')]
        _need(isinstance(row,list) and len(row)==8 and row[0] in stats and row[0] not in seen
              and all(type(v) is int for v in row[1:]),'ledger: invalid standings row')
        seen.add(row[0])
        t=stats[row[0]]
        _need(row[1:7]==t[:6] and (points is None or row[7]==t[6]),
              'ledger: standings disagree with results for '+row[0])
        if points is None:
            t[6]=None
    return {'fixtures':sorted(fixtures,key=lambda x:x['round']),'stats':stats,
            'played':played,'pending':len(rows)-played,'rounds':rounds,
            'missing':rounds*(n//2)-len(rows),
            'openRounds':[r for r in range(1,rounds+1) if counts[r]!=n//2]}

def league_ledger(audit):
    """Retain group identities even when adjacent groups have unequal sizes."""
    part=audit.get('participants') or {}
    hist=audit.get('july1') or {}
    fmt=audit.get('format') or {}
    if (audit.get('category')!='LEAGUE_DIVISION' or not isinstance(hist,dict) or
            not hist.get('matches') or not hist.get('standings') or
            not isinstance(part,dict) or not isinstance(part.get('names'),list)):
        return None
    facts=historical_facts(audit)
    if facts is None:
        return None
    _need(not facts['unmapped'],'ledger: '+', '.join(facts['unmapped']))
    rows=facts['results']+facts['pending']
    labels=part['names']
    _need(len(labels)==fmt.get('teams') and len({norm(x) for x in labels})==len(labels),
          'ledger: roster count or identity mismatch')
    rule=(audit.get('regulation') or {}).get('researchPoints') or {}
    points=None
    if rule.get('status')=='V':
        points=[rule[k] for k in ('win','draw','loss')]
        _need(all(type(v) is int and 0<=v<=255 for v in points),'ledger: invalid points')
    standings=hist['standings']
    groups=part.get('groups')
    if groups is not None:
        first=(fmt.get('stages') or {}).get('firstPhase') or {}
        rounds=first.get('rounds')
        _need(isinstance(groups,dict) and isinstance(standings,dict) and groups and
              set(groups)==set(standings)=={m.get('group') for m in rows} and
              all(isinstance(v,list) and len(v)>=2 for v in groups.values()) and
              sorted(len(v) for v in groups.values())==sorted(fmt['groups']) and
              Counter(k for v in groups.values() for k in v)==Counter(labels),
              'ledger: group membership or table mismatch')
        _need(type(rounds) is int and rounds>0 and
              all(rounds==2*(len(v) if len(v)%2 else len(v)-1) for v in groups.values()) and
              first.get('matches')==rounds*sum(len(v)//2 for v in groups.values()),
              'ledger: unsupported first group phase')
        tables={g:_table_ledger(names,standings[g],[m for m in rows if m['group']==g],points,rounds)
                for g,names in groups.items()}
    else:
        _need(all('group' not in m for m in rows),'ledger: unbound group')
        if 'rounds' in fmt:
            rr=league_round_robin(fmt)
            _need(rr['meetings']==2,'ledger: double round robin required')
            rounds=rr['rounds']
        elif hist.get('cutoffDate') and not facts['pending'] and len(rows)==len(labels)*(len(labels)-1):
            # One complete historical segment only. The annual format is separate.
            rounds=2*(len(labels) if len(labels)%2 else len(labels)-1)
        else:
            return None
        tables={'1':_table_ledger(labels,standings,rows,points,rounds)}
    return {'groups':tables,'sourceState':facts['sourceState'],'pointsChecked':points is not None,
            'cutoff':facts['cutoff'],'missing':sum(t['missing'] for t in tables.values())}

def ledger_averages(audit,ledger):
    """Cross-check annual snapshots without treating a missing year as zero."""
    history=audit['july1']
    source=history.get('averageHistory')
    if not source:
        return {}
    _need(ledger['pointsChecked'] and len(ledger['groups'])==1,
          'averages: checked ordinary table required')
    stats=next(iter(ledger['groups'].values()))['stats']
    resolved=history.get('averageResolution')
    result={}
    def pair(obj):
        if obj is None:
            return None
        p=obj['points']
        n=obj.get('played',obj.get('matches'))
        _need('played' in obj or 'matches' in obj,'averages: missing denominator')
        _need(obj.get('matches',n)==n,'averages: conflicting denominator')
        if p is None and n is None:
            return None
        _need(type(p) is int and type(n) is int and n>0,'averages: incomplete annual record')
        return [p,n]
    _need(('rows' in source)!=('averages' in source),'averages: ambiguous source')
    used=False
    for row in source.get('rows',source.get('averages')):
        name=row['club']
        _need(name in stats and name not in result,'averages: unknown or duplicate club')
        now=pair(row['current2026'])
        _need(now==[stats[name][6],stats[name][0]],'averages: current standings mismatch '+name)
        if 'rows' in source:
            prior=[pair(row[k]) for k in ('prior2024','prior2025')]
            total=[row['totalPoints'],row['totalMatches']]
            _need(total==row['exactRatio'],'averages: conflicting exact ratio')
        else:
            seasons=row['seasons2024and2025']
            _need([v['year'] for v in seasons]==[2024,2025],'averages: wrong season')
            prior=list(map(pair,seasons))
            total=[row['numerator'],row['denominator']]
            if 'alternatives2025' in row:
                _need(isinstance(resolved,dict) and resolved.get('status')=='V_SOURCE_RECONCILIATION'
                      and resolved.get('club')==name and resolved.get('proof') and
                      prior[1] is None and total==[None,None],'averages: unresolved competing sources')
                fix=resolved['cutoff2026']
                choice=pair(resolved['resolvedHistorical2025'])
                _need(choice and fix==history.get('averageReconciliation') and
                      choice==pair(fix['historical2025']) and pair(fix['historical2024'])==prior[0]
                      and pair(fix['current2026'])==now and
                      list(map(pair,row['alternatives2025'])).count(choice)==1,
                      'averages: reconciliation disagrees with source')
                prior[1]=choice
                total=[fix['numerator'],fix['denominator']]
                used=True
        _need(not (prior[0] and not prior[1]) and all(type(v) is int for v in total)
              and total==[sum(v[i] for v in prior+[now] if v) for i in range(2)],
              'averages: inconsistent totals '+name)
        result[name]={'prior':prior,'current':now,'ratio':total}
    _need(set(result)==set(stats) and (not resolved or used),'averages: coverage or resolution mismatch')
    return result

def bind_ledger(audit,ledger,members):
    labels=audit['participants']['names']
    ids={name:entry['club'] for name,(entry,_) in zip(labels,members)}
    _need(len(ids)==len(labels)==len(members)==len(set(ids.values())) and
          all(name in ids for t in ledger['groups'].values() for name in t['stats']),
          'ledger: incomplete native binding')
    return {g:[dict(m,home=ids[m['home']],away=ids[m['away']]) for m in table['fixtures']]
            for g,table in ledger['groups'].items()}


def exact_table_start(audit,ledger,members,reg):
    """Emit only fully witnessed programmes. Pending is not a postponement."""
    hist=audit['july1']
    _need(all(_refs(audit,k) for k in ('participants','format','july1','regulation')) and
          hist.get('cutoffDate')==ledger['cutoff'] and not ledger['missing'] and
          ledger['pointsChecked'] and not set(hist)-{'cutoffDate','matches','pending','standings','counts'},
          'ledger: incomplete or unreviewed opening')
    pending=hist['pending'] if isinstance(hist['pending'],list) else [hist['pending']]
    common={'round','group','date','home','away','status'}
    _need(all(set(m)<=common and m.get('status','SCHEDULED')=='SCHEDULED' for m in pending)
          and all(set(m)<=common|{'homeGoals','awayGoals','hg','ag','score','winner'}
                  and m.get('status','COMPLETED')=='COMPLETED' for m in hist['matches']),
          'ledger: extra source facts need dedicated review')
    rule=audit['regulation']['researchPoints']
    table=reg['table']
    _need(table.get('points')==[rule[k] for k in ('win','draw','loss')] and
          not table.get('draw_penalties') and not table.get('carry_stage'),
          'ledger: ordinary scoring differs')
    bound=bind_ledger(audit,ledger,members)
    by_name=dict(zip(audit['participants']['names'],[e for e,_ in members]))
    out={}
    for key,t in ledger['groups'].items():
        indices={by_name[name].get('group',1 if len(bound)==1 else None) for name in t['stats']}
        _need(len(indices)==1,'ledger: split native group')
        index=indices.pop()
        _need(type(index) is int and 1<=index<=len(bound) and index not in out,
              'ledger: ambiguous native group')
        rows=bound[key]
        prefix=max(m['round'] for m in rows if 'hg' in m)
        _need(all(('hg' in m)==(m['round']<=prefix) for m in rows),
              'ledger: pending inside played prefix needs postponement evidence')
        out[index]={'prefix_rounds':prefix,'fixtures':rows,'deductions':[]}
    return {'cutoff':ledger['cutoff'],'groups':[out[i] for i in sorted(out)]}

def native_history_candidate(root, audit):
    """Compile a complete played phase into the existing adopt START vocabulary.

    Independently validate a real UUID crosswalk, result totals, dates and
    standings. Only historical complete round-robin phases are supported here;
    future fixtures, deductions, later phases and lifecycle remain separate.
    The returned fragment is a candidate, not an approval or published history.
    """
    from datetime import date
    from collections import Counter
    if audit.get('category')!='LEAGUE_DIVISION':
        return None
    part, history = audit.get('participants') or {}, audit.get('july1') or {}
    if not isinstance(part,dict) or not isinstance(part.get('names'),list) or not isinstance(history,dict):
        return None
    if not (history.get('matches') and history.get('standings') and history.get('cutoffDate')):
        return None
    # This route builds a completed phase, not an incomplete league's
    # future programme. Keep partial ledgers for the independent converter.
    if not part.get('nativeBindings') and (history.get('pending') or not history.get('cutoffDate')):
        return None
    _need(_refs(audit,'participants'),'participants: source membership not verified')
    points=(audit.get('regulation') or {}).get('researchPoints') or {}
    _need(points.get('status')=='V' and all(type(points.get(k)) is int and points[k]==v for k,v in (('win',3),('draw',1),('loss',0))),
          'history: verified 3/1/0 scoring rule missing')
    number,members=_members(root,audit['country'],part)
    labels=part['names']
    names={label:rec['team']['team_name'] for label,(_,rec) in zip(labels,members)}
    _need(len(set(names.values()))==len(names),'history: duplicate native name')
    cutoff=date.fromisoformat(history['cutoffDate'])
    _need(cutoff==date(2026,7,1),'history: wrong START cutoff')
    matches=history['matches']
    _need(isinstance(matches,list) and len(labels)>1,'history: unsupported full table')
    n=len(labels)
    totals={k:[0,0,0,0,0,0,0] for k in labels}
    pairs,rounds,seen_day,seen_round=Counter(),{},set(),set()
    status=Counter()
    for x in matches:
        home,away=x['home'],x['away']
        day=date.fromisoformat(x['date'])
        rnd,hg,ag=x['round'],x['homeGoals'],x['awayGoals']
        _need(home in names and away in names and home!=away and day<cutoff
              and type(rnd) is int and rnd>0
              and type(hg) is int and type(ag) is int and 0<=hg<=255 and 0<=ag<=255,
              'history: invalid historical fixture')
        _need(x.get('status') in ('COMPLETED','COMPLETED_RESCHEDULED','AWARDED'),
              'history: non-final result')
        status[x['status']]+=1
        for label,gf,ga in ((home,hg,ag),(away,ag,hg)):
            _need((label,day) not in seen_day and (label,rnd) not in seen_round,
                  'history: date or round collision')
            seen_day.add((label,day));seen_round.add((label,rnd))
            t=totals[label];t[0]+=1;t[1 if gf>ga else 2 if gf==ga else 3]+=1
            t[4]+=gf;t[5]+=ga;t[6]+=3 if gf>ga else 1 if gf==ga else 0
        pairs[frozenset((home,away))]+=1
        rounds.setdefault(rnd,[]).append(x['date'])
    _need(len(pairs)==n*(n-1)//2 and len(set(pairs.values()))==1,'history: incomplete pair coverage')
    meetings=next(iter(pairs.values()))
    cycle=n if n%2 else n-1
    _need(1<=meetings<=4 and set(rounds)==set(range(1,meetings*cycle+1))
          and all(len(ds)==n//2 for ds in rounds.values()),'history: incomplete full phase')
    standings=history['standings']
    _need(isinstance(standings,list) and len(standings)==n
          and all(isinstance(r,list) and len(r)==8 and r[0] in totals and r[1:]==totals[r[0]] for r in standings)
          and len({r[0] for r in standings})==n,'history: source table differs from ledger')
    start={'year':2026,'cutoff':cutoff.isoformat(),'names':names,'meetings':meetings,
           'prefixRounds':len(rounds),'results':deepcopy(matches),
           'roundDates':[{'round':r,'dates':sorted(ds)} for r,ds in sorted(rounds.items())]}
    # Reuse the production START compiler, not a second sports engine.
    import adopt
    notes=[]
    keys,typed=adopt.league_programme(root,number,start,notes)
    _need(len(keys)==n and len(typed['groups'])==1
          and len(typed['groups'][0]['fixtures'])==len(matches)
          and all('hg' in x and 'ag' in x for x in typed['groups'][0]['fixtures']),
          'history: START compiler lost a historical result')
    return {'nativeCountry':number,'participantUuids':[rec['uuid'] for _,rec in members],
            'start':start,'table_start_history':typed,'sourceState':audit['fields'].get('july1','?'),
            'resultStatuses':dict(status),'exceptions':deepcopy(history.get('exceptions',[])),
            'scope':'PARTIAL_NATIVE_START_NOT_APPROVAL_OR_RUNTIME'}


def operational_row(root,row,audit=None):
    """Read-time projection; existing verified compiler inputs have priority."""
    from pathlib import Path
    root=Path(root)
    row=deepcopy(row)
    if row.get('world')!='2627' or row.get('conflicts'):
        return row
    if audit is None:
        audits=row.get('pilotResearchAudits') or row.get('pilotResearchAudit')
        if isinstance(audits,list):
            if len(audits)!=1:
                return row
            audit=audits[0]
        else:
            audit=audits
    if not isinstance(audit,dict):
        return row
    tid=row.get('technicalIdentity') or {}
    if (audit.get('world')!=row['world'] or audit.get('country')!=tid.get('country') or
            audit.get('category')!=tid.get('category') or audit.get('season') not in ('2026','2026/27')):
        return row
    if any(row.get(k) for k in ('ceDefinitionCompilerInput','cupResearchInput','seededCupResearchInput')):
        return row
    # The checked, explicit source-to-existing-row crosswalk supplies technical
    # identity. It does not certify sporting rules or change the source audit.
    if audit.get('legacyCanonicalIdentity')==tid and _refs(audit,'name'):
        audit=deepcopy(audit)
        audit['fields']['identity']='V'
    if tid.get('category')=='LEAGUE_DIVISION':
        try:
            ledger=league_ledger(audit)
            if ledger:
                row['legacyLedgerCandidate']=ledger
                ledger['averages']=ledger_averages(audit,ledger)
        except (ValueError,KeyError,TypeError,IndexError,OSError,AttributeError) as exc:
            row['legacyLedgerBlocker']=str(exc)
        try:
            candidate=native_history_candidate(root,audit)
            if candidate is not None:
                row['legacyNativeStartCandidate']=candidate
        except (ValueError,KeyError,TypeError,IndexError,OSError,AttributeError) as exc:
            row['legacyNativeStartBlocker']=str(exc)
    try:
        if tid['category']=='LEAGUE_DIVISION':
            return _league_projection(root,row,audit)
        if tid['category'] not in ('NATIONAL_CUP','LEAGUE_CUP','SUPERCUP_OR_INTERCONTINENTAL','PROMOTION_PLAYOFF','REGIONAL_STATE_LEAGUE'):
            return row
        values=_cup_projection(root,row,audit)
        refs=[]
        for field in values:
            if field=='calendar':
                refs+=_refs(audit,'calendar')+_refs(audit,'roundDates')+_refs(audit,'competitionDays')
            elif field=='identity':
                refs+=_refs(audit,'name')+_refs(audit,'identity')
            else:
                refs+=_refs(audit,field)
        # A reviewed movement consisting solely of the same successor graph
        # is retained for exact comparison by compile_ce (no second writer).
        # Existing matrix field verification is preserved, except exact new V
        # claims with source evidence; no P/I to V inferred from mere presence.
        states=dict(row.get('operationalFields',row.get('fields',{})))
        for field in values:
            if _refs(audit,field) or field=='identity' or field=='calendar':
                states[field]='V'
        for field in ('name','roundDates','competitionDays','seasonChange'):
            if _refs(audit,field):
                states[field]='V'
        row['operationalFields']=states
        row['ceDefinitionCompilerInput']=dict(values,sources=refs)
        return row
    except (ValueError,KeyError,TypeError,IndexError,OSError,AttributeError) as exc:
        # Use the existing compiler/report classifier; no alternate taxonomy.
        row['legacyOperationalBlocker']=str(exc)
        return row


def _mixed_calendar_selftest():
    from gap_exchange import mixed_preliminary_shape
    fmt={'phase1':{'entrants':5,'singleTies':1,'triangularGroups':1,'advanceEachTriangular':1,
                   'advance':2,'nominalMatches':4},
         'phase2':{'entrants':4,'advance':2,'nominalMatches':2},
         'remaining':{'entrants':4,'knockoutSlots':[2,1],'thirdPlace':False},'nominalTotal':9}
    shape=mixed_preliminary_shape(fmt)
    days=['2026-06-01','2026-06-02','2026-06-04','2026-07-01']
    audit={'world':'2627','season':'2026','sources':['https://example.org/cup'],
           'fields':{'format':'V','roundDates':'V','july1':'V'},
           'format':{'phaseDetails':fmt},'regulation':{'table':{'points':[3,1,0]}},
           'roundDates':{'dateProfile':{'phase1':days,'phase2':['2026-07-11','2026-07-12'],
                                        'semifinal':['2026-08-03']*2,'final':['2026-08-18']},
                         'phase2Slots':[{'ref':'B2','date':'2026-07-11'},{'ref':'B1','date':'2026-07-12'}]},
           'july1':{'historical':[
               dict(date=days[0],sourceRef='A1',tie=1,home='X',away='Y',score=[0,0],pens=[5,4]),
               dict(date=days[1],sourceRef='GR',group='G',round=1,home='C',away='D',score=[1,0]),
               dict(date=days[2],sourceRef='GR',group='G',round=2,home='D',away='E',
                    awardedScore=[0,3],status='WALKOVER')],
               'pending':[dict(date=days[3],ref='GR',round=3,home='E',away='C')],
               'groupStates':[{'group':'G','rows':[['C',1,3,1,0],['D',2,0,0,4],['E',1,3,3,0]]}]}}
    rules=[{},{},{'tieRefs':['B1','B2']},{},{}]
    before=deepcopy(audit)
    bound=bind_mixed_slots(audit,shape,rules)
    assert bound[2]=={'first_edition_tie_days':['2026-07-12','2026-07-11']}
    assert audit==before and 'tieRefs' in rules[2]
    for defect in ('P','slot','profile','score','pending','status','collision','winner','table','cutoff','pair','foreign'):
        bad=deepcopy(audit)
        history=bad['july1']
        fixtures=history['historical']
        order=deepcopy(rules)
        if defect=='P': bad['fields']['roundDates']='P'
        elif defect=='slot': bad['roundDates']['phase2Slots'][1]['ref']='B2'
        elif defect=='profile': bad['roundDates']['dateProfile']['phase2'][0]='2026-07-13'
        elif defect=='score': fixtures[0]['pens']=[4,4]
        elif defect=='pending': history['pending'][0]['score']=[0,0]
        elif defect=='status': history['pending'][0]['status']='COMPLETED'
        elif defect=='collision':
            fixtures[2]['date']=days[1]
            bad['roundDates']['dateProfile']['phase1'][2]=days[1]
        elif defect=='winner': fixtures[0]['winner']='Y'
        elif defect=='table': history['groupStates'][0]['rows'][0][2]=4
        elif defect=='cutoff': history['cutoff']='2026-07-02'
        elif defect=='pair': history['pending'][0].pop('away')
        elif defect=='foreign': order[2]['tieRefs'][0]='Z1'
        try:bind_mixed_slots(bad,shape,order)
        except ValueError:pass
        else:raise AssertionError('unsafe mixed calendar: '+defect)


def _league_ledger_selftest():
    audit={'world':'2627','country':'AAA','season':'2026','category':'LEAGUE_DIVISION',
           'fields':{k:'V' for k in ('participants','july1','format','regulation')},
           'sources':['https://example.org/league'],'format':{'teams':2,'rounds':2},
           'participants':{'names':['A','B']},
           'regulation':{'researchPoints':dict(status='V',win=3,draw=1,loss=0)},
           'july1':{'cutoffDate':'2026-07-01',
                    'matches':[dict(round=1,date='2026-06-30',home='A',away='B',score=[2,0])],
                    'pending':[dict(round=2,date='2026-07-01',home='B',away='A')],
                    'standings':[['A',1,1,0,0,2,0,3],['B',1,0,0,1,0,2,0]]}}
    members=[({'club':k},{}) for k in ('9:7','9:8')]
    reg={'table':{'points':[3,1,0]}}
    before=deepcopy(audit)
    group=exact_table_start(audit,league_ledger(audit),members,reg)['groups'][0]
    assert group['prefix_rounds']==1 and group['fixtures'][0]['hg']==2
    assert group['fixtures'][1]==dict(round=2,date='2026-07-01',home='9:8',away='9:7')
    assert audit==before
    for defect in ('P','pair','round','points','foreign','missing','alias','pending','order'):
        bad=deepcopy(audit)
        h=bad['july1']
        ids=deepcopy(members)
        if defect=='P': bad['fields']['july1']='P'
        elif defect=='pair': h['pending'][0].update(home='A',away='B')
        elif defect=='round': h['pending'][0]['round']=1
        elif defect=='points': h['standings'][0][-1]=2
        elif defect=='foreign': h['pending'][0]['away']='C'
        elif defect=='missing': h['pending']=[]
        elif defect=='alias': ids[1]=ids[0]
        elif defect=='pending': h['pending'][0]['score']=[0,0]
        elif defect=='order': h['matches'][0]['round'],h['pending'][0]['round']=2,1
        try:exact_table_start(bad,league_ledger(bad),ids,reg)
        except ValueError:pass
        else:raise AssertionError('unsafe league programme: '+defect)


def operational_selftest():
    _league_ledger_selftest()
    _mixed_calendar_selftest()
    from tempfile import TemporaryDirectory
    from pathlib import Path
    import json
    with TemporaryDirectory() as td:
        root=Path(td)
        base=root/'data_json/worlds/2627'
        (base/'teams').mkdir(parents=True)
        (base/'competitions').mkdir()
        (root/'docs').mkdir()
        (base/'competitions/team_files.json').write_text(json.dumps({'files':[{'number':22,'fifa':'AAA'}]}))
        (base/'teams/T.json').write_text(json.dumps({'country':22,'teams':[
            {'uuid':'u'+str(i),'team':{'country_number':22,'team_ordinal':i,'team_name':n,'league':0}}
            for i,n in enumerate(('ALPHA','BETA'))]}))
        refs=['https://example.org/rules']
        audit={'world':'2627','country':'AAA','category':'NATIONAL_CUP','name':'Example Cup','season':'2026/27',
               'sources':refs,'fields':dict.fromkeys(('name','identity','participants','format','regulation',
                    'roundDates','competitionDays','qualification','seasonChange'),'V'),
               'participants':{'names':['ALPHA','BETA'],'count':2},
               'format':{'teams':2,'phases':[{'kind':'KNOCKOUT','pairing':'DRAW','match':{'legs':1,'penalties':1,'extra_time':0},
                    'window':{'first':'08-15','last':'08-20','weekdays':'SAT','rest':2},
                    'first_edition_days':['2026-08-15']}]},
               'regulation':{'match':{'bench':7,'subs':5,'windows':3,'halftime_free':1,
                       'et_extra_subs':0,'et_extra_windows':0,'discipline':1}},
               'roundDates':{'expiry':{'date':'08-21','year_offset':0}},
               'qualification':{'next_entrants':[{'source':'LEAGUE_MEMBERS','league':{'country':22,'comp_id':1,'division':0}}]}}
        audit['fields'].update(movement='NA',july1='NA',evolution='NA')
        row={'world':'2627','row':1,'name':'Example Cup','technicalIdentity':{'world':'2627','country':'AAA',
             'id':'example','detail':'','category':'NATIONAL_CUP'},'fields':audit['fields']}
        result=operational_row(root,row,audit)
        assert 'ceDefinitionCompilerInput' in result,result
        val=result['ceDefinitionCompilerInput']
        assert val['participants']['first_edition']['entrants'][0]['club']=='22:1'
        assert val['format']['phases'][0]['kind']=='KNOCKOUT'
        assert val['participants']['next_entrants'][0]['source']=='LEAGUE_MEMBERS'
        assert 'ceDefinitionCompilerInput' not in row
        # Matrix-only nominal alias with a real, exactly validated native slot.
        import country_operational as co
        import country_data
        matrix=root/country_data.MATRIX
        matrix.parent.mkdir(parents=True,exist_ok=True)
        matrix.write_text('{"rows":[],"ceOnlyEntries":[]}',encoding='utf-8')
        full='ALPHA FOOTBALL CLUB LONG NAME'
        binding={'schema':'swos-packet-1','domain':'club','world':'2627','season':'2026-27',
                 'identity':{'key':'2627:AAA:CLUB:ALPHA','country':'AAA','name':full},
                 'fields':{'name':{'state':'V','value':full,'sources':[{'ref':'test'}]},
                           'identity':{'state':'V','value':{'stableClub':'22:1','uuid':'u0','country':'AAA'},'sources':[{'ref':'test'}]}},
                 'catalogueSourceIds':{'EFEM':'123'},
                 'provenance':{'producer':'native_clubs:catalogue_registration'}}
        plan={}
        co.stage_catalogue_bindings(root,'AAA',[binding],plan)
        cp=co.path(root,'AAA','2627');cp.parent.mkdir(parents=True,exist_ok=True);cp.write_bytes(plan[cp])
        linked=deepcopy(audit);linked['participants']['names'][0]=full
        assert operational_row(root,row,linked)['ceDefinitionCompilerInput']['participants']['first_edition']['entrants'][0]['club']=='22:1'
        stale=json.loads(cp.read_bytes())
        stale[co.CATALOGUE_BINDINGS][binding['identity']['key']]['fields']['identity']['value']['uuid']='u1'
        cp.write_text(json.dumps(stale),encoding='utf-8')
        assert 'ceDefinitionCompilerInput' not in operational_row(root,row,linked)
        conflict=deepcopy(binding)
        conflict['identity']['name']=conflict['fields']['name']['value']='BETA'
        plan={}
        cp.unlink()
        co.stage_catalogue_bindings(root,'AAA',[conflict],plan);cp.write_bytes(plan[cp])
        assert 'ceDefinitionCompilerInput' not in operational_row(root,row,audit)
        cp.unlink()
        bad=deepcopy(audit);bad['participants']['names'][1]='UNKNOWN'
        absent=[]
        _,partial=_members(root,'AAA',bad['participants'],coverage=absent)
        assert [e['club'] for e,_ in partial]==['22:1'] and absent==['UNKNOWN']
        assert 'ceDefinitionCompilerInput' not in operational_row(root,row,bad)
        bad=deepcopy(audit);bad['fields']['qualification']='P'
        assert 'ceDefinitionCompilerInput' not in operational_row(root,row,bad)
        successor=deepcopy(audit)
        successor['movement']=deepcopy(successor['qualification'])
        successor['fields']['movement']='V'
        result=operational_row(root,row,successor)['ceDefinitionCompilerInput']
        assert result['movement']['next_entrants']==result['participants']['next_entrants']
        successor['movement']['next_entrants'][0]['league']['division']=1
        assert 'ceDefinitionCompilerInput' not in operational_row(root,row,successor)
        optional=deepcopy(audit);optional['fields']['movement']='?'
        assert 'ceDefinitionCompilerInput' in operational_row(root,row,optional)
        bad=deepcopy(audit);bad['season']='2026'
        assert 'ceDefinitionCompilerInput' not in operational_row(root,row,bad)
        # Fully verified single-match template, no pre-written CE phase graph.
        compact=deepcopy(audit)
        compact['format']={'teams':2,'description':'single match','pairing':'DRAW','higher_home':1,
                           'matchRules':{'extraTime':False,'penalties':True}}
        compact['roundDates'].update(firstMatch='2026-08-15',
            window={'first':'08-15','last':'08-20','weekdays':'SAT','rest':2})
        got=operational_row(root,row,compact)['ceDefinitionCompilerInput']
        assert got['format']['phases'][0]['kind']=='KNOCKOUT'
        assert got['calendar']['phases']['0']['first_edition_days']==['2026-08-15']
        for field in ('pairing','matchRules','higher_home'):
            invalid=deepcopy(compact);invalid['format'].pop(field)
            assert 'ceDefinitionCompilerInput' not in operational_row(root,row,invalid)
        deferred=deepcopy(audit)
        deferred['season']='2026'
        deferred['participants']={'from_sources':True,'count':2}
        deferred['qualification']={'next_entrants':[{'source':'CUP_WINNER','competition':100},
            {'source':'CUP_WINNER','competition':101,'else_next':True}]}
        result=operational_row(root,row,deferred)['ceDefinitionCompilerInput']
        assert result['participants']['first_edition']=={'year':2026,'from_sources':True}
        for change in ({'count':3},{'names':['ALPHA','BETA']}):
            unsafe=deepcopy(deferred);unsafe['participants'].update(change)
            assert 'ceDefinitionCompilerInput' not in operational_row(root,row,unsafe)
        unsafe=deepcopy(deferred);unsafe['format']['phases'][0]['first_edition_days']=['2026-06-15']
        assert 'ceDefinitionCompilerInput' not in operational_row(root,row,unsafe)
        # Raw source ledger -> actual CE definition input, not a second
        # report or a pre-written historical CE object.
        source=deepcopy(audit)
        teamfile=base/'teams/T.json'
        original=teamfile.read_text()
        teams=json.loads(original)
        teams['teams'] += [{'uuid':'u'+str(i),'team':{'country_number':22,'team_ordinal':i,'team_name':n,'league':0}}
                           for i,n in ((2,'GAMMA'),(3,'DELTA'))]
        teamfile.write_text(json.dumps(teams))
        source['season']='2026'
        source['participants']={'names':['ALPHA','BETA','GAMMA','DELTA'],'count':4}
        source['format']={'teams':4,'phases':[
            {'kind':'KNOCKOUT','pairing':'DRAW','match':{'legs':1,'penalties':1,'extra_time':0},
             'window':{'first':'06-20','last':'07-05','weekdays':'SAT,SUN','rest':2}},
            {'kind':'KNOCKOUT','pairing':'DRAW','match':{'legs':1,'penalties':1,'extra_time':0},
             'window':{'first':'07-12','last':'07-12','weekdays':'SUN','rest':2},'first_edition_days':['2026-07-12']}]}
        source['fields']['july1']='V'
        source['july1']={'cutoffDate':'2026-07-01',
            'historical':[{'tie':1,'phase':1,'date':'2026-06-20','home':'ALPHA','away':'BETA',
                           'homeGoals':None,'awayGoals':None,'awardedScore':[3,0],'status':'WALKOVER','winner':'ALPHA'}],
            'pending':[{'tie':2,'phase':1,'date':'2026-07-05','home':'GAMMA','away':'DELTA','status':'SCHEDULED'}]}
        before=deepcopy(source)
        result=operational_row(root,row,source)
        got=result['ceDefinitionCompilerInput']
        assert got['format']['phases'][0]['first_year_pairs']==[[1,2],[3,4]]
        assert got['calendar']['phases']['0']['first_edition_tie_days']==['2026-06-20','2026-07-05']
        assert got['july1']=={'historical':[{'club_start':True,'year':2026,'phase':1,'tie':1,
            'date':'2026-06-20','home':'22:1','away':'22:2','hg':3,'ag':0,'pre_start':True}]}
        assert source==before and operational_row(root,row,source)==result
        penalty=deepcopy(source)
        penalty['july1']['historical'][0]={'tie':1,'phase':1,'date':'2026-06-20','home':'ALPHA','away':'BETA',
                                            'homeGoals':1,'awayGoals':1,'penalties':[4,5],'winner':'BETA'}
        assert operational_row(root,row,penalty)['ceDefinitionCompilerInput']['july1']['historical'][0]['pens']==[4,5]
        for field,value in (('winner','BETA'),('awardedScore',[0,0]),('homeGoals',1),
                            ('date','2026-07-01'),('tie',2)):
            invalid=deepcopy(source)
            invalid['july1']['historical'][0][field]=value
            assert 'ceDefinitionCompilerInput' not in operational_row(root,row,invalid)
        for field,value in (('home','ALPHA'),('away','UNKNOWN'),('awardedScore',[3,0]),('date','2026-06-30')):
            invalid=deepcopy(source)
            invalid['july1']['pending'][0][field]=value
            assert 'ceDefinitionCompilerInput' not in operational_row(root,row,invalid)
        invalid=deepcopy(source)
        invalid['fields']['july1']='P'
        assert 'ceDefinitionCompilerInput' not in operational_row(root,row,invalid)
        invalid=deepcopy(source)
        invalid['format']['phases'][0]['first_edition_tie_days']=['2026-06-21','2026-07-05']
        assert 'ceDefinitionCompilerInput' not in operational_row(root,row,invalid)
        # Mixed source opening: ordinary triangle and KO use the same
        # first-edition native membership. All source rounds and cutoff rows
        # are witnessed, no CE-shaped history in input.
        mix=deepcopy(source)
        mix['participants']={'entrants':[{'name':n,'join_phase':0 if i<2 else 1,
            **({'group':1} if i>=2 else {})} for i,n in enumerate(('ALPHA','BETA','GAMMA','DELTA','EPSILON'))],
            'count':5}
        mixteams=json.loads(teamfile.read_text())
        mixteams['teams'].append({'uuid':'u4','team':{'country_number':22,'team_ordinal':4,
            'team_name':'EPSILON','league':0}})
        teamfile.write_text(json.dumps(mixteams))
        mix['format']={'teams':5,'phases':[
            {'kind':'KNOCKOUT','pairing':'DRAW','higher_home':1,
             'match':{'legs':1,'penalties':1,'extra_time':0},
             'window':{'first':'06-20','last':'07-05','weekdays':'SAT,SUN','rest':2}},
            {'kind':'TABLE','pairing':'LISTED','groups':1,'meetings':1,'qualify':1,
             'parallel':True,'entry_only':True,
             'window':{'first':'06-20','last':'07-05','weekdays':'SAT,SUN','rest':2}},
            {'kind':'KNOCKOUT','pairing':'DRAW','higher_home':1,'qualifier_phases':[1,2],
             'match':{'legs':1,'penalties':1,'extra_time':0},
             'window':{'first':'07-12','last':'07-12','weekdays':'SUN','rest':2},
             'first_edition_days':['2026-07-12']}]}
        mix['fields']['table']='V'
        mix['regulation']['table']={'points':[3,1,0],'tiebreak':['POINTS','GOAL_DIFF','GOALS_FOR','LOT'],
                                    'provenance':'VERIFIED'}
        mix['july1']={'cutoffDate':'2026-07-01','historical':[
            {'phase':1,'tie':1,'home':'ALPHA','away':'BETA','date':'2026-06-20','hg':1,'ag':0},
            {'phase':2,'round':1,'home':'GAMMA','away':'DELTA','date':'2026-06-20','hg':2,'ag':0},
            {'phase':2,'round':2,'home':'EPSILON','away':'GAMMA','date':'2026-06-27','hg':0,'ag':1}],
            'pending':[{'phase':2,'round':3,'home':'DELTA','away':'EPSILON','date':'2026-07-05'}],
            'groupStates':[{'group':'A','rows':[['GAMMA',2,6,3,0],['DELTA',1,0,0,2],
                                                ['EPSILON',1,0,0,1]]}]}
        before=deepcopy(mix)
        _,mm=_members(root,'AAA',mix['participants'],5)
        mw=mixed_entry_history(mix,mix['participants'],mm)
        assert mw['first_year_pairs']==[[1,2]] and len(mw['historical'])==1
        tw=mw['table_start_history']
        assert tw['phase']==1 and tw['groups'][0]['prefix_rounds']==2
        assert 'hg' not in tw['groups'][0]['fixtures'][2]
        result=operational_row(root,row,mix)
        assert result['ceDefinitionCompilerInput']['july1']=={'historical':mw['historical'],
                                                            'table_start_history':tw},result
        assert 'first_edition_days' not in result['ceDefinitionCompilerInput']['calendar']['phases']['1']
        assert mix==before and operational_row(root,row,mix)==result
        for defect in ('unverified','pair','round','points','phase','future','duplicate'):
            unsafe=deepcopy(mix)
            if defect=='unverified': unsafe['fields']['july1']='P'
            elif defect=='pair': unsafe['july1']['pending'][0].pop('away')
            elif defect=='round': unsafe['july1']['historical'][1].pop('round')
            elif defect=='points': unsafe['july1']['groupStates'][0]['rows'][0][2]=5
            elif defect=='phase': unsafe['july1']['historical'][1]['phase']=1
            elif defect=='future': unsafe['july1']['historical'][1]['date']='2026-07-01'
            elif defect=='duplicate': unsafe['july1']['pending'][0]['home']='GAMMA'
            assert 'ceDefinitionCompilerInput' not in operational_row(root,row,unsafe),defect
        teamfile.write_text(original)
        history=deepcopy(audit)
        history.update(category='LEAGUE_DIVISION',season='2026')
        history['participants']['nativeBindings']=[
            {'status':'TEAM_EXTRA_JOIN_VERIFIED_NOT_RUNTIME_CE','club':n,'uuid':'u'+str(i),
             'country':22,'teamOrdinal':i,'nativeName':n} for i,n in enumerate(('ALPHA','BETA'))]
        history['regulation']['researchPoints']={'status':'V','win':3,'draw':1,'loss':0}
        history['fields']['july1']='P'
        history['july1']={'cutoffDate':'2026-07-01',
            'matches':[{'round':1,'date':'2026-06-01','home':'ALPHA','away':'BETA','homeGoals':1,'awayGoals':0,'status':'COMPLETED'},
                       {'round':2,'date':'2026-06-08','home':'BETA','away':'ALPHA','homeGoals':0,'awayGoals':0,'status':'COMPLETED'}],
            'standings':[['ALPHA',2,1,1,0,1,0,4],['BETA',2,0,1,1,0,1,1]]}
        c=native_history_candidate(root,history)
        assert c['sourceState']=='P' and len(c['table_start_history']['groups'][0]['fixtures'])==2
        frag=historical_facts(history)
        assert len(frag['results'])==2 and frag['results'][0]['hg']==1
        part=deepcopy(history)
        part['july1']['matches'][0]['group']='A'
        part['july1']['matches'][1]['date']='2026-07-01'
        part['july1']['pending']={'date':'2026-07-01','home':'ALPHA','away':'BETA'}
        frag=historical_facts(part)
        assert len(frag['results'])==len(frag['pending'])==len(frag['unmapped'])==1
        assert frag['results'][0]['group']=='A' and 'hg' not in frag['pending'][0]
        projected=dict(row,calendarCompilerInput={'selector':{'country':22,'compId':1,'division':0}})
        projected['technicalIdentity']=dict(row['technicalIdentity'],category='LEAGUE_DIVISION')
        sport_audit=deepcopy(history)
        sport_audit['regulation']={'match':{'bench':7},'table':{'points':3}}
        sport_audit['fields']['regulation']='V'
        p=_league_projection(root,projected,sport_audit)
        assert p['sportCompilerInput']['fields']=={'tableOverride':{'points':3}}
        assert p['legacySportBlockers'][0].startswith('matchOverride:')
        for field in ('uuid','date','points'):
            bad=deepcopy(history)
            if field=='uuid':
                bad['participants']['nativeBindings'][0]['uuid']='wrong'
            elif field=='date':
                bad['july1']['matches'][0]['date']='2026-07-01'
            else:
                bad['regulation']['researchPoints']['win']=2
            try:
                native_history_candidate(root,bad)
            except ValueError:
                pass
            else:
                raise AssertionError('unsafe history accepted: '+field)
        # Real conversion from two verified source rows, without a handwritten
        # nativeLeagues approval or pre-created lower division.
        teamfile.write_text(json.dumps({'country':22,'teams':[
            {'uuid':'u'+str(k),'team':{'country_number':22,'team_ordinal':k,'team_name':name,
                                      'league':0 if k<2 else 4}}
            for k,name in enumerate(('ALPHA','BETA','GAMMA','DELTA'))]}))
        (base/'competitions/leagues.json').write_text(json.dumps({'leagues':[{
            'id':'_family','comp':{'team_number':22,'comp_id':1,'type':0},
            'divisions':[{'teams':2,'promoted':0,'relegated':0}]}]}))
        def division(k,labels,up,down):
            av=deepcopy(audit)
            av.update(category='LEAGUE_DIVISION',name='Division '+str(k+1))
            av['participants']={'names':labels,'count':2}
            av['format']={'teams':2,'rounds':2}
            av['regulation']['table']={'points':[3,1,0],'tiebreak':['POINTS','GOAL_DIFF','GOALS_FOR','LOT'],
                                       'provenance':'VERIFIED'}
            av['movement']={'promoted':up,'relegated':down}
            av['fields'].update(movement='V',qualification='NA')
            av.pop('qualification',None)
            av['roundDates']={'phases':[{'window':{'first':'08-15','last':'08-22','weekdays':'SAT','rest':2},
                        'first_edition_days':['2026-08-15','2026-08-22']}],
                'expiry':{'date':'08-23','year_offset':0},
                'nativeCalendar':{'first_match':'08-15','last_match':'08-22','last_match_year_offset':0,
                     'match_weekdays':'SAT','extra_weekdays':'','min_rest_days':2,'breaks':[]}}
            tid={'world':'2627','country':'AAA','category':'LEAGUE_DIVISION',
                 'id':'_family' if k==0 else 'reviewed:example','detail':'div1' if k==0 else ''}
            row={'row':k+11,'world':'2627','technicalIdentity':tid,'pilotResearchAudit':av}
            if k:
                row['candidateRegistration']={'catalogueSlot':{'nativeFamily':{'id':'_family','division':k}}}
            return row
        family=[division(0,['ALPHA','BETA'],0,1),division(1,['GAMMA','DELTA'],1,0)]
        before=deepcopy(family)
        plan=compile_native_family(root,'AAA',family)
        assert plan['familyRows']==[11,12] and plan['familyMovement']==[(0,1),(1,0)]
        assert plan['newDivisions'][0]['clubs']==['GAMMA','DELTA']
        assert plan['nativeLeagues'][1]['start']['entries']==[['22:3',0],['22:4',0]]
        assert plan['nativeLeagues'][0]['definition']['phases'][0]['kind']=='TABLE'
        assert family==before
        # Exact source components use the same staged CE contract; do not
        # promote an incomplete overall regulation or discard other clauses.
        source_family=deepcopy(family)
        av=source_family[0]['pilotResearchAudit']
        av['regulation']['table'].pop('points')
        av['regulation']['researchPoints']={'status':'V','article':9,'win':3,'draw':1,'loss':0}
        av['regulation']['match']={'bench':7,'discipline':1}
        av['regulation']['researchSubstitutions']={'status':'V','ordinarySubs':5,'ordinaryWindows':3,
              'halfTimeFree':True,'extraTimeAdditionalSub':0,'extraTimeAdditionalWindow':0}
        # Exact independent limit witnesses do not promote the broader
        # regulation; partial, wrong-season and conflicting TXT data fail.
        partial=deepcopy(av)
        partial['fields']['regulation']='P'
        partial['regulation']['researchBench']={'status':'V','bench':7}
        partial['regulation']['researchSubstitutions']={'status':'P'}
        partial['gapAnswerEvidence']=[{'field':'matchLimits','state':'V','edition':partial['season'],
            'sources':[{'ref':'exact-limit-test'}],
            'value':{'ordinarySubs':5,'ordinaryWindows':3,'halfTimeFree':True,
                     'extraTimeAdditionalSub':0,'extraTimeAdditionalWindow':0}}]
        proof,refs=reviewed_match_limits(partial)
        assert proof=={'bench':7,'subs':5,'windows':3,'halftime_free':1,
                       'et_extra_subs':0,'et_extra_windows':0,'provenance':'VERIFIED'} and refs
        assert partial['fields']['regulation']=='P'
        incomplete=deepcopy(partial)
        incomplete['gapAnswerEvidence'][0]['state']='P'
        assert reviewed_match_limits(incomplete)==(None,[])
        for defect in ('edition','conflict','raw','source'):
            unsafe=deepcopy(partial)
            answer=unsafe['gapAnswerEvidence'][0]
            if defect=='edition': answer['edition']='2025'
            elif defect=='conflict':
                other=deepcopy(answer);other['value']['ordinarySubs']=4
                unsafe['gapAnswerEvidence'].append(other)
            elif defect=='raw': unsafe['regulation']['match']['subs']=4
            else: answer['sources']=[]
            try: reviewed_match_limits(unsafe)
            except ValueError: pass
            else: raise AssertionError('unsafe independent limits: '+defect)
        untouched=deepcopy(source_family)
        converted=compile_native_family(root,'AAA',source_family)
        assert converted['nativeLeagues']==plan['nativeLeagues'] and source_family==untouched
        for defect,expected in (('review','review=P'),('points','conflicting source'),
                                ('subs','conflicting substitution source'),('tie','uncompiled clauses'),
                                ('partialSubs','source not verified'),('discipline','discipline unknown'),
                                ('source','review=V')):
            bad=deepcopy(source_family)
            a=bad[0]['pilotResearchAudit']; r=a['regulation']
            if defect=='review': a['fields']['regulation']='P'
            elif defect=='points': r['table']['points']=[2,1,0]
            elif defect=='subs': r['match']['subs']=4
            elif defect=='tie': r['researchTie']={'status':'V','lastTwo':'neutral extra match'}
            elif defect=='partialSubs': r['researchSubstitutions']['status']='P'
            elif defect=='discipline': r['match'].pop('discipline')
            else: a['sources']=[]
            try: family_regulation(a)
            except ValueError as exc: assert expected in str(exc),str(exc)
            else: raise AssertionError('unsafe regulation accepted: '+defect)
        bad=deepcopy(source_family)
        bad[0]['pilotResearchAudit']['fields']['regulation']='P'
        try: compile_native_family(root,'AAA',bad)
        except ValueError as exc: assert 'native family div1' in str(exc) and 'review=P' in str(exc)
        else: raise AssertionError('partial regulation published')
        bad=deepcopy(family);bad[1]['pilotResearchAudit']['movement']['biennial']=True
        try: compile_native_family(root,'AAA',bad)
        except ValueError: pass
        else: raise AssertionError('conditional movement flattened')
        bad=deepcopy(family);bad[1]['pilotResearchAudit']['fields']['movement']='P'
        try: compile_native_family(root,'AAA',bad)
        except ValueError: pass
        else: raise AssertionError('unverified movement published')
        teamfile.write_text(original)
    assert table_stage_shape({'groups':1,'teams':17,'rounds':34})=={'groups':1,'pairing':'LISTED','meetings':2}
    assert table_stage_shape({'groups':1,'teams':16,'rounds':30})=={'groups':1,'pairing':'LISTED','meetings':2}
    try:table_stage_shape({'groups':1,'teams':16,'clubs':18,'rounds':30})
    except ValueError:pass
    else:raise AssertionError('Conflicting team count accepted')
    entrants=[{'group':g} for g,n in enumerate((4,4,3,3),1) for _ in range(n)]
    assert table_stage_shape({'groups':[3,3,4,4],'teams':14,'rounds':6,'matches':36,'topPerGroup':2},entrants)=={
        'groups':4,'pairing':'LISTED','meetings':2,'qualify':2}
    for bad in ({'groups':[3,3,4,4],'teams':14,'rounds':5},
                {'groups':[3,3,4,4],'teams':14,'rounds':6,'matches':35},
                {'groups':1,'teams':17,'rounds':34,'meetings':1}):
        try:table_stage_shape(bad,entrants)
        except ValueError:pass
        else:raise AssertionError('Invalid table stage accepted')
    assert league_round_robin({'teams':16,'rounds':30})=={'teams':16,'meetings':2,'rounds':30}
    assert league_round_robin({'teams':17,'rounds':34,'byePerRound':1})['meetings']==2
    for fmt in ({'teams':17,'rounds':34,'byePerRound':0},{'teams':16,'rounds':30,'stages':[]},
                {'teams':16,'rounds':30,'nominalMatches':239}):
        try:league_round_robin(fmt)
        except ValueError:pass
        else:raise AssertionError('Wrong table shape accepted')
    # Compact mixed cup: topology is compiled, not copied from a report.
    mixed={'format':{'teams':74,'phaseDetails':{
        'phase1':{'entrants':46,'singleTies':20,'triangularGroups':2,'advanceEachTriangular':2,'advance':24,'nominalMatches':26},
        'phase2':{'entrants':40,'advance':20,'nominalMatches':20},
        'remaining':{'entrants':32,'knockoutSlots':[16,8,4,2,2],'thirdPlace':True},'nominalTotal':78}},
        'participants':{'entrants':[{'join_phase':0} for _ in range(40)]+
            [{'join_phase':1,'group':g} for g in (1,2) for _ in range(3)]+
            [{'join_phase':2} for _ in range(16)]+[{'join_phase':3} for _ in range(12)]},
        'fields':{'format':'V'},'sources':['https://example.org/rules']}
    mixed['format']['stageRules']=[{'pairing':'DRAW','legs':1} for _ in range(9)]
    mixed['format']['stageRules'][1]={'pairing':'LISTED'}
    mixed['format']['stageRules'][-2:]=[{'pairing':'SOURCES','legs':1},{'pairing':'SOURCES','legs':1}]
    phases=compact_mixed_phases(mixed)
    assert len(phases)==9 and phases[1]['parallel'] and phases[2]['qualifier_phases']==[1,2]
    assert phases[-2]['ties'][0]['home']=={'loser':[7,1]}
    assert phases[-1]['ties'][0]['away']=={'winner':[7,2]}
    bad=deepcopy(mixed);bad['participants']['entrants'][0]['join_phase']=3
    try:compact_mixed_phases(bad)
    except ValueError:pass
    else:raise AssertionError('wrong mixed entry count accepted')
    print('PASS operational dossier projection: scoped binding, graph, dates, rules, access, historical fragment and negative gates; round-robin cardinality')
