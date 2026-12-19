"""Offline research conversion and gap exchange, not a second publisher."""
from collections import Counter
import json
from copy import deepcopy
from pathlib import Path
from types import SimpleNamespace
import re

import country_data
from gap_fields import states
from matrix_storage import read_matrix, plan_matrix, encode
from research_checkpoint import writer_lock, recover, publish, replace
from verified_inputs import value_digest
from normalize import match_limit_values
import legacy_dossier

SCHEMA = 'SWOS_GAP_ANSWERS_V1'
FIELDS = ('name','identity','participants','format','regulation','movement',
          'qualification','july1','roundDates','competitionDays','evolution','seasonChange')
LIMITS = ('bench','subs','windows','halftime_free','et_extra_subs','et_extra_windows')
MAPPING = 'docs/competition_research/legacy_dossier_maps/2627'
ANSWERS = 'docs/competition_research/gap_answers/2627'
LOG = 'diagnostica/LOG/LACUNE'


def encode_like(previous,obj):
    """Serialise a source dossier keeping its own layout: adding audits must not rewrite it."""
    if previous is None:
        return encode(obj)
    first=re.search(rb'\n( +)',previous)
    if not first:
        return encode(obj)
    text=json.dumps(obj,ensure_ascii=False,indent=len(first.group(1)))+'\n'
    if b'\r\n' in previous:
        text=text.replace('\n','\r\n')
    return text.encode('utf-8')


def pointer(doc, path):
    if not isinstance(path, list) or not path:
        raise ValueError('Missing source pointer')
    for key in path:
        if isinstance(doc, dict) and isinstance(key, str) and key in doc:
            doc = doc[key]
        elif isinstance(doc, list) and type(key) is int and 0 <= key < len(doc):
            doc = doc[key]
        else:
            raise ValueError('Invalid source pointer: ' + str(path))
    return deepcopy(doc)


def unique(items, predicate):
    hits = [x for x in items if predicate(x)]
    if len(hits) != 1:
        raise ValueError('Missing or ambiguous exact target')
    return hits[0]


def projected_names(raw, shape, count):
    """Exact source structures shared by club pools and competition entrants."""
    if shape == 'grouped-labels':
        if not isinstance(raw, dict) or not all(isinstance(v,list) for v in raw.values()):
            raise ValueError('Invalid grouped membership')
        raw = [n for group in raw.values() for n in group]
    if not isinstance(raw,list):
        raise ValueError('Invalid source membership list')
    names=[]
    for value in raw:
        if shape in ('labels','grouped-labels'):
            name=value
        elif shape=='first-column' and isinstance(value,list) and value:
            name=value[0]
        elif shape=='label-region' and isinstance(value,list) and len(value)==2 and all(isinstance(x,str) and x.strip() for x in value):
            name=value[0]+' ('+value[1]+')'
        elif shape=='selection-objects' and isinstance(value,dict) and value.get('type')=='REGIONAL_SELECTION':
            name=value.get('name')
        else:
            raise ValueError('Unsupported membership structure: '+shape)
        if not isinstance(name,str) or not name.strip():
            raise ValueError('Invalid membership label')
        names.append(name)
    if type(count) is not int or len(names)!=count or len(set(legacy_dossier.norm(n) for n in names))!=count:
        raise ValueError('Membership count or identity mismatch')
    return names


def pool_sources(country,dossier,mapping):
    """Read approved pool targets and exact original names; never infer eligibility."""
    decisions=country_data.reviewed_dossier_decisions(dossier,mapping,country,'2627')
    result=[]
    for spec in mapping.get('poolTargets',[]):
        decision=decisions[spec['decision']]
        if 'pools' not in decision['fields']:
            raise ValueError('Pool decision not pinned')
        target=dossier[decision['block']]['pools'][spec['key']]
        kind,count=target['type'],target['count']
        if kind not in ('CLUB','REGIONAL_SELECTION') or type(count) is not int or not 0<spec['count']<=count:
            raise ValueError('Invalid pool scope')
        if spec['verifiedClubNames'] and kind!='CLUB':
            raise ValueError('Selection is not a club')
        raw=pointer(dossier,spec['path'])
        names=projected_names(raw,spec['shape'],spec['count'])
        sources=[]
        for path in spec['sources']:
            value=pointer(dossier,path)
            sources.extend(value if isinstance(value,list) else [value])
        if not sources or not all(isinstance(u,str) and u.startswith(('https://','http://')) for u in sources):
            raise ValueError('Pool source missing')
        result.append(dict(spec,kind=kind,targetCount=count,names=names,sourceUrls=sorted(set(sources)),
                           sha256=value_digest(raw),valueSha256=value_digest(names)))
    if len({s['key'] for s in result})!=len(result):
        raise ValueError('Duplicate pool target')
    return result


def entry_sources(dossier,spec,audit):
    """Join explicitly mapped, disjoint first-edition source groups.
    This proves nominal identities, not the join phase or sporting qualification.
    """
    refs=spec.get('entrySources')
    if not refs:
        return
    part=audit.get('participants') or {}
    counts=part.get('entry')
    if audit['fields'].get('participants')!='V' or not isinstance(counts,dict) or set(counts)!=set(refs):
        raise ValueError('Entry groups do not match verified source counts')
    names=[]
    bindings=[]
    for key,ref in refs.items():
        raw=pointer(dossier,ref['path'])
        group=projected_names(raw,ref['shape'],counts[key])
        names.extend(group)
        audit['legacySourcePointers']['participants.entrySources.'+key]={
            'path':ref['path'],'sha256':value_digest(raw),'projection':ref['shape'],
            'valueSha256':value_digest(group)}
        if 'bindingsPath' in ref:
            path=ref['bindingsPath']
            crosswalk=pointer(dossier,path)
            if (not isinstance(crosswalk,list) or len(crosswalk)!=len(group)
                    or not all(isinstance(b,dict) and isinstance(b.get('club'),str) for b in crosswalk)
                    or {b['club'] for b in crosswalk}!=set(group)):
                raise ValueError('Entry group crosswalk labels differ: '+key)
            bindings.extend(deepcopy(crosswalk))
            audit['legacySourcePointers']['participants.entryBindings.'+key]={
                'path':path,'sha256':value_digest(crosswalk)}
    if len(set(legacy_dossier.norm(n) for n in names))!=len(names) or len(names)!=(audit.get('format') or {}).get('teams'):
        raise ValueError('Cup source groups overlap or count differs')
    if 'names' in part and part['names']!=names:
        raise ValueError('Conflicting entrant lists')
    part.update(names=names,count=len(names))
    if bindings:
        if 'nativeBindings' in part and part['nativeBindings']!=bindings:
            raise ValueError('Conflicting entrant crosswalk')
        part['nativeBindings']=bindings
        part['nativeBindingsScope']='EXPLICIT_SOURCE_GROUPS'
    audit['participants']=part


