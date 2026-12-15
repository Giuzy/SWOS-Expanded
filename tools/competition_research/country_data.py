"""One country/world research view, derived from existing authoritative stores.
No writes, sporting inference or automatic promotion. Sources remain in place
until their writers can migrate together; this is not a second database.
"""
import hashlib
import json
import re
from pathlib import Path

SCHEMA = 'SWOS_COUNTRY_VIEW_1'
MATRIX = 'docs/competition_research/closure/AUTOMATIC_INSERTION.json'
ROSTER = 'SWOS_Roster_Research/results_2627'
SECTIONS = ('dossier', 'rosterGaps', 'clubCandidates', 'extraCandidates', 'approval', 'structure', 'bookmarkWorklist', 'evidenceLinks', 'localAssets', 'legacyDossierMap')


def scope(country, world):
    if not isinstance(country, str) or not re.fullmatch(r'[A-Z]{3}', country):
        raise ValueError('Expected exact FIFA country code')
    if world not in ('9697', '2627'):
        raise ValueError('Unknown world')


def section_path(country, world, section):
    scope(country, world)
    if section == 'approval':
        return f'docs/competition_research/approvals/{world}/{country}.json'
    if section not in SECTIONS:
        raise ValueError('Unknown country section')
    if world != '2627':
        return None  # current roster/dossier paths are explicitly 2627 only
    if section == 'legacyDossierMap':
        return f'docs/competition_research/legacy_dossier_maps/{world}/{country}.json'
    if section == 'structure':
        return f'docs/competition_research/structures/{world}/{country}.json'
    if section == 'localAssets':
        return f'{ROSTER}/local_assets/{country}.json'
    if section == 'evidenceLinks':
        return f'{ROSTER}/evidence_links/{country}.json'
    if section == 'bookmarkWorklist':
        return f'{ROSTER}/sources/bookmark_gaps/{country}.json'
    folder = {'dossier': 'competition_candidates', 'rosterGaps': 'countries',
              'clubCandidates': 'import_candidates/clubs',
              'extraCandidates': 'import_candidates/extras'}[section]
    return f'{ROSTER}/{folder}/{country}.json'


def safe_path(root, relative):
    root = Path(root).resolve()
    p = (root / relative).resolve()
    if not p.is_relative_to(root):
        raise ValueError('Country source outside repository: ' + relative)
    return p


def read_section(root, country, world, section):
    """Preserve complete existing JSON and provenance; absence is not NA."""
    relative = section_path(country, world, section)
    if relative is None:
        return {'state': 'NO_WORLD_SOURCE', 'path': None, 'data': None}
    p = safe_path(root, relative)
    if not p.is_file():
        return {'state': 'MISSING_FILE', 'path': relative, 'data': None}
    content = p.read_bytes()
    obj = json.loads(content.decode('utf-8-sig'))
    if not isinstance(obj, dict):
        raise ValueError('Expected JSON object: ' + relative)
    if obj.get('country', country) != country or obj.get('world', world) != world:
        raise ValueError('Country/world mismatch: ' + relative)
    if world == '2627' and section in ('dossier', 'rosterGaps', 'clubCandidates', 'extraCandidates'):
        year = obj.get('researchYear', 2026)
        if type(year) is not int or year != 2026:
            raise ValueError('Research year mismatch: ' + relative)
    if section == 'approval' and (obj.get('schema'), obj.get('country'), obj.get('world')) != ('SWOS_USER_APPROVALS_1', country, world):
        raise ValueError('Invalid approval file: ' + relative)
    if section == 'evidenceLinks' and ((obj.get('schema'), obj.get('country'), obj.get('world')) !=
            ('SWOS_EVIDENCE_LINKS_1', country, world) or not isinstance(obj.get('links'), list)):
        raise ValueError('Invalid evidence link file: ' + relative)
    if section == 'localAssets' and ((obj.get('schema'), obj.get('country'), obj.get('world')) !=
            ('SWOS_LOCAL_GRAPHICS_ASSETS_1', country, world) or not isinstance(obj.get('assets'), dict)):
        raise ValueError('Invalid local graphics assets: ' + relative)
    if section == 'clubCandidates' and not isinstance(obj.get('clubs'), list):
        raise ValueError('Invalid club candidates: ' + relative)
    result = {'state': 'PRESENT', 'path': relative,
              'sha256': hashlib.sha256(content).hexdigest(), 'data': obj}
    if section == 'approval':
        # Preserve the raw digest; allow only a checkout's LF/CRLF conversion.
        lf = content.replace(b'\r\n', b'\n')
        result['lfSha256'] = hashlib.sha256(lf).hexdigest()
        result['crlfSha256'] = hashlib.sha256(lf.replace(b'\n', b'\r\n')).hexdigest()
    return result


