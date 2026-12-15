"""Complete read-only source inventory for C/R.
Existing country matrix, dossiers and roster Store remain authoritative.
A research assessment, a provider observation and a publishable packet are
different things. No new data store, inferred sporting rules or writers.
"""
from collections import Counter
from pathlib import Path
import re
import json

STATES = ('V','P','I','NA','?')
COUNTRY = re.compile(r'[A-Z]{3}')


def assessment_rows(dossier):
    """Expose explicit assessment rows, preserving source paths and history.
    Never synthesize a competition ID or merge two labels by similarity.
    """
    result = []
    def visit(value, path):
        if not isinstance(value,dict):
            return
        for key, child in value.items():
            here = path+[key]
            if key in ('matrix','candidateMatrix','targetedMatrix') and isinstance(child,dict):
                for i,row in enumerate(child.get('rows',[]) if isinstance(child.get('rows'),list) else []):
                    if not isinstance(row,dict):
                        continue
                    label = row.get('competition') or row.get('name')
                    if not isinstance(label,str) or not label.strip():
                        label = 'RIGA '+str(row['row']) if type(row.get('row')) is int else None
                    if label is None:
                        continue
                    fields = row.get('fields')
                    fields = {k:v for k,v in fields.items() if isinstance(v,str) and v in STATES} if isinstance(fields,dict) else {}
                    result.append({'name':label,'path':here+['rows',i],
                                   'fields':fields,'row':row.get('row'),
                                   'status':row.get('status')})
            if isinstance(child,dict):
                visit(child,here)
    visit(dossier,[])
    for key in ('pilotResearchAudits','observations'):
        rows=dossier.get(key,[])
        if not isinstance(rows,list):
            raise ValueError('Malformed dossier '+key)
        for i,row in enumerate(rows):
            if not isinstance(row,dict) or not isinstance(row.get('name'),str) or not row['name'].strip():
                continue
            fields=row.get('fields')
            fields={k:v for k,v in fields.items() if isinstance(v,str) and v in STATES} if isinstance(fields,dict) else {}
            result.append({'name':row['name'],'path':[key,i],'fields':fields,
                           'row':None,'status':row.get('status')})
    return result


def pointer(path):
    return '/'+ '/'.join(str(k).replace('~','~0').replace('/','~1') for k in path)


def assessment_lines(row,source):
    fields = ', '.join(k+'='+v for k,v in row['fields'].items()) or 'nessuno stato esplicito'
    return ['RICERCA C %s | %s#%s | %s | NON CERTIFICA CE' %
            (row['name'],source,pointer(row['path']),fields)]


def dossier_report(section,match,code):
    data=section['data'] or {}
    entries=[r for r in assessment_rows(data) if match(world='2627',country=code,
             confederation='NATIONAL',key=pointer(r['path']),name=r['name'])]
    full=match(world='2627',country=code,confederation='NATIONAL',key=code,name=code)
    if not full and not entries:
        return [],[]
    # Keep every named assessment snapshot (including historical assessments)
    # and list all other source sections, even if they have no matrix row.
    lines=['DOSSIER C %s %s | %s' % (code,section['state'],section['path'])]
    for key,value in data.items():
        if isinstance(value,dict):
            status=value.get('status')
            lines.append('  BLOCCO %s | chiavi=%s | stato=%s' %
                         (pointer([key]),', '.join(value),str(status)[:160] if status else '-'))
            for field in ('scope','approval','userDecision'):
                if field in value:
                    lines.append('    %s | %s | DICHIARAZIONE FONTE NON COMPILATA' %
                        (pointer([key,field]),json.dumps(value[field],ensure_ascii=False)))
        elif isinstance(value,list):
            lines.append('  BLOCCO %s | record=%d' % (pointer([key]),len(value)))
    for row in entries:
        lines.extend(assessment_lines(row,section['path']))
    # Count per source assessment matrix, not as different competitions.
    groups=Counter(pointer(r['path'][:-2]) for r in entries if r['path'][-2]=='rows')
    for key,n in sorted(groups.items()):
        lines.append('  ASSESSMENT %s: %d righe nominali (snapshot ricerca, non CE)'%(key,n))
    return lines,entries


