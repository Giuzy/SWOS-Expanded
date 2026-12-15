"""Read-only, per-record publication blockers. Never promotes evidence or writes sport data."""
from collections import Counter
import packets
from operator_ui import ui, heading, ask, FIELD_LABELS

LABELS = dict(FIELD_LABELS, kit='DIVISE', coach='ALLENATORE', roster='ROSA',
              club='CLUB', position='RUOLO', shirt='NUMERO MAGLIA',
              nationality='NAZIONALITA', birthDate='DATA NASCITA',
              attributes='ATTRIBUTI', overall='OVERALL', edition='EDIZIONE',
              table='CLASSIFICA', draw='SORTEGGIO', viewer='MENU')
STATES = {'PUBLISHABLE':'VERIFICATO', 'PARTIAL_NOT_APPROVED':'P - PARZIALE NON VERIFICATO',
          'NO DATA':'I/? - MANCANTE O NON VERIFICATO', 'NOT APPLICABLE':'NA',
          'P':'P - PARZIALE', 'I':'I - INCOMPLETO', '?':'? - NON VERIFICATO'}


def field_lines(status, required):
    return [('%s: %s' % (LABELS.get(k,k.upper()), STATES.get(status.get(k,'NO DATA'),status.get(k,'NO DATA'))))
            for k in required if status.get(k) != 'PUBLISHABLE']


def choose(items):
    """Each entry is (display label, exact item). Search, then page the matches."""
    if not items:
        ui('NESSUN ELEMENTO NELLA SELEZIONE. NESSUN BLOCCO CERTIFICABILE.')
        return None
    q = ask('CERCA NOME / ID (INVIO = TUTTI, 0 = INDIETRO):').casefold()
    if q == '0':
        return None
    items = sorted((x for x in items if q in x[0].casefold()), key=lambda x:x[0].casefold())
    if not items:
        ui('NESSUN RISULTATO.')
        return None
    page = 0
    while True:
        heading('ELEMENTI %d-%d DI %d' % (page*20+1,min((page+1)*20,len(items)),len(items)))
        for n,(label,_) in enumerate(items[page*20:(page+1)*20],page*20+1):
            ui('%4d. %s' % (n,label[:125]))
        v = ask('NUMERO | N = SUCCESSIVA | P = PRECEDENTE | 0 = INDIETRO').upper()
        if v == '0':
            return None
        if v == 'N' and (page+1)*20 < len(items):
            page += 1
        elif v == 'P' and page:
            page -= 1
        elif v.isdigit() and 1 <= int(v) <= len(items):
            return items[int(v)-1]
        else:
            ui('SCELTA NON VALIDA.')


def ce_lines(p,r,action,post):
    if r['status']=='READY' and (post or action in ('ADDED','UPDATED','ADOPTED','ALREADY_CURRENT')):
        if action=='ALREADY_CURRENT':
            return ['GIA PRESENTE E INVARIATA: NESSUN NUOVO INSERIMENTO.']
        return ['NESSUN BLOCCO PRE-GATE. IL CANCELLO CE NON E STATO ESEGUITO.']
    lines = []
    if r.get('reason'):
        lines.append('BLOCCO: '+r['reason'])
    if action and action not in ('ADDED','UPDATED','ADOPTED','ALREADY_CURRENT'):
        lines.append('PUBBLICAZIONE: '+action)
    st = r['fields']
    required = ['identity','participants','format']
    if st.get('calendar')!='PUBLISHABLE' and not all(st.get(k)=='PUBLISHABLE' for k in ('roundDates','competitionDays')):
        required.append('calendar' if 'calendar' in p['fields'] else 'roundDates')
        if 'calendar' not in p['fields']:
            required.append('competitionDays')
    if 'seeded bracket requires' in str(r.get('reason')) or 'postseason needs' in str(r.get('reason')):
        required.append('regulation')
    lines.extend(field_lines(st,required))
    for k in required:
        for why in p['fields'].get(k,{}).get('unmapped') or []:
            lines.append('%s: %s' % (LABELS.get(k,k.upper()),why))
    lines.extend('CE NON SUPPORTA: '+k for k in r.get('notConnected',[]))
    return list(dict.fromkeys(lines)) or ['BLOCCO NON CLASSIFICATO: '+r['status']]


