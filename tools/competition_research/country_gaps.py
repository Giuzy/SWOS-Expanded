"""Derived country gap worklist. No source, decision or native-data writer.

The legacy bookmark entities remain EFEM_RESEARCH_V1. Matrix review targets
are separate, because a browser observation is not a native identity proof.
"""
from collections import Counter
from pathlib import Path
import sys
import country_operational
from gap_fields import states, wanted

SCHEMA = 'SWOS_MATRIX_GAPS_1'
FIELDS = ('name','identity','participants','format','regulation','movement',
          'qualification','july1','roundDates','competitionDays','evolution','seasonChange')
REQUIRED = {'club': ('name','identity','kit','coach','roster'),
            'player': ('identity','club','name','position','shirt')}


def project(doc, reviewed=(), errors=()):
    """Use exact existing keys and field states. Never infer a missing rule."""
    cc, world = doc['country'], doc['world']
    entities = []
    for row in doc['matrix']['rows'] + doc['matrix']['ceOnlyEntries']:
        s = states(row)
        fields = wanted(row, FIELDS)
        if s.get('calendar') in ('I','P') and not all(s.get(k)=='V' for k in ('roundDates','competitionDays')):
            fields.append('calendar')
        unknown = ['july1'] if s.get('july1','?') == '?' else []
        if fields or unknown:
            entities.append({'kind':'competition','row':row.get('row'),'researchKey':row.get('researchKey'),
                'name':row.get('name'),'inventoryPath':row.get('inventoryPath'),
                'technicalIdentity':row.get('technicalIdentity'),
                'gaps':{k:s.get(k,'?') for k in fields},'unknownApplicability':unknown,
                'evidenceByField':{k:row.get('evidenceByField',{}).get(k) for k in fields},
                'scope':'MATRIX_RESEARCH_NOT_PUBLICATION'})
    sections = doc['sections']
    reviewed_keys = {(p['domain'],p['identity']['key']) for _,p in reviewed if p['identity'].get('country')==cc}
    if world == '2627':
        section = sections['clubCandidates']
        for club in (section['data'] or {}).get('clubs',[]):
            # Provider ID is a research identity, not a native club key.
            if club.get('source') and club.get('sourceId') is not None:
                entities.append({'kind':'clubCandidate','source':club['source'],'sourceId':club['sourceId'],
                    'name':club.get('name'),'sourcePath':section['path'],'status':club.get('status'),
                    'gaps':{'nativeBinding':'?'},'scope':'REVIEW_CANDIDATE_NOT_REQUIRED_NEW_CLUB'})
        section = sections['extraCandidates']
        for club in (section['data'] or {}).get('clubs',[]):
            for group in club.get('groups') or []:
                if not club.get('clubKey') or not group.get('normalizedName'):
                    continue
                key = 'cand:%s:%s' % (club['clubKey'],group['normalizedName'])
                if ('player',key) in reviewed_keys:
                    continue
                pos = group.get('positionCandidate') or {}
                entities.append({'kind':'playerCandidate','key':key,'clubKey':club['clubKey'],
                    'name':group.get('name'),'sourcePath':section['path'],'status':group.get('status'),
                    'gaps':{'identity':'?','club':'?','name':'P','position':'P' if pos.get('status')=='ROLE_CANDIDATE' else '?','shirt':'?'},
                    'sources':[{'source':o.get('source'),'sourceId':o.get('sourceId'),'url':o.get('evidence')}
                               for o in group.get('observations',[]) if o.get('evidence')],
                    'scope':'REVIEW_CANDIDATE_NOT_REQUIRED_PLAYER'})
        section = sections['rosterGaps']
        for key,club in sorted((section['data'] or {}).get('existing_club_gaps',{}).items()):
            gap, tests = club.get('capacity_gap'), club.get('test_slots')
            if club.get('association') not in (None,cc):
                raise ValueError('Foreign roster gap in country source')
            if (type(gap) is int and gap>0) or (type(tests) is int and tests>0):
                entities.append({'kind':'roster','clubKey':key,'name':club.get('name'),
                    'sourcePath':section['path'],'capacityGapTo30':gap,'testSlots':tests,
                    'gaps':{'roster':'I'},'scope':'RESEARCH_SNAPSHOT_NOT_LIVE_CAPACITY'})
    # The existing native packet validator/proof builder remains authoritative.
    if reviewed:
        import packets
        import verified_inputs
        from rosters import PROOF_FIELDS
        for origin,p in reviewed:
            ident = p['identity']
            if ident.get('country')!=cc or p['world']!=world:
                continue
            domain = p['domain']; required = REQUIRED[domain]
            status = packets.field_status(p)
            gaps = {k:p['fields'].get(k,{}).get('state','?') for k in required
                    if status.get(k)!='PUBLISHABLE' or not verified_inputs.valid_v(p['fields'].get(k,{}))}
            reasons = {k:(status[k] if status[k]!='PUBLISHABLE' else 'INVALID_V_EVIDENCE') for k in gaps}
            if domain=='player' and not gaps:
                try:
                    proof = verified_inputs.proof_values(p,required)
                    reasons.update({k:'MISSING_PROOF_FIELD' for k in PROOF_FIELDS if k not in proof})
                except ValueError as exc:
                    reasons['proof'] = str(exc)
            if gaps or reasons:
                entities.append({'kind':'reviewedNative','domain':domain,'key':ident['key'],
                    'name':ident.get('name'),'sourcePath':str(origin),'gaps':gaps,'reasons':reasons,
                    'scope':'PACKET_REVIEW_NOT_NATIVE_GATE'})
    return {'schema':SCHEMA,'country':cc,'world':world,'scope':'ONLY_GAPS_AND_REVIEW_TARGETS_NOT_SPORT_CERTIFICATION',
            'coachRegistry':doc['coachRegistry'],'sections':{k:v['state'] for k,v in sections.items() if k!='bookmarkWorklist'},
            'entities':entities,'counts':dict(Counter(e['kind'] for e in entities)),
            'errors':list(errors),'unscopedNativePacketsNotAssigned':sum(p['identity'].get('country') is None for _,p in reviewed)}