def roster_report(sections,code):
    """Counts of distinct source records or observations, never verified players."""
    data=sections['rosterGaps']['data'] or {}
    efem=data.get('efemResearch',{})
    fm=data.get('fmResearch',{})
    kinds=Counter(r.get('kind','UNKNOWN') for r in efem.values())
    fields=Counter(k for r in efem.values() if r.get('kind')=='players'
                   for k,v in r.get('fields',{}).items() if v)
    fm_rows=sum(len(snapshots) for snapshots in fm.values())
    fm_players=sum(len(r.get('players') or {}) for snapshots in fm.values() for r in snapshots.values())
    clubs=(sections['clubCandidates']['data'] or {}).get('clubs',[])
    extras=(sections['extraCandidates']['data'] or {}).get('clubs',[])
    groups=sum(len(c.get('groups') or []) for c in extras)
    roster_rows=sum(len(c.get('players') or []) for c in clubs)
    lines=['FONTI R %s | EFEM %s | FM snapshot=%d osservazioni giocatori=%d' %
           (code,', '.join('%s=%d'%x for x in sorted(kinds.items())) or '0',fm_rows,fm_players),
           '  EFEM campi giocatori osservati (record con storia): '+', '.join('%s=%d'%x for x in sorted(fields.items())),
           '  CANDIDATI CLUB: %d club / %d record rosa; EXTRA: %d club / %d gruppi nominali' %
           (len(clubs),roster_rows,len(extras),groups),
           '  LACUNE ROSE NATIVE NELLA FONTE: %d (snapshot, non capienza live)' %
           len(data.get('existing_club_gaps',{}))]
    for key,row in sorted(efem.items()):
        if row.get('kind') in ('players','staff'):
            lines.append('  R FONTE EFEM %s %s | campi=%s' %
                         (key,code,', '.join(sorted(row.get('fields',{})))))
    for c in clubs:
        if c.get('players'):
            lines.append('  R ROSA CANDIDATA %s | %d record' %(c.get('name'),len(c['players'])))
    for c in extras:
        if c.get('groups'):
            lines.append('  R EXTRA %s | %d gruppi' %(c.get('name'),len(c['groups'])))
    return lines,dict(efemPlayers=kinds['players'],fmPlayerObservations=fm_players,
                      clubRosterRecords=roster_rows,extraGroups=groups)


def competition_provider_lines(data,code,match):
    """Provider competition leads, not verified formats or eligibility."""
    lines=[]
    for url,snapshots in sorted(data.get('fmResearch',{}).items()):
        for digest,row in sorted(snapshots.items()):
            ev=row.get('bookmarkEvidence') or {}
            comp=ev.get('competition')
            if isinstance(comp,dict):
                name=row.get('name') or comp.get('name') or ''
                key='FM:'+str(row.get('id'))
                if match(world='2627',country=code,confederation='NATIONAL',key=key,name=name):
                    lines.append('  C FONTE FM %s | %s | %s / %s | campi=%s | NON CERTIFICA CE' %
                        (key,name,url,digest,', '.join(sorted(comp))))
    return lines


def report(root,match,domain,country_scope=None):
    """Same country/world sources as the existing matrix; no reads of future worlds.
    An exact country never opens a foreign dossier. Global C includes global rows.
    """
    from country_data import MATRIX, ROSTER, read_section
    from matrix_storage import raw, read_country
    from gap_fields import states
    from matrix_packets import confederation
    import country_operational
    root=Path(root);matrix=root/MATRIX;manifest=raw(matrix)
    if domain not in ('C','R'):
        raise ValueError('Unsupported source coverage domain')
    if country_scope:
        codes=[country_scope]
    else:
        codes=set(manifest.get('rowShards',{}))
        codes.update(r.get('country') or 'GLOBAL_'+r['world'] for r in manifest.get('ceOnlyEntries',[]))
        for folder in ('competition_candidates','countries','import_candidates/clubs','import_candidates/extras'):
            codes.update(p.stem for p in (root/ROSTER/folder).glob('*.json') if COUNTRY.fullmatch(p.stem))
        codes=sorted(codes)
    lines=[];totals=Counter();assessments=[]
    for code in codes:
        if domain=='C':
            rows=read_country(matrix,code)+[r for r in manifest.get('ceOnlyEntries',[])
                if (r.get('country') or 'GLOBAL_'+r['world'])==code]
            for row in rows:
                cc=row.get('technicalIdentity',{}).get('country') or row.get('country')
                name=row.get('name') or ''
                key=row.get('researchKey') or '%s:%s:%s'%(row['world'],code,row.get('row'))
                if not match(world=row['world'],country=cc,confederation=confederation(dict(row,country=row.get('country') or code)),key=key,name=name):
                    continue
                totals['matrixRows']+=1
                lines.append('MATRICE C %s | %s | %s | %s' %
                    (key,name,row.get('inventoryPath') or 'CE_ONLY',', '.join('%s=%s'%x for x in states(row).items())))
        if not COUNTRY.fullmatch(code):
            continue
        full=match(world='2627',country=code,confederation='NATIONAL' if domain=='C' else None,key=code,name=code)
        if domain=='R' and not full:
            continue
        if domain=='C':
            section=read_section(root,code,'2627','dossier')
            detail,entries=dossier_report(section,match,code)
            if not detail:
                continue
            lines.extend(detail);totals['assessmentRows']+=len(entries)
            totals['dossiers']+=int(section['state']=='PRESENT')
            assessments.extend(dict(r,country=code,source=section['path']) for r in entries)
            wanted=('structure','evidenceLinks','localAssets','rosterGaps')
        else:
            wanted=('rosterGaps','clubCandidates','extraCandidates','bookmarkWorklist')
        sections={k:read_section(root,code,'2627',k) for k in wanted}
        for k,sec in sections.items():
            lines.append('FONTE %s %s %s | %s | %s'%(domain,code,k,sec['state'],sec['path']))
        # Resolve explicit approval with the existing canonical reader.
        # An invalid approval is reported, not used as a fallback source.
        try:
            app=country_operational.approval(root,code,'2627')
            from country_data import reviewed_dossier_decisions
            decisions = reviewed_dossier_decisions(
                country_operational.section(root,code,'2627','dossier')['data'],
                country_operational.section(root,code,'2627','legacyDossierMap')['data'],code,'2627')
            lines.append('  DECISIONI DOSSIER RICONOSCIUTE %s: %s'%(code, ', '.join(decisions) if decisions else 'NESSUNA'))
            lines.append('  APPROVAL OPERATIVA %s: %s'%(code,', '.join(app) if app else 'NON ANCORA COMPILATA'))
            if domain=='R' and app:
                archives=country_operational.approved_squad_sources(root,code,'2627',app)
                for k,rec in archives.items():
                    lines.append('  ARCHIVIO ROSE APPROVATO %s %s | %s'%(code,k,rec.get('path')))
        except (ValueError,KeyError,TypeError,OSError) as exc:
            lines.append('  DECISIONI NON RISOLTE %s: %s'%(code,exc))
            totals['approvalErrors']+=1
        if domain=='C':
            provider=competition_provider_lines(sections['rosterGaps']['data'] or {},code,match)
            lines.extend(provider);totals['providerCompetitions']+=len(provider)
        if domain=='R':
            detail,counts=roster_report(sections,code)
            lines.extend(detail);totals.update(counts);totals['countries']+=1
    if domain=='C':
        summary='RESULT FONTI C | righe matrice/CE-only=%d | dossier=%d | righe assessment (anche storiche)=%d | osservazioni comp FM=%d | errori decisioni=%d' % (
            totals['matrixRows'],totals['dossiers'],totals['assessmentRows'],totals['providerCompetitions'],totals['approvalErrors'])
    else:
        summary='RESULT FONTI R | paesi=%d | record EFEM giocatori=%d | osservazioni FM giocatori=%d | record rose candidate=%d | gruppi EXTRA=%d' % (
            totals['countries'],totals['efemPlayers'],totals['fmPlayerObservations'],totals['clubRosterRecords'],totals['extraGroups'])
    return [summary]+lines,assessments


