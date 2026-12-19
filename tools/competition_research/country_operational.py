"""One operational country/world input; old approvals are immutable migration evidence.
The V2 matrix and roster Store remain the upstream research writers. Technical
approvals are generated from explicit decisions, never inferred from candidates.
"""
from contextlib import contextmanager
from contextvars import ContextVar
from copy import deepcopy
import json
import hashlib
import re
import os
import tempfile
from pathlib import Path
import country_data

SCHEMA = 'SWOS_COUNTRY_OPERATIONAL_1'
APPROVAL = 'SWOS_USER_APPROVALS_1'
DIRECTORY = 'docs/competition_research/closure/countries'
HEADER = frozenset(('schema', 'country', 'world'))
ACTIVE = ContextVar('swos_country_input', default=None)
UNSET = object()


def relative(country, world):
    country_data.scope(country, world)
    return f'{DIRECTORY}/{world}/{country}.json'


def path(root, country, world):
    return country_data.safe_path(root, relative(country, world))


def decision_body(approval, country, world):
    if approval is None:
        return None
    if (not isinstance(approval, dict) or
            (approval.get('schema'), approval.get('country'), approval.get('world')) !=
            (APPROVAL, country, world) or
            not isinstance(approval.get('approvedBy'), str) or not approval['approvedBy'].strip() or
            not isinstance(approval.get('competitions'), dict)):
        raise ValueError('Invalid explicit approval: ' + country)
    return deepcopy({k: v for k, v in approval.items() if k not in HEADER})


def value_digest(value):
    return hashlib.sha256(json.dumps(value,sort_keys=True,ensure_ascii=False,
                                    separators=(',',':'),allow_nan=False).encode('utf-8')).hexdigest()


def at_path(value, path):
    if not isinstance(path,list) or not path:
        raise ValueError('Empty approval reference path')
    for part in path:
        if isinstance(value,dict) and isinstance(part,str) and part in value:
            value=value[part]
        elif isinstance(value,list) and type(part) is int and 0<=part<len(value):
            value=value[part]
        else:
            raise ValueError('Missing approval reference value: '+repr(path))
    return value


def verified_matrix_path(document, row, field, path):
    """Reference existing typed league compiler facts, not raw candidate values."""
    if not isinstance(path,list) or len(path)<2:
        return False
    if path[:2]==['ceDefinitionCompilerInput',field]:
        return True
    packet=row.get(path[0])
    identity=row.get('technicalIdentity')
    if (not isinstance(packet,dict) or not isinstance(identity,dict)
            or packet.get('schema')!=1 or packet.get('identity')!=identity
            or identity.get('country')!=document['country']
            or identity.get('category')!='LEAGUE_DIVISION'
            or packet.get('world')!=row.get('world') or row.get('world')!=document['world']
            or document['world']!='2627'
            or not isinstance(packet.get('verification'),dict)):
        return False
    if path[0]=='calendarCompilerInput':
        fields={'participantUuids':'participants','format':'format',
                'firstMatch':'roundDates','lastMatch':'roundDates','rounds':'roundDates',
                'weekdayWeights':'competitionDays','localBreaks':'roundDates'}
        required=('identity','nativeMembership','window','roundTemplate','sampleCounts','internationalBreaks')
        return (packet.get('scope')=='VERIFIED_CALENDAR_FIELDS_ONLY_NOT_FULL_SPORTING_CLOSURE'
                and fields.get(path[1])==field
                and all(packet['verification'].get(k)=='V' for k in required))
    if path[0]=='sportCompilerInput' and len(path)>=3 and path[1]=='fields':
        calendar=row.get('calendarCompilerInput') or {}
        fields={'tableOverride':'regulation','matchOverride':'regulation','squadLimits':'regulation','movement':'movement',
                'parallelLevel':'movement','playout':'movement','qualification':'qualification'}
        key=path[2]
        return (packet.get('scope')=='REVIEWED_CE_SPORT_FIELDS'
                and packet.get('selector')==calendar.get('selector')
                and isinstance(packet.get('selector'),dict)
                and fields.get(key)==field and packet['verification'].get(key)=='V'
                and isinstance(packet.get('sources'),dict)
                and isinstance(packet['sources'].get(key),str) and bool(packet['sources'][key].strip()))
    return False


def reference_source(document, ref):
    """Read the scoped source of an explicit reference, without certifying a new digest."""
    if (not isinstance(ref,dict) or ref.get('state')!='V'
            or not isinstance(ref.get('sources'),list) or not ref['sources']
            or any(not isinstance(x,dict) or not any(isinstance(x.get(k),str) and x[k].strip()
                    for k in ('url','ref')) for x in ref['sources'])):
        raise ValueError('Approval reference requires explicit V and evidence')
    section=ref.get('section'); path=ref.get('path')
    if section=='matrix':
        rows=[r for r in document['matrix']['rows'] if r.get('row')==ref.get('row')]
        if len(rows)!=1:raise ValueError('Approval reference matrix row missing/ambiguous')
        row=rows[0]; field=ref.get('field')
        states = row.get('operationalFields', row.get('fields', {}))
        if (not isinstance(states, dict) or states.get(field)!='V'
                or not verified_matrix_path(document,row,field,path)):
            raise ValueError('Approval reference requires normalized V matrix field')
        source=row
    elif section in ('dossier','rosterGaps','clubCandidates','extraCandidates','structure'):
        source=document['sections'][section]['data']
        if not isinstance(path,list) or not path or path[0] in ('nativeImportPackets','approvalValueRefs'):
            raise ValueError('Approval reference must address original source evidence')
    else:
        raise ValueError('Invalid approval reference section')
    value=at_path(source,path)
    if value is None:
        raise ValueError('Approved source value unavailable; review required')
    return deepcopy(value)


def reference_value(document, ref):
    """Explicit V decision referencing the frozen source, never an inferred answer."""
    value=reference_source(document, ref)
    if value_digest(value)!=ref.get('sha256'):
        raise ValueError('Approved source value changed; review required')
    return value


def reference_target(target):
    if (not isinstance(target,list) or not target or not isinstance(target[0],str)
            or not isinstance(target[-1],str)
            or any(not isinstance(part, str) and type(part) is not int for part in target)
            or any(type(part) is int and part < 0 for part in target)
            or target[0] in HEADER|{'approvedBy','approvalValueRefs'}):
        raise ValueError('Invalid approval reference target')
    return target