def reviewed_dossier_decisions(dossier, mapping, country, world):
    """Recognize digest-pinned source decisions, not a complete CE approval."""
    if mapping is None or 'decisionRefs' not in mapping:
        return {}
    if (mapping.get('schema'), mapping.get('country'), mapping.get('world')) != ('SWOS_LEGACY_DOSSIER_MAP_1', country, world):
        raise ValueError('Decision map scope mismatch: ' + country)
    if not isinstance(dossier, dict) or (dossier.get('country'), dossier.get('world')) != (country, world):
        raise ValueError('Decision dossier scope mismatch: ' + country)
    refs = mapping['decisionRefs']
    if not isinstance(refs, list):
        raise ValueError('Invalid reviewed decision references')
    result = {}
    for ref in refs:
        key, block, status = ref['key'], ref['block'], ref['status']
        if not isinstance(key, str) or not key or key in result or not isinstance(block, str):
            raise ValueError('Invalid/duplicate reviewed decision')
        raw = dossier.get(block)
        if (not isinstance(raw, dict) or raw.get('status') != status or
                not isinstance(status, str) or not status.startswith('USER_APPROVED_') or
                raw.get('country', country) != country or raw.get('world', world) != world):
            raise ValueError('Reviewed decision source changed: ' + key)
        fields = ref['fields']
        if not isinstance(fields, dict) or not fields:
            raise ValueError('Reviewed decision has no exact fields: ' + key)
        for field, expected in fields.items():
            value = raw[field]
            if value is None:
                raise ValueError('Reviewed decision value absent: ' + key + '/' + field)
            digest = hashlib.sha256(json.dumps(value, sort_keys=True, ensure_ascii=False,
                                     separators=(',', ':'), allow_nan=False).encode('utf-8')).hexdigest()
            if digest != expected:
                raise ValueError('Reviewed decision value changed: ' + key + '/' + field)
        result[key] = {'block': block, 'status': status, 'fields': dict(fields),
                       'scope': 'EXPLICIT_SOURCE_DECISION_NOT_CE_CERTIFICATION'}
    return result


def read_country_data(root, country, world, *, include_bookmark=True):
    """Bounded country projection: existing matrix row reader remains authoritative."""
    from matrix_storage import read_country, raw, key
    scope(country, world)
    matrix = safe_path(root, MATRIX)
    rows = [r for r in read_country(matrix, country) if r['world'] == world]
    if any(key(r) != country for r in rows) or len({r['row'] for r in rows}) != len(rows):
        raise ValueError('Invalid country matrix rows')
    ce_only = [r for r in raw(matrix).get('ceOnlyEntries', [])
               if r.get('world') == world and (r.get('country') or key(r)) == country]
    sections = {name: read_section(root, country, world, name) for name in SECTIONS
                if include_bookmark or name != 'bookmarkWorklist'}
    recognized = reviewed_dossier_decisions(sections['dossier']['data'], sections['legacyDossierMap']['data'], country, world)
    return {'schema': SCHEMA, 'country': country, 'world': world,
            'reviewedDossierDecisions': recognized,
            'matrix': {'path': MATRIX, 'rows': rows, 'ceOnlyEntries': ce_only},
            'sections': sections,
            'coachRegistry': {'path': f'data_json/coaches/{world}.json',
                              'scope': 'WORLD_REFERENCE_ONLY'},
            'status': 'DERIVED_READ_ONLY_NOT_CERTIFICATION'}