def selftest():
    from copy import deepcopy
    dossier={'scopeAudit':{'matrix':{'rows':[{'row':1,'name':'A','fields':{'name':'P'}}]}},
             'handoff':{'candidateMatrix':{'rows':[{'competition':'A','fields':{'name':'V'}},
                                                  {'competition':'B','fields':{'format':'P','july1':'NA'}}]}},
             'rules':{'sources':['x'],'format':'unlinked'}}
    before=deepcopy(dossier)
    rows=assessment_rows(dossier)
    assert len(rows)==3 and rows[0]['fields']['name']=='P' and rows[1]['fields']['name']=='V'
    assert rows[-1]['path']==['handoff','candidateMatrix','rows',1]
    assert dossier==before
    section={'data':dossier,'path':'PAR.json','state':'PRESENT'}
    lines,chosen=dossier_report(section,lambda **kw:kw['country']=='PAR','PAR')
    assert len(chosen)==3 and any('BLOCCO /rules' in l for l in lines)
    assert dossier_report(section,lambda **kw:kw['country']=='ITA','PAR')==([],[])
    selected=dossier_report(section,lambda **kw:kw['name']=='B','PAR')[1]
    assert len(selected)==1 and selected[0]['name']=='B'
    sections={'rosterGaps':{'data':{'efemResearch':{'players:1':{'kind':'players','fields':{'name':[1]}}},
              'fmResearch':{'u':{'snapshot':{'players':{'p':{}}}}}}},
              'clubCandidates':{'data':{'clubs':[{'name':'A','players':[{}]}]}},
              'extraCandidates':{'data':{'clubs':[{'name':'B','groups':[{}]}]}}}
    _,counts=roster_report(sections,'PAR')
    assert counts=={'efemPlayers':1,'fmPlayerObservations':1,'clubRosterRecords':1,'extraGroups':1}
    sources={'fmResearch':{'url':{'digest':{'name':'Cup','id':'42','bookmarkEvidence':{'competition':{'name':'Cup'}}},
                              'club':{'name':'Club','id':'43','bookmarkEvidence':{'club':{}}}}}}
    assert len(competition_provider_lines(sources,'PAR',lambda **kw:kw['country']=='PAR'))==1
    assert not competition_provider_lines(sources,'PAR',lambda **kw:kw['country']=='URU')
    print('PASS source coverage: historical assessments, unlinked blocks, country selection, roster sources, immutability')