def league_lines(r):
    c = r.get('compilerResult',{})
    status = r['status']
    if status in ('READY','ALREADY_CURRENT','PUBLISHED_FIELDS','PUBLISHED_CALENDAR_FIELDS'):
        return ['NESSUN BLOCCO DI COMPILAZIONE SUI CAMPI TRATTATI. GATE NON PROVATO IN QUESTA VERIFICA.']
    lines = []
    if r.get('evidenceStatus'):
        lines.append('EVIDENZA REVISIONATA: '+str(r['evidenceStatus']))
        lines.append('CE: '+str(r.get('ceReadiness') or 'NON REGISTRATA / NON PRONTA'))
    normalized = r.get('normalization') or {}
    values = normalized.get('values') or {}
    if values:
        lines.append('VALORI NORMALIZZATI IN VOCABOLARIO CE (STATO SORGENTE CONSERVATO):')
        for field, value in values.items():
            lines.append('  %s: %s' % (LABELS.get(field, field.upper()), str(value)))
    research = normalized.get('research') or {}
    if research:
        lines.append('STRUTTURE DI RICERCA LETTE DAL NORMALIZZATORE: ' + ', '.join(sorted(research)))
    for field, reasons in (normalized.get('unmapped') or {}).items():
        for why in reasons:
            lines.append('%s NON COLLEGATO: %s' % (LABELS.get(field, field.upper()), why))
    lines.append('BLOCCO: '+str(c.get('reason') or r.get('reason') or status))
    if not c and r.get('fieldStatuses'):
        gaps = r.get('operationalMissingFields',{})
        # These are observed evidence gaps, not a claim that every optional field is required.
        if gaps:
            lines.append('LACUNE OPERATIVE NOTE (NON TUTTE NECESSARIAMENTE BLOCCANTI):')
            lines += ['%s: %s' % (LABELS.get(k,k.upper()),STATES.get(v,v)) for k,v in gaps.items()]
    aliases = r.get('sourceAliases') or (r.get('target') or {}).get('sourceAliases') or []
    if aliases:
        lines.append('FONTI / ALIAS RICONCILIATI (RIFERIMENTI, NON NUOVE COMPETIZIONI):')
        for a in aliases:
            scope = ('EDIZIONE ' + str(a.get('season'))) if a.get('reviewedIdentityScope') == 'EDITION' else 'IDENTITA'
            indexes = ','.join(str(i) for i in a.get('observationIndexes', []))
            lines.append('  %s / %s - %s (%s; observation %s)' %
                         (a.get('source'), a.get('sourceId'), a.get('name'), scope, indexes))
    nominal = r.get('nominalIdentityAudit') or {}
    if nominal.get('unmatchedParticipantIds'):
        lines.append('PARTECIPANTI: %d ID NON CORRISPONDENTI AL CATALOGO NOMINALE.' % len(nominal['unmatchedParticipantIds']))
    for k,v in c.get('fieldActions',{}).items():
        if v=='MATCHING ERROR':
            lines.append('%s: %s' % (LABELS.get(k,k.upper()),v))
    return lines