def legacy_audits(country, dossier, mapping, rows):
    """Convert explicitly mapped old structures, not infer rules from prose."""
    if (mapping.get('schema'), mapping.get('world'), mapping.get('country')) != (
            'SWOS_LEGACY_DOSSIER_MAP_1', '2627', country):
        raise ValueError('Legacy mapping scope mismatch')
    if dossier.get('country') != country or dossier.get('world') != '2627':
        raise ValueError('Legacy dossier scope mismatch')
    if not mapping.get('competitions') or 'assessment' not in mapping:
        return {}                 # decisions-only mapping (new reviewed dossiers): no legacy audit bindings
    recognized = country_data.reviewed_dossier_decisions(dossier, mapping, country, '2627')
    assessment = pointer(dossier, mapping['assessment'])
    output = {}
    bound = set()
    for spec in mapping['competitions']:
        label = spec['label']
        old = unique(assessment, lambda x: x['competition'] == label)
        field_states = old['fields']
        if any(v not in ('V','P','I','NA','?') for v in field_states.values()):
            raise ValueError('Invalid legacy states')
        edition = spec['edition']
        if edition not in ('2026','2026/27') or label in output:
            raise ValueError('Invalid or duplicate legacy edition/identity')
        rowid = spec.get('row')
        if rowid is not None:
            row = unique(rows, lambda r: r['row'] == rowid)
            if row['technicalIdentity'] != spec['technicalIdentity'] or rowid in bound:
                raise ValueError('Legacy binding mismatch')
            bound.add(rowid)
        fields = {k:field_states.get(k,'?') for k in FIELDS}
        for k in ('roundDates','competitionDays'):
            fields[k] = field_states.get(k, field_states.get('calendar','?'))
        audit = {'name':spec['name'], 'country':country,'world':'2627','season':edition,
                 'category':spec['category'],'scope':'RESEARCH_ONLY_NOT_RUNTIME_OR_JULY1_MEMBERSHIP',
                 'legacyConversionId':label,'fields':fields,'legacySourcePointers':{},
                 'sources':[], 'head':mapping['sourceHead']}
        if spec.get('decisionKeys'):
            audit['legacyApprovedDecisionRefs'] = {key: deepcopy(recognized[key]) for key in spec['decisionKeys']}
        for dest, path in spec['values'].items():
            parts = dest.split('.')
            if parts[0] not in FIELDS or parts[0] in ('name','identity') or any(not p for p in parts):
                raise ValueError('Invalid legacy target field: ' + dest)
            node = audit
            for key in parts[:-1]:
                node = node.setdefault(key,{})
            if parts[-1] in node:
                raise ValueError('Duplicate legacy target field')
            value = pointer(dossier,path)
            node[parts[-1]] = value
            audit['legacySourcePointers'][dest] = {'path':path,'sha256':value_digest(value)}
        for dest, projection in spec.get('projections', {}).items():
            parts = dest.split('.')
            if parts[0] not in FIELDS or parts[0] in ('name', 'identity') or any(not p for p in parts):
                raise ValueError('Invalid legacy projection field: ' + dest)
            path = projection['path']
            raw = pointer(dossier, path)
            shape = projection['shape']
            if shape == 'first-column':
                if not isinstance(raw, list) or not all(isinstance(r, list) and r for r in raw):
                    raise ValueError('Invalid legacy table projection: ' + dest)
                value = [r[0] for r in raw]
            elif shape == 'grouped-labels':
                if not isinstance(raw, dict) or not all(isinstance(v, list) for v in raw.values()):
                    raise ValueError('Invalid legacy groups projection: ' + dest)
                value = [name for group in raw.values() for name in group]
            else:
                raise ValueError('Unknown legacy projection shape: ' + shape)
            if (not all(isinstance(v, str) and v.strip() for v in value) or
                    len(value) != projection['count'] or len(set(legacy_dossier.norm(v) for v in value)) != len(value)):
                raise ValueError('Incomplete/duplicate legacy membership: ' + dest)
            node = audit
            for key in parts[:-1]:
                node = node.setdefault(key, {})
            if parts[-1] in node:
                raise ValueError('Duplicate legacy projected field: ' + dest)
            node[parts[-1]] = value
            audit['legacySourcePointers'][dest] = {'path': path, 'sha256': value_digest(raw),
                                                   'projection': shape, 'valueSha256': value_digest(value)}
        for path in spec['sources']:
            value = pointer(dossier,path)
            urls = value if isinstance(value,list) else [value]
            if any(not isinstance(url,str) or not url.startswith(('https://','http://')) for url in urls):
                raise ValueError('Missing explicit legacy source URL')
            audit['sources'].extend(urls)
        audit['sources'] = sorted(set(audit['sources']))
        if not audit['sources']:
            raise ValueError('Legacy conversion without sources')
        if rowid is not None:
            audit['legacyCanonicalIdentity']=deepcopy(row['technicalIdentity'])
        entry_sources(dossier,spec,audit)
        output[label] = (rowid,audit)
    return output


def nominal_club_witnesses(root, country):
    """Reuse exact mapped V membership evidence; no new native or provider IDs.
    Only real club league lists, never regional selections or eligibility guesses.
    """
    from matrix_storage import read_country
    root=Path(root)
    config=root/MAPPING/(country+'.json')
    if not config.is_file():
        return {}
    mapping=json.loads(config.read_text(encoding='utf-8-sig'))
    relative=country_data.section_path(country,'2627','dossier')
    dossier=json.loads((root/relative).read_text(encoding='utf-8-sig'))
    rows=[r for r in read_country(root/country_data.MATRIX,country) if r['world']=='2627']
    result={}
    for target,(_,audit) in legacy_audits(country,dossier,mapping,rows).items():
        if audit['category']!='LEAGUE_DIVISION' or audit['fields'].get('participants')!='V':
            continue
        part=audit.get('participants') or {}
        names=part.get('names')
        proof=audit['legacySourcePointers'].get('participants.names')
        if not isinstance(names,list) or not proof or proof.get('valueSha256')!=value_digest(names):
            continue
        if type(part.get('count')) is not int or len(names)!=part['count']:
            continue
        for name in names:
            w={'country':country,'world':'2627','season':audit['season'],'name':name,
               'file':relative,'target':target,'path':proof['path'],'sha256':proof['sha256'],
               'valueSha256':proof['valueSha256'],'sources':audit['sources']}
            result.setdefault(legacy_dossier.norm(name),[]).append(w)
    # Approved source lists of real pool clubs are the same identity evidence
    # as a verified league list. Do not require a provider UID or an active league.
    for spec in pool_sources(country,dossier,mapping):
        if not spec['verifiedClubNames']:
            continue
        for name in spec['names']:
            w={'country':country,'world':'2627','season':'2026','name':name,
               'file':relative,'target':'pool:'+spec['key'],'path':spec['path'],
               'sha256':spec['sha256'],'valueSha256':spec['valueSha256'],'sources':spec['sourceUrls']}
            result.setdefault(legacy_dossier.norm(name),[]).append(w)
    # "selectionTeams" (user decision): a real regional selection plays, and can be
    # promoted, as a team under its own name. Exact source list and URLs only.
    for spec in mapping.get('selectionTeams',[]):
        names=pointer(dossier,spec['path'])
        sources=[pointer(dossier,p) for p in spec['sources']]
        if (not isinstance(names,list) or len(names)!=spec['count'] or
                not all(isinstance(n,str) and n.strip() for n in names) or
                not sources or not all(isinstance(u,str) and u.startswith('https://') for u in sources)):
            raise ValueError('Invalid selection team list')
        for name in names:
            if legacy_dossier.norm(name) in result:
                raise ValueError('Selection team overlaps a club: '+name)
            result[legacy_dossier.norm(name)]=[{'country':country,'world':'2627','season':'2026','name':name,
                'file':relative,'target':'selection:'+name,'path':spec['path'],'sha256':value_digest(names),
                'valueSha256':value_digest(name),'sources':sources,'identityOnly':True}]
    # A real identity in an unfilled, approved pool's research scope can be
    # registered without making it a sporting member of that pool.
    pools={s['key']:s for s in pool_sources(country,dossier,mapping)}
    candidate_counts=Counter()
    for spec in mapping.get('nominalIdentityCandidates',[]):
        pool=pools[spec['pool']]
        raw=pointer(dossier,spec['path'])
        name=spec['name']
        if (pool['kind']!='CLUB' or not pool['verifiedClubNames'] or
                not isinstance(raw,dict) or
                any(not isinstance(raw.get(k),str) or not raw[k].startswith('V ')
                    or raw[k]!=spec[k] for k in ('membershipStatus','local2026Status')) or
                name!=raw.get('name','')+' ('+raw.get('city','')+')' or
                not isinstance(raw.get('sources'),list) or not raw['sources'] or
                not all(isinstance(u,str) and u.startswith(('https://','http://')) for u in raw['sources']) or
                legacy_dossier.norm(name) in result):
            raise ValueError('Invalid or overlapping identity-only candidate: '+name)
        candidate_counts[spec['pool']]+=1
        if candidate_counts[spec['pool']]>pool['targetCount']-len(pool['names']):
            raise ValueError('Identity-only candidates exceed approved open pool scope')
        result[legacy_dossier.norm(name)]=[{'country':country,'world':'2627','season':'2026',
            'name':name,'file':relative,'target':'pool-candidate:'+spec['pool'],
            'path':spec['path'],'sha256':value_digest(raw),'valueSha256':value_digest(name),
            'sources':raw['sources'],'identityOnly':True}]
    return result