def build(root, country, world='2627'):
    root = Path(root).resolve()
    # A generated worklist is an output, never a dependency of its replacement.
    doc = country_operational.capture(root,country,world,include_bookmark=False)
    reviewed, errors = [], []
    if world=='2627':
        folder = str(Path(__file__).resolve().parents[1]/'data_compiler')
        if folder not in sys.path:
            sys.path.insert(0,folder)
        import verified_inputs
        for domain in REQUIRED:
            ok,bad = verified_inputs.load(root,domain,countries={country})
            reviewed.extend((str(p.relative_to(root)),packet) for p,packet in ok)
            errors.extend({'domain':domain,'path':str(p.relative_to(root)),'reason':e} for p,e in bad)
    return project(doc,reviewed,errors)


def selftest():
    row={'row':1,'name':'A','fields':{'name':'V','identity':'V','format':'P','movement':'NA','july1':'?'}}
    old={'row':2,'fields':{'july1':'NA','movement':'V'}}
    empty={'state':'MISSING_FILE','path':None,'data':None}
    doc={'country':'ECU','world':'2627','matrix':{'rows':[row],'ceOnlyEntries':[]},'coachRegistry':{'path':'global'},
         'sections':{'clubCandidates':empty,'extraCandidates':{'state':'PRESENT','path':'extras','data':{'clubs':[{'clubKey':'c','groups':[{'normalizedName':'p','name':'P','status':'NOMINAL_CANDIDATE'}]}]}},
                     'rosterGaps':{'state':'PRESENT','path':'gaps','data':{'existing_club_gaps':{'c':{'association':'ECU','capacity_gap':0,'test_slots':2}}}},
                     'bookmarkWorklist':empty}}
    import copy
    before=copy.deepcopy(doc)
    result=project(doc)
    assert doc==before and result['counts']=={'competition':1,'playerCandidate':1,'roster':1}
    c=result['entities'][0]
    assert c['gaps']['format']=='P' and not {'name','identity','movement','july1'} & c['gaps'].keys()
    assert c['unknownApplicability']==['july1']
    assert result['entities'][1]['key']=='cand:c:p' and result['entities'][2]['testSlots']==2
    doc['world']='9697';doc['matrix']['rows']=[old]
    result=project(doc)
    assert result['counts']=={'competition':1} and 'july1' not in result['entities'][0]['gaps']
    print('PASS matrix gap worklist: exact scope, verified and NA excluded, unknown applicability, candidate separation')