def show(root, packet_root, selection, previous, run_competitions, run_new_clubs):
    heading('BLOCCHI DI INSERIMENTO')
    domain = ask('C - COMPETIZIONI\nK - CLUB\nR - GIOCATORI / ROSE\nS - STATISTICHE EA\n0 - INDIETRO').upper()
    if domain not in ('C','K','R','S'):
        if domain != '0':
            ui('SCELTA NON VALIDA.')
        return
    if domain=='S':
        stats_detail()
        return
    if previous is None:
        try:
            match,label = selection('3')
        except ValueError as exc:
            ui(str(exc))
            return
        if match is None:
            return
    else:
        _,match,label = previous
    ui('SELEZIONE: '+str(label).upper())
    out=[]
    items=[]
    if domain=='C':
        import definition_preview as dp
        from matrix_storage import raw
        import re
        exact=re.fullmatch(r'paese ([A-Z]{3})',label)
        scope=exact.group(1) if exact else None
        audits=[]; source_audit=[]
        comp=run_competitions('3',match,False,(),5,out,league_audit=audits,country_scope=scope,source_audit=source_audit)
        for row in source_audit:
            import source_coverage
            items.append((row['name']+' | '+row['country']+' / ASSESSMENT RICERCA '+source_coverage.pointer(row['path']),('research_assessment',row)))
        for p,r,action,post in comp:
            label = str((r.get('definition') or {}).get('name') or p.get('_name') or
                        (p['fields'].get('identity',{}).get('value') or {}).get('name') or r['key'])
            items.append((label+' | '+r['key'],('ce',p,r,action,post)))
        for r in audits:
            t=r['target']
            items.append((str(t['label'])+' | '+str(t['world'])+' / '+str(t['row']),('league',r)))
        manifest=raw(dp.MATRIX)
        for country in ([scope] if scope else dp.catalogue_countries(manifest)):
            for t in dp.country_targets(country,manifest):
                if t['kind']=='row':
                    continue
                if t['kind'] == 'reviewed-candidate':
                    key = str(t['key'])
                    if match(world=t.get('world','2627'),country=t.get('country'),confederation=None,key=key,name=t['label']):
                        alias_count = len(t.get('sourceAliases', []))
                        detail = ('%d fonti' % alias_count) if alias_count else 'audit revisionato'
                        items.append((str(t['label'])+' | '+country+' / '+str(t.get('season','2026/27'))+' / '+detail,
                                      ('reviewed-candidate',t,manifest)))
                else:
                    key=str(t.get('sourceId',t.get('researchKey','')))
                    if match(world=t.get('world','2627'),country=t.get('country'),confederation=None,key=key,name=t['label']):
                        items.append((str(t['label'])+' | '+country+' / '+str(t.get('source','CE'))+' / '+key,('candidate',t,manifest)))
        for line in out:
            print(line)
    elif domain=='K':
        import re
        import verified_inputs
        import club_catalogue
        exact=re.fullmatch(r'paese ([A-Z]{3})',label)
        scope=exact.group(1) if exact else None
        ok,bad=verified_inputs.load(root,'club',countries={scope} if scope else None)
        for row in club_catalogue.load(root,match,ok,scope):
            items.append((row['name']+' | '+row['country']+' / '+row['state'],('club_catalogue',row)))
        for path,p in ok:
            ident=p['identity']
            if p['domain']=='club' and match(world=p['world'],country=ident.get('country'),confederation=None,key=ident['key'],name=ident.get('name')):
                items.append((str(ident.get('name'))+' | '+ident['country']+' / '+ident['key'],('club',p)))
        for path,err in bad:
            print('PACCHETTO CLUB NON VALIDO',path,err)
    else:
        import rosters
        cands=rosters.candidate_packets()
        associations={}
        for p in cands:
            associations.setdefault(p.get('_clubKey'),set()).add(p.get('_country'))
            ident=p['identity']
            if match(world=p['world'],country=p.get('_country'),confederation=None,key=ident['key'],name=ident['name']):
                items.append((str(ident['name'])+' | CANDIDATO / '+ident['key'],('player',p)))
        import verified_inputs
        ok,bad=verified_inputs.load(root,'player')
        for path,p in ok:
            if p['domain']!='player':
                continue
            ident=p['identity']
            cv=p['fields'].get('club',{}).get('value') or {}
            countries=associations.get(cv.get('clubKey'),set()) if isinstance(cv,dict) else set()
            if match(world=p['world'],country=next(iter(countries)) if len(countries)==1 else None,
                     confederation=None,key=ident['key'],name=ident['name']):
                items.append((str(ident['name'])+' | PACCHETTO / '+ident['key'],('verified_player',p)))
        for path,err in bad:
            print('PACCHETTO GIOCATORE NON VALIDO',path,err)
    while True:
        selected=choose(items)
        if selected is None:
            return
        title,item=selected
        kind=item[0]
        heading(title)
        if kind=='ce':
            lines=ce_lines(*item[1:])
        elif kind=='league':
            lines=league_lines(item[1])
        elif kind=='research_assessment':
            import source_coverage
            lines=source_coverage.assessment_lines(item[1],item[1]['source'])
            lines.append('ASSESSMENT NOMINALE: verificare collegamento matrice e identita prima della pubblicazione; gli stati della ricerca non sono promossi.')
        elif kind in ('candidate','reviewed-candidate'):
            import definition_preview as dp
            try:
                lines=league_lines(dp.run_target(item[1],item[2]))
            except (ValueError,KeyError,TypeError,OSError) as exc:
                lines=['BLOCCO: '+str(exc)]
        elif kind=='club_catalogue':
            import club_catalogue
            lines=club_catalogue.details(item[1])
        elif kind=='club':
            p=item[1]
            ident=p['identity']
            audit=[]
            run_new_clubs('3',lambda **k: k.get('key')==ident['key'] and k.get('world')==p['world'],False,audit)
            lines=[l.strip() for l in audit if l.strip().startswith(('BLOCKED ','SKIP ')) and not l.strip().endswith(': already native')]
            if not lines:
                lines=['CLUB GIA PRESENTE: NON SERVE UN NUOVO INSERIMENTO.'] if any(l.strip().endswith(': already native') for l in audit) else ['NESSUN BLOCCO NEL PIANO DEL SINGOLO CLUB (C+K RICHIEDE ANCHE IL LEGAME CE).']
            for l in audit:
                print(l)
        else:
            import rosters
            p=item[1]
            lines=field_lines(packets.field_status(p),('identity','club','name','position','shirt'))
            if not lines and kind=='verified_player':
                proof,rejected=rosters.verified_proofs(lambda **k: k.get('key')==p['identity']['key'],
                                                        only_player_key=p['identity']['key'], candidates=cands)
                if proof:
                    import sys
                    sys.path.insert(0,str(root/'SWOS_Roster_Research'))
                    import verified_extra_batch as veb
                    _,outcomes=veb.prepare(root,proof)
                    lines=[str(s) for _,s in outcomes if s not in ('APPEND_PREPARED','BASE_TEST_REPLACED','EXTRA_TEST_REPLACED','EXISTING_IDENTITY_BOUND','SOURCE_ALREADY_PRESENT')]
                    if not lines:
                        lines=['NESSUN BLOCCO NEL PIANO EXTRA DEL SINGOLO GIOCATORE.']
                else:
                    lines=['PROVA DI IDENTITA / APPARTENENZA AL CLUB NON COMPLETA.']+rejected[:8]
            if not lines:
                lines=['CANDIDATO NON CERTIFICATO.']
        for line in lines:
            ui('  '+line)
        if ask('INVIO = ALTRO ELEMENTO | 0 = INDIETRO')=='0':
            return