def destination(body, target):
    reference_target(target)
    parent=at_path(body,target[:-1]) if len(target)>1 else body
    if not isinstance(parent,dict):raise ValueError('Approval reference target parent must be an object')
    return parent,target[-1]


def generate_approval(document):
    raw=document['decisions']
    if raw is None:return None
    if not isinstance(raw,dict) or HEADER.intersection(raw):
        raise ValueError('Invalid canonical decisions')
    body=deepcopy(raw)
    refs=body.pop('approvalValueRefs',[])
    if not isinstance(refs,list):raise ValueError('approvalValueRefs must be a list')
    targets = []
    for ref in refs:
        if not isinstance(ref,dict):raise ValueError('Invalid approval reference')
        target=reference_target(ref.get('target'))
        for other in targets:
            length=min(len(target),len(other))
            if target[:length]==other[:length]:
                raise ValueError('Overlapping approval reference targets: '+repr(target))
        targets.append(target)
    # All targets must exist in the explicit decision skeleton. A previously
    # resolved reference must never create a parent for a second reference.
    for ref,target in zip(refs,targets):
        parent,key=destination(body,target)
        if key in parent:raise ValueError('Approval reference overlaps explicit value: '+repr(target))
        parent[key]=reference_value(document,ref)
    value=dict(body,schema=APPROVAL,country=document['country'],world=document['world'])
    decision_body(value,document['country'],document['world'])
    return deepcopy(value)


def preserve_refs(previous, new_body):
    """An unrelated explicit operator change must not flatten approved references."""
    refs=(previous.get('decisions') or {}).get('approvalValueRefs',[])
    if not refs or 'approvalValueRefs' in new_body:return new_body
    generated=generate_approval(previous)
    kept=[]
    for ref in refs:
        try:
            parent,key=destination(new_body,ref['target'])
            old=at_path(generated,ref['target'])
        except (ValueError,TypeError,KeyError):continue
        if key in parent and value_digest(parent[key])==value_digest(old):
            del parent[key]
            kept.append(deepcopy(ref))
    if kept:new_body['approvalValueRefs']=kept
    return new_body


def stored(root, country, world, legacy):
    p = path(root, country, world)
    if not p.is_file():
        return None
    doc = json.loads(p.read_text(encoding='utf-8-sig'))
    if (not isinstance(doc, dict) or
            (doc.get('schema'), doc.get('country'), doc.get('world')) != (SCHEMA, country, world) or
            'decisions' not in doc or 'legacyApprovalSha256' not in doc):
        raise ValueError('Invalid canonical country: ' + str(p))
    allowed = {legacy.get('sha256')}
    if legacy['state'] == 'PRESENT':
        allowed.update((legacy['lfSha256'], legacy['crlfSha256']))
    if doc['legacyApprovalSha256'] not in allowed:
        raise ValueError('Legacy approval changed after migration; reconcile explicit decisions: ' + country)
    try:
        generate_approval(doc)
    except ValueError:
        if legacy.get('state') != 'PRESENT' and not isinstance((doc.get('decisions') or {}).get('competitions'), dict):
            return None          # no approval yet: the stored reviewed-decision notes are not an approval
        raise
    return doc


SQUAD_FIELDS = ('extraSquads', 'clubSquads')


def approved_squad_sources(root, country, world, app):
    """Freeze existing explicitly referenced roster archives, not new evidence."""
    records = {}
    if app is None:
        return records
    for field in SQUAD_FIELDS:
        rel = app.get(field)
        if not rel:
            continue
        if world != '2627' or not isinstance(rel, str) or not re.fullmatch(
                r'squads/2627/' + re.escape(country) + r'_[A-Za-z0-9_]+\.json', rel):
            raise ValueError('Invalid approved squad source scope: ' + field)
        relative = 'docs/competition_research/' + rel
        path = country_data.safe_path(root, relative)
        if path.parent != country_data.safe_path(root, 'docs/competition_research/squads/2627'):
            raise ValueError('Approved squad source outside its archive: ' + field)
        content = path.read_bytes()
        data = json.loads(content.decode('utf-8-sig'))
        if (not isinstance(data, dict) or not isinstance(data.get('clubs'), list)
                or data.get('country', country) != country or data.get('world', world) != world):
            raise ValueError('Invalid approved squad source: ' + relative)
        records[field] = {'path': relative, 'sha256': hashlib.sha256(content).hexdigest(),
                          'data': data, 'scope': 'EXISTING_EXPLICIT_APPROVAL_NOT_NEW_CERTIFICATION'}
    return records


def approved_squad(root, app, field):
    """Read the exact frozen roster input inside an operation."""
    if field not in SQUAD_FIELDS:
        raise ValueError('Unknown approved squad field')
    country, world = app['country'], app['world']
    root = Path(root).resolve()
    active = ACTIVE.get()
    if active is not None:
        if active[:3] != (root, country, world):
            raise ValueError('Approved squad read outside operation scope')
        record = active[3].get('approvedSquadSources', {}).get(field)
        if record is None or record['path'] != 'docs/competition_research/' + app[field]:
            raise ValueError('Approved squad source not in operation snapshot')
    else:
        record = approved_squad_sources(root, country, world, app).get(field)
        if record is None:
            raise ValueError('Approved squad source absent')
    return deepcopy(record['data'])


CATALOGUE_BINDINGS = 'nativeCatalogueBindings'


def validate_membership_witness(w,country,name):
    """Persist the exact dossier locator, not a fictional provider ID."""
    if (not isinstance(w,dict) or w.get('country')!=country or w.get('world')!='2627'
            or w.get('season') not in ('2026','2026/27') or w.get('name')!=name
            or w.get('file')!='SWOS_Roster_Research/results_2627/competition_candidates/'+country+'.json'
            or not isinstance(w.get('target'),str) or not w['target']
            or not isinstance(w.get('path'),list) or not w['path']
            or not all(isinstance(k,str) and k for k in w['path'])
            or not all(isinstance(w.get(k),str) and re.fullmatch(r'[0-9a-f]{64}',w[k]) for k in ('sha256','valueSha256'))
            or not isinstance(w.get('sources'),list) or not w['sources']
            or not all(isinstance(u,str) and u.startswith(('https://','http://')) for u in w['sources'])):
        raise ValueError('Invalid verified nominal club witness: '+str(name))