def header(country):
    return SCHEMA+'\t2627\t'+country


def answers(path,country):
    if not path.is_file():
        return []
    def pairs(items):
        result = {}
        for k,v in items:
            if k in result:
                raise ValueError('Duplicate JSON key: '+k)
            result[k]=v
        return result
    def constant(value):
        raise ValueError('Invalid JSON number: '+value)
    lines=path.read_text(encoding='utf-8-sig').splitlines()
    if not lines or lines[0].strip()!=header(country):
        raise ValueError('TXT schema/world/country mismatch')
    result=[]
    for line in lines[1:]:
        if not line.strip() or line.lstrip().startswith('#'):
            continue
        a=json.loads(line,object_pairs_hook=pairs,parse_constant=constant)
        if (not isinstance(a,dict) or set(a)!={'target','edition','field','state','value','sources'}
                or not isinstance(a['target'],str)
                or a['edition'] not in ('2026','2026/27')
                or a['field'] not in set(FIELDS)-{'name','identity'}|{'matchLimits'}
                or a['state'] not in ('V','P','I','NA','?')
                or not isinstance(a['sources'],list) or not a['sources']
                or any(not isinstance(s,dict) or not any(isinstance(s.get(k),str) and s[k].strip()
                    for k in ('url','ref')) for s in a['sources'])
                or (a['state']=='V' and a['value'] is None)):
            raise ValueError('Invalid TXT answer: '+line[:120])
        result.append(a)
    return result


def extend_verified_value(old, new, path):
    """Add exact sourced missing dictionary keys; no implicit change of known facts.
    Lists and scalar values are atomic; a conflict leaves the input untouched.
    """
    if value_digest(old)==value_digest(new):
        return deepcopy(old)
    if not isinstance(old,dict) or not isinstance(new,dict):
        raise ValueError('Conflicting existing evidence: '+path)
    merged=deepcopy(old)
    for k,v in new.items():
        merged[k]=extend_verified_value(old[k],v,path+'.'+k) if k in old else deepcopy(v)
    return merged


def conflicts_path(root,country):
    """The registry lives in the state's definition file (key answerConflicts): no file of its own."""
    import adopt
    return adopt.structure_path(country,Path(root))


def load_conflicts(root,country):
    path=conflicts_path(root,country)
    return (json.loads(path.read_text(encoding='utf-8-sig')).get('answerConflicts') or {}) if path.is_file() else {}


def save_conflicts(root,country,registry):
    import adopt
    path=conflicts_path(root,country)
    if not path.is_file():
        return
    doc=adopt._load(path)
    if (doc.get('answerConflicts') or {})==registry:
        return
    if registry:
        doc['answerConflicts']=registry
    else:
        doc.pop('answerConflicts',None)
    adopt._write(path,doc)


def conflict_key(a):
    return a['target']+'|'+a['field']+'|'+value_digest(a['value'])[:16]


def write_conflicts(root,country,found):
    """Answers that disagree with a value already held. A decision of the user (keep / take the new one) is kept
    with the conflict; a conflict that is gone is dropped. found: {key: record}"""
    old=load_conflicts(root,country)
    out={k:dict(v,**{'decision':old.get(k,{}).get('decision'),'seen':old.get(k,{}).get('seen',0)}) for k,v in found.items()}
    for k,v in old.items():          # decided ones stay even when the answer is not met this time
        if v.get('decision') and k not in out:
            out[k]=v
    save_conflicts(root,country,out)
    if out:
        print('CONFLITTI DA DECIDERE (%d), li chiede l importatore (registro nel file dello Stato)'%sum(1 for v in out.values() if not v.get('decision')))


def add_answer(audit,a):
    """Store typed evidence in the existing audit; never certify an entire rule from a fragment."""
    if audit['season'] in ('?', '', None):
        audit['season'] = a['edition']      # edition not known yet: the sourced answer names it (as for a new row)
    if audit['season']!=a['edition']:
        raise ValueError('TXT edition mismatch: '+a['target'])
    field=a['field']
    if field=='matchLimits':
        value,gaps=match_limit_values(a['value'])
        if gaps or not value:
            raise ValueError('Invalid match limits: '+str(gaps))
        old=audit.get('regulation',{}).get('match',{})
        node=extend_verified_value(old,value,'regulation.match')
        if a['state']!='V' and node!=old and (audit.get('fields') or {}).get('regulation')=='V':
            raise ValueError('Unverified extension of verified regulation')
        audit.setdefault('regulation',{})['match']=node
    else:
        if field in audit:
            if value_digest(audit[field])!=value_digest(a['value']) and a['state']!='V':
                # only what is missing is added; a key that already has another value is a real conflict
                try:
                    audit[field]=extend_verified_value(audit[field],a['value'],field)
                except ValueError:
                    raise ValueError('Unverified extension or conflict: '+field)
            else:
                audit[field]=extend_verified_value(audit[field],a['value'],field)
        else:
            audit[field]=deepcopy(a['value'])
    evidence=audit.setdefault('gapAnswerEvidence',[])
    if a not in evidence:
        evidence.append(deepcopy(a))
    # Keep broad source assessments unchanged. Only the complete explicitly
    # sourced match profile can enter the existing sport compiler below.