def stats_detail():
    import stats
    rows,snaps=stats.ea_records()
    heading('STATISTICHE EA - CONVERSIONE SOSPESA')
    ui('BLOCCO GLOBALE: CONVERSIONE EA -> SWOS NON AUTORIZZATA.')
    if not rows:
        ui('SNAPSHOT EA LOCALE ASSENTE.')
        return
    items=[('%s | %s | EA %s:%s' % (r.get('name'),r.get('club'),e,i),(e,i,r))
           for e,i,r in rows if 'women' not in str(r.get('gender','')).casefold()]
    while True:
        selected=choose(items)
        if selected is None:
            return
        title,(e,i,r)=selected
        heading(title)
        ui('CONVERSIONE SOSPESA. IDENTITA EA -> SWOS NON CERTIFICATA DA QUESTO IMPORTATORE.')
        if e not in snaps:
            ui('EDIZIONE: SNAPSHOT VERIFICATO ASSENTE.')
        else:
            p=stats.packet(e,i,r,snaps[e])
            missing=[k for k,v in p['fields']['attributes']['value'].items() if v is None]
            if missing:
                ui('ATTRIBUTI EA MANCANTI: '+', '.join(missing))
            for k in ('overall','position'):
                if p['fields'][k]['state']!='V':
                    ui(LABELS[k]+': MANCANTE')
        ui('LE LACUNE EA NON RIMUOVONO IL BLOCCO GLOBALE.')
        if ask('INVIO = ALTRO ELEMENTO | 0 = INDIETRO')=='0':
            return


def selftest():
    assert field_lines({'identity':'PUBLISHABLE','kit':'NO DATA'},('identity','kit'))==['DIVISE: I/? - MANCANTE O NON VERIFICATO']
    p={'fields':{'identity':{},'participants':{},'format':{},'roundDates':{},'competitionDays':{},'evolution':{}}}
    r={'status':'BLOCKED','reason':'required fields not publishable','fields':{'identity':'PUBLISHABLE','participants':'PUBLISHABLE','format':'PUBLISHABLE','roundDates':'NO DATA','competitionDays':'PUBLISHABLE'}}
    lines=ce_lines(p,r,None,False)
    assert any('DATE TURNI' in x for x in lines) and not any('EVOLUZIONE' in x for x in lines)
    assert 'NESSUN BLOCCO PRE-GATE' in ce_lines(p,dict(r,status='READY'),'ADDED',False)[0]
    assert 'BLOCCO' in league_lines({'status':'BLOCKED','reason':'candidate'})[0]
    alias_lines = league_lines({'status':'BLOCKED','reason':'Reviewed identity only',
                                'fieldStatuses':{'participants':'P'},
                                'operationalMissingFields':{'participants':'P'},
                                'sourceAliases':[{'source':'Transfermarkt','sourceId':'KHM1','name':'C. Premier League',
                                                  'reviewedIdentityScope':'EDITION','season':'2026/27',
                                                  'observationIndexes':[0]}]})
    assert any('Transfermarkt / KHM1' in x and 'EDIZIONE 2026/27' in x for x in alias_lines)
    complete_lines = league_lines({'status':'BLOCKED','reason':'CE NON PRONTA',
                                   'evidenceStatus':'COMPLETA',
                                   'ceReadiness':'NON REGISTRATA: valori normalizzati e gate CE richiesti',
                                   'fieldStatuses':{},'operationalMissingFields':{}})
    assert complete_lines[0] == 'EVIDENZA REVISIONATA: COMPLETA'
    assert complete_lines[1].startswith('CE: NON REGISTRATA')
    assert not any('INCOMPLETO' in x for x in complete_lines[:2])
    print('PASS blocker-only required fields / pre-gate, candidate, evidence status and reviewed-alias labels')