def validate_catalogue_bindings(doc, country, world):
    """Technical native bindings, not sporting approvals or source certification."""
    entries = doc.get(CATALOGUE_BINDINGS, {})
    if not isinstance(entries, dict) or (entries and world != '2627'):
        raise ValueError('Invalid catalogue bindings container')
    raw_keys, uuids, provider_ids = set(), set(), set()
    for key, packet in entries.items():
        if not isinstance(key,str) or not isinstance(packet,dict):
            raise ValueError('Invalid catalogue binding entry')
        ident = packet.get('identity', {})
        field = packet.get('fields', {}).get('identity', {})
        value = field.get('value') or {}
        sources = packet.get('catalogueSourceIds')
        if (packet.get('schema') != 'swos-packet-1' or packet.get('domain') != 'club' or
                packet.get('world') != world or packet.get('season') != '2026-27' or
                ident.get('country') != country or ident.get('key') != key or
                not key.startswith('2627:'+country+':CLUB:') or
                packet.get('provenance', {}).get('producer') != 'native_clubs:catalogue_registration' or
                field.get('state') != 'V' or field.get('unmapped') or
                not isinstance(value, dict) or value.get('country') != country or
                not isinstance(value.get('stableClub'), str) or not re.fullmatch(r'[0-9]+:[0-9]+',value['stableClub']) or
                not isinstance(value.get('uuid'), str) or not value['uuid'] or
                not isinstance(sources, dict) or not (sources or packet.get('catalogueMembershipEvidence')) or
                any(k not in ('EFEM','FM') or not isinstance(v,str) or not v for k,v in sources.items())):
            raise ValueError('Invalid catalogue binding: '+str(key))
        if packet.get('catalogueMembershipEvidence'):
            validate_membership_witness(packet['catalogueMembershipEvidence'],country,ident.get('name'))
        if value['stableClub'] in raw_keys or value['uuid'] in uuids or any((k,v) in provider_ids for k,v in sources.items()):
            raise ValueError('Conflicting catalogue binding: '+key)
        raw_keys.add(value['stableClub']); uuids.add(value['uuid'])
        provider_ids.update(sources.items())
    return entries


def catalogue_bindings(root, country, world='2627'):
    """Read the exact technical associations from the existing country matrix."""
    root = Path(root).resolve()
    active = ACTIVE.get()
    if active is not None and active[:3] == (root,country,world):
        doc = active[3]
    else:
        legacy = country_data.read_section(root,country,world,'approval')
        doc = stored(root,country,world,legacy)
    return deepcopy(validate_catalogue_bindings(doc or {},country,world))


def encode_country(doc):
    """Same bytes from K publication and matrix refresh; existing key order preserved."""
    ordered = dict(doc)
    if CATALOGUE_BINDINGS in ordered:
        ordered[CATALOGUE_BINDINGS] = ordered.pop(CATALOGUE_BINDINGS)
    return (json.dumps(ordered, ensure_ascii=False, separators=(',', ':')) + '\n').encode('utf-8')


def stage_catalogue_bindings(root, country, packets, planned):
    """Join the existing K transaction. Serialize just once per country."""
    if not packets:
        return
    p = path(root,country,'2627')
    doc = json.loads(planned[p]) if p in planned else capture(root,country,'2627')
    entries = validate_catalogue_bindings(doc,country,'2627')
    for packet in packets:
        key = packet['identity']['key']
        if key in entries and entries[key] != packet:
            raise ValueError('Catalogue binding already exists; reconcile: '+key)
        entries[key] = deepcopy(packet)
    doc[CATALOGUE_BINDINGS] = entries
    validate_catalogue_bindings(doc,country,'2627')
    planned[p] = encode_country(doc)


def capture_sources(root, country, world='2627', *, include_bookmark=True):
    """Read fresh upstream data and the validated previous decision snapshot."""
    doc = country_data.read_country_data(root, country, world, include_bookmark=include_bookmark)
    legacy = doc['sections'].pop('approval')
    old = stored(root, country, world, legacy)
    body = old['decisions'] if old is not None else decision_body(legacy['data'], country, world)
    doc.update(schema=SCHEMA, decisions=deepcopy(body),
               legacyApprovalSha256=legacy.get('lfSha256', legacy.get('sha256')),
               status='OPERATIONAL_INPUT_NOT_SPORT_CERTIFICATION')
    if old is not None and CATALOGUE_BINDINGS in old:
        doc[CATALOGUE_BINDINGS] = deepcopy(validate_catalogue_bindings(old,country,world))
    return doc, old


def capture(root, country, world='2627', *, include_bookmark=True):
    """Refresh source data, without promoting any field or rewriting evidence."""
    doc, _ = capture_sources(root, country, world, include_bookmark=include_bookmark)
    app = generate_approval(doc)
    doc['approvedSquadSources'] = approved_squad_sources(root, country, world, app)
    return doc


def section(root, country, world, name):
    root = Path(root).resolve()
    active = ACTIVE.get()
    # Read a roster archive only through its existing explicit approval.
    # This is the same frozen archive used by the legacy C reader.
    if name in ('approvedExtraSquads', 'approvedClubSquads'):
        field = {'approvedExtraSquads':'extraSquads', 'approvedClubSquads':'clubSquads'}[name]
        if active is not None and active[:3] == (root, country, world):
            record = active[3].get('approvedSquadSources', {}).get(field)
        else:
            record = approved_squad_sources(root, country, world, approval(root, country, world)).get(field)
        if record is None:
            return {'state':'MISSING_FILE','path':None,'data':None}
        return dict(deepcopy(record), state='PRESENT')
    if active is not None and active[:3] == (root, country, world):
        doc = active[3]
        if name != 'approval':
            return deepcopy(doc['sections'][name])
    elif name != 'approval':
        return country_data.read_section(root, country, world, name)
    else:
        legacy = country_data.read_section(root, country, world, 'approval')
        doc = stored(root, country, world, legacy)
        if doc is None:
            return legacy
        # A persisted projection is not a fresh source witness. Keep the
        # immutable ACTIVE operation snapshot, but resolve standalone reads
        # with reviewed references against today's source values.
        if (doc.get('decisions') or {}).get('approvalValueRefs'):
            doc = capture(root, country, world)
    value = generate_approval(doc)
    return {'state': 'PRESENT' if value is not None else 'MISSING_FILE',
            'path': relative(country, world), 'data': value}


def approval(root, country, world='2627'):
    return section(root, country, world, 'approval')['data']