def selftest():
    from tempfile import TemporaryDirectory
    value = {'teams': 32, 'bracket': [32, 16, 8, 4, 2]}
    expected = hashlib.sha256(json.dumps(value, sort_keys=True, ensure_ascii=False,
                                      separators=(',', ':')).encode('utf-8')).hexdigest()
    dossier = {'country': 'ECU', 'world': '2627', 'review': {'status': 'USER_APPROVED_RULE', 'value': value}}
    mapping = {'schema': 'SWOS_LEGACY_DOSSIER_MAP_1', 'country': 'ECU', 'world': '2627',
               'decisionRefs': [{'key': 'rule', 'block': 'review', 'status': 'USER_APPROVED_RULE',
                                 'fields': {'value': expected}}]}
    assert set(reviewed_dossier_decisions(dossier, mapping, 'ECU', '2627')) == {'rule'}
    for bad in (dict(dossier, country='CHI'), dict(dossier, review={'status': 'P', 'value': value}),
                dict(dossier, review={'status': 'USER_APPROVED_RULE', 'value': {'teams': 16}})):
        try:
            reviewed_dossier_decisions(bad, mapping, 'ECU', '2627')
        except ValueError:
            pass
        else:
            raise AssertionError('Changed or unapproved decision accepted')
    with TemporaryDirectory() as td:
        root = Path(td)
        def put(relative, data):
            p = root / relative
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_text(json.dumps(data), encoding='utf-8')
            return p
        a = {'row': 1, 'world': '2627', 'technicalIdentity': {'country': 'ECU'},
             'fields': {'name': 'V', 'format': 'P'}, 'evidence': [1, 2]}
        b = {'row': 2, 'world': '9697', 'technicalIdentity': {'country': 'ECU'}}
        c = {'row': 3, 'world': '2627', 'technicalIdentity': {'country': 'CHI'}}
        put(MATRIX, {'rows': [a, b, c], 'ceOnlyEntries': []})
        dossier = {'country': 'ECU', 'world': '2627', 'decisions': ['unchanged']}
        put(section_path('ECU', '2627', 'dossier'), dossier)
        app = {'schema': 'SWOS_USER_APPROVALS_1', 'country': 'ECU', 'world': '2627',
               'approvedBy': 'existing explicit decision'}
        p = put(section_path('ECU', '2627', 'approval'), app)
        before = {str(f): f.read_bytes() for f in root.rglob('*.json')}
        view = read_country_data(root, 'ECU', '2627')
        assert view['matrix']['rows'] == [a]
        assert view['sections']['dossier']['data'] == dossier
        assert view['sections']['approval']['data'] == app
        assert view['sections']['clubCandidates']['state'] == 'MISSING_FILE'
        assert view['coachRegistry']['scope'] == 'WORLD_REFERENCE_ONLY'
        old = read_country_data(root, 'ECU', '9697')
        assert old['matrix']['rows'] == [b]
        assert old['sections']['dossier']['state'] == 'NO_WORLD_SOURCE'
        assert read_country_data(root, 'ECU', '2627') == view
        assert {str(f): f.read_bytes() for f in root.rglob('*.json')} == before
        for country, world in (('../', '2627'), ('ECU', '2027')):
            try:
                read_country_data(root, country, world)
            except ValueError:
                pass
            else:
                raise AssertionError('Invalid scope accepted')
        for section in ('dossier', 'rosterGaps', 'clubCandidates', 'extraCandidates'):
            put(section_path('ECU', '2627', section), {'country': 'ECU', 'researchYear': 2027, 'clubs': []})
            try:
                read_section(root, 'ECU', '2627', section)
            except ValueError as exc:
                assert 'Research year mismatch' in str(exc)
            else:
                raise AssertionError('Future research year accepted')
        p.write_text(json.dumps(dict(app, country='CHI')), encoding='utf-8')
        try:
            read_section(root, 'ECU', '2627', 'approval')
        except ValueError:
            pass
        else:
            raise AssertionError('Foreign approval accepted')
    _v2_selftest()


def _v2_selftest():
    """Use the real V2 storage/index path with an isolated three-row fixture."""
    from tempfile import TemporaryDirectory
    import matrix_storage as m
    with TemporaryDirectory() as td:
        root = Path(td)
        p = root / MATRIX
        p.parent.mkdir(parents=True)
        rows = [{'row': i, 'world': w, 'technicalIdentity': {'country': cc}}
                for i, w, cc in ((1, '2627', 'ECU'), (2, '9697', 'ECU'), (3, '2627', 'CHI'))]
        groups, lookup, shards = {}, {}, {}
        for r in rows:
            cc = m.key(r)
            relative = m.row_path(r)
            rp = p.parent / relative
            rp.parent.mkdir(parents=True, exist_ok=True)
            rp.write_bytes(m.encode(r))
            groups.setdefault(cc, []).append(m.project(r, relative))
            lookup[str(r['row'])] = cc
        for cc, records in groups.items():
            relative = f'automatic_insertion/{cc}.json'
            shards[cc] = relative
            (p.parent / relative).write_bytes(m.encode({'rowIndex': records}))
        ce = {'world': '2627', 'country': 'ECU', 'researchKey': 'ECU:test'}
        p.write_bytes(m.encode({'matrixStorage': m.V2, 'rowShards': shards,
                                'rowLookup': lookup, 'metadataShards': {}, 'ceOnlyEntries': [ce]}))
        before = {f: f.read_bytes() for f in root.rglob('*.json')}
        for i, cc, world in ((0, 'ECU', '2627'), (1, 'ECU', '9697'), (2, 'CHI', '2627')):
            view = read_country_data(root, cc, world)
            assert view['matrix']['rows'] == [rows[i]]
            assert view['matrix']['ceOnlyEntries'] == ([ce] if i == 0 else [])
        assert before == {f: f.read_bytes() for f in root.rglob('*.json')}