def attach(row,audit):
    old=row.get('pilotResearchAudit')
    if old is not None and old.get('legacyConversionId')!=audit.get('legacyConversionId'):
        raise ValueError('Existing reviewed audit must be preserved')
    if row.get('pilotResearchAudits'):
        raise ValueError('Multiple existing audits require explicit reconciliation')
    row['pilotResearchAudit']=deepcopy(audit)
    cal=row.get('calendarCompilerInput')
    if not cal or row['technicalIdentity'].get('category')!='LEAGUE_DIVISION':
        return
    verified={}
    refs=[]
    for a in audit.get('gapAnswerEvidence',[]):
        if a['field']!='matchLimits' or a['state']!='V':
            continue
        value,gaps=match_limit_values(a['value'])
        if gaps:
            raise ValueError('Invalid verified limits')
        verified.update(value)
        refs.extend(s.get('url') or s['ref'] for s in a['sources'])
    if set(verified)!=set(LIMITS):
        return
    value,gaps=match_limit_values(verified,required=LIMITS)
    if gaps or any(v>15 for v in value.values()):
        raise ValueError('Complete match profile rejected: '+str(gaps))
    sport=row.setdefault('sportCompilerInput',{'schema':1,'world':'2627',
        'identity':deepcopy(row['technicalIdentity']),'selector':deepcopy(cal['selector']),
        'scope':'REVIEWED_CE_SPORT_FIELDS','fields':{},'verification':{},'sources':{}})
    if sport['identity']!=row['technicalIdentity'] or sport['selector']!=cal['selector']:
        raise ValueError('Existing sport packet identity mismatch')
    obj=dict(value,provenance='VERIFIED')
    previous=sport['fields'].get('matchOverride')
    if previous is not None:
        if any(previous.get(k)!=value[k] for k in LIMITS):
            raise ValueError('Existing sporting definition conflict')
        return
    sport['fields']['matchOverride']=obj
    sport['verification']['matchOverride']='V'
    sport['sources']['matchOverride']='; '.join(sorted(set(refs)))


def prepare(root,country,apply=False,*,row_overrides=None,frozen_out=None):
    """One existing research transaction, before any game publication."""
    root=Path(root).resolve()
    country_data.scope(country,'2627')
    mp=root/country_data.MATRIX
    dp=country_data.safe_path(root,country_data.section_path(country,'2627','dossier'))
    config=country_data.safe_path(root,MAPPING+'/'+country+'.json')
    ap=country_data.safe_path(root,ANSWERS+'/'+country+'.txt')
    cache=root/'tools/competition_research/cache/strict_online'
    journal=cache/'publication_pending.json'
    def process():
        if not dp.is_file() and not ap.is_file() and not config.is_file():
            return {},0
        matrix=read_matrix(mp)
        rows=[r for r in matrix['rows'] if r['world']=='2627' and r['technicalIdentity'].get('country')==country]
        raw=dp.read_bytes() if dp.is_file() else None
        dossier=json.loads(raw.decode('utf-8-sig')) if raw is not None else {'country':country,'world':'2627'}
        if dossier.get('country')!=country or dossier.get('world','2627')!='2627':
            raise ValueError('Dossier scope mismatch')
        # Structural discovery always runs. The older pointer map is only an
        # optional explicit disambiguation of already reviewed historical sources.
        mapping=json.loads(config.read_text(encoding='utf-8-sig')) if config.is_file() else None
        converted=legacy_audits(country,dossier,mapping,rows) if mapping else {}
        covered=[path for spec in (mapping or {}).get('competitions',[]) for path in spec['values'].values()]
        covered.extend(p['path'] for spec in (mapping or {}).get('competitions',[]) for p in spec.get('projections', {}).values())
        auto=legacy_dossier.discover(country,dossier,rows,covered)
        bound={i for i,_ in converted.values() if i is not None}
        for target,(rid,audit) in auto.items():
            if rid in bound:
                audit['legacyBindingStatus']='EXPLICIT_EXISTING_CROSSWALK_PRESERVED'
                rid=None
            converted[target]=(rid,audit)
        found={}
        decided=load_conflicts(root,country)
        for a in answers(ap,country):
            target=a['target']
            if target not in converted:
                if not re.fullmatch(r'row:[1-9][0-9]*',target):
                    raise ValueError('Unknown exact TXT target: '+target)
                rid=int(target[4:])
                row=unique(rows,lambda r:r['row']==rid)
                # TXT for an existing row must carry its exact current identity.
                # A mapped row uses its explicit legacy edition instead.
                mapped=[k for k,(i,_) in converted.items() if i==rid]
                if mapped:
                    target=mapped[0]
                else:
                    old=row.get('pilotResearchAudit')
                    if old is None:
                        # Row N is already an exact canonical competition key.
                        # The response supplies its edition, never a new native ID.
                        old={'name':row['name'],'country':country,'world':'2627','season':a['edition'],
                             'category':row['technicalIdentity']['category'],'legacyConversionId':target,
                             'scope':'RESEARCH_ONLY_NOT_RUNTIME_OR_JULY1_MEMBERSHIP',
                             'fields':{k:states(row).get(k,'?') for k in FIELDS},'sources':[]}
                    elif old.get('legacyConversionId')!=target:
                        raise ValueError('Existing reviewed audit must be used by its exact target')
                    converted[target]=(rid,deepcopy(old))
            key=conflict_key(a)
            decision=(decided.get(key) or {}).get('decision')
            if decision=='nuovo':
                a=dict(a,state='V')           # the user took the new value
            try:
                add_answer(converted[target][1],a)
            except ValueError as exc:
                if not str(exc).startswith('Unverified extension'):
                    raise
                # a real conflict: the rest goes on; the user decides (the importer asks, see state_insert)
                if decision!='tieni':
                    print('RISPOSTA NON APPLICATA (conflitto con un valore gia presente): %s %s'%(a['target'],a['field']))
                    found[key]={'target':a['target'],'field':a['field'],'state':a['state'],'held':converted[target][1].get(a['field']),
                                'new':a['value'],'sources':[x.get('url') or x.get('ref') for x in a['sources']]}
        write_conflicts(root,country,found)
        if not converted:
            return {},0
        existing=dossier.get('pilotResearchAudits',[])
        if not isinstance(existing,list):
            raise ValueError('Invalid existing audit list')
        unrelated=[a for a in existing if a.get('legacyConversionId') not in converted]
        for label,(rid,audit) in converted.items():
            previous=[a for a in existing if a.get('legacyConversionId')==label]
            if len(previous)>1:
                raise ValueError('Duplicate previously converted audit')
            # Preserve accepted TXT evidence even if the answer file is removed.
            if previous:
                for a in previous[0].get('gapAnswerEvidence',[]):
                    add_answer(audit,a)
            if rid is not None:
                row=unique(rows,lambda r:r['row']==rid)
                if label.startswith('legacy:') and (row.get('pilotResearchAudits') or
                        (row.get('pilotResearchAudit') and row['pilotResearchAudit'].get('legacyConversionId')!=label)):
                    audit['legacyBindingStatus']='EXISTING_REVIEWED_AUDIT_PRESERVED'
                    converted[label]=(None,audit)
                else:
                    attach(row,audit)
        if row_overrides is not None:
            for rid,_ in converted.values():
                if rid is not None:
                    row_overrides[rid]=deepcopy(unique(rows,lambda r:r['row']==rid))
        dossier['pilotResearchAudits']=unrelated+[a for _,a in converted.values()]
        if frozen_out is not None:
            import evidence_links
            frozen_out.update(dossier=deepcopy(dossier),links=evidence_links.load(root,country))
        pending={}
        data=encode_like(raw,dossier)
        if raw is None or json.loads(raw.decode('utf-8-sig'))!=dossier:
            pending[dp]=(raw,data)
        for path,data in plan_matrix(mp,matrix).items():
            pending[path]=(path.read_bytes() if path.exists() else None,data)
        changed=publish(root,journal,pending) if apply else len(pending)
        return converted,changed
    if not apply:
        return process()
    with writer_lock(cache/'publication.lock'):
        recover(root,journal)
        return process()