def approved_countries(root, world='2627'):
    country_data.scope('ITA', world)
    root = Path(root)
    import re
    directories = (root / 'docs/competition_research/approvals' / world, root / DIRECTORY / world)
    codes = {p.stem for folder in directories if folder.is_dir()
             for p in folder.glob('*.json') if re.fullmatch(r'[A-Z]{3}', p.stem)}
    result = []
    for code in sorted(codes):
        try:
            legacy = country_data.read_section(root, code, world, 'approval')
            doc = stored(root, code, world, legacy)
            if (doc['decisions'] is not None if doc is not None else legacy['state'] == 'PRESENT'):
                result.append(code)
        except (ValueError, KeyError, TypeError, OSError, AttributeError):
            # Keep invalid decision scopes visible to the existing blocked-input path.
            result.append(code)
    return result


def catalogue_countries(root, world='2627'):
    """All national catalogue scopes, including those without an approval."""
    from matrix_storage import read_index, raw, key
    country_data.scope('ITA', world)
    matrix = Path(root) / country_data.MATRIX
    rows = read_index(matrix) + raw(matrix).get('ceOnlyEntries', [])
    codes = {r.get('country') or key(r) for r in rows if r.get('world') == world}
    return sorted(c for c in codes if isinstance(c, str) and re.fullmatch(r'[A-Z]{3}', c))


@contextmanager
def _lock(p):
    p.parent.mkdir(parents=True, exist_ok=True)
    lock = p.with_suffix('.lock')
    try:
        fd = os.open(lock, os.O_CREAT | os.O_EXCL | os.O_WRONLY)
    except FileExistsError as exc:
        raise ValueError('Canonical country already being updated: ' + str(lock)) from exc
    os.close(fd)
    try:
        yield
    finally:
        lock.unlink(missing_ok=True)


def _save(p, doc, expected):
    data = encode_country(doc)
    if p.is_file() and p.read_bytes() == data:
        return False
    tmp = None
    try:
        with tempfile.NamedTemporaryFile(dir=p.parent, prefix=p.name + '.', suffix='.tmp', delete=False) as f:
            tmp = Path(f.name)
            f.write(data)
            f.flush()
            os.fsync(f.fileno())
        if (p.read_bytes() if p.is_file() else None) != expected:
            raise ValueError('Canonical country changed during update: ' + str(p))
        os.replace(tmp, p)
        return True
    finally:
        if tmp is not None:
            tmp.unlink(missing_ok=True)


def refresh(root, country, world='2627', *, new_approval=UNSET, expected_approval=UNSET, require_catalogue=False):
    """Only an explicit operator answer can replace the decisions. No-op is byte-identical."""
    if ACTIVE.get() is not None:
        raise ValueError('Cannot update decisions during an active import')
    p = path(root, country, world)
    with _lock(p):
        previous = p.read_bytes() if p.is_file() else None
        doc = capture(root, country, world)
        if require_catalogue:
            require_catalogue_entry(doc)
        if new_approval is not UNSET:
            if expected_approval is UNSET or generate_approval(doc) != expected_approval:
                raise ValueError('Approval changed since operator review: ' + country)
            doc['decisions'] = preserve_refs(doc, decision_body(new_approval, country, world))
            doc['approvedSquadSources'] = approved_squad_sources(root, country, world, generate_approval(doc))
        changed = _save(p, doc, previous)
    return doc, changed


REFERENCE_REVIEW = 'SWOS_APPROVAL_REFERENCE_REVIEW_1'


def reference_changes(fresh, old):
    """Describe only stale references. Candidates are not new approvals."""
    refs = (fresh.get('decisions') or {}).get('approvalValueRefs', [])
    if refs and old is None:
        raise ValueError('Reference reconciliation requires a validated prior canonical snapshot')
    changes = []
    for ref in refs:
        try:
            reference_value(fresh, ref)
            continue
        except (ValueError, KeyError, TypeError) as exc:
            row = {'target': deepcopy(ref['target']), 'oldReference': deepcopy(ref),
                   'oldValue': reference_value(old, ref), 'reason': str(exc),
                   'status': 'SOURCE_UNAVAILABLE'}
        try:
            candidate = reference_source(fresh, ref)
        except (ValueError, KeyError, TypeError):
            pass
        else:
            row.update(status='SOURCE_CHANGED', candidateValue=candidate,
                       candidateSha256=value_digest(candidate))
        changes.append(row)
    return changes


def reference_review(root, country, world='2627', *, review=None, apply=False):
    """Review/reconcile explicit stale pointers; no sport or native publication.

    The stored decision snapshot is used only to describe and CAS the prior
    approval. Every replacement must be explicitly supplied with current V
    evidence and its exact digest. Missing/P sources never become approvals.
    """
    if ACTIVE.get() is not None:
        raise ValueError('Cannot review decisions during an active import')
    if apply != (review is not None):
        raise ValueError('Apply requires an explicit reference review document')
    p = path(root, country, world)

    def plan():
        fresh, old = capture_sources(root, country, world)
        changes = reference_changes(fresh, old)
        expected = value_digest(fresh['decisions'])
        result = {'schema': REFERENCE_REVIEW, 'country': country, 'world': world,
                  'expectedDecisionsSha256': expected, 'changes': changes,
                  'status': 'REVIEW_REQUIRED' if changes else 'CURRENT'}
        return fresh, result

    if not apply:
        return plan()[1]

    with _lock(p):
        previous = p.read_bytes() if p.is_file() else None
        fresh, result = plan()
        if (previous is None or not isinstance(review, dict)
                or (review.get('schema'), review.get('country'), review.get('world')) !=
                   (REFERENCE_REVIEW, country, world)
                or review.get('expectedDecisionsSha256') != result['expectedDecisionsSha256']
                or not isinstance(review.get('reviewedBy'), str) or not review['reviewedBy'].strip()
                or not isinstance(review.get('replacementRefs'), list)):
            raise ValueError('Invalid or stale explicit approval reference review')
        required = {value_digest(x['target']) for x in result['changes']}
        replacements = {}
        for ref in review['replacementRefs']:
            if not isinstance(ref, dict) or not isinstance(ref.get('target'), list):
                raise ValueError('Invalid replacement reference')
            key = value_digest(ref['target'])
            if key not in required or key in replacements:
                raise ValueError('Replacement must target exactly one stale reference')
            reference_target(ref['target'])
            reference_value(fresh, ref)
            replacements[key] = dict(deepcopy(ref), reviewedBy=review['reviewedBy'])
        if set(replacements) != required:
            raise ValueError('All stale references must be explicitly reconciled')
        if not required:
            return dict(result, status='UNCHANGED')
        updated = deepcopy(fresh)
        body = updated['decisions']
        body['approvalValueRefs'] = [replacements.get(value_digest(ref['target']), ref)
                                     for ref in body['approvalValueRefs']]
        # The replacement evidence remains part of the only canonical decision.
        # The previous snapshot is never used to generate executable approval.
        app = generate_approval(updated)
        updated['approvedSquadSources'] = approved_squad_sources(root, country, world, app)
        if (capture_sources(root, country, world)[0] != fresh or
                approved_squad_sources(root, country, world, app) != updated['approvedSquadSources']):
            raise ValueError('Approval reference sources changed during review')
        changed = _save(p, updated, previous)
        return dict(result, status='UPDATED' if changed else 'UNCHANGED',
                    expectedDecisionsSha256=value_digest(body))


REFERENCE_COMPACTION = 'SWOS_APPROVAL_REFERENCE_COMPACTION_1'


def compact_references(doc, requests):
    """Replace explicitly selected, identical approved literals with source pointers."""
    original=generate_approval(doc)
    if original is None or not isinstance(requests,list) or not requests:
        raise ValueError('Compaction requires existing approval and explicit source selections')
    updated=deepcopy(doc)
    raw=updated['decisions']
    refs=raw.setdefault('approvalValueRefs',[])
    report=[]
    for spec in requests:
        if not isinstance(spec,dict) or 'sha256' in spec:
            raise ValueError('Select the source explicitly; digest is derived by the importer')
        target=reference_target(spec.get('target'))
        parent,key=destination(raw,target)
        if key not in parent:
            raise ValueError('Compaction requires an existing literal decision: '+repr(target))
        candidate=reference_source(doc,spec)
        digest=value_digest(candidate)
        if value_digest(parent[key])!=digest:
            raise ValueError('Source differs from the existing approved value: '+repr(target))
        ref=dict(deepcopy(spec),sha256=digest)
        del parent[key]
        refs.append(ref)
        report.append(ref)
    generated=generate_approval(updated)
    # Dict iteration order is executable in some approval readers (linked
    # overrides and competition ordering). Do not compact if order changes.
    if json.dumps(generated,ensure_ascii=False,allow_nan=False)!=json.dumps(original,ensure_ascii=False,allow_nan=False):
        raise ValueError('Reference selection would change generated approval order or content')
    return updated,report


def reference_compaction(root,country,world='2627',*,request,apply=False):
    """Explicit, lossless migration only; never author a new sporting decision."""
    if ACTIVE.get() is not None:
        raise ValueError('Cannot compact during an active import')
    if (not isinstance(request,dict) or
            (request.get('schema'),request.get('country'),request.get('world'))!=(REFERENCE_COMPACTION,country,world)):
        raise ValueError('Invalid reference compaction scope')
    p=path(root,country,world)

    def plan():
        doc=capture(root,country,world)
        digest=value_digest(doc['decisions'])
        if (apply and request.get('expectedDecisionsSha256')!=digest) or (
                request.get('expectedDecisionsSha256') is not None and request['expectedDecisionsSha256']!=digest):
            raise ValueError('Decisions changed since compaction preview')
        updated,refs=compact_references(doc,request.get('selections'))
        return doc,updated,{'schema':REFERENCE_COMPACTION,'country':country,'world':world,
                           'expectedDecisionsSha256':digest,'references':refs,'status':'PREVIEW_IDENTICAL_APPROVAL'}

    if not apply:
        return plan()[2]
    with _lock(p):
        previous=p.read_bytes() if p.is_file() else None
        doc,updated,result=plan()
        if capture(root,country,world)!=doc:
            raise ValueError('Sources changed since compaction planning')
        changed=_save(p,updated,previous)
        return dict(result,status='UPDATED_IDENTICAL_APPROVAL' if changed else 'UNCHANGED',
                    expectedDecisionsSha256=value_digest(updated['decisions']))


def require_catalogue_entry(doc):
    if not (doc['matrix']['rows'] or doc['matrix']['ceOnlyEntries']):
        raise ValueError('No catalogue entries in selected country/world')


def sync_countries(root, countries, world='2627', *, apply=False):
    """Diagnostic migration only: no sporting publication or new decisions.

    Validate all requested scopes before writing. Each country is independent;
    preview never writes. Reuse the canonical lock/CAS writer on apply.
    """
    codes = list(dict.fromkeys(countries))
    if not codes:
        country_data.scope('ITA', world)
    for code in codes:
        country_data.scope(code, world)
    result = []
    for code in codes:
        try:
            if apply:
                doc, changed = refresh(root, code, world, require_catalogue=True)
                status = 'UPDATED' if changed else 'UNCHANGED'
            else:
                doc = capture(root, code, world)
                require_catalogue_entry(doc)
                status = 'PREVIEW'
            result.append({'country': code, 'world': world, 'status': status,
                           'matrixRows': len(doc['matrix']['rows']),
                           'ceOnlyEntries': len(doc['matrix']['ceOnlyEntries']),
                           'explicitDecisions': doc['decisions'] is not None,
                           'unavailableSections': {k: v['state'] for k, v in doc['sections'].items()
                                                   if v['state'] != 'PRESENT'}})
        except (ValueError, KeyError, TypeError, OSError, AttributeError) as exc:
            result.append({'country': code, 'world': world, 'status': 'BLOCKED', 'reason': str(exc)})
    return result


@contextmanager
def operation(root, country, world='2627', *, persist=False):
    """One frozen input for the existing publisher; verification never writes."""
    root = Path(root).resolve()
    if ACTIVE.get() is not None:
        raise ValueError('Nested country import')
    doc = refresh(root, country, world)[0] if persist else capture(root, country, world)
    token = ACTIVE.set((root, country, world, doc))
    try:
        yield deepcopy(doc)
    finally:
        ACTIVE.reset(token)


def assert_current(root, country, world='2627'):
    active = ACTIVE.get()
    if active is not None and (active[:3] != (Path(root).resolve(), country, world) or
                               capture(root, country, world) != active[3]):
        raise ValueError('Country input changed since preview/gate: ' + country)