def catalogue_report(root,country,converted,frozen=None):
    """One scope report: competitions, cups and approved pools, not just CE packets."""
    root=Path(root)
    config=root/MAPPING/(country+'.json')
    if not config.is_file():
        return []
    mapping=json.loads(config.read_text(encoding='utf-8-sig'))
    dossier=frozen if frozen is not None else json.loads((root/country_data.section_path(country,'2627','dossier')).read_text(encoding='utf-8-sig'))
    lines=['CATALOGO COMPLETO 2627 | '+country+' | binding distinto da attivazione sportiva']
    for spec in mapping['competitions']:
        if spec['label'] not in converted:
            continue
        rid,audit=converted[spec['label']]
        part=audit.get('participants') or {}
        fmt=audit.get('format') or {}
        count=part.get('count',fmt.get('teams','?'))
        absent=[]
        if isinstance(part.get('names'),list) and legacy_dossier._refs(audit,'participants'):
            try:
                absent=[]
                _,members=legacy_dossier._members(root,country,part,coverage=absent)
                coverage='%d/%s'%(len(members),count)
            except (ValueError,KeyError,TypeError,OSError,AttributeError) as exc:
                coverage='NON VERIFICATO: '+str(exc)
        elif isinstance(part.get('activeCandidates'),list):
            coverage='%d candidati selezione (non TEAM)'%len(part['activeCandidates'])
        else:
            coverage='NON VERIFICATO'
        lines.append('CATALOGO C %s | %s | partecipanti=%s | binding=%s | riga=%s' %
                     (spec['name'],spec['category'],count,coverage,rid))
        lines.extend('CATALOGO C MANCANTE %s | %s' % (spec['name'],label) for label in absent)
    for pool in pool_sources(country,dossier,mapping):
        absent=[]
        if pool['verifiedClubNames']:
            try:
                absent=[]
                _,members=legacy_dossier._members(root,country,
                    {'names':pool['names'],'count':len(pool['names'])},coverage=absent)
                coverage='%d/%d'%(len(members),pool['targetCount'])
            except (ValueError,KeyError,TypeError,OSError,AttributeError) as exc:
                coverage='NON VERIFICATO: '+str(exc)
        else:
            coverage='NON VERIFICATO (selezioni, non TEAM)'
        lines.append('CATALOGO POOL %s | %s | target=%d | nominali/candidati=%d | binding=%s | attivazione: esito modulo POOL/CE' %
                     (pool['label'],pool['kind'],pool['targetCount'],len(pool['names']),coverage))
        lines.extend('CATALOGO POOL MANCANTE %s | %s' % (pool['label'],label) for label in absent)
        if len(pool['names'])<pool['targetCount']:
            lines.append('CATALOGO POOL %s | %d posti senza assegnazione verificata' % (pool['label'],pool['targetCount']-len(pool['names'])))
    return lines