def reference_selftest():
    doc={'country':'ECU','world':'2627','matrix':{'rows':[{'row':7,
         'fields':{'participants':'V'},'ceDefinitionCompilerInput':{'participants':{'clubs':[1,2]}}}]},
         'sections':{},'decisions':{'approvedBy':'synthetic review','competitions':{'cup':{}}}}
    value={'clubs':[1,2]}
    ref={'state':'V','sources':[{'ref':'synthetic review'}],'section':'matrix','row':7,'field':'participants',
         'path':['ceDefinitionCompilerInput','participants'],'sha256':value_digest(value),
         'target':['competitions','cup','entrants']}
    doc['decisions']['approvalValueRefs']=[ref]
    app=generate_approval(doc)
    assert app['competitions']['cup']['entrants']==value and 'approvalValueRefs' not in app
    body=decision_body(app,'ECU','2627');body['anotherDecision']=True
    kept=preserve_refs(doc,body)
    assert kept['approvalValueRefs']==[ref] and 'entrants' not in kept['competitions']['cup']
    bad=deepcopy(doc);bad['matrix']['rows'][0]['ceDefinitionCompilerInput']['participants']['clubs'].append(3)
    try:generate_approval(bad)
    except ValueError:pass
    else:raise AssertionError('Changed reviewed approval value accepted')
    bad=deepcopy(doc);bad['matrix']['rows'][0]['fields']['participants']='P'
    try:generate_approval(bad)
    except ValueError:pass
    else:raise AssertionError('Partial value promoted')
    # Empty/missing operational fields are not permission to use a legacy V.
    bad=deepcopy(doc);bad['matrix']['rows'][0]['operationalFields']={}
    try:generate_approval(bad)
    except ValueError:pass
    else:raise AssertionError('Empty operational state fell back to legacy V')
    bad=deepcopy(doc);bad['matrix']['rows'][0]['operationalFields']={'participants':'P'}
    try:generate_approval(bad)
    except ValueError:pass
    else:raise AssertionError('Operational P fell back to legacy V')
    # A child pointer must not modify the exact approved parent after digest
    # validation; this must fail in either input order.
    child=dict(ref,target=['competitions','cup','entrants','extra'])
    for targets in ([ref,child],[child,ref],[ref,ref],
                    [dict(ref,target=['competitions',True,'entrants'])]):
        bad=deepcopy(doc);bad['decisions']['approvalValueRefs']=targets
        try:generate_approval(bad)
        except ValueError:pass
        else:raise AssertionError('Overlapping or invalid reference target accepted')
    good=deepcopy(doc)
    good['decisions']['approvalValueRefs']=[ref,dict(ref,target=['competitions','cup','other'])]
    assert generate_approval(good)['competitions']['cup']=={'entrants':value,'other':value}
    typed=deepcopy(doc)
    ident={'country':'ECU','category':'LEAGUE_DIVISION','world':'2627','id':'fixture','detail':'div1'}
    selector={'country':50,'compId':93,'division':0}
    row=typed['matrix']['rows'][0]
    row.update(world='2627',technicalIdentity=ident,operationalFields={'regulation':'V','roundDates':'V'})
    row['calendarCompilerInput']={'schema':1,'world':'2627','identity':ident,'selector':selector,
        'scope':'VERIFIED_CALENDAR_FIELDS_ONLY_NOT_FULL_SPORTING_CLOSURE','firstMatch':'2026-08-01',
        'verification':dict.fromkeys(('identity','nativeMembership','window','roundTemplate','sampleCounts','internationalBreaks'),'V')}
    row['sportCompilerInput']={'schema':1,'world':'2627','identity':ident,'selector':selector,
        'scope':'REVIEWED_CE_SPORT_FIELDS','fields':{'matchOverride':{'bench':12}},
        'verification':{'matchOverride':'V'},'sources':{'matchOverride':'synthetic review'}}
    vr=dict(ref,field='regulation',path=['sportCompilerInput','fields','matchOverride','bench'],sha256=value_digest(12))
    assert reference_value(typed,vr)==12
    cr=dict(ref,field='roundDates',path=['calendarCompilerInput','firstMatch'],sha256=value_digest('2026-08-01'))
    assert reference_value(typed,cr)=='2026-08-01'
    for changed in ('identity','verification','scope','selector','operational'):
        bad=deepcopy(typed);r=bad['matrix']['rows'][0];p=r['sportCompilerInput']
        if changed=='identity':p['identity']=dict(ident,country='CHI')
        elif changed=='verification':p['verification']['matchOverride']='P'
        elif changed=='scope':p['scope']='CANDIDATE'
        elif changed=='selector':p['selector']=dict(selector,division=1)
        else:r['operationalFields']['regulation']='P'
        try:reference_value(bad,vr)
        except ValueError:pass
        else:raise AssertionError('Invalid typed matrix reference accepted: '+changed)
    bad=deepcopy(typed);bad['matrix']['rows'][0]['calendarCompilerInput']['verification']['window']='P'
    try:reference_value(bad,cr)
    except ValueError:pass
    else:raise AssertionError('Unverified calendar packet accepted')
    print('PASS canonical approval source references: V only, exact digest, disjoint targets, no duplicate values')


def approved_squad_selftest():
    with tempfile.TemporaryDirectory() as td:
        root = Path(td)
        app = {'country':'JOR','world':'2627','extraSquads':'squads/2627/JOR_extras.json'}
        p = root/'docs/competition_research'/app['extraSquads']
        p.parent.mkdir(parents=True)
        data = {'clubs':[{'club':'EXAMPLE','players':[]}]}
        p.write_text(json.dumps(data),encoding='utf-8')
        records = approved_squad_sources(root,'JOR','2627',app)
        assert records['extraSquads']['data']==data
        token = ACTIVE.set((root,'JOR','2627',{'approvedSquadSources':records}))
        try:
            p.write_text('{"clubs":[]}',encoding='utf-8')
            assert approved_squad(root,app,'extraSquads')==data
            assert section(root,'JOR','2627','approvedExtraSquads')['data']==data
            assert section(root,'JOR','2627','approvedClubSquads')['state']=='MISSING_FILE'
        finally:
            ACTIVE.reset(token)
        assert approved_squad(root,app,'extraSquads')=={'clubs':[]}
        for rel in ('../JOR.json','squads/2627/ITA_extras.json','squads/2728/JOR_extras.json'):
            try:approved_squad_sources(root,'JOR','2627',dict(app,extraSquads=rel))
            except ValueError:pass
            else:raise AssertionError('foreign or escaping squad archive accepted')
    print('PASS approved squad archive scope and frozen snapshot')


def compaction_selftest():
    with tempfile.TemporaryDirectory() as td:
        root=Path(td)
        def put(rel,obj):
            p=root/rel;p.parent.mkdir(parents=True,exist_ok=True)
            p.write_text(json.dumps(obj),encoding='utf-8')
            return p
        put(country_data.MATRIX,{'rows':[],'ceOnlyEntries':[]})
        cc='ECU'
        app={'schema':APPROVAL,'country':cc,'world':'2627','approvedBy':'synthetic decision',
             'competitions':{'cup':{'set':{'bench':12,'subs':5}}}}
        legacy=put(country_data.section_path(cc,'2627','approval'),app)
        source=put(country_data.section_path(cc,'2627','dossier'),
                   {'country':cc,'world':'2627','rules':{'bench':12,'subs':5}})
        original=legacy.read_bytes()
        selection={'section':'dossier','path':['rules','subs'],'target':['competitions','cup','set','subs'],
                   'state':'V','sources':[{'ref':'existing synthetic review'}]}
        request={'schema':REFERENCE_COMPACTION,'country':cc,'world':'2627','selections':[selection]}
        preview=reference_compaction(root,cc,request=request)
        assert preview['references'][0]['sha256']==value_digest(5)
        assert not path(root,cc,'2627').exists()
        try:reference_compaction(root,cc,request=request,apply=True)
        except ValueError:pass
        else:raise AssertionError('Apply without preview digest accepted')
        reviewed=dict(request,expectedDecisionsSha256=preview['expectedDecisionsSha256'])
        for bad in (dict(selection,path=['rules','bench']),
                    dict(selection,target=['competitions','cup','set','unknown']),
                    dict(selection,state='P'),
                    dict(selection,path=['rules','bench'],target=['competitions','cup','set','bench'])):
            try:reference_compaction(root,cc,request=dict(reviewed,selections=[bad]),apply=True)
            except ValueError:pass
            else:raise AssertionError('Unsafe compaction accepted')
            assert not path(root,cc,'2627').exists()
        assert reference_compaction(root,cc,request=reviewed,apply=True)['status']=='UPDATED_IDENTICAL_APPROVAL'
        assert approval(root,cc)==app and legacy.read_bytes()==original
        saved=capture(root,cc)
        assert 'subs' not in saved['decisions']['competitions']['cup']['set']
        assert saved['decisions']['approvalValueRefs'][0]['sha256']==value_digest(5)
        before=path(root,cc,'2627').read_bytes()
        source.write_text(json.dumps({'country':cc,'world':'2627','rules':{'bench':12,'subs':4}}))
        try:approval(root,cc)
        except ValueError:pass
        else:raise AssertionError('Compacted reference silently changed')
        assert path(root,cc,'2627').read_bytes()==before
    print('PASS approval compaction: exact source digest, order and approval preserved, no preview write')


def selftest():
    reference_selftest()
    approved_squad_selftest()
    compaction_selftest()
    with tempfile.TemporaryDirectory() as td:
        root = Path(td)
        def put(rel, obj):
            p = root / rel
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_text(json.dumps(obj), encoding='utf-8')
            return p
        row = {'row': 1, 'world': '2627', 'technicalIdentity': {'country': 'ECU'}, 'fields': {'name': 'P'}}
        oldrow = dict(row, row=2, world='9697')
        put(country_data.MATRIX, {'rows': [row, oldrow], 'ceOnlyEntries': []})
        app = {'schema': APPROVAL, 'country': 'ECU', 'world': '2627',
               'approvedBy': 'explicit test decision', 'competitions': {}, 'newDivisions': [{'test': 1}]}
        legacy = put(country_data.section_path('ECU', '2627', 'approval'), app)
        original = legacy.read_bytes()
        dossier = country_data.section_path('ECU', '2627', 'dossier')
        put(dossier, {'country': 'ECU', 'world': '2627', 'evidence': [1]})
        with operation(root, 'ECU') as doc:
            assert generate_approval(doc) == app and approval(root, 'ECU') == app
            assert doc['matrix']['rows'] == [row]
            assert_current(root, 'ECU')
        assert not path(root, 'ECU', '2627').exists()
        doc, changed = refresh(root, 'ECU')
        assert changed and generate_approval(doc) == app and legacy.read_bytes() == original
        assert 'approval' not in doc['sections'] and not refresh(root, 'ECU')[1]
        legacy.write_bytes((json.dumps(app, indent=2) + '\n').encode())
        # Whitespace edits other than LF/CRLF still require reconciliation.
        try:
            capture(root, 'ECU')
        except ValueError:
            pass
        else:
            raise AssertionError('Changed approval bytes accepted')
        legacy.write_bytes(original)
        # Simulate a previous Windows snapshot with its raw CRLF digest.
        other = put(country_data.section_path('CHI', '2627', 'approval'), dict(app, country='CHI'))
        raw = other.read_bytes() + b'\n'
        other.write_bytes(raw.replace(b'\n', b'\r\n'))
        previous, _ = refresh(root, 'CHI')
        previous['legacyApprovalSha256'] = country_data.read_section(root, 'CHI', '2627', 'approval')['sha256']
        path(root, 'CHI', '2627').write_text(json.dumps(previous), encoding='utf-8')
        other.write_bytes(raw)
        assert refresh(root, 'CHI')[1]
        assert approval(root, 'CHI') == dict(app, country='CHI') and not refresh(root, 'CHI')[1]
        other.write_bytes(raw.replace(b'\n', b'\r\n'))
        assert not refresh(root, 'CHI')[1]
        # Return the test fixture to the original country inventory.
        other.unlink(); path(root, 'CHI', '2627').unlink()
        assert approved_countries(root) == ['ECU']
        assert capture(root, 'ECU', '9697')['matrix']['rows'] == [oldrow]
        with operation(root, 'ECU'):
            put(dossier, {'country': 'ECU', 'world': '2627', 'evidence': [1, 2]})
            assert section(root, 'ECU', '2627', 'dossier')['data']['evidence'] == [1]
            try:
                assert_current(root, 'ECU')
            except ValueError:
                pass
            else:
                raise AssertionError('Changed evidence accepted after gate')
        assert refresh(root, 'ECU')[1]
        edited = dict(app, approvedBy='next explicit answer')
        refresh(root, 'ECU', new_approval=edited, expected_approval=app)
        assert approval(root, 'ECU') == edited and legacy.read_bytes() == original
        # Standalone approval reads must reject stale source references even
        # before the next operation or canonical refresh.
        referenced = capture(root, 'ECU')
        del referenced['decisions']['newDivisions']
        referenced['decisions']['approvalValueRefs'] = [{
            'state': 'V', 'sources': [{'ref': 'synthetic review'}],
            'section': 'dossier', 'path': ['evidence'], 'sha256': value_digest([1, 2]),
            'target': ['newDivisions']}]
        path(root, 'ECU', '2627').write_text(json.dumps(referenced), encoding='utf-8')
        assert approval(root, 'ECU')['newDivisions'] == [1, 2]
        put(dossier, {'country': 'ECU', 'world': '2627', 'evidence': [1, 2, 3]})
        try:
            approval(root, 'ECU')
        except ValueError:
            pass
        else:
            raise AssertionError('Standalone stale approval reference accepted')
        # A stale pointer is blocked by all normal readers, but a specific
        # reviewed replacement can be persisted without changing the legacy file.
        before_review = path(root, 'ECU', '2627').read_bytes()
        preview = reference_review(root, 'ECU')
        assert preview['status'] == 'REVIEW_REQUIRED' and len(preview['changes']) == 1
        change = preview['changes'][0]
        assert change['oldValue'] == [1, 2] and change['candidateValue'] == [1, 2, 3]
        assert path(root, 'ECU', '2627').read_bytes() == before_review
        replacement = dict(change['oldReference'], sha256=change['candidateSha256'],
                           sources=[{'ref':'explicit new synthetic review'}])
        reviewed = {k:preview[k] for k in ('schema','country','world','expectedDecisionsSha256')}
        reviewed.update(reviewedBy='synthetic operator', replacementRefs=[replacement])
        for bad in (dict(reviewed,country='CHI'), dict(reviewed,expectedDecisionsSha256='bad'),
                    dict(reviewed,replacementRefs=[]), dict(reviewed,replacementRefs=[replacement,replacement]),
                    dict(reviewed,replacementRefs=[dict(replacement,state='P')]),
                    dict(reviewed,replacementRefs=[dict(replacement,sha256='bad')])):
            try:
                reference_review(root, 'ECU', review=bad, apply=True)
            except ValueError:
                pass
            else:
                raise AssertionError('Invalid reference reconciliation accepted')
            assert path(root, 'ECU', '2627').read_bytes() == before_review
        put(dossier, {'country':'ECU','world':'2627','evidence':[1,2,3,4]})
        try:
            reference_review(root, 'ECU', review=reviewed, apply=True)
        except ValueError:
            pass
        else:
            raise AssertionError('Stale replacement accepted')
        assert path(root, 'ECU', '2627').read_bytes() == before_review
        put(dossier, {'country':'ECU','world':'2627','evidence':[1,2,3]})
        assert reference_review(root,'ECU',review=reviewed,apply=True)['status']=='UPDATED'
        assert approval(root,'ECU')['newDivisions']==[1,2,3]
        assert capture(root,'ECU')['decisions']['approvalValueRefs'][0]['reviewedBy']=='synthetic operator'
        assert reference_review(root,'ECU')['status']=='CURRENT' and legacy.read_bytes()==original
        print('PASS explicit stale approval reference reconciliation: preview, scope, CAS, evidence, negatives')
        del referenced['decisions']['approvalValueRefs']
        referenced['decisions']['newDivisions'] = edited['newDivisions']
        path(root, 'ECU', '2627').write_text(json.dumps(referenced), encoding='utf-8')
        try:
            refresh(root, 'ECU', new_approval=app, expected_approval=app)
        except ValueError:
            pass
        else:
            raise AssertionError('Stale answer overwrote newer decision')
        legacy.write_text(json.dumps(dict(app, approvedBy='external edit')), encoding='utf-8')
        try:
            capture(root, 'ECU')
        except ValueError:
            pass
        else:
            raise AssertionError('Conflicting legacy edit silently accepted')
        assert approval(root, 'CHI') is None
        assert not path(root, 'CHI', '2627').exists()
    print('PASS canonical country: migration, decisions, no-op, preview, scope, stale input and conflicts')
    sync_selftest()