def mixed_preliminary_shape(fmt):
    """Compile source cardinalities into the two CE core kinds.
    The returned skeleton is deliberately not a definition: pairing, exact
    entrance/group assignment, calendar, rules and successor sources still
    have to come from the verified inputs. No sporting defaults.
    """
    if not isinstance(fmt,dict) or not isinstance(fmt.get('phase1'),dict):
        return None
    a,b,c=fmt['phase1'],fmt.get('phase2'),fmt.get('remaining')
    if 'singleTies' not in a or 'triangularGroups' not in a:
        return None
    if not isinstance(b,dict) or not isinstance(c,dict):
        raise ValueError('mixed preliminary: incomplete subsequent stages')
    def count(obj,key):
        x=obj.get(key)
        if type(x) is not int or x<=0:
            raise ValueError('mixed preliminary: invalid '+key)
        return x
    ties,groups,qual=count(a,'singleTies'),count(a,'triangularGroups'),count(a,'advanceEachTriangular')
    if qual>=3 or count(a,'entrants')!=2*ties+3*groups or count(a,'advance')!=ties+groups*qual:
        raise ValueError('mixed preliminary: participants/qualifiers disagree')
    if count(a,'nominalMatches')!=ties+3*groups:
        raise ValueError('mixed preliminary: first-round match count differs')
    n=count(b,'entrants')
    if n%2 or count(b,'advance')!=n//2 or count(b,'nominalMatches')!=n//2 or n<a['advance']:
        raise ValueError('mixed preliminary: second round arithmetic differs')
    z=count(c,'entrants')
    if z<b['advance'] or z<2 or z&(z-1):
        raise ValueError('mixed preliminary: knockout entrance differs')
    third=c.get('thirdPlace')
    if type(third) is not bool:
        raise ValueError('mixed preliminary: third-place applicability missing')
    expected=[]
    size=z
    while size>2:
        size//=2
        expected.append(size)
    # Source profile gives successive survivor counts through semi-finals,
    # then the total final-day fixtures (one final, optional third place).
    if c.get('knockoutSlots')!=expected+[1+int(third)]:
        raise ValueError('mixed preliminary: knockout slot profile differs')
    total=a['nominalMatches']+b['nominalMatches']+z-1+int(third)
    if count(fmt,'nominalTotal')!=total:
        raise ValueError('mixed preliminary: total match count differs')
    stages=[{'kind':'KNOCKOUT','entrants':2*ties,'ties':ties},
            {'kind':'TABLE','entrants':3*groups,'groups':groups,'meetings':1,'qualify':qual,
             'parallel':True,'entry_only':True},
            {'kind':'KNOCKOUT','entrants':n,'ties':n//2,'qualifier_phases':[1,2],
             'new_entrants':n-a['advance']},
            {'kind':'KNOCKOUT','entrants':z,'ties':z//2,'new_entrants':z-b['advance']}]
    size=z//2
    while size>=2:
        stages.append({'kind':'KNOCKOUT','entrants':size,'ties':size//2,'new_entrants':0})
        size//=2
    return {'stages':stages,'thirdPlace':third,'nominalMatches':total,
            'totalEntrants':a['entrants']+n-a['advance']+z-b['advance']}


def regional_selection_shape(audit):
    """Typed regional selection pool and bracket, distinct from club TEAM.
    Research keys only; never pretend these candidates are roster-backed CE keys.
    """
    if audit.get('category')!='REGIONAL_SELECTION_TOURNAMENT':
        return None
    part=audit.get('participants') or {}
    fmt=audit.get('format') or {}
    init=part.get('initialization')
    if not isinstance(init,dict) or init.get('entityType')!='REGIONAL_SELECTION':
        return None
    if not audit.get('legacyApprovedDecisionRefs'):
        raise ValueError('regional selection: approved scope/bracket missing')
    active,reserve=part.get('activeCandidates'),part.get('reserveCandidates')
    if not isinstance(active,list) or not isinstance(reserve,list) or len(active)!=init.get('active') or len(reserve)!=init.get('reserve') or len(active)+len(reserve)!=init.get('total'):
        raise ValueError('regional selection: approved active/reserve counts differ')
    bracket=fmt.get('approvedGameBracket')
    if not isinstance(bracket,list) or not bracket or bracket[0]!=len(active) or bracket[-1]!=2 or any(type(n) is not int or n<2 or n%2 for n in bracket) or any(x!=2*y for x,y in zip(bracket,bracket[1:])):
        raise ValueError('regional selection: invalid approved bracket')
    seen=set()
    def read(items):
        out=[]
        for x in items:
            if not isinstance(x,dict) or x.get('type')!='REGIONAL_SELECTION' or not all(isinstance(x.get(k),str) and x[k].strip() for k in ('name','department')):
                raise ValueError('regional selection: invalid identity')
            key=(legacy_dossier.norm(x['name']),legacy_dossier.norm(x['department']))
            if key in seen:
                raise ValueError('regional selection: repeated identity across active/reserve')
            seen.add(key)
            out.append(dict(deepcopy(x),researchKey='2627:'+audit['country']+':REGIONAL_SELECTION:'+value_digest(key)))
        return out
    return {'active':read(active),'reserve':read(reserve),'stages':[{'kind':'KNOCKOUT','entrants':n,'ties':n//2} for n in bracket],
            'nativeBinding':'NOT_CONNECTED','eligibility':'REVIEW_REQUIRED'}


def compiler_inputs(root, converted):
    """Run the existing evidence adapters on every mapped audit, including
    unregistered identities. No new CE ID, approval or publication is made."""
    from normalize import _reviewed_audits
    import evidence_ce
    lines = []
    normalized = 0
    for target, (rid, audit) in converted.items():
        name = audit.get('name', target)
        try:
            result = _reviewed_audits(audit)
            normalized += 1
            present = sorted(result['research'])
            lines.append('C INPUT %s | row=%s | campi con valori=%s | puntatori=%d | decisioni=%s' %
                         (name, rid, ','.join(present) or '-', len(audit.get('legacySourcePointers',{})),
                          ','.join(sorted(audit.get('legacyApprovedDecisionRefs',{}))) or '-'))
            shape=mixed_preliminary_shape((audit.get('format') if isinstance(audit.get('format'), dict) else {}).get('phaseDetails'))
            if shape is not None:
                lines.append('  MODULO TABLE/KO PARALLELI: %d entranti, %d incontri, %d fasi + terzo posto=%s (forma, non attivazione)' %
                             (shape['totalEntrants'],shape['nominalMatches'],len(shape['stages']),shape['thirdPlace']))
                try:
                    evidence=legacy_dossier.mixed_calendar(audit,shape)
                    if evidence:
                        lines.append('  CALENDARIO MISTO | %d date | %d KO decisi | %d gruppi | punti verificati=%s | slot=%s | coppie mancanti=%s | fonte=%s | NON ATTIVATO' %
                            (evidence['total'],len(evidence['winners']),len(evidence['groups']),
                             evidence['pointsChecked'],{k:len(v) for k,v in evidence['slots'].items()},
                             evidence['missingPairs'],evidence['sourceState']))
                except (ValueError,TypeError,KeyError,AttributeError) as exc:
                    lines.append('  CALENDARIO MISTO BLOCCATO: '+str(exc))
            selections=regional_selection_shape(audit)
            if selections is not None:
                lines.append('  MODULO SELEZIONI: %d attive + %d riserva, %d turni KO; binding roster/CE non collegato' %
                             (len(selections['active']),len(selections['reserve']),len(selections['stages'])))
            if result['values']:
                lines.append('  VALORI CE PARZIALI (non approvati): '+json.dumps(result['values'],ensure_ascii=False,sort_keys=True))
            fragment=legacy_dossier.historical_facts(audit)
            if fragment is not None:
                lines.append('  STORICO NORMALIZZATO: %d risultati / %d pendenti / %d lacune | fonte=%s | NON ATTIVATO' %
                    (len(fragment['results']),len(fragment['pending']),len(fragment['unmapped']),fragment['sourceState']))
                lines.extend('  STORICO: '+why for why in fragment['unmapped'])
            if audit.get('category') == 'LEAGUE_DIVISION':
                try:
                    if legacy_dossier._refs(audit,'format'):
                        fmt=legacy_dossier.league_round_robin(audit.get('format'))
                        lines.append('  MODULO TABLE: %d club, %d incontri per coppia, %d turni (formato, non attivazione)' %
                                     (fmt['teams'],fmt['meetings'],fmt['rounds']))
                except (ValueError,TypeError,KeyError):
                    pass
                entrants = []
                absent=[]
                part = audit.get('participants')
                if isinstance(part,dict) and isinstance(part.get('names'),list) and legacy_dossier._refs(audit,'participants'):
                    _, members = legacy_dossier._members(Path(root),audit['country'],part,coverage=absent)
                    entrants = [entry['club'] for entry,_ in members]
                    lines.append('  BINDING TEAM ESATTI: %d/%d' % (len(entrants),len(part['names'])))
                    lines.extend('  BINDING TEAM MANCANTE: '+label for label in absent)
                try:
                    ledger=legacy_dossier.league_ledger(audit)
                    if ledger:
                        tables=list(ledger['groups'].values())
                        lines.append('  LEDGER TABLE | gruppi=%d risultati=%d pendenti=%d fixture mancanti=%d punti verificati=%s fonte=%s' %
                            (len(tables),sum(t['played'] for t in tables),sum(t['pending'] for t in tables),
                             ledger['missing'],ledger['pointsChecked'],ledger['sourceState']))
                        averages=legacy_dossier.ledger_averages(audit,ledger)
                        if averages:
                            lines.append('  MEDIE RISCONTRATE: %d | nessun seed automatico' % len(averages))
                        if entrants and not absent:
                            bound=legacy_dossier.bind_ledger(audit,ledger,members)
                            lines.append('  LEDGER CON ID CE: %d gare | NON ATTIVATO' %
                                         sum(len(g) for g in bound.values()))
                except (ValueError,TypeError,KeyError,AttributeError) as exc:
                    lines.append('  LEDGER TABLE BLOCCATO: '+str(exc))
                candidate = legacy_dossier.native_history_candidate(Path(root),audit)
                if candidate is not None:
                    fixtures = candidate['table_start_history']['groups'][0]['fixtures']
                    lines.append('  START FRAMMENTO COMPILATO: %d gare | %d UUID | fonte=%s | NON ATTIVATO' %
                                 (len(fixtures),len(candidate['participantUuids']),candidate['sourceState']))
                entry = dict(audit,key=target,auditPayloads=[audit])
                definition, missing = evidence_ce.convert(entry,entrants,0)
                for why in missing:
                    lines.append('  CONTRATTO CE: '+why)
                if definition is not None and not absent:
                    lines.append('  DEFINIZIONE CANDIDATA: richiede binding, approvazione operativa e gate.')
            if rid is None:
                lines.append('  IDENTITA CE: non assegnata; dati fonte mantenuti, nessun ID inventato.')
            for field, reasons in sorted(result['unmapped'].items()):
                for reason in reasons:
                    lines.append('  %s: %s' % (field,reason))
        except (ValueError,KeyError,TypeError,IndexError,OSError,AttributeError) as exc:
            import traceback
            where=traceback.extract_tb(exc.__traceback__)[-1]
            lines.append('C INPUT %s | normalizzazione parziale/bloccata: %s (%s:%d)' % (name,exc,Path(where.filename).name,where.lineno))
    lines.append('C INPUT TOTALI: %d/%d audit passati al normalizzatore (non READY)' % (normalized,len(converted)))
    return lines


def gap_log(root,country,converted,results=(),classify_result=None):
    """Small human/agent TXT; do not send known-but-unmapped facts to research."""
    root=Path(root)
    from matrix_storage import read_country
    lines=[header(country),'# SOLO LACUNE C; risposte JSON per riga nel file '+ANSWERS+'/'+country+'.txt',
           '# Nessuna promozione automatica degli stati; fonti e edizione obbligatorie.',
           '# DATA_MISSING = cercare; CONVERSION_OR_VALIDATION = dati presenti; MODULE_UNSUPPORTED = codice.']
    mapped={i for i,_ in converted.values() if i is not None}
    resolved={p['identity'].get('row') for p,r,action,post in results if r['status']=='READY' and
              (post or action in ('ADDED','UPDATED','ADOPTED','ALREADY_CURRENT'))}
    placed=(root/'docs/competition_research/approvals/2627'/(country+'.json')).is_file()   # inserted by the importer
    for target,(rid,audit) in (() if placed else converted.items()):
        if rid is not None and rid in resolved:
            continue
        lines.append('# '+target+' | '+audit['name']+' | edizione '+audit['season']+' | riga '+str(rid))
        if audit.get('legacyBindingStatus'):
            lines.append('# '+audit['legacyBindingStatus'])
        if audit.get('legacyConversionConflict'):
            lines.append('# CONVERSION_OR_VALIDATION | '+audit['legacyConversionConflict'])
        for field in FIELDS:
            st=audit['fields'].get(field,'?')
            if st=='NA':
                continue
            if st=='V' and field not in audit and field in ('name','identity'):
                continue
            if rid is None and target.startswith('legacy:'):
                kind='SCOPE_OR_BINDING_REVIEW'
            elif field in audit or st=='V':
                kind='CONVERSION_OR_VALIDATION'
            else:
                kind='DATA_MISSING_OR_UNKNOWN'
            lines.append('# %s | %s | %s | %s'%(target,field,st,kind))
        if audit.get('category')=='REGIONAL_SELECTION_TOURNAMENT':
            lines.append('# MODULE_UNSUPPORTED | selezione regionale separata da TEAM; binding roster OG e collegamento rappresentante club richiesti')
            lines.append('# DATA_MISSING_OR_UNKNOWN | confermare eleggibilita delle selezioni attive/riserva, regole rosa e rappresentante, date/regole non certificate')
        if audit.get('category')=='SUPERCUP_OR_INTERCONTINENTAL':
            lines.append('# CONVERSION_OR_VALIDATION | apertura da fonti sportive CE, nessun partecipante futuro anticipato')
            lines.append('# DATA_MISSING_OR_UNKNOWN | chiudere eventuali regole di doppietta, criterio di parita, date e limiti gara non certificati')
        if rid is None:
            lines.append('# CONVERSION_OR_VALIDATION | binding/crosswalk nativo non risolto')
    for row in (() if placed else read_country(root/country_data.MATRIX,country)):
        if row['world']!='2627' or row['row'] in mapped or row['row'] in resolved:
            continue
        for field,st in states(row).items():
            if st in ('P','I','?'):
                kind='CONVERSION_OR_VALIDATION' if row.get('evidenceByField',{}).get(field) or row.get('strictSourceLeads') else 'DATA_MISSING_OR_UNKNOWN'
                lines.append('# row:%s | %s | %s | %s'%(row['row'],field,st,kind))
    for p,r,action,post in results:
        if p['world']!='2627':
            continue
        if r['status']!='READY':
            kind=classify_result(p,r) if classify_result else ('MODULE_UNSUPPORTED' if r.get('notConnected') else 'CONVERSION_OR_VALIDATION')
            lines.append('# %s | %s | %s'%(p['identity']['key'],kind,r.get('reason') or r['status']))
    config=root/MAPPING/(country+'.json')
    if config.is_file():
        mapping=json.loads(config.read_text(encoding='utf-8-sig'))
        dossier=json.loads((root/country_data.section_path(country,'2627','dossier')).read_text(encoding='utf-8-sig'))
        for pool in pool_sources(country,dossier,mapping):
            missing=pool['targetCount']-len(pool['names'])
            if missing:
                lines.append('# POOL %s | DATA_MISSING_OR_UNKNOWN | %d posti: confermare identita eleggibili e assegnazione; usare fonti e candidati gia raccolti, nessun club fittizio' %
                             (pool['label'],missing))
    path=root/LOG/country/'LACUNE_COMPETIZIONI.txt'
    try:                    # no more separate rules gaps file: everything goes in the questions file
        path.unlink()
    except FileNotFoundError:
        pass
    return lines       # text lines (questions + informative notes) for the questions file


def bulk(root,country):
    """Reuse the actual bookmark worklist schema, target matcher and local shards."""
    from collect_names import existing_index
    from efem_roster_source import plan,target_aliases
    from efem_bookmark import worklist,scoped_target
    root=Path(root)
    out=root/country_data.ROSTER
    national=json.loads((root/'docs/NATIONAL_ROSTER_SOURCE_MAP_2627.json').read_text(encoding='utf-8-sig'))['records']
    target=scoped_target(plan(root,out,national,existing_index(root),only=country)[country])
    shard=country_data.read_section(root,country,'2627','rosterGaps')['data'] or {}
    manifest=out/'candidates.json'
    meta=json.loads(manifest.read_text(encoding='utf-8-sig')) if manifest.is_file() else {}
    from roster_storage import SCHEMA as STORAGE
    if meta.get('researchYear',2026)!=2026 or meta.get('storage') not in (None,STORAGE):
        raise ValueError('Invalid research manifest')
    own=shard.get('efemResearch',{}) if meta.get('storage')==STORAGE else meta.get('efemResearch',{}).get(country,shard.get('efemResearch',{}))
    cp=SimpleNamespace(data={'efemResearch':{country:own},'efemQueryStatus':meta.get('efemQueryStatus',{})})
    return worklist(cp,country,target['name'],target,out,target_aliases(root),root=root)


def selftest():
    from tempfile import TemporaryDirectory
    legacy_dossier.selftest()
    legacy_dossier.operational_selftest()
    identity={'world':'2627','country':'XXX','category':'LEAGUE_DIVISION','id':'x','detail':'div1'}
    row={'row':1,'technicalIdentity':identity,'calendarCompilerInput':{'selector':{'country':1,'division':0}}}
    audit={'season':'2026','legacyConversionId':'A','fields':{'regulation':'P'},'regulation':{'match':{'bench':7}}}
    a={'target':'A','edition':'2026','field':'matchLimits','state':'V',
       'value':{'bench':7,'subs':5,'windows':3,'halftime_free':1,'et_extra_subs':0,'et_extra_windows':0},
       'sources':[{'url':'https://example.org/rules'}]}
    add_answer(audit,a)
    add_answer(audit,a)
    attach(row,audit)
    assert len(audit['gapAnswerEvidence'])==1 and audit['fields']['regulation']=='P'
    assert row['sportCompilerInput']['fields']['matchOverride']['subs']==5
    old=deepcopy(row);attach(row,audit);assert old==row
    for invalid in (dict(a,edition='2026/27'),dict(a,value={'bench':8}),dict(a,value={'subs':True})):
        try:add_answer(audit,invalid)
        except ValueError:pass
        else:raise AssertionError('Invalid gap answer accepted')
    partial={'season':'2026','fields':{'roundDates':'P'},'roundDates':{'firstMatch':'2026-07-04'}}
    answer=dict(a,field='roundDates',value={'lastMatch':'2026-11-29'})
    add_answer(partial,answer)
    assert partial['roundDates']=={'firstMatch':'2026-07-04','lastMatch':'2026-11-29'}
    assert not legacy_dossier._refs(partial,'roundDates')  # fragment is not full certification
    full=dict(answer,value=deepcopy(partial['roundDates']))
    add_answer(partial,full)
    assert legacy_dossier._refs(partial,'roundDates')
    before=deepcopy(partial)
    add_answer(partial,full)
    assert partial==before
    for bad in (dict(answer,value={'firstMatch':'2026-07-05'}),
                dict(answer,state='P',value={'firstMatch':'2026-07-06'}),
                dict(answer,value={'lastMatch':['2026-11-29']})):
        try:add_answer(partial,bad)
        except ValueError:pass
        else:raise AssertionError('Conflicting/unverified extension accepted')
        assert partial==before
    with TemporaryDirectory() as td:
        path=Path(td)/'answer.txt'
        path.write_text(header('XXX')+'\n'+json.dumps(a),encoding='utf-8')
        assert answers(path,'XXX')==[a]
        try:answers(path,'PAR')
        except ValueError:pass
        else:raise AssertionError('Wrong country accepted')
    assert projected_names([['Same','North'],['Same','South']],'label-region',2)==['Same (North)','Same (South)']
    for raw,shape,count in (([['Same','North'],['Same','North']],'label-region',2),(['A'],'labels',2)):
        try:projected_names(raw,shape,count)
        except ValueError:pass
        else:raise AssertionError('Invalid membership accepted')
    example={'fields':{'participants':'V'},'participants':{'entry':{'A':2,'B':1}},
             'format':{'teams':3},'legacySourcePointers':{}}
    entry_sources({'a':['One','Two'],'b':[['Three','East']]},
        {'entrySources':{'A':{'path':['a'],'shape':'labels'},'B':{'path':['b'],'shape':'label-region'}}},example)
    assert example['participants']['names']==['One','Two','Three (East)']
    assert example['participants']['count']==3
    assert len(example['legacySourcePointers'])==2
    example={'fields':{'participants':'V'},'participants':{'entry':{'A':2,'B':1}},
             'format':{'teams':3},'legacySourcePointers':{}}
    sources={'a':['One','Two'],'b':['Three'],'bind':[{'club':'One'},{'club':'Two'}]}
    specs={'entrySources':{'A':{'path':['a'],'shape':'labels','bindingsPath':['bind']},'B':{'path':['b'],'shape':'labels'}}}
    entry_sources(sources,specs,example)
    assert example['participants']['nativeBindingsScope']=='EXPLICIT_SOURCE_GROUPS'
    assert example['participants']['nativeBindings']==sources['bind']
    assert example['participants']['names']==['One','Two','Three']
    try:entry_sources(dict(sources,bind=[{'club':'One'},{'club':'Other'}]),specs,example)
    except ValueError:pass
    else:raise AssertionError('Cross-group binding accepted')
    mixed=json.loads('{"phase1":{"entrants":46,"singleTies":20,"triangularGroups":2,"advance":24,"advanceEachTriangular":2,"nominalMatches":26},"phase2":{"entrants":40,"advance":20,"nominalMatches":20},"remaining":{"entrants":32,"knockoutSlots":[16,8,4,2,2],"thirdPlace":true},"nominalTotal":78}')
    shape=mixed_preliminary_shape(mixed)
    assert shape['totalEntrants']==74 and shape['nominalMatches']==78
    assert shape['stages'][1]['entry_only'] and shape['stages'][2]['qualifier_phases']==[1,2]
    assert sum(x.get('ties',0) for x in shape['stages'])+6+1==78
    invalid=deepcopy(mixed);invalid['phase1']['advance']=23
    try:mixed_preliminary_shape(invalid)
    except ValueError:pass
    else:raise AssertionError('Invalid mixed preliminary accepted')
    def selection(name):return {'name':name,'department':'North','type':'REGIONAL_SELECTION'}
    reg={'category':'REGIONAL_SELECTION_TOURNAMENT','country':'AAA','legacyApprovedDecisionRefs':{'scope':{'sha256':'test'}},
         'participants':{'initialization':{'entityType':'REGIONAL_SELECTION','active':4,'reserve':1,'total':5},
          'activeCandidates':[selection(x) for x in ('A','B','C','D')],'reserveCandidates':[selection('E')]},
         'format':{'approvedGameBracket':[4,2]}}
    planned=regional_selection_shape(reg)
    assert len(planned['active'])==4 and len(planned['reserve'])==1 and planned['nativeBinding']=='NOT_CONNECTED'
    bad=deepcopy(reg);bad['participants']['reserveCandidates']=[selection('A')]
    try:regional_selection_shape(bad)
    except ValueError:pass
    else:raise AssertionError('Selection duplicated across pool accepted')
    print('PASS gap exchange: exact edition, verified complete match conversion, conflict and repeat; source groups and pool names; mixed cup and regional selection shape')