def sync_selftest():
    with tempfile.TemporaryDirectory() as td:
        root = Path(td)
        def put(rel, obj):
            p = root / rel
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_text(json.dumps(obj), encoding='utf-8')
            return p
        rows = [{'row': i, 'world': w, 'technicalIdentity': {'country': cc}}
                for i, w, cc in ((1,'2627','ECU'),(2,'2627','CHI'),(3,'9697','ECU'))]
        put(country_data.MATRIX, {'rows': rows, 'ceOnlyEntries': []})
        app = {'schema': APPROVAL, 'country': 'ECU', 'world': '2627',
               'approvedBy': 'explicit test decision', 'competitions': {}}
        legacy = put(country_data.section_path('ECU','2627','approval'), app)
        put(country_data.section_path('CHI','2627','approval'), dict(app,country='CHI'))
        before = {p: p.read_bytes() for p in root.rglob('*.json')}
        codes = approved_countries(root)
        assert codes == ['CHI','ECU']
        assert catalogue_countries(root)==['CHI','ECU']
        assert catalogue_countries(root,'9697')==['ECU']
        preview = sync_countries(root, codes)
        assert all(r['status']=='PREVIEW' and r['matrixRows']==1 and r['explicitDecisions'] for r in preview)
        assert {p: p.read_bytes() for p in root.rglob('*.json')} == before
        try:
            sync_countries(root, ['ECU','../'], apply=True)
        except ValueError:
            pass
        else:
            raise AssertionError('Invalid scope accepted')
        assert not path(root,'ECU','2627').exists()
        first = sync_countries(root, ['ECU','XXX','CHI','ECU'], apply=True)
        assert [r['status'] for r in first]==['UPDATED','BLOCKED','UPDATED']
        assert not path(root,'XXX','2627').exists()
        assert approval(root,'ECU')==app
        assert legacy.read_bytes()==before[legacy]
        snapshots = {p: p.read_bytes() for p in root.rglob('*.json')}
        assert all(r['status']=='UNCHANGED' for r in sync_countries(root,codes,apply=True))
        assert {p: p.read_bytes() for p in root.rglob('*.json')}==snapshots
        legacy.write_text(json.dumps(dict(app,approvedBy='external edit')),encoding='utf-8')
        assert [r['status'] for r in sync_countries(root,['ECU','CHI'],apply=True)]==['BLOCKED','UNCHANGED']
        assert path(root,'ECU','2627').read_bytes()==snapshots[path(root,'ECU','2627')]
        old = sync_countries(root,['ECU','CHI'],'9697',apply=True)
        assert [r['status'] for r in old]==['UPDATED','BLOCKED']
        assert not old[0]['explicitDecisions'] and approval(root,'ECU','9697') is None
        assert approved_countries(root,'9697')==[]
        assert not path(root,'CHI','9697').exists()
    print('PASS canonical country sync: preview, explicit scope, no-op, blocked independence, legacy and world isolation')


if __name__ == '__main__':
    selftest()
