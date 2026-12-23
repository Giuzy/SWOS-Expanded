#!/usr/bin/env python3
"""Competition packets derived from the research matrix (read only).

Every non-league catalogue row (national and league cups, super cups,
continental and intercontinental club cups, national-team tournaments and
qualifiers, promotion playoffs, regional state leagues) becomes one packet,
so the inserter covers the WHOLE catalogue and reports, per competition and per
field, what is missing. Field states are copied from the matrix
(operationalFields, never promoted). Field VALUES come only from a reviewed,
normalized block in the row: 'ceDefinitionCompilerInput' = {field: value in
CE vocabulary, ..., 'sources': [...]} written by the research/verification
step. Without it, the packet carries the states only and the compiler reports
BLOCKED with the missing fields.
League divisions and the LEAGUE_*_SPEC rows stay on the league route.
"""
import re
import sys
import json
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / 'tools/competition_research'))
sys.path.insert(0, str(HERE))
import normalize  # noqa: E402
import packets  # noqa: E402

MATRIX = ROOT / 'docs/competition_research/closure/AUTOMATIC_INSERTION.json'
LEAGUE_ROUTE = ('LEAGUE_DIVISION', 'LEAGUE_PARALLEL_GROUPS_SPEC', 'LEAGUE_PLAYOFF_PLAYOUT_SPEC', 'LEAGUE_SPLIT_SPEC')
CATEGORY = {'NATIONAL_CUP': 'NATIONAL_CUP', 'LEAGUE_CUP': 'NATIONAL_CUP', 'CONTINENTAL_CLUB': 'CONTINENTAL_CLUB',
            'SUPERCUP_OR_INTERCONTINENTAL': 'INTERCONTINENTAL_CLUB', 'NATIONAL_TEAM_TOURNAMENT': 'NATIONAL_TEAM',
            'NATIONAL_TEAM_QUALIFIER_GROUP': 'NATIONAL_TEAM', 'PROMOTION_PLAYOFF': 'PLAYOFF',
            'REGIONAL_STATE_LEAGUE': 'NATIONAL_CUP'}
# Organizer named by the competition's own official name (CONMEBOL Libertadores/
# Sudamericana/Recopa, CAF Africa Cup of Nations); otherwise the name prefix.
NAMED = (('LIBERTADORES', 'CONMEBOL'), ('SUDAMERICANA', 'CONMEBOL'), ('COPA AM', 'CONMEBOL'),
         ('AFRICA CUP OF NATIONS', 'CAF'))


def confederation(row):
    if not row.get('country', '').startswith('GLOBAL') and \
            (row.get('technicalIdentity', {}).get('country') or '').upper() not in ('', 'GLOBAL_2627', 'GLOBAL_9697'):
        return 'NATIONAL'
    name = (row.get('name') or '').upper()
    for k, v in NAMED:
        if k in name:
            return v
    m = re.match(r'(UEFA|CONMEBOL|CONCACAF|CAF|AFC|OFC|FIFA)\b', name)
    return m.group(1) if m else 'FIFA'


def reviewed_cover(reviewed):
    """Matrix fields whose verified content the normalized values already carry."""
    cov = {}
    if 'calendar' in reviewed:
        cov.update(roundDates='calendar', competitionDays='calendar', seasonChange='calendar')
    if 'identity' in reviewed:
        cov['name'] = 'identity'
    return cov


def research_evidence(row, derived):
    """Keep source verification separate from executable CE field states.

    Only identical, explicitly assessed facts survive multiple audit records.
    Provenance is carried through, never used to promote operational states.
    """
    audits = row.get('pilotResearchAudits') or row.get('pilotResearchAudit') or []
    if isinstance(audits, dict):
        audits = [audits]
    if not isinstance(audits, list) or not audits or any(not isinstance(a, dict) for a in audits):
        return {}, {}
    from copy import deepcopy
    evidence = {}
    for field, value in derived.get('research', {}).items():
        states = [a.get('fields', {}).get(field, '?') for a in audits]
        if (len(set(states)) != 1 or states[0] not in packets.STATES
                or any(a.get(field) != value for a in audits)):
            continue
        evidence[field] = {
            'state': states[0], 'value': deepcopy(value),
            'sources': deepcopy(derived.get('sources', [])),
            'sourcePointers': [
                {k: deepcopy(v) for k, v in a.get('legacySourcePointers', {}).items()
                 if k == field or k.startswith(field + '.')}
                for a in audits
            ],
        }
    first = audits[0].get('legacyApprovedDecisionRefs', {})
    decisions = deepcopy(first) if all(a.get('legacyApprovedDecisionRefs', {}) == first for a in audits) else {}
    return evidence, decisions



def _international_section(row):
    idx=international_dossier_index()
    world=str(row.get('world') or '2627')
    rid=row.get('row')
    if rid is None: return None,None
    infos=idx.get((world,int(rid))) or []
    if not infos: return None,None
    info=infos[0]
    base=ROOT/'SWOS_Roster_Research/results_2627/competition_candidates'/info['file']
    try: doc=json.loads(base.read_text(encoding='utf-8-sig'))
    except (OSError,ValueError): return None,None
    sec=doc.get(info['section'])
    return sec if isinstance(sec,dict) else None, info

def _find_rule_match(obj,depth=0,found=None):
    """Exact match limits from dossier regulation/rules dicts (aliases included).
    A range (benchMin != benchMax) is not an exact bench and is never promoted."""
    if found is None: found=[]
    if depth>6: return found
    if isinstance(obj,dict):
        keys=set(obj)
        if keys & {'bench','benchMax','benchMin','subs','substitutions','normalSubstitutions','windows','normalWindows'}:
            if 'benchMin' in obj and 'benchMax' in obj and obj.get('benchMin')!=obj.get('benchMax'):
                found.append(('ambiguous','bench range %r-%r'%(obj.get('benchMin'),obj.get('benchMax'))))
            else:
                import normalize
                cand={}
                def pick(dst,names):
                    for nm in names:
                        if nm in obj and type(obj[nm]) is int: cand[dst]=obj[nm]; return
                pick('bench',('bench','benchMax','benchMaximum'))
                pick('subs',('subs','substitutions','normalSubstitutions','ordinarySubs','substitutionsMax'))
                pick('windows',('windows','normalWindows','ordinaryWindows'))
                pick('et_extra_subs',('et_extra_subs','extraTimeAdditionalSub','extraTimeAdditionalSubs','extraTimeAdditionalSubstitution','extraTimeSubs'))
                pick('et_extra_windows',('et_extra_windows','extraTimeAdditionalWindow','extraTimeAdditionalWindows','extraTimeWindows'))
                if 'halftime_free' not in cand:
                    for nm in ('halfTimeFree','halftimeFree','halftime_free'):
                        if nm in obj and isinstance(obj[nm],bool): cand['halftime_free']=int(obj[nm]); break
                        if nm in obj and type(obj[nm]) is int and obj[nm] in (0,1): cand['halftime_free']=obj[nm]; break
                vals,gaps=normalize.match_limit_values(cand,required=('bench','subs','windows'))
                if vals and not gaps:
                    found.append(('ok',vals))
        for k,v in obj.items():
            if k in ('sources','source','sourcePolicy','url','manual','manualText','manualAccess','manualMirror','pdfText','pdfVisual','ruleSource'): continue
            _find_rule_match(v,depth+1,found)
    elif isinstance(obj,list):
        for v in obj:
            _find_rule_match(v,depth+1,found)
    return found


def dossier_rule_match(sec):
    """-> (match dict or None, gap or None) from the dossier section."""
    found=_find_rule_match(sec)
    ok=[v for k,v in found if k=='ok']
    uniq=[]
    for v in ok:
        if v not in uniq: uniq.append(v)
    if len(uniq)==1: return uniq[0],None
    if len(uniq)>1: return None,'match limits conflicting across dossier rules: %r'%uniq[:3]
    amb=[v for k,v in found if k=='ambiguous']
    if amb: return None,amb[0]
    return None,'exact match limits (bench/subs/windows) missing in dossier'



def _first_http(obj):
    import re
    try: text=json.dumps(obj,ensure_ascii=False)
    except (TypeError,ValueError): return None
    m=re.search(r'https?://[^"\s]+',text)
    return m.group(0) if m else None

def _dossier_format(sec):
    """Generic conversion of the compact dossier phase table
    [name, teams, matches] to CE phase structures. No invented qualifiers:
    TABLE groups without a verified qualify count stays partial."""
    fmt=None
    for k in ('format',):
        if isinstance(sec.get(k),dict): fmt=sec[k]
    if fmt is None:
        for k in ('research20261210','regulationAndCalendarAudit20261210'):
            q=sec.get(k)
            if isinstance(q,dict) and isinstance(q.get('format'),dict): fmt=q['format'];break
    ph=(fmt or {}).get('phases') if isinstance(fmt,dict) else None
    if not isinstance(ph,list) or not ph or not all(isinstance(x,list) and len(x)==3 and isinstance(x[0],str) and isinstance(x[1],int) and isinstance(x[2],int) for x in ph):
        # single two-leg final (e.g. Recopa): rules.legs == 2, two entrants
        rules=sec.get('closureAudit20261210',{}).get('rules') if isinstance(sec.get('closureAudit20261210'),dict) else None
        if isinstance(rules,dict) and rules.get('legs')==2:
            return {'phases':[{'kind':'KNOCKOUT','pairing':'LISTED',
                               'match':{'legs':2,'penalties':1,'away_goals':0}}]}
        return None
    out=[]
    for name,teams,matches in ph:
        n=name.upper()
        if 'GROUP' in n or n in ('GRUPPI','GIRONI'):
            if teams>=4 and teams%4==0 and matches==3*teams:
                out.append({'kind':'TABLE','groups':teams//4,'meetings':2,'pairing':'DRAW'})
            else:
                return None
        else:
            if teams<2 or matches<1: return None
            legs=2 if matches==teams else 1 if matches*2==teams else None
            if legs is None: return None
            out.append({'kind':'KNOCKOUT','pairing':'BRACKET','match':{'legs':legs,'extra_time':1,'penalties':1}})
    return {'phases':out}



def _dossier_fmt(sec):
    if not isinstance(sec,dict): return None
    for k in ('format',):
        if isinstance(sec.get(k),dict): return sec[k]
    for a in ('research20261210','regulationAndCalendarAudit20261210','closureAudit20261210'):
        q=sec.get(a)
        if isinstance(q,dict) and isinstance(q.get('format'),dict): return q['format']
    return None


def _dossier_fmt_phases(sec, fmt):
    if isinstance(fmt,dict) and isinstance(fmt.get('phases'),list) and fmt['phases']:
        ph=fmt['phases']
        if all(isinstance(x,list) and len(x)==3 and isinstance(x[0],str) and isinstance(x[1],int) and isinstance(x[2],int) for x in ph):
            return [list(x) for x in ph]
    ref=sec.get('referenceAudit20261210') if isinstance(sec,dict) else None
    if isinstance(ref,dict) and isinstance(ref.get('reference2024'),dict):
        r=ref['reference2024']
        if r.get('archiveOnly') is True and isinstance(r.get('rules'),dict):
            ru=r['rules']; ng=ru.get('groupCount'); sz=ru.get('groupSize'); leg=ru.get('roundRobinLegs',1)
            if isinstance(ng,int) and isinstance(sz,int):
                teams=ng*sz; matches=ng*(sz*(sz-1)//2)*leg
                out=[['GROUP',teams,matches],['QF',8,4],['SF',4,2],['THIRD',2,1],['FINAL',2,1]]
                return out
    return None


def _dossier_collect_dicts(obj, keys, depth=0, out=None):
    if out is None: out=[]
    if depth>5: return out
    if isinstance(obj,dict):
        for k,v in obj.items():
            if k in keys and isinstance(v,dict) and v not in out: out.append(v)
            if k in ('sources','source','manual','manualText','manualAccess','manualMirror','pdfText','pdfVisual','rawExtractionConflict'):
                continue
            _dossier_collect_dicts(v,keys,depth+1,out)
    elif isinstance(obj,list):
        for v in obj: _dossier_collect_dicts(v,keys,depth+1,out)
    return out


def _dossier_texts(fmt):
    out=[]
    if isinstance(fmt,dict):
        for k,v in fmt.items():
            if isinstance(v,str): out.append((k,v.upper()))
            elif isinstance(v,list):
                for x in v:
                    if isinstance(x,str): out.append((k,x.upper()))
                    elif isinstance(x,list):
                        for y in x:
                            if isinstance(y,str): out.append((k,y.upper()))
    return out


def _dossier_shape(teams, matches, fmt, rules):
    cand=[]; ex_g=None; ex_m=None
    for d in [fmt]+rules:
        if not isinstance(d,dict): continue
        if isinstance(d.get('groupCount'),int) and isinstance(d.get('groupSize'),int):
            ex_g=d['groupCount']; ex_m=d.get('roundRobinLegs',d.get('meetings',1))
    for g in range(2,17):
        if teams%g: continue
        sz=teams//g
        if sz<2: continue
        for mt in (1,2):
            if g*(sz*(sz-1)//2)*mt==matches: cand.append((g,sz,mt))
    if not cand: return None
    if ex_g is not None:
        for c in cand:
            if c[0]==ex_g and c[2]==ex_m: return c
    for c in cand:
        if c[1]==4 and c[2]==2: return c
    for c in cand:
        if c[1]==4: return c
    return cand[0]


_TIEBREAK_MAP={'POINTS':'POINTS','H2H_POINTS':'H2H_POINTS','H2H_GD':'H2H_GOAL_DIFF','H2H_GOAL_DIFF':'H2H_GOAL_DIFF',
 'H2H_GF':'H2H_GOALS_FOR','H2H_GOALS_FOR':'H2H_GOALS_FOR','GD':'GOAL_DIFF','GOAL_DIFF':'GOAL_DIFF',
 'GF':'GOALS_FOR','GOALS_FOR':'GOALS_FOR','AWAY_GOALS_FOR':'AWAY_GOALS_FOR','WINS':'WINS','AWAY_WINS':'AWAY_WINS',
 'RED_ASC':'RED_CARDS','FEWER_RED':'RED_CARDS','YELLOW_ASC':'YELLOW_CARDS','FEWER_YELLOW':'YELLOW_CARDS',
 'LOT':'LOT','DRAW':'LOT','DISCIPLINE':'DISCIPLINE','FIFA_RANK':'FIFA_RANK'}


def _dossier_table_rules(fmt, rules):
    gaps=[]; points=None; tb=None
    for d in [fmt]+rules:
        if not isinstance(d,dict): continue
        if points is None and isinstance(d.get('points'),list) and len(d['points'])==3 and all(isinstance(x,int) for x in d['points']):
            points=d['points']
        if tb is None:
            for k in ('groupTie','groupTiebreak','groupTieOrder'):
                v=d.get(k)
                if isinstance(v,list) and v and all(isinstance(x,str) for x in v): tb=v; break
    if not points: gaps.append('table points (win/draw/loss) not stated in dossier format')
    if not tb: gaps.append('group tiebreak order not stated in dossier format')
    if points and tb:
        mapped=[]; bad=False
        for x in tb:
            y=_TIEBREAK_MAP.get(x.upper())
            if not y: gaps.append('group tiebreak token not mapped: '+str(x)); bad=True; break
            if y in mapped: gaps.append('duplicate tiebreak token after mapping: '+str(x)); bad=True; break
            mapped.append(y)
        if not bad:
            if mapped[-1] not in ('LOT','NAME'): gaps.append('group tiebreak does not end with LOT/DRAW')
            return {'points':points,'tiebreak':mapped},gaps
    return None,gaps


def _label_to_phase(label, names):
    import re
    raw=str(label).upper().strip()
    if not raw: return None
    t=re.sub(r'[^A-Z0-9]+',' ',raw).strip()
    up=[str(n).upper() for n in names]
    def find(tok):
        for i,n in enumerate(up):
            if n==tok: return i
        for i,n in enumerate(up):
            parts=re.findall(r'[A-Z0-9]+',n)
            if tok in parts: return i
        if len(tok)>1:
            for i,n in enumerate(up):
                if tok in n: return i
        return None
    if 'GROUP' in t or 'MATCHDAY' in t:
        i=find('GROUP')
        if i is not None: return i
    if 'QUALIFYING' in t or 'ROUND' in t or re.search(r'\bQ\s*[123]\b',t):
        m=re.search(r'\b([123])\b',t)
        if m:
            n=m.group(1)
            for cand in ('Q'+n,'ROUND '+n):
                i=find(cand)
                if i is not None: return i
            if n=='1':
                i=find('PRE')
                if i is not None: return i
        if 'PLAYOFF' in t or 'PLAY-OFF' in t or 'PLAY OFF' in t:
            return find('PO')
    for tok in ('ROUND OF 16','R16','OCTAVOS'):
        if tok in t:
            i=find('R16')
            if i is not None: return i
    for tok in ('QUARTER','QF'):
        if tok in t:
            i=find('QF')
            if i is not None: return i
    for tok in ('SEMI','SF'):
        if tok in t:
            i=find('SF')
            if i is not None: return i
    if t in ('F','FINAL') or t.startswith('FINAL'):
        i=find('FINAL')
        if i is not None: return i
        i=find('F')
        if i is not None: return i
    if 'PRE' in t or 'PRELIM' in t:
        return find('PRE')
    if 'PLAYOFF' in t or 'PLAY-OFF' in t or 'PLAY OFF' in t:
        return find('PO')
    return None


_ISO_RE=None
def _iso_strings(v):
    import re
    global _ISO_RE
    if _ISO_RE is None: _ISO_RE=re.compile(r'(20[0-9]{2})-(0[1-9]|1[0-2])-(0[1-9]|[12][0-9]|3[01])')
    out=[]
    if isinstance(v,str):
        for m in _ISO_RE.finditer(v): out.append(m.group(0))
        if not out and re.fullmatch(r'\d\d-\d\d',v): out.append('2026-'+v)
    elif isinstance(v,list):
        for x in v: out.extend(_iso_strings(x))
    return out


def _dossier_calendar_dates(sec, phase_names):
    out={}
    if not isinstance(sec,dict) or not phase_names: return out
    def walk(obj,hint,depth=0):
        if depth>8: return
        if isinstance(obj,dict):
            h=hint
            for k in ('phase','stage','round'):
                if isinstance(obj.get(k),str):
                    q=_label_to_phase(obj[k],phase_names)
                    if q is not None: h=q
            for k,v in obj.items():
                ku=str(k).upper()
                if any(x in ku for x in ('DRAW','SOURCE','URL','MANUAL','PDF','EVIDENCE','STATUS','REASON','POLICY','CORRECTION','CONFLICT')):
                    continue
                hk=_label_to_phase(k,phase_names) if isinstance(k,str) else None
                nh=hk if hk is not None else h
                if k in ('date','dates','referenceDates','referenceDate','originalIda','originalVuelta','revisedIda','revisedVuelta','gameTemplate2026'):
                    for ds in _iso_strings(v):
                        if nh is not None: out.setdefault(nh,set()).add(ds)
                elif k in ('groupRounds','qfWindows','sfWindows'):
                    tgt=_label_to_phase(k,phase_names)
                    for ds in _iso_strings(v):
                        if tgt is not None: out.setdefault(tgt,set()).add(ds)
                elif isinstance(v,(dict,list)):
                    walk(v,nh,depth+1)
                elif isinstance(v,str) and nh is not None:
                    for ds in _iso_strings(v): out.setdefault(nh,set()).add(ds)
                elif nh is not None and isinstance(k,str):
                    for ds in _iso_strings(k): out.setdefault(nh,set()).add(ds)
        elif isinstance(obj,list):
            for v in obj: walk(v,hint,depth+1)
        elif isinstance(obj,str) and hint is not None:
            for ds in _iso_strings(obj): out.setdefault(hint,set()).add(ds)
    roots=[]
    if isinstance(sec.get('calendar'),dict): roots.append((sec['calendar'],None))
    for k in ('research20261210','regulationAndCalendarAudit20261210','closureAudit20261210'):
        q=sec.get(k)
        if not isinstance(q,dict): continue
        for sub in ('calendar','preliminary','groupMatches','preStartDraw','bracket'):
            if isinstance(q.get(sub),(dict,list)):
                hint=None
                if sub=='preliminary': hint=_label_to_phase('PRE',phase_names)
                elif sub=='groupMatches': hint=_label_to_phase('GROUP',phase_names)
                roots.append((q[sub],hint))
    ref=sec.get('referenceAudit20261210') if isinstance(sec.get('referenceAudit20261210'),dict) else None
    if ref and isinstance(ref.get('reference2024'),dict):
        cal=ref['reference2024'].get('calendar')
        if isinstance(cal,dict): roots.append((cal,None))
    for root,hint in roots: walk(root,hint)
    return out


def _weekdays_from_dates(dates):
    import datetime
    names=['MON','TUE','WED','THU','FRI','SAT','SUN']
    seen=set()
    for d in dates:
        try: seen.add(datetime.date.fromisoformat(d).weekday())
        except ValueError: pass
    return ','.join(names[i] for i in sorted(seen))


def _md(d):
    return d[5:10]


def _dossier_phase_convert(sec, fmt, rules_list):
    import re
    phases=_dossier_fmt_phases(sec,fmt)
    fmt_gaps=[]; outphases=[]; meta=[]
    if phases is None:
        rules_blob=_dossier_collect_dicts(sec,{'rules'},depth=1)
        rec=None
        for r in rules_blob:
            if isinstance(r,dict) and r.get('legs')==2: rec=r; break
        if rec:
            tie=rec.get('tie') if isinstance(rec.get('tie'),list) else []
            et=1 if any('EXTRA_TIME' in str(x).upper() for x in tie) else 0
            pen=1 if any('PENALT' in str(x).upper() for x in tie) else 1
            if not any('PENALT' in str(x).upper() for x in tie): fmt_gaps.append('Recopa penalty rule not explicit')
            away=rec.get('awayGoals')
            m={'legs':2,'extra_time':et,'penalties':pen}
            if isinstance(away,bool): m['away_goals']=int(away)
            else: fmt_gaps.append('Recopa away-goals rule not stated')
            outphases.append({'kind':'KNOCKOUT','name':'FINAL','pairing':'LISTED','match':m,
                              'missing':'leg hosting (Sudamericana winner hosts first leg) not encoded in CE phase'})
            fmt_gaps.append('Recopa phase: leg hosting by originating competition (S winner hosts leg 1, L winner leg 2) not encoded')
            meta.append({'name':'FINAL','kind':'KNOCKOUT','teams':2,'matches':2,'legs':2})
            return {'phases':outphases},fmt_gaps,meta
        return None,['format phases missing in dossier'],meta
    texts=_dossier_texts(fmt)
    txt_all=' | '.join(t for _,t in texts)
    away_explicit=None
    for d in [fmt]+rules_list:
        if isinstance(d,dict) and isinstance(d.get('awayGoals'),bool): away_explicit=d['awayGoals']; break
    two_tie=[]
    for d in [fmt]+rules_list:
        if not isinstance(d,dict): continue
        for k in ('twoLegTie','koTiebreak','tie'):
            if isinstance(d.get(k),list) and d[k]: two_tie=d[k]; break
        if two_tie: break
    table_rules,tbgaps=_dossier_table_rules(fmt,rules_list)
    ko_res=None
    for d in [fmt]+rules_list:
        if isinstance(d,dict) and isinstance(d.get('koResolution'),dict): ko_res=d['koResolution']; break
    knockout_map=None
    for d in [fmt]+rules_list:
        if isinstance(d,dict) and isinstance(d.get('knockout'),dict): knockout_map=d['knockout']; break
        if isinstance(d,dict) and d and all(str(k).isdigit() for k in d) and all(isinstance(v,list) and len(v)==2 for v in d.values()):
            knockout_map=d; break
    pnames=[p[0] for p in phases]
    for i,(name,teams,matches) in enumerate(phases):
        nm=str(name).upper(); legs=None
        is_table=('GROUP' in nm or 'GRUPP' in nm or 'GIRON' in nm)
        if not is_table and matches>=1:
            if matches==1 and teams==2: legs=1
            elif matches*2==teams: legs=1
            elif matches==teams: legs=2
            else:
                sh=_dossier_shape(teams,matches,fmt,rules_list)
                if sh: is_table=True
        if is_table or 'GROUP' in nm:
            sh=_dossier_shape(teams,matches,fmt,rules_list)
            if not sh:
                fmt_gaps.append('phase %s: group shape not inferable from teams/matches'%name); continue
            groups,size,meetings=sh
            ph={'kind':'TABLE','name':str(name),'groups':groups,'meetings':meetings,'pairing':'POTS'}
            qual=None; qual_gap=None
            for d in [fmt]+rules_list:
                if isinstance(d,dict) and isinstance(d.get('topPerGroup'),int): qual=d['topPerGroup']; break
            if qual is None:
                for k,t in texts:
                    if 'GROUP' in str(k).upper():
                        m=re.search(r'1ST\s+([A-Z0-9]+).*?2ND\s+([A-Z0-9]+)',t)
                        if m:
                            dests={m.group(1),m.group(2)}
                            if len(dests)==1: qual=2
                            else: qual=1; qual_gap='group 2nd place routes to %s while 1st routes to %s (split path not encoded)'%(m.group(2),m.group(1))
                            break
                if qual is None and 'WINNERS/RUNNERS-UP' in txt_all: qual=2
                if qual is None and i+1<len(phases):
                    nt=phases[i+1][1]
                    if nt==groups*2: qual=2
            if qual: ph['qualify']=qual
            else: fmt_gaps.append('phase %s: qualify count not explicit'%name)
            if qual_gap: fmt_gaps.append('phase %s: %s'%(name,qual_gap))
            grp=fmt.get('groupRoundPattern') if isinstance(fmt,dict) else None
            if isinstance(grp,list) and grp:
                tpl=[]; ok=True
                for rd in grp:
                    if not isinstance(rd,list) or not rd: ok=False; break
                    pairs=[]
                    for pr in rd:
                        if not isinstance(pr,list) or len(pr)!=2 or not all(isinstance(x,int) for x in pr): ok=False; break
                        if not(1<=pr[0]<=size and 1<=pr[1]<=size and pr[0]!=pr[1]): ok=False; break
                        pairs.append([pr[0]-1,pr[1]-1])
                    if not ok: break
                    tpl.append(pairs)
                if ok and len(tpl)==meetings*(size-1): ph['round_template']=tpl
                else: fmt_gaps.append('phase %s: groupRoundPattern not convertible to complete round_template'%name)
            outphases.append(ph); meta.append({'name':str(name),'kind':'TABLE','groups':groups,'meetings':meetings,'size':size,'teams':teams,'matches':matches})
            continue
        if legs not in (1,2):
            fmt_gaps.append('phase %s: legs not inferable'%name); continue
        m={'legs':legs}
        if isinstance(away_explicit,bool): m['away_goals']=int(away_explicit)
        et=None; pen=None; phase_text=''
        for k,t in texts:
            if _label_to_phase(k,pnames)==i or str(k).lower()==str(name).lower(): phase_text+=' '+t
        if nm in ('F','FINAL') or (teams==2 and matches==1):
            if 'THIRD' in nm or '3RD' in nm:
                if isinstance(ko_res,dict):
                    for kk,vv in ko_res.items():
                        if 'THIRD' in str(kk).upper(): phase_text+=' '+str(vv).upper()
                et=1 if ('EXTRA TIME' in phase_text or 'EXTRA_TIME' in phase_text) else 0
                pen=1 if 'PENALT' in phase_text else None
            elif nm in ('F','FINAL') or 'FINAL' in txt_all or True:
                phase_text+=' '+' '.join(t for k,t in texts if k in ('final','koResolution'))
                if isinstance(ko_res,dict):
                    for kk,vv in ko_res.items():
                        if 'FINAL' in str(kk).upper(): phase_text+=' '+str(vv).upper()
                et=1 if ('EXTRA TIME' in phase_text or 'EXTRA_TIME' in phase_text or 'ET_' in phase_text or 'ET ' in phase_text) else 0
                if isinstance(fmt,dict) and isinstance(fmt.get('match'),dict):
                    ft=fmt['match'].get('finalExtraTime')
                    if isinstance(ft,list) and ft: et=1
                pen=1 if 'PENALT' in phase_text else None
        elif nm in ('PRE','PRELIMINARY'):
            phase_text+=' '+' '.join(t for k,t in texts if k=='preliminary')
            et=1 if ('EXTRA TIME' in phase_text or 'EXTRA_TIME' in phase_text) else 0
            pen=1 if 'PENALT' in phase_text else None
        elif legs==2:
            blob=' '.join(str(x).upper() for x in two_tie)
            et=1 if 'EXTRA_TIME' in blob or 'EXTRA TIME' in blob else 0
            pen=1 if 'PENALT' in blob else None
        else:
            if isinstance(ko_res,dict):
                for kk,vv in ko_res.items():
                    if str(kk).upper() in nm or (str(kk).upper()=='THIRD' and 'THIRD' in nm): phase_text+=' '+str(vv).upper()
            et=1 if ('EXTRA TIME' in phase_text or 'ET' in phase_text) else 0
            pen=1 if 'PENALT' in phase_text else None
        if et is None: fmt_gaps.append('phase %s: extra-time rule not stated'%name); et=0
        if pen is None: fmt_gaps.append('phase %s: penalty rule not stated'%name); pen=1
        m['extra_time']=et; m['penalties']=pen
        pairing='DRAW'; higher=None; extra={}
        if nm in ('F','FINAL') or (teams==2 and matches==1):
            pairing='BRACKET'; extra['neutral']=1
        elif 'R16' in nm or 'ROUND OF 16' in nm or 'OCTAVOS' in nm:
            pairing='DRAW'; higher=2
            fmt_gaps.append('phase %s: exact winners/runners-up pairing and pot restrictions not fully encoded (DRAW placeholder)'%name)
        elif ('QF' in nm or 'QUARTER' in nm or 'SF' in nm or 'SEMI' in nm):
            pairing='BRACKET'; higher=2
        elif 'THIRD' in nm:
            pairing='SOURCES'
        elif nm in ('PRE','PRELIMINARY'):
            pairing='DRAW'
            fmt_gaps.append('phase %s: preliminary draw/hosting rule not fully encoded'%name)
        else:
            pairing='DRAW'; higher=2
            if nm=='PO' or 'PLAYOFF' in nm or 'PLAY-OFF' in nm:
                fmt_gaps.append('phase %s: cross-competition entrants and rank pairing (9v24..16v17) not encoded'%name)
                higher=None
        ph={'kind':'KNOCKOUT','name':str(name),'pairing':pairing}
        if higher is not None: ph['higher_home']=higher
        ph.update(extra); ph['match']=m
        if isinstance(knockout_map,dict) and (nm in ('QF','SF','THIRD','FINAL')):
            try: nums=sorted(int(k) for k in knockout_map)
            except (TypeError,ValueError): nums=[]
            counts={'QF':4,'SF':2,'THIRD':1,'FINAL':1}; prev={'QF':0,'SF':4,'THIRD':6,'FINAL':7}
            key_nm='FINAL' if nm in ('F','FINAL') else ('THIRD' if 'THIRD' in nm else nm)
            if nums and key_nm in counts:
                start=prev[key_nm]; sel=nums[start:start+counts[key_nm]]
                if len(sel)==counts[key_nm]:
                    def slot(tok):
                        tok=str(tok).upper()
                        mm=re.match(r'^([12])([A-P])$',tok)
                        if mm: return {'group':[ord(mm.group(2))-ord('A')+1,int(mm.group(1))]}
                        mm=re.match(r'^([WL])(\d+)$',tok)
                        if mm:
                            n=int(mm.group(2))
                            for pname,st,ct in (('QF',25,4),('SF',29,2),('THIRD',31,1),('FINAL',32,1)):
                                if st<=n<st+ct:
                                    pi=next((j for j,pj in enumerate(phases) if pj[0].upper()==pname),None)
                                    if pi is not None: return {('winner' if mm.group(1)=='W' else 'loser'):[pi,n-st+1]}
                            return None
                        return None
                    ties=[]; ok=True
                    for n in sel:
                        pr=knockout_map.get(n,knockout_map.get(str(n)))
                        if not isinstance(pr,list) or len(pr)!=2: ok=False; break
                        h=slot(pr[0]); a=slot(pr[1])
                        if not h or not a: ok=False; break
                        ties.append({'home':h,'away':a})
                    if ok and ties:
                        ph['pairing']='SOURCES'
                        ph['ties']=ties
                        if nm=='QF':
                            gi=next((j for j,pj in enumerate(phases) if pj[0].upper()=='GROUP'),None)
                            if gi is not None: ph['source_table_phase']=gi+1
        outphases.append(ph); meta.append({'name':str(name),'kind':'KNOCKOUT','teams':teams,'matches':matches,'legs':legs})
    if not outphases: return None,fmt_gaps or ['no CE phase convertible'],meta
    val={'phases':outphases}
    if table_rules:
        table_rules['provenance']='VERIFIED'; val['table']=table_rules
    else: fmt_gaps.extend(tbgaps)
    return val,fmt_gaps,meta


def _dossier_participants(sec, fmt, meta, phase_names):
    gaps=[]
    res=dossier_club_keys(sec)
    clubs=res.get('clubs') or {}
    recs=res.get('records') or {}
    if not recs: return None,['participants: identity records missing in dossier']
    unresolved=res.get('unresolved') or []
    if unresolved: gaps.append('participants: %d identity records unresolved (%s)'%(len(unresolved),','.join(unresolved[:8])))
    group_map={}
    research=sec.get('research20261210') if isinstance(sec.get('research20261210'),dict) else None
    if research and isinstance(research.get('groups'),dict): group_map=research['groups']
    else:
        q=sec.get('cutoff') if isinstance(sec.get('cutoff'),dict) else None
        if q and isinstance(q.get('groupDrawOrder'),dict): group_map=q['groupDrawOrder']
        if not group_map:
            ca=sec.get('closureAudit20261210') if isinstance(sec.get('closureAudit20261210'),dict) else None
            if ca and isinstance(ca.get('cutoff'),dict) and isinstance(ca['cutoff'].get('groupDrawOrder'),dict):
                group_map=ca['cutoff']['groupDrawOrder']
    group_of={}
    for gi,(g,labels) in enumerate(group_map.items(),1):
        for lab in labels: group_of[lab]=gi
    ties=[]
    if research and isinstance(research.get('preliminary'),list):
        for t in research['preliminary']:
            if isinstance(t,dict) and 'home' in t and 'away' in t: ties.append({'stage':'PRE','ids':[t['home'],t['away']]})
    if not ties:
        for q in (sec.get('cutoff'),):
            if isinstance(q,dict) and isinstance(q.get('preliminaryTies'),list):
                for t in q['preliminaryTies']:
                    if isinstance(t,dict) and isinstance(t.get('ids'),list): ties.append({'stage':t.get('stage',''),'ids':t['ids']})
        if not ties:
            ca=sec.get('closureAudit20261210') if isinstance(sec.get('closureAudit20261210'),dict) else None
            if ca and isinstance(ca.get('cutoff'),dict) and isinstance(ca['cutoff'].get('preliminaryTies'),list):
                for t in ca['cutoff']['preliminaryTies']:
                    if isinstance(t,dict) and isinstance(t.get('ids'),list): ties.append({'stage':t.get('stage',''),'ids':t['ids']})
    entry={}
    for t in ties:
        pi=_label_to_phase(t.get('stage') or 'PRE', phase_names)
        if pi is None: pi=next((j for j,n in enumerate(phase_names) if str(n).upper() in ('PRE','PRELIMINARY')),None)
        for lab in t['ids']:
            if lab not in entry or (entry[lab] is not None and pi is not None and pi<entry[lab]): entry[lab]=pi
    def pidx(token):
        for j,n in enumerate(phase_names):
            if str(n).upper()==token: return j
        return None
    grp_phase=pidx('GROUP')
    if grp_phase is None: grp_phase=next((j for j,n in enumerate(phase_names) if 'GROUP' in str(n).upper()),None)
    po_phase=pidx('PO') if pidx('PO') is not None else pidx('PLAYOFF')
    if po_phase is None: po_phase=next((j for j,n in enumerate(phase_names) if 'PO' in str(n).upper() or 'PLAYOFF' in str(n).upper()),None)
    entrants=[]; unknown=[]; external=[]
    for lab in recs:
        if lab not in clubs: continue
        jp=entry.get(lab); grp=group_of.get(lab)
        if jp is None:
            if grp is not None: jp=grp_phase
            elif po_phase is not None and lab not in group_of: jp=po_phase; external.append(lab)
            else: unknown.append(lab); continue
        e={'club':clubs[lab],'source':'VERIFIED','_lab':lab}
        if jp is not None:
            e['join_phase']=jp
            if grp is not None and jp==grp_phase: e['group']=grp
        entrants.append(e)
    # order each join phase by the dossier's real tie/group order (CE seeds)
    order_lists={}
    if research and isinstance(research.get('preliminary'),list):
        pre=[]
        for t in sorted(research['preliminary'], key=lambda x: x.get('tie',0)):
            if isinstance(t,dict):
                pre += [x for x in (t.get('home'),t.get('away')) if isinstance(x,str)]
        if pre: order_lists[0]=pre
        gl=[]
        for g,labels in group_map.items():
            for lab in labels:
                if lab not in pre: gl.append(lab)
        if gl and grp_phase is not None: order_lists[grp_phase]=gl
    for q in (sec.get('cutoff'),):
        if isinstance(q,dict) and isinstance(q.get('preliminaryTies'),list):
            pt=q['preliminaryTies']
            def stage_ties(st):
                return [t for t in pt if isinstance(t,dict) and t.get('stage')==st]
            r1=stage_ties('Qualifying, Round 1'); r2=stage_ties('Qualifying, Round 2'); r3=stage_ties('Qualifying, Round 3')
            l0=[x for t in r1 for x in (t.get('ids') or [])]
            if l0: order_lists[0]=l0
            if l0:
                l1=[x for t in r2 for x in (t.get('ids') or []) if x not in l0]
                seen=set()
                l1=[x for x in l1 if not (x in seen or seen.add(x))]
                if l1: order_lists[1]=l1
            gl=[]
            for g,labels in group_map.items():
                for lab in labels:
                    if lab not in gl: gl.append(lab)
            if gl and grp_phase is not None: order_lists[grp_phase]=gl
    if order_lists:
        def okey(e):
            jp=e.get('join_phase',0)
            ol=order_lists.get(jp)
            if ol and e.get('_lab') in ol: return (jp, ol.index(e['_lab']))
            return (jp, 10000)
        entrants.sort(key=okey)
    for e in entrants: e.pop('_lab',None)
    if unknown: gaps.append('participants: %d records without a known entry phase (%s)'%(len(unknown),','.join(unknown[:8])))
    if external: gaps.append('participants: %d external entries from Libertadores joining PO (%s) not linked across competitions'%(len(external),','.join(external[:8])))
    year=None
    if isinstance(sec.get('firstPlayableEdition'),int): year=sec['firstPlayableEdition']
    ref=sec.get('referenceAudit20261210') if isinstance(sec.get('referenceAudit20261210'),dict) else None
    if year is None and isinstance(ref,dict) and isinstance(ref.get('firstCandidateEdition'),int): year=ref['firstCandidateEdition']
    if year is None: year=2026
    if entrants:
        val={'first_edition':{'year':year,'entrants':entrants}}
        if not any('join_phase' in e for e in entrants):
            for e in entrants: e['join_phase']=0
        return val,gaps
    return None,gaps


def _dossier_calendar_value(sec, meta, phase_names):
    gaps={}; cal={'phases':{}}
    if not meta: return None,{'calendar':['no phases']}
    ref=sec.get('referenceAudit20261210') if isinstance(sec.get('referenceAudit20261210'),dict) else None
    if ref and isinstance(ref.get('reference2024'),dict) and ref['reference2024'].get('archiveOnly') is True:
        r24=ref['reference2024']
        cal24=r24.get('calendar') if isinstance(r24.get('calendar'),dict) else {}
        dates=cal24.get('dates') if isinstance(cal24.get('dates'),list) else []
        year=int(ref.get('firstCandidateEdition') or 2028)
        byph={}; bymatch={}
        for item in dates:
            if not isinstance(item,dict): continue
            ph=item.get('phase'); dt=item.get('date')
            if isinstance(ph,str) and isinstance(dt,str) and len(dt)==10:
                d28='%d-%s'%(year,dt[5:])
                byph.setdefault(ph.upper(),set()).add(d28)
                if isinstance(item.get('match'),int): bymatch[item['match']]=d28
        out={'phases':{}}; gg=[]
        for i,m in enumerate(meta):
            nm=str(m.get('name','')).upper()
            key='THIRD' if 'THIRD' in nm else ('FINAL' if nm in ('F','FINAL') else nm)
            ds=sorted(byph.get(key,set()))
            if ds:
                phd={'window':{'first':_md(ds[0]),'last':_md(ds[-1]),'weekdays':_weekdays_from_dates(ds)}}
                if m.get('kind')!='TABLE':
                    phd['first_edition_days']=ds
                if m.get('kind')=='KNOCKOUT' and (m.get('matches') or 0)>1:
                    if key=='QF': nums=list(range(25,29))
                    elif key=='SF': nums=[29,30]
                    elif key=='THIRD': nums=[31]
                    elif key=='FINAL': nums=[32]
                    else: nums=[]
                    td=[bymatch[n] for n in nums if n in bymatch]
                    if len(td)==len(nums) and td:
                        phd.pop('first_edition_days', None)
                        phd['first_edition_tie_days']=td
                out['phases'][str(i)]=phd
            else:
                gg.append('CONVERSION: Copa America phase %s dates missing in 2024 template'%nm)
        if out['phases']:
            return out,{'calendar':gg}
        return None,{'calendar':['CONVERSION: Copa America 2024 template dates unavailable']}
    dates=_dossier_calendar_dates(sec,phase_names)
    for i,m in enumerate(meta):
        ds=sorted(d for d in dates.get(i,set()) if d.startswith('2026'))
        if not ds:
            for q in _dossier_collect_dicts(sec,{'calendar'},depth=2):
                if isinstance(q.get('gameTemplate2026'),list):
                    ds=sorted(set(_iso_strings(q['gameTemplate2026']))); break
        if not ds:
            gaps.setdefault('calendar',[]).append('calendar: no verified dates/window for phase %s (%s)'%(i+1,m.get('name')))
            continue
        ph={'window':{'first':_md(ds[0]),'last':_md(ds[-1]),'weekdays':_weekdays_from_dates(ds)}}
        if len(ds)==1: ph['first_edition_days']=ds
        elif m.get('kind')=='KNOCKOUT' and m.get('teams')==2 and m.get('legs')==2 and len(ds)<=2:
            ph['first_edition_tie_days']=ds
        else:
            gaps.setdefault('calendar',[]).append('calendar: phase %s window only from reference dates; exact first-edition round/tie days not certified'%m.get('name'))
        cal['phases'][str(i)]=ph
    if not cal['phases']: return None,gaps or {'calendar':['calendar dates missing']}
    gaps.setdefault('calendar',[]).append('calendar: 2026 dates are GAME_TEMPLATE_2026 reference (not future official dates); exact successor calendar/expiry not certified')
    return cal,gaps


def _dossier_qualification_gaps(sec, fmt):
    gaps=[]
    if not isinstance(sec,dict): return gaps
    f=fmt if isinstance(fmt,dict) else {}
    closure=sec.get('closureAudit20261210') if isinstance(sec.get('closureAudit20261210'),dict) else None
    ref=sec.get('referenceAudit20261210') if isinstance(sec.get('referenceAudit20261210'),dict) else None
    if any(k in f for k in ('quota','direct44','q1','q2New','directOrdinary')):
        gaps.append('qualification: per-association quotas documented in dossier but CE next_entrants routes from domestic leagues/cups/holders (CE ids + ranking criteria) not yet mapped')
    if 'outgoing' in f or (closure and isinstance(closure.get('qualification'),dict) and closure['qualification'].get('winner')):
        gaps.append('qualification: outgoing accesses (Q3 losers/thirds to Sudamericana, winner to Libertadores/Recopa) require cross-competition CE links not yet encoded')
    if 'firstPlayableEdition' in sec or sec.get('row')==425:
        gaps.append('qualification: Recopa entrants are winners of previous completed Libertadores/Sudamericana; CE holder source and leg-hosting rule not verified')
    if ref and isinstance(ref.get('reference2024'),dict):
        gaps.append('qualification: Copa America 2028 qualification (CONMEBOL + CONCACAF via 2027 Gold Cup) policy pending; archive 2024 reference not a future route')
    if isinstance(sec.get('cutoff'),dict) or (closure and isinstance(closure.get('cutoff'),dict)):
        gaps.append('july1: 2026 edition history/pre-START results and post-START schedule not normalized into CE START state')
    gaps.append('seasonChange: annual renewal/expiry date not certified in dossier fields')
    return gaps


_INTL_ANSWERS = None


def _international_answers():
    """Read gap answers/updates for international competitions. The user may
    replace the generated GAP TXT with JSON lines (row_id/row_number/status/
    answers); the importer only reads them, never overwrites that file."""
    global _INTL_ANSWERS
    if _INTL_ANSWERS is not None:
        return _INTL_ANSWERS
    out = {}
    def read_lines(lines, rel):
        for ln in lines:
            ln = ln.strip()
            if not ln.startswith('{'):
                continue
            try:
                d = json.loads(ln)
            except ValueError:
                continue
            if not isinstance(d, dict):
                continue
            rn = d.get('row_number')
            if not isinstance(rn, int):
                rid = str(d.get('row_id', '')).split(':')[-1]
                rn = int(rid) if rid.isdigit() else None
            if isinstance(rn, int):
                d['_file'] = rel
                out[rn] = d
    # 1) canonical gap answers file (same convention as countries)
    ans = ROOT / 'docs/competition_research/gap_answers/2627'
    if ans.is_dir():
        for path in sorted(ans.glob('*.txt')):
            try:
                read_lines(path.read_text(encoding='utf-8-sig').splitlines(),
                           str(path.relative_to(ROOT)).replace('\\', '/'))
            except OSError:
                pass
    # 2) updated LOG gap file (if user pasted JSON answers there, latest wins)
    base = ROOT / 'diagnostica/LOG/LACUNE'
    if base.is_dir():
        for path in sorted(base.glob('*/LACUNE_COMPETIZIONI.txt')):
            try:
                read_lines(path.read_text(encoding='utf-8-sig').splitlines(),
                           str(path.relative_to(ROOT)).replace('\\', '/'))
            except OSError:
                pass
    _INTL_ANSWERS = out
    return out


_CE_DEFS = None


def _ce_definitions():
    global _CE_DEFS
    if _CE_DEFS is None:
        try:
            doc = json.loads((ROOT / 'data_json/worlds/2627/competitions/ce_competitions.json').read_text(encoding='utf-8'))
            _CE_DEFS = doc.get('competitions') or []
        except (OSError, ValueError):
            _CE_DEFS = []
    return _CE_DEFS


def _qualifier_rules(iso, keyword):
    """Existing register_only country qualifier definitions (same compiler
    ecosystem) whose next_entrants rules carry the association routes."""
    out = []
    exact = iso.upper() + ' ' + keyword.upper()
    for d in sorted(_ce_definitions(), key=lambda x: x.get('id') or 0):
        nm = (d.get('name') or '').upper()
        if not d.get('register_only'):
            continue
        if not (nm.startswith(iso.upper() + ' ') and keyword in nm):
            continue
        rules = d.get('next_entrants') or []
        if isinstance(rules, list) and rules:
            out.append((d.get('id'), nm, [dict(r) for r in rules if isinstance(r, dict)]))
    ex = [x for x in out if x[1] == exact]
    return ex if ex else out


def _rule_places(rule, produced):
    if not isinstance(rule, dict):
        return 0
    if isinstance(rule.get('fill_to'), int):
        return max(0, rule['fill_to'] - produced)
    if isinstance(rule.get('from'), int) and isinstance(rule.get('to'), int) and rule['to'] >= rule['from']:
        return rule['to'] - rule['from'] + 1
    return 1


def _assign_phases(rules, slots):
    """Split/copy association rules so each entrant slot gets its CE join_phase.
    Only splits rules that genuinely span a phase boundary (LEAGUE_RANK ranges
    or fill_to rules); every original field is preserved."""
    out = []
    produced = 0
    for r in rules:
        cap = _rule_places(r, produced)
        if cap <= 0:
            continue
        segs = []
        pos = 0
        while pos < cap:
            if produced + pos >= len(slots):
                break
            ph = slots[produced + pos]
            n = 0
            while pos + n < cap and produced + pos + n < len(slots) and slots[produced + pos + n] == ph:
                n += 1
            if n == 0:
                break
            segs.append((ph, pos, n))
            pos += n
        for ph, off, cnt in segs:
            nr = dict(r)
            nr['join_phase'] = ph
            if isinstance(r.get('fill_to'), int):
                nr['fill_to'] = produced + off + cnt
            elif isinstance(r.get('from'), int) and isinstance(r.get('to'), int) and r['to'] >= r['from']:
                nr['from'] = r['from'] + off
                nr['to'] = r['from'] + off + cnt - 1
            out.append(nr)
        produced += pos
    return out, produced


def _country_qual_context(iso):
    """Domestic league/cup CE identities usable to translate answer routes."""
    try:
        d = json.loads((ROOT / 'docs/competition_research/structures/2627' / (iso.upper() + '.json')).read_text(encoding='utf-8-sig'))
        lg = d['parts']['leagues.json']
        leagues = lg['leagues'] if isinstance(lg, dict) else lg
        comp = leagues[0]['comp']
        cn = int(comp['team_number']); cid = int(comp['comp_id'])
        lid = ((cn + 1) << 24) | (cid << 16) | (1 << 8) | 1
    except (OSError, ValueError, KeyError, IndexError, TypeError):
        return None
    cups = []
    for c in _ce_definitions():
        if c.get('country') == cn and isinstance(c.get('id'), int) and c.get('name'):
            nm = (c.get('name') or '').upper()
            if 'COPA' in nm or 'CUP' in nm:
                cups.append((c['id'], nm))
    return {'country': cn, 'league': lid, 'cups': cups}


def _plain_route_rule(iso, text, phase):
    """Generic translator of an unambiguous answer route to one CE rule.
    Complex/mixed/conditional routes return None (reported as conversion gap)."""
    import re
    ctx = _country_qual_context(iso)
    if not ctx:
        return None
    up = str(text).upper().strip()
    if not up or ' + ' in up or ' OR ' in up or ' AND ' in up:
        return None
    # explicit domestic cup (match all significant name words of a CE cup def)
    for cid, cname in ctx['cups']:
        toks = [w for w in re.findall(r'[A-Z0-9]+', cname)
                if w not in ('COPA', 'CUP', 'DE', 'DEL', 'LA', 'THE', 'LIGA', 'LEAGUE', 'PRIMERA', 'DIVISION')]
        if toks and all(w in up for w in toks):
            if 'RUNNER-UP' in up or 'RUNNER UP' in up:
                return {'source': 'CUP_RUNNER_UP', 'competition': cid, 'season_offset': 1, 'join_phase': phase}
            if 'WINNER' in up or 'CHAMPION' in up:
                return {'source': 'CUP_WINNER', 'competition': cid, 'season_offset': 1, 'join_phase': phase}
            return None
    part = up.split(' / ')[0]
    # separate short tournaments are not the annual league table
    if any(w in part for w in ('APERTURA', 'CLAUSURA', 'INTERMEDIO', 'ABSOLUTO')):
        return None
    # "non-finalist", "best ...", "next N" etc are not plain league ranks
    if any(w in part for w in ('NON-FINALIST', 'BEST ', 'NEXT ', ' NON-', 'POSITION ')) or 'NON ' in part:
        return None
    rng = re.search(r'\b(\d+)(?:ST|ND|RD|TH)?\s*(?:TO|-|\u2013)\s*(\d+)(?:ST|ND|RD|TH)\b', part)
    if not rng:
        rng = re.search(r'\bPOSITIONS?\s*(\d+)\s*(?:-|\u2013)\s*(\d+)\b', part)
    if rng:
        lo, hi = int(rng.group(1)), int(rng.group(2))
        if 1 <= lo <= hi <= 64:
            return {'source': 'LEAGUE_RANK', 'competition': ctx['league'], 'season_offset': 1,
                    'from': lo, 'to': hi, 'join_phase': phase}
        return None
    n = re.search(r'\b(\d+)(?:ST|ND|RD|TH)\b', part)
    if n:
        k = int(n.group(1))
        if 1 <= k <= 64:
            return {'source': 'LEAGUE_RANK', 'competition': ctx['league'], 'season_offset': 1,
                    'from': k, 'to': k, 'join_phase': phase}
        return None
    if 'CHAMPION' in part:
        return {'source': 'LEAGUE_RANK', 'competition': ctx['league'], 'season_offset': 1,
                'from': 1, 'to': 1, 'join_phase': phase}
    if 'RUNNER-UP' in part or 'RUNNER UP' in part:
        return {'source': 'LEAGUE_RANK', 'competition': ctx['league'], 'season_offset': 1,
                'from': 2, 'to': 2, 'join_phase': phase}
    return None


def _find_cup_id(ctx, body_upper):
    import re
    for cid, cname in ctx.get('cups', []):
        toks = [w for w in re.findall(r'[A-Z0-9]+', cname)
                if w not in ('COPA', 'CUP', 'DE', 'DEL', 'LA', 'THE', 'LIGA', 'LEAGUE', 'PRIMERA', 'DIVISION')]
        if not toks: continue
        if all(w in body_upper for w in toks):
            return cid
    return None


def _find_answer_text_hint(ans, *needles):
    stack = [ans]
    seen = 0
    while stack and seen < 200:
        x = stack.pop(); seen += 1
        if isinstance(x, dict):
            stack.extend(x.values())
        elif isinstance(x, list):
            stack.extend(x)
        elif isinstance(x, str):
            up = x.upper()
            if all(n.upper() in up for n in needles):
                return x
    return None


def _pattern_slot_rules(iso, target, slot_texts, slots, clar_hint=None):
    """Translate the remaining approved route patterns (short tournaments,
    annual/interim table fill skipping Libertadores entrants, cup+annual
    fallback) using the existing CE domestic definitions. Returns None when
    every slot cannot be mapped exactly."""
    import re
    ctx = _country_qual_context(iso)
    if not ctx: return None
    defs = [c for c in _ce_definitions() if c.get('country') == ctx['country']]
    claus = None
    for c in defs:
        nm = (c.get('name') or '').upper()
        if 'CLAUSURA' in nm and isinstance(c.get('id'), int):
            claus = c['id']; break
    if claus is None:
        for c in defs:
            if 'ANNUAL' in [str(k).upper() for k in c.keys()] and isinstance(c.get('id'), int):
                claus = c['id']; break
    if not slot_texts or not slots: return None
    LIB_ID = 13107458
    def body_of(text):
        return str(text).split(':', 1)[-1].strip()
    # single mixed string describing all remaining places (Sudamericana PRE)
    if len(slot_texts) == 1 and len(slots) > 1:
        body = body_of(slot_texts[0]); bu = body.upper(); ph = slots[0]
        cup = _find_cup_id(ctx, bu)
        annual = ('TABLA' in bu or 'ACUMULADA' in bu or 'ANUAL' in bu)
        if annual and 'RUNNER-UP' in bu and 'NEXT' in bu and not cup:
            if claus is None: return None
            return [{'source': 'CUP_RUNNER_UP', 'competition': ctx['league'], 'season_offset': 1, 'join_phase': ph, 'skip_qualified': True},
                    {'source': 'CUP_RUNNER_UP', 'competition': claus, 'season_offset': 1, 'join_phase': ph, 'skip_qualified': True},
                    {'source': 'INTERIM_RANK', 'competition': claus, 'season_offset': 1,
                     'fill_to': len(slots), 'not_members_of': [LIB_ID], 'join_phase': ph}]
        if annual and 'NEXT' in bu and not cup:
            if claus is None: return None
            return [{'source': 'INTERIM_RANK', 'competition': claus, 'season_offset': 1,
                     'fill_to': len(slots), 'not_members_of': [LIB_ID], 'join_phase': ph}]
        if annual and 'NEXT' in bu and cup and ' + ' in bu:
            if claus is None: return None
            return [{'source': 'CUP_WINNER', 'competition': cup, 'season_offset': 1, 'join_phase': ph,
                     'unless_blocked': True},
                    {'source': 'INTERIM_RANK', 'competition': claus, 'season_offset': 1,
                     'fill_to': len(slots), 'not_members_of': [LIB_ID], 'join_phase': ph}]
        # league rank range + domestic cup runner-up (or next league rank):
        # e.g. "Liga 4th to 6th + Copa Chile runner-up or Liga 7th".
        if cup and ('RUNNER-UP' in bu or 'RUNNER UP' in bu) and ' OR ' in bu:
            mm = re.search(r'(\d+)(?:ST|ND|RD|TH)?\s*(?:TO|-|\u2013)\s*(\d+)(?:ST|ND|RD|TH)?', bu)
            if mm:
                lo, hi = int(mm.group(1)), int(mm.group(2))
                if 1 <= lo <= hi <= 64 and (hi - lo + 1) + 1 == len(slots):
                    return [
                        {'source': 'LEAGUE_RANK', 'competition': ctx['league'], 'season_offset': 1,
                         'from': lo, 'to': hi, 'not_members_of': [LIB_ID], 'join_phase': ph},
                        {'source': 'CUP_RUNNER_UP', 'competition': cup, 'season_offset': 1,
                         'skip_qualified': True, 'join_phase': ph},
                        {'source': 'LEAGUE_RANK', 'competition': ctx['league'], 'season_offset': 1,
                         'from': hi + 1, 'to': hi + 1, 'fill_to': len(slots),
                         'not_members_of': [LIB_ID], 'join_phase': ph},
                    ]
        # split final standings: a non-Libertadores rank range of the final
        # group plus the next group's top places with displacement, described
        # by the approved answer clarification (e.g. 4th-6th + second group).
        if 'NON-LIBERTADORES' in bu and ('FINAL' in bu or 'HEXAGONAL' in bu or 'GRUPO' in bu):
            hint = str(clar_hint or '').upper()
            mm = re.search(r'(\d+)(?:ST|ND|RD|TH)\s*(?:TO|-|\u2013)\s*(\d+)(?:ST|ND|RD|TH)\s*NON-LIBERTADORES', hint)
            if mm and 'DISPLAC' in hint:
                lo, hi = int(mm.group(1)), int(mm.group(2))
                if 1 <= lo <= hi <= 64 and (hi - lo + 1) + 1 == len(slots):
                    return [
                        {'source': 'LEAGUE_RANK', 'competition': ctx['league'], 'season_offset': 1,
                         'from': lo, 'to': hi, 'not_members_of': [LIB_ID], 'join_phase': ph},
                        {'source': 'LEAGUE_RANK', 'competition': ctx['league'], 'season_offset': 1,
                         'from': hi + 1, 'to': hi + 1, 'reallocate': True,
                         'not_members_of': [LIB_ID], 'join_phase': ph},
                    ]
        return None
    if len(slot_texts) != len(slots): return None
    rules = []
    k = 0
    for text, ph in zip(slot_texts, slots):
        bu = body_of(text).upper()
        cup = _find_cup_id(ctx, bu)
        rule = None
        if cup and ' OR ' not in bu and ' + ' not in bu:
            if 'RUNNER-UP' in bu or 'RUNNER UP' in bu:
                rule = {'source': 'CUP_RUNNER_UP', 'competition': cup, 'season_offset': 1, 'join_phase': ph}
            elif 'WINNER' in bu or 'CHAMPION' in bu:
                rule = {'source': 'CUP_WINNER', 'competition': cup, 'season_offset': 1, 'join_phase': ph}
        elif cup and ' OR ' in bu and ('TABLA' in bu or 'ANUAL' in bu or 'ACUMULADA' in bu):
            if claus is None: return None
            rules.append({'source': 'CUP_WINNER', 'competition': cup, 'season_offset': 1,
                          'join_phase': ph, 'skip_qualified': True, 'unless_blocked': True})
            rules.append({'source': 'INTERIM_RANK', 'competition': claus, 'season_offset': 1,
                          'fill_to': k + 1, 'join_phase': ph})
            k += 1
            continue
        elif 'APERTURA' in bu and 'CHAMPION' in bu:
            rule = {'source': 'LEAGUE_RANK', 'competition': ctx['league'], 'season_offset': 1,
                    'from': 1, 'to': 1, 'join_phase': ph}
        elif 'CLAUSURA' in bu or 'CAMPEONATO URUGUAYO' in bu or 'ABSOLUTO' in bu:
            if claus is None: return None
            if 'RUNNER-UP' in bu or 'RUNNER UP' in bu or 'VICE' in bu:
                rule = {'source': 'CUP_RUNNER_UP', 'competition': claus, 'season_offset': 1, 'join_phase': ph}
            elif 'CHAMPION' in bu:
                rule = {'source': 'CUP_WINNER', 'competition': claus, 'season_offset': 1, 'join_phase': ph}
        elif ('TABLA' in bu or 'ACUMULADA' in bu or 'ANUAL' in bu) and ('NON-CHAMPION' in bu or 'NON-FINALIST' in bu):
            if claus is None: return None
            rule = {'source': 'INTERIM_RANK', 'competition': claus, 'season_offset': 1,
                    'fill_to': k + 1, 'join_phase': ph}
        if rule is None: return None
        rules.append(rule); k += 1
    # double short-champion (PAR): if the second champion is already qualified,
    # the best eligible annual non-champion takes the second group berth.
    if target == 'LIBERTADORES' and len(rules) >= 3 and rules[0].get('source') == 'LEAGUE_RANK' \
            and rules[1].get('source') == 'CUP_WINNER' and rules[0].get('join_phase') == rules[1].get('join_phase'):
        rules[1] = dict(rules[1], skip_qualified=True)
        rules.insert(2, {'source': 'INTERIM_RANK', 'competition': rules[1]['competition'],
                         'season_offset': 1, 'fill_to': 2, 'join_phase': rules[1]['join_phase']})
    if target == 'LIBERTADORES' and rules and rules[-1].get('source') == 'CUP_WINNER' and claus is not None:
        last = dict(rules[-1], skip_qualified=True)
        rules[-1] = last
        rules.append({'source': 'INTERIM_RANK', 'competition': claus, 'season_offset': 1,
                      'fill_to': len(slots), 'join_phase': last.get('join_phase')})
    # 23/12/2026: a cup winner already qualified through the league gives the place to the next club of the
    # annual table (rule used for every CONMEBOL cup: the loser of the cup final does NOT take the place). Only
    # where an annual-table rule follows the cup winner directly (the chain that already scrolls).
    if target in ('LIBERTADORES', 'SUDAMERICANA'):
        for i in range(len(rules) - 1):
            if rules[i].get('source') == 'CUP_WINNER' and not rules[i].get('skip_qualified') \
                    and rules[i + 1].get('source') == 'INTERIM_RANK' and rules[i + 1].get('fill_to'):
                rules[i] = dict(rules[i], skip_qualified=True)
    return rules


def _plain_slot_rules(iso, slot_texts, slots):
    """Only if every slot text maps to exactly one plain rule (no invention)."""
    if not slot_texts or not slots:
        return None
    if len(slot_texts) == 1 and len(slots) > 1 and len(set(slots)) == 1:
        r = _plain_route_rule(iso, slot_texts[0], slots[0])
        if isinstance(r, dict) and isinstance(r.get('from'), int) and isinstance(r.get('to'), int) and r['to'] - r['from'] + 1 == len(slots):
            return [r]
        return None
    if len(slot_texts) != len(slots):
        return None
    out = []
    for text, ph in zip(slot_texts, slots):
        r = _plain_route_rule(iso, text, ph)
        if not isinstance(r, dict):
            return None
        out.append(r)
    return out


def _answer_next_entrants(rid, ans, meta):
    """Build CE next_entrants routes from answers + existing country qualifier
    definitions; never invents routes where the CE/imported source is missing."""
    rules_out = []
    gaps = []
    names = [m['name'].upper() for m in meta]
    def pidx(tok):
        for i, n in enumerate(names):
            if n == tok or tok in n:
                return i
        return None
    qual = ans.get('qualification') if isinstance(ans, dict) else None
    if not isinstance(qual, dict):
        return None, []
    if rid == 425:
        # Leg 1 host is the Sudamericana champion, leg 2 the Libertadores champion.
        rules_out = [
            {'source': 'CUP_WINNER', 'competition_ref': '2627:GLOBAL_2627:424', 'join_phase': 0},
            {'source': 'CUP_WINNER', 'competition_ref': '2627:GLOBAL_2627:321', 'join_phase': 0},
        ]
        return rules_out, gaps
    routes = qual.get('quotas_and_domestic_routes')
    if not isinstance(routes, dict):
        return None, gaps
    target = 'LIBERTADORES' if rid in (321, 423) else 'SUDAMERICANA'
    group_idx = pidx('GROUP')
    if group_idx is None:
        group_idx = 1 if target == 'SUDAMERICANA' else 3
    def _shift_fill(rules, off):
        if not off:
            return rules
        out = []
        for r in rules:
            r = dict(r)
            if isinstance(r.get('fill_to'), int) and r['fill_to'] > 0:
                r['fill_to'] += off
            out.append(r)
        return out
    country_offset = 0
    for iso, info in routes.items():
        if not isinstance(iso, str) or not isinstance(info, dict):
            continue
        total = info.get('total') if isinstance(info.get('total'), int) else 0
        slot_texts = info.get('slots') if isinstance(info.get('slots'), list) else []
        slots = []
        if target == 'LIBERTADORES':
            q2 = pidx('Q2')
            q1 = pidx('Q1')
            for st in slot_texts:
                su = str(st).upper()
                if su.startswith('GROUP'):
                    slots.append(group_idx)
                elif su.startswith('Q2'):
                    slots.append(q2 if q2 is not None else 1)
                elif su.startswith('Q1'):
                    slots.append(q1 if q1 is not None else 0)
            if len(slots) < total:
                slots += [group_idx] * (total - len(slots))
        else:
            for st in slot_texts:
                su = str(st).upper()
                if su.startswith('GROUP'):
                    slots.append(group_idx)
                elif su.startswith('PRE'):
                    pre = pidx('PRE')
                    slots.append(pre if pre is not None else 0)
            if len(slots) < total:
                first_phase = slots[0] if slots else (group_idx if iso in ('ARG', 'BRA') else (pidx('PRE') or 0))
                slots += [first_phase] * (total - len(slots))
        qdefs = _qualifier_rules(iso, target)
        plain = _plain_slot_rules(iso, slot_texts, slots)
        # A register wrapper that only copies LEAGUE_MEMBERS of another
        # register definition hides the per-slot rules; the answer's exact
        # per-slot routes are the direct translation in that case.
        wrapper = bool(qdefs) and any(
            r.get('source') == 'LEAGUE_MEMBERS'
            for _did, _nm, rs in qdefs for r in rs)
        ctx_cups = (_country_qual_context(iso) or {}).get('cups') or []
        cup_named = any(
            all(w in ' '.join(str(x) for x in slot_texts).upper() for w in
                [t for t in __import__('re').findall(r'[A-Z0-9]+', cname)
                 if t not in ('COPA', 'CUP', 'DE', 'DEL', 'LA', 'THE', 'LIGA', 'LEAGUE', 'PRIMERA', 'DIVISION')])
            for _cid, cname in ctx_cups
            if [t for t in __import__('re').findall(r'[A-Z0-9]+', cname)
                if t not in ('COPA', 'CUP', 'DE', 'DEL', 'LA', 'THE', 'LIGA', 'LEAGUE', 'PRIMERA', 'DIVISION')])
        if plain:
            # Approved answer routes may overlap (e.g. cup winner also in the
            # league places): pass a duplicate slot to the next best league club.
            simple = []
            for r in plain:
                r = dict(r)
                if r.get('source') in ('LEAGUE_RANK', 'CUP_WINNER'):
                    r['reallocate'] = True
                simple.append(r)
            rules_out.extend(_shift_fill(simple, country_offset))
            country_offset += len(slots)
            continue
        clar_hint = _find_answer_text_hint(ans, 'NON-LIBERTADORES', 'DISPLAC')
        pat = _pattern_slot_rules(iso, target, slot_texts, slots, clar_hint=clar_hint)
        if pat:
            rules_out.extend(_shift_fill(pat, country_offset))
            country_offset += len(slots)
            continue
        if not qdefs:
            if iso == 'ECU' and target == 'SUDAMERICANA':
                gaps.append('MODULE_UNSUPPORTED: ECU Sudamericana rules confirmed (Primer Hexagonal 4th-6th non-Libertadores + Fase Final Grupo 2 top 2 with displacement; seeding ECU1-4; PRE intra-association open draw, better seed hosts leg 2); needs CE domestic phase/rank selector for LigaPro Hexagonal/Fase Final groups')
            else:
                gaps.append('CONVERSION: %s answer routes present (%s) and dossier rules present; CE route mapping/conflict resolution needed for %s' % (
                    iso, ' | '.join(str(x) for x in slot_texts)[:240], target.title()))
            continue
        combined = []
        for _did, _nm, rs in qdefs:
            combined.extend(rs)
        assigned = None
        if iso == 'COL' and target == 'LIBERTADORES' and len(combined) == 3 and len(slots) == 4 \
                and combined[0].get('source') == 'CUP_WINNER' and combined[1].get('source') == 'CUP_WINNER' \
                and combined[2].get('source') == 'INTERIM_RANK' and combined[2].get('fill_to') == 4 \
                and slots[2] == slots[3]:
            # If the same club wins Apertura and Finalizacion, the free group
            # berth is completed by the next annual-rank club (after_duplicate),
            # not by an extra Q2 club.
            assigned = [
                {k: v for k, v in dict(combined[0], join_phase=slots[0]).items() if k != 'only_members_of'},
                {k: v for k, v in dict(combined[1], join_phase=slots[1], skip_qualified=True).items()
                 if k not in ('else_next', 'to', 'only_members_of')},
                dict(combined[2], join_phase=slots[1], fill_to=2, after_duplicate=True),
                dict(combined[2], join_phase=slots[2], fill_to=4),
            ]
            produced = 4
        if assigned is None:
            assigned, produced = _assign_phases(combined, slots)
        rules_out.extend(_shift_fill(assigned, country_offset))
        country_offset += len(slots)
        if produced != len(slots):
            gaps.append('qualification: %s routes produce %d slots vs expected %d (country qualifier definitions/order need verification)' % (
                iso, produced, len(slots)))
    if rid in (321, 423):
        # Holders enter the group stage as extra group slots; if already
        # qualified, the slot goes to the next best unqualified club of the
        # holder's same-association top league (previous season table).
        rules_out.append({'source': 'CUP_WINNER', 'competition': 'SELF', 'join_phase': group_idx,
                          'reallocate_same_association': True})
        rules_out.append({'source': 'CUP_WINNER', 'competition_ref': '2627:GLOBAL_2627:424', 'join_phase': group_idx,
                          'reallocate_same_association': True})
        rules_out.append({'source': 'SAME_ASSOCIATION_LEAGUE', 'join_phase': group_idx})
    if rid == 424:
        # A club already playing the same season's Libertadores cannot also be
        # drawn into Sudamericana: exclude Libertadores members from every route.
        for r in rules_out:
            if r.get('source') not in ('LEAGUE_RANK', 'INTERIM_RANK', 'CUP_WINNER', 'CUP_RUNNER_UP'):
                continue
            nm = r.get('not_members_of')
            nm = list(nm) if isinstance(nm, list) else []
            if 13107458 not in nm and len(nm) < 3:
                nm.append(13107458)
            r['not_members_of'] = nm
        # 4 Libertadores Q3 losers and 8 group thirds enter through phase cross_inputs
    return rules_out, gaps


def _exact_calendar_enrich(sec, meta, phase_names, cal):
    """Populate exact first-edition days/tie days/group days from the dossier's
    collected 2026 match/slot data (same dossier fields already used for
    participants/evidence). Returns remaining calendar gaps."""
    gaps = []
    if not isinstance(cal, dict) or not isinstance(cal.get('phases'), dict):
        return gaps
    def pidx(tok):
        tok = tok.upper()
        for i, n in enumerate(phase_names):
            if str(n).upper() == tok:
                return i
        if len(tok) > 1:
            for i, n in enumerate(phase_names):
                if tok in str(n).upper():
                    return i
        return None
    def setdays(pi, exact_days=None, tie_days=None, group_days=None, first_days=None):
        key = str(pi)
        e = cal['phases'].setdefault(key, {})
        if first_days is None and exact_days is not None:
            first_days = exact_days
        if first_days:
            e.setdefault('window', {'first': _md(min(first_days)), 'last': _md(max(first_days)),
                                    'weekdays': _weekdays_from_dates(first_days)})
            if not tie_days:
                e['first_edition_days'] = first_days
        if tie_days:
            e.pop('first_edition_days', None)
            e['first_edition_tie_days'] = tie_days
        if group_days:
            e['first_edition_group_days'] = group_days
    # Libertadores: cutoff preliminary ties / matches / octavos + postStart slots
    cut = sec.get('cutoff') if isinstance(sec.get('cutoff'), dict) else None
    if cut:
        pties = cut.get('preliminaryTies') if isinstance(cut.get('preliminaryTies'), list) else []
        matches = cut.get('matches') if isinstance(cut.get('matches'), list) else []
        stages = {}
        for t in pties:
            if not isinstance(t, dict): continue
            pi = _label_to_phase(t.get('stage', ''), phase_names)
            ds = [x for x in (t.get('dates') or []) if isinstance(x, str)]
            if pi is not None and ds:
                stages.setdefault(pi, []).append(ds)
        for pi, dslist in stages.items():
            flat = [d for ds in dslist for d in ds]
            setdays(pi, exact_days=sorted(set(flat)), tie_days=flat)
        # group matchdays
        gi = pidx('GROUP')
        gorder = cut.get('groupDrawOrder') if isinstance(cut.get('groupDrawOrder'), dict) else {}
        if gi is not None and matches and gorder:
            id_group = {}
            for gname, ids in gorder.items():
                try: gidx = list(gorder.keys()).index(gname)
                except ValueError: gidx = len(id_group)
                for cid in ids: id_group[cid] = gidx
            rounds = {}
            for m in matches:
                st = str(m.get('stage', ''))
                if 'GROUP' not in st.upper(): continue
                import re
                mm = re.search(r'(\d+)', st)
                rn = int(mm.group(1)) if mm else None
                if rn is None: continue
                g = id_group.get(m.get('homeId'))
                if g is None: g = id_group.get(m.get('awayId'))
                if g is None: continue
                rounds.setdefault((g, rn), []).append(m.get('date'))
            if rounds:
                nrounds = max(r for _, r in rounds)
                ngroups = len(gorder)
                base = []
                for rn in range(1, nrounds + 1):
                    all_d = [d for (g, r), ds in rounds.items() if r == rn for d in ds if isinstance(d, str)]
                    base.append(min(all_d) if all_d else None)
                if all(base):
                    gd = []
                    ok = True
                    for g in range(ngroups):
                        rowd = []
                        for rn in range(1, nrounds + 1):
                            ds = [d for d in rounds.get((g, rn), []) if isinstance(d, str)]
                            if not ds: ok = False; break
                            rowd.append(min(ds))
                        gd.append(rowd)
                    if ok:
                        # offsets must stay within +-7 days of the round base
                        import datetime
                        offs_ok = True
                        for g in range(ngroups):
                            for rn in range(nrounds):
                                try:
                                    delta = (datetime.date.fromisoformat(gd[g][rn]) -
                                             datetime.date.fromisoformat(base[rn])).days
                                except ValueError:
                                    offs_ok = False; break
                                if delta < -7 or delta > 7: offs_ok = False; break
                            if not offs_ok: break
                        if offs_ok:
                            setdays(gi, exact_days=base, group_days=gd)
        # QF/SF slot dates in calendar.postStart
        calx = sec.get('calendar') if isinstance(sec.get('calendar'), dict) else None
        post = calx.get('postStart') if isinstance(calx, dict) else None
        if isinstance(post, dict):
            def _dates_of(obj, out):
                if isinstance(obj, dict):
                    for k, v in obj.items():
                        if isinstance(k, str) and len(k) == 10 and k[4] == '-' and k[7] == '-':
                            out.add(k)
                        _dates_of(v, out)
                elif isinstance(obj, list):
                    for v in obj:
                        if isinstance(v, str) and len(v) == 10 and v[4] == '-' and v[7] == '-':
                            out.add(v)
                        _dates_of(v, out)
            for tok in ('QF', 'SF'):
                pi = pidx(tok)
                if pi is None or tok not in post:
                    continue
                ds = set(); _dates_of(post[tok], ds)
                if ds:
                    setdays(pi, exact_days=sorted(ds))
                # tie days from the official slot-date counts (chronological legs)
                node = post[tok]
                rsd = node.get('referenceSlotDates') if isinstance(node, dict) else None
                if isinstance(rsd, dict):
                    def _expand(d):
                        if not isinstance(d, dict): return []
                        out = []
                        for dt, cnt in sorted(d.items()):
                            if isinstance(dt, str) and isinstance(cnt, int) and cnt > 0:
                                out += [dt] * cnt
                        return out
                    leg1 = _expand(rsd.get('ida')) or _expand(rsd.get('originalIda'))
                    leg2 = _expand(rsd.get('vuelta')) or _expand(rsd.get('originalVuelta'))
                    # QF/SF dossier also stores revised slot dates under revisedIda/revisedVuelta
                    if isinstance(node, dict):
                        legs = None
                        if tok == 'SF' and isinstance(node.get('revisedIda'), list) and isinstance(node.get('revisedVuelta'), list):
                            legs = (list(node['revisedIda']), list(node['revisedVuelta']))
                        if legs and len(legs[0]) == len(legs[1]) and len(legs[0]) > 0 and all(isinstance(x, str) for x in legs[0] + legs[1]):
                            leg1, leg2 = legs
                    if leg1 and leg2 and len(leg1) == len(leg2):
                        td = []
                        for a, b in zip(leg1, leg2):
                            td += [a, b]
                        ce = cal['phases'].setdefault(str(pi), {})
                        ce.pop('first_edition_days', None)
                        ce['first_edition_tie_days'] = td
        # R16 from octavos or postStart R16 positions
        r16 = pidx('R16')
        if r16 is not None:
            octv = cut.get('octavos') if isinstance(cut.get('octavos'), list) else []
            rows = []
            for idx, o in enumerate(octv, 1):
                if isinstance(o, dict) and isinstance(o.get('referenceDates'), list):
                    rows.append((o.get('displayPosition', idx), [d for d in o['referenceDates'] if isinstance(d, str)]))
            if rows:
                rows.sort(key=lambda x: x[0])
                flat = [d for _, ds in rows for d in ds]
                setdays(r16, exact_days=sorted(set(flat)), tie_days=flat)
    # Sudamericana research structures
    rs = sec.get('research20261210') if isinstance(sec.get('research20261210'), dict) else None
    if rs:
        pre = pidx('PRE')
        if pre is not None and isinstance(rs.get('preliminary'), list):
            rows = []
            for t in rs['preliminary']:
                if isinstance(t, dict) and isinstance(t.get('date'), str):
                    rows.append((t.get('tie', len(rows) + 1), t['date']))
            if rows:
                rows.sort(key=lambda x: x[0])
                flat = [d for _, d in rows]
                setdays(pre, exact_days=sorted(set(flat)), tie_days=flat)
        gi = pidx('GROUP')
        gm = rs.get('groupMatches') if isinstance(rs.get('groupMatches'), list) else []
        if gi is not None and gm:
            groups = sorted({m.get('group') for m in gm if isinstance(m, dict) and m.get('group')})
            rounds = {}
            for m in gm:
                if not isinstance(m, dict): continue
                try: g = groups.index(m.get('group'))
                except ValueError: continue
                rn = m.get('round')
                if isinstance(rn, int) and isinstance(m.get('date'), str):
                    rounds.setdefault((g, rn), []).append(m['date'])
            if rounds and groups:
                nrounds = max(r for _, r in rounds)
                base = []
                for rn in range(1, nrounds + 1):
                    all_d = [d for (g, r), ds in rounds.items() if r == rn for d in ds]
                    base.append(min(all_d) if all_d else None)
                import datetime
                if all(base):
                    gd = []; ok = True
                    for g in range(len(groups)):
                        rowd = []
                        for rn in range(1, nrounds + 1):
                            ds = rounds.get((g, rn), [])
                            if not ds: ok = False; break
                            rowd.append(min(ds))
                        gd.append(rowd)
                    if ok:
                        for g in range(len(groups)):
                            for rn in range(nrounds):
                                delta = (datetime.date.fromisoformat(gd[g][rn]) -
                                         datetime.date.fromisoformat(base[rn])).days
                                if delta < -7 or delta > 7: ok = False; break
                            if not ok: break
                    if ok:
                        setdays(gi, exact_days=base, group_days=gd)
        # preStartDraw playoffs -> PO
        po = pidx('PO')
        draw = rs.get('preStartDraw') if isinstance(rs.get('preStartDraw'), dict) else None
        if po is not None and draw and isinstance(draw.get('playoffs'), list):
            flat = []
            for t in draw['playoffs']:
                if isinstance(t, dict) and isinstance(t.get('dates'), list):
                    flat.extend(d for d in t['dates'] if isinstance(d, str))
            if flat:
                setdays(po, exact_days=sorted(set(flat)), tie_days=flat)
    b = sec.get('regulationAndCalendarAudit20261210', {}).get('bracket') if isinstance(sec.get('regulationAndCalendarAudit20261210'), dict) else None
    if isinstance(b, dict):
        r16 = pidx('R16')
        if r16 is not None and isinstance(b.get('r16'), list):
            rows = []
            for o in b['r16']:
                if isinstance(o, dict) and isinstance(o.get('referenceDates'), list):
                    rows.append((o.get('position', len(rows) + 1), [d for d in o['referenceDates'] if isinstance(d, str)]))
            rows.sort(key=lambda x: x[0])
            flat = [d for _, ds in rows for d in ds]
            if flat: setdays(r16, exact_days=sorted(set(flat)), tie_days=flat)
        for token, key in (('QF', 'qf'), ('SF', 'sf')):
            pi = pidx(token)
            if pi is not None and isinstance(b.get(key), list):
                rows = []
                for idx, o in enumerate(b[key], 1):
                    if isinstance(o, dict) and isinstance(o.get('dates'), list):
                        rows.append((idx, [d for d in o['dates'] if isinstance(d, str)]))
                flat = [d for _, ds in rows for d in ds]
                if flat:
                    setdays(pi, exact_days=sorted(set(flat)), tie_days=flat)
        fi = pidx('F')
        if fi is not None and isinstance(b.get('final'), dict) and isinstance(b['final'].get('date'), str):
            setdays(fi, exact_days=[b['final']['date']])
        if fi is None:
            for i, m in enumerate(meta):
                if m.get('name', '').upper() in ('F', 'FINAL') and isinstance(b.get('final'), dict) and isinstance(b['final'].get('date'), str):
                    setdays(i, exact_days=[b['final']['date']])
    # remaining gaps: phases without exact days
    for i, m in enumerate(meta):
        e = cal['phases'].get(str(i))
        has_exact = isinstance(e, dict) and any(e.get(k) for k in ('first_edition_days', 'first_edition_tie_days', 'first_edition_group_days'))
        if not has_exact:
            gaps.append('calendar: phase %s (%s) exact first-edition days not found in collected dossier dates' % (i + 1, m.get('name')))
        elif not e.get('first_edition_tie_days') and not e.get('first_edition_group_days') and m.get('kind') == 'KNOCKOUT' and (m.get('matches') or 0) > 1:
            gaps.append('calendar: phase %s (%s) window/days only; tie-by-tie pairing days not fully specified' % (i + 1, m.get('name')))
    return gaps


def _dossier_history(sec, rid, meta, phase_names):
    """Project the collected 2026 pre-START match ledger into CE historical
    club_start entries (KO) and table_start_history (groups), with the real
    first-edition pairs/seeds. No future results are included."""
    import re
    if rid not in (321, 423, 424):
        return None, {}, []
    clubs = (dossier_club_keys(sec) or {}).get('clubs') or {}
    gaps = []
    hist = []
    first_pairs = {}
    table = None
    names = [str(n).upper() for n in phase_names]
    def pidx(tok):
        for i, n in enumerate(names):
            if n == tok: return i
        return None

    def club_of(lab):
        return clubs.get(lab)

    if rid in (321, 423):
        cut = sec.get('cutoff') if isinstance(sec.get('cutoff'), dict) else None
        if not cut:
            return None, {}, ['CONVERSION: Libertadores cutoff ledger missing']
        pties = cut.get('preliminaryTies') if isinstance(cut.get('preliminaryTies'), list) else []
        matches = cut.get('matches') if isinstance(cut.get('matches'), list) else []
        stages = [('Qualifying, Round 1', 'Q1'), ('Qualifying, Round 2', 'Q2'), ('Qualifying, Round 3', 'Q3')]
        stage_ties = {}
        stage_winners = {}
        for st, pname in stages:
            ties = [t for t in pties if isinstance(t, dict) and t.get('stage') == st]
            stage_ties[pname] = ties
            stage_winners[pname] = [t.get('winner') for t in ties]
        # seeds inside each qualifier pool
        q1_labels = [x for t in stage_ties['Q1'] for x in (t.get('ids') or [])]
        q1_seed = {lab: i + 1 for i, lab in enumerate(q1_labels)}
        q1_win_seed = {lab: i + 1 for i, lab in enumerate(stage_winners['Q1']) if isinstance(lab, str)}
        q2_new = []
        for t in stage_ties['Q2']:
            for lab in (t.get('ids') or []):
                if lab not in q1_seed and lab not in q2_new:
                    q2_new.append(lab)
        base = len(q1_win_seed)
        q2_seed = dict(q1_win_seed)
        for i, lab in enumerate(q2_new):
            # CE first-edition entrant seeds include the earlier Q1 entrants
            # (join_phase 0) before the direct Q2 entrants (join_phase 1).
            q2_seed[lab] = len(q1_labels) + i + 1
        q2_win_seed = {lab: i + 1 for i, lab in enumerate(stage_winners['Q2']) if isinstance(lab, str)}
        # first_year_pairs by phase
        for pname, seedmap in (('Q1', q1_seed), ('Q2', q2_seed), ('Q3', q2_win_seed)):
            prs = []
            for t in stage_ties[pname]:
                ids = t.get('ids') or []
                if len(ids) == 2 and ids[0] in seedmap and ids[1] in seedmap:
                    prs.append([seedmap[ids[0]], seedmap[ids[1]]])
            if prs:
                first_pairs[pname] = prs
        # historical club_start entries
        for st, pname in stages:
            pi = pidx(pname)
            if pi is None: continue
            for ti, t in enumerate(stage_ties[pname], 1):
                ids = t.get('ids') or []
                ms = [m for m in matches if isinstance(m, dict) and m.get('stage') == st and
                      {m.get('homeId'), m.get('awayId')} == set(ids)]
                ms.sort(key=lambda m: m.get('date') or '')
                for li, m in enumerate(ms, 1):
                    h = club_of(m.get('homeId')); a = club_of(m.get('awayId'))
                    sc = m.get('score') if isinstance(m.get('score'), list) and len(m.get('score')) == 2 else None
                    if not h or not a or not sc:
                        gaps.append('CONVERSION: Libertadores %s tie %d leg %d unresolved club/score' % (pname, ti, li))
                        continue
                    e = {'club_start': True, 'year': 2026, 'phase': pi + 1, 'tie': ti, 'leg': li,
                         'date': m.get('date'), 'home': h, 'away': a,
                         'hg': int(sc[0]), 'ag': int(sc[1]), 'pre_start': True}
                    if isinstance(m.get('penalties'), list) and len(m['penalties']) == 2:
                        e['pens'] = [int(m['penalties'][0]), int(m['penalties'][1])]
                    elif li == len(ms) and isinstance(t.get('penalties'), list) and len(t['penalties']) == 2:
                        e['pens'] = [int(t['penalties'][0]), int(t['penalties'][1])]
                    hist.append(e)
        # group table_start_history
        gi = pidx('GROUP')
        gorder = cut.get('groupDrawOrder') if isinstance(cut.get('groupDrawOrder'), dict) else {}
        if gi is not None and gorder and matches:
            id_group = {}
            for gidx, (gname, ids) in enumerate(gorder.items()):
                for cid in ids: id_group[cid] = gidx
            groups = []
            ok = True
            for gidx, (gname, ids) in enumerate(gorder.items()):
                by_round = {}
                for m in matches:
                    if not isinstance(m, dict): continue
                    st = str(m.get('stage', ''))
                    if 'GROUP' not in st.upper(): continue
                    if id_group.get(m.get('homeId')) != gidx and id_group.get(m.get('awayId')) != gidx:
                        continue
                    mm = re.search(r'(\d+)', st)
                    if not mm: continue
                    rn = int(mm.group(1))
                    sc = m.get('score')
                    if not isinstance(sc, list) or len(sc) != 2: ok = False; break
                    h = club_of(m.get('homeId')); a = club_of(m.get('awayId'))
                    if not h or not a: ok = False; break
                    by_round.setdefault(rn, []).append({'round': rn, 'home': h, 'away': a,
                                                        'date': m.get('date'), 'hg': int(sc[0]), 'ag': int(sc[1])})
                if not ok: break
                fixtures = []
                for rn in sorted(by_round):
                    fixtures.extend(by_round[rn])
                if len(fixtures) != 12: ok = False; break
                groups.append({'prefix_rounds': 6, 'deductions': [], 'fixtures': fixtures})
            if ok and groups:
                table = {'phase': gi, 'cutoff': '2026-07-01', 'groups': groups}
            else:
                gaps.append('CONVERSION: Libertadores group ledger incomplete for table_start_history')
    else:  # Sudamericana 424
        rs = sec.get('research20261210') if isinstance(sec.get('research20261210'), dict) else None
        if not rs:
            return None, {}, ['CONVERSION: Sudamericana research ledger missing']
        pre = [t for t in (rs.get('preliminary') or []) if isinstance(t, dict)]
        pre.sort(key=lambda t: t.get('tie', 0))
        pre_labels = []
        for t in pre:
            pre_labels += [x for x in (t.get('home'), t.get('away')) if isinstance(x, str)]
        if pre_labels:
            first_pairs['PRE'] = [[2 * i + 1, 2 * i + 2] for i in range(len(pre_labels) // 2)]
        for t in pre:
            h = club_of(t.get('home')); a = club_of(t.get('away'))
            sc = t.get('score')
            if not h or not a or not isinstance(sc, list) or len(sc) != 2:
                gaps.append('CONVERSION: Sudamericana PRE tie %s unresolved' % t.get('tie'))
                continue
            e = {'club_start': True, 'year': 2026, 'phase': 1, 'tie': int(t.get('tie') or 0),
                 'date': t.get('date'), 'home': h, 'away': a,
                 'hg': int(sc[0]), 'ag': int(sc[1]), 'pre_start': True}
            if isinstance(t.get('pso'), list) and len(t['pso']) == 2:
                e['pens'] = [int(t['pso'][0]), int(t['pso'][1])]
            hist.append(e)
        gi = pidx('GROUP')
        gm = rs.get('groupMatches') if isinstance(rs.get('groupMatches'), list) else []
        if gi is not None and gm:
            groups = []
            ok = True
            gnames = sorted({m.get('group') for m in gm if isinstance(m, dict) and m.get('group')})
            for g in gnames:
                by_round = {}
                for m in gm:
                    if not isinstance(m, dict) or m.get('group') != g: continue
                    rn = m.get('round'); sc = m.get('score')
                    h = club_of(m.get('home')); a = club_of(m.get('away'))
                    if not isinstance(rn, int) or not isinstance(sc, list) or len(sc) != 2 or not h or not a:
                        ok = False; break
                    by_round.setdefault(rn, []).append({'round': rn, 'home': h, 'away': a,
                                                        'date': m.get('date'), 'hg': int(sc[0]), 'ag': int(sc[1])})
                if not ok: break
                fixtures = []
                for rn in sorted(by_round): fixtures.extend(by_round[rn])
                if len(fixtures) != 12: ok = False; break
                groups.append({'prefix_rounds': 6, 'deductions': [], 'fixtures': fixtures})
            if ok and groups:
                table = {'phase': gi, 'cutoff': '2026-07-01', 'groups': groups}
            else:
                gaps.append('CONVERSION: Sudamericana group ledger incomplete for table_start_history')
    if not hist and not table:
        return None, {}, gaps
    obj = {}
    if hist: obj['historical'] = hist
    if table: obj['table_start_history'] = table
    return obj, first_pairs, gaps


def _dossier_conversion(sec, rid=None):
    if not isinstance(sec, dict):
        return None
    fmt = _dossier_fmt(sec)
    ans_doc = _international_answers().get(int(rid)) if rid is not None else None
    if isinstance(ans_doc, dict) and ans_doc.get('status') == 'ALIAS_OF_321' and not isinstance(ans_doc.get('answers'), dict):
        canon = str(ans_doc.get('canonical_row', '')).split(':')[-1]
        if canon.isdigit():
            cand = _international_answers().get(int(canon))
            if isinstance(cand, dict) and isinstance(cand.get('answers'), dict):
                ans_doc = dict(cand, status='ALIAS_OF_321', canonical_row=ans_doc.get('canonical_row'))
    ans = ans_doc.get('answers') if isinstance(ans_doc, dict) and isinstance(ans_doc.get('answers'), dict) else None
    answers_used = bool(ans_doc)
    rules_list = []
    for k in ('closureAudit20261210', 'research20261210', 'regulationAndCalendarAudit20261210', 'referenceAudit20261210'):
        q = sec.get(k)
        if isinstance(q, dict):
            rules_list.append(q)
    rules_list.append(sec)
    for q in _dossier_collect_dicts(sec, {'rules', 'format', 'knockout'}, depth=3):
        if q not in rules_list:
            rules_list.append(q)
    if ans and isinstance(ans.get('format'), dict) and isinstance(ans['format'].get('table_points'), dict):
        tp = ans['format']['table_points']
        w, d, l = tp.get('win'), tp.get('draw'), tp.get('loss')
        if all(type(x) is int for x in (w, d, l)):
            rules_list.insert(0, {'points': [w, d, l]})
    val_fmt, fgaps, meta = _dossier_phase_convert(sec, fmt, rules_list)
    phase_names = [m['name'] for m in meta]
    values = {}
    gaps = {}
    if val_fmt:
        values['format'] = val_fmt
    match, mgap = dossier_rule_match(sec)
    if match:
        values['regulation'] = {'match': match}
    if mgap:
        gaps['regulation'] = [mgap]
    pv, pgaps = _dossier_participants(sec, fmt, meta, phase_names)
    if pv:
        values['participants'] = pv
    if pgaps:
        gaps['participants'] = pgaps
    cal, cgaps = _dossier_calendar_value(sec, meta, phase_names)
    if cal is None and meta and not (sec.get('referenceAudit20261210')):
        cal = {'phases': {}}
    if cal is not None:
        c_rem = _exact_calendar_enrich(sec, meta, phase_names, cal)
        if rid == 530:
            c_rem = [g for g in c_rem if 'exact first-edition days not found' not in g]
        values['calendar'] = cal
        cg = cgaps.get('calendar', []) if isinstance(cgaps, dict) else []
        # exact days replace "window only"/"no dates" generic gaps
        cg = [g for g in cg if 'no verified dates/window' not in g and 'window only from reference dates' not in g]
        gaps['calendar'] = cg + c_rem
    elif cgaps:
        gaps['calendar'] = cgaps.get('calendar', [])
    qgaps = _dossier_qualification_gaps(sec, fmt)
    # ---- apply answers (read only; never promotes matrix states) ----
    if ans:
        rega = ans.get('regulation') if isinstance(ans.get('regulation'), dict) else {}
        fa = ans.get('format') if isinstance(ans.get('format'), dict) else {}
        qual = ans.get('qualification') if isinstance(ans.get('qualification'), dict) else {}
        # regulation match limits / extra-time rules
        mm = values.get('regulation', {}).get('match')
        if mm is None and isinstance(rega.get('bench_max'), int) and isinstance(rega.get('subs_max'), int) and isinstance(rega.get('sub_windows'), int):
            mm = {'bench': rega['bench_max'], 'subs': rega['subs_max'], 'windows': rega['sub_windows']}
            if isinstance(rega.get('extra_time_sub'), int):
                mm['et_extra_subs'] = rega['extra_time_sub']
            values['regulation'] = {'match': mm}
            gaps.pop('regulation', None)
        elif isinstance(mm, dict):
            if 'et_extra_subs' not in mm and isinstance(rega.get('extra_time_sub'), int):
                if mm.get('subs', 0) + rega['extra_time_sub'] <= mm.get('bench', 99):
                    mm['et_extra_subs'] = rega['extra_time_sub']
        away = rega.get('knockout_away_goals') if isinstance(rega.get('knockout_away_goals'), bool) else None
        if isinstance(val_fmt, dict):
            for ph in val_fmt['phases']:
                nm = str(ph.get('name', '')).upper()
                if rid == 530 and nm == 'GROUP' and ph.get('kind') == 'TABLE':
                    # approved temporary publication: 10 CONMEBOL nations now,
                    # the 6 CONCACAF guest places are declared empty slots
                    # (each real club beats the missing opponent 3-0); the
                    # future Gold Cup qualifiers will replace them.
                    ph['uneven_groups'] = True
                    ph['empty_slots'] = 6
                if nm == 'GROUP' and rid == 424 and isinstance(fa.get('phase_GROUP'), dict):
                    if isinstance(fa['phase_GROUP'].get('split_advancement'), dict):
                        ph['qualify'] = 2
                    ph['cross_inputs'] = [{'competition': 13107458, 'phase': 3, 'kind': 'TIE_LOSER'}]
            for ph in val_fmt['phases']:
                nm = str(ph.get('name', '')).upper()
                if ph.get('kind') != 'KNOCKOUT' or not isinstance(ph.get('match'), dict):
                    continue
                m = ph['match']
                if isinstance(away, bool):
                    m['away_goals'] = int(away)
                is_third = 'THIRD' in nm
                is_final = (nm in ('F', 'FINAL') or 'FINAL' in nm) and not is_third
                tb = None
                if is_final:
                    tb = rega.get('knockout_tie_breaker_FINAL')
                    if not isinstance(tb, str) and isinstance(fa.get('phase_FINAL'), dict):
                        tb = fa['phase_FINAL'].get('tie_breaker')
                elif is_third:
                    tb = rega.get('knockout_tie_breaker_QF_SF_3RD')
                else:
                    for k in ('knockout_tie_breaker_Q1_to_SF', 'knockout_tie_breaker_PRE_to_SF', 'knockout_tie_breaker_QF_to_SF'):
                        if isinstance(rega.get(k), str):
                            tb = rega[k]; break
                if isinstance(tb, str):
                    tu = tb.upper()
                    if 'NO_EXTRA_TIME' in tu or 'DIRECT_NO_EXTRA' in tu or tu.startswith('PENALTIES'):
                        m['extra_time'] = 0
                        m['penalties'] = 1
                    elif 'EXTRA_TIME' in tu or 'EXTRA TIME' in tu:
                        m['extra_time'] = 1
                        if 'PENALT' in tu:
                            m['penalties'] = 1
                if nm == 'R16' and isinstance(fa.get('phase_R16'), dict):
                    ph.pop('missing', None)
                    ph['pairing'] = 'WINNERS_RUNNERS_DRAW'
                    ph['higher_home'] = 2
                    if fa['phase_R16'].get('allow_same_group') is True:
                        ph['allow_same_group'] = True
                    if rid == 424:
                        ph['qualifier_phases'] = [2, 3]
                        ph['qualifier_rank'] = 1
                if 'THIRD' not in nm and nm == 'PO' and rid == 424 and isinstance(fa.get('phase_PO'), dict):
                    ph.pop('missing', None)
                    ph['pairing'] = 'SEEDED'
                    ph['take_from'] = 9
                    ph['take_to'] = 16
                    ph['higher_home'] = 2
                    ph['cross_inputs'] = [{'competition': 13107458, 'phase': 4, 'kind': 'GROUP_RANK', 'rank': 3}]
                if nm == 'PRE' and isinstance(fa.get('phase_PRE'), dict):
                    fmt_next = str(fa['phase_PRE'].get('2027_onwards_format', '')).upper()
                    if 'TWO_LEGGED' in fmt_next or 'TWO-LEGGED' in fmt_next:
                        ph.pop('missing', None)
                        ph['match']['legs'] = 2
                        ph['first_edition_legs'] = 1
                        ph['higher_home'] = 2
                        ph['home_by'] = 'ENTRY_SEED'
                        fgaps = [g for g in fgaps if 'preliminary draw/hosting rule' not in g]
                        if str(fa['phase_PRE'].get('draw_rule', '')).upper().startswith('INTRA_ASSOCIATION'):
                            ph['draw_within_groups'] = True
                            ph['draw_by_association'] = True
                            fgaps = [g for g in fgaps if 'intra-association open draw' not in g]
        # clean resolved format gaps
        fgaps = [g for g in fgaps if not (
            (isinstance(fa.get('table_points'), dict) and 'table points' in g) or
            (('penalty rule not stated' in g or 'extra-time rule not stated' in g or 'away-goals rule not stated' in g) and (
                isinstance(rega.get('knockout_away_goals'), bool) or rega or fa.get('phase_FINAL') or fa.get('phase_R16'))))]
        if isinstance(fa.get('phase_R16'), dict):
            fgaps = [g for g in fgaps if 'exact winners/runners-up pairing' not in g]
        if isinstance(fa.get('phase_PO'), dict):
            fgaps = [g for g in fgaps if 'cross-competition entrants and rank pairing' not in g]
        if rid == 424 and isinstance(fa.get('phase_GROUP'), dict) and isinstance(fa.get('phase_GROUP'), dict):
            if isinstance(fa['phase_GROUP'].get('split_advancement'), dict):
                fgaps = [g for g in fgaps if 'split path not encoded' not in g]
            gaps['participants'] = [g for g in gaps.get('participants', [])
                                    if 'external entries from Libertadores joining PO' not in g]
        if ans_doc.get('status') == 'ALIAS_OF_321':
            pass
        if rid == 425:
            fgaps = [g for g in fgaps if 'Recopa phase: leg hosting' not in g and 'Recopa away-goals' not in g]
        if rid == 425 and isinstance(val_fmt, dict):
            for ph in val_fmt['phases']:
                ph.pop('missing', None)
                ph['name'] = ph.get('name', 'FINAL')
        # qualification/participants answers
        ne, ngaps = _answer_next_entrants(rid, ans, meta)
        if ne is not None:
            if rid == 425:
                values['participants'] = {'first_edition': {'year': int(sec.get('firstPlayableEdition') or 2027), 'from_sources': True},
                                          'next_entrants': ne}
                gaps['participants'] = []
                qgaps = [g for g in qgaps if 'Recopa entrants' not in g and 'july1' not in g]
            else:
                if isinstance(values.get('participants'), dict):
                    values['participants']['next_entrants'] = ne
                else:
                    values['participants'] = {'next_entrants': ne}
                values['qualification'] = {'next_entrants': ne}
                qgaps = [g for g in qgaps if 'per-association quotas documented' not in g and 'outgoing accesses' not in g]
                qgaps.extend(ngaps)
        if rid == 530 and isinstance(ans.get('participants'), dict):
            pa = ans['participants']
            # CONMEBOL automatic 10 members: resolve native nation keys (82:ordinal)
            ref0 = sec.get('referenceAudit20261210') if isinstance(sec.get('referenceAudit20261210'), dict) else None
            r24 = ref0.get('reference2024') if isinstance(ref0, dict) and isinstance(ref0.get('reference2024'), dict) else None
            con_codes = r24.get('conmebol') if isinstance(r24, dict) and isinstance(r24.get('conmebol'), list) else []
            natmap = {}
            try:
                fn = json.loads((ROOT / 'data_json/worlds/2627/rankings/fifa_nations.json').read_text(encoding='utf-8'))
                for rec in fn.get('records') or []:
                    if isinstance(rec, dict) and isinstance(rec.get('code'), str) and isinstance(rec.get('teamFile'), int) and isinstance(rec.get('ordinal'), int):
                        natmap[rec['code']] = '%d:%d' % (rec['teamFile'], rec['ordinal'])
            except (OSError, ValueError):
                pass
            entrants = []
            missing_nat = []
            for code in con_codes:
                key = natmap.get(code)
                if key:
                    entrants.append({'nation': key, 'code': code, 'source': 'VERIFIED'})
                else:
                    missing_nat.append(code)
            if entrants:
                values['participants'] = {'first_edition': {'year': 2028, 'entrants': entrants},
                                          'next_entrants': [{'source': 'LEAGUE_RANK', 'competition': 13108226,
                                                             'from': 1, 'to': len(entrants), 'join_phase': 0}]}
            gaps['participants'] = []
            if missing_nat:
                gaps['participants'].append('CONVERSION: CONMEBOL codes without native key: ' + ','.join(missing_nat))
        # seasonChange expiry from approved answers
        sca = ans.get('seasonChange') if isinstance(ans.get('seasonChange'), dict) else {}
        cala = ans.get('calendar') if isinstance(ans.get('calendar'), dict) else {}
        ex = sca.get('expiry_date') or cala.get('season_expiry_date')
        if isinstance(ex, str) and len(ex) >= 5:
            md = ex[-5:]
            se = {'expiry': {'date': md, 'year_offset': 0}}
            cyc = str(sca.get('cycle') or cala.get('cycle') or '').upper()
            if 'QUADRIENNIAL' in cyc:
                se['cycle_years'] = 4
            values['seasonChange'] = se
            gaps.pop('seasonChange', None)
        # july1: project collected 2026 pre-START ledger into CE history
        if isinstance(qual, dict) or ans.get('july1'):
            hist_obj, fpairs, hgaps = _dossier_history(sec, rid, meta, phase_names)
            if hist_obj:
                values['july1'] = hist_obj
                if isinstance(val_fmt, dict):
                    for ph in val_fmt['phases']:
                        nm = str(ph.get('name', '')).upper()
                        if nm in fpairs:
                            ph['first_year_pairs'] = fpairs[nm]
                th = hist_obj.get('table_start_history') if isinstance(hist_obj, dict) else None
                if isinstance(th, dict) and isinstance(values.get('calendar'), dict):
                    tph = th.get('phase')
                    if isinstance(tph, int) and str(tph) in values['calendar'].get('phases', {}):
                        ce = values['calendar']['phases'][str(tph)]
                        ce.pop('first_edition_days', None)
                        ce.pop('first_edition_group_days', None)
                gaps.pop('july1', None)
            if hgaps:
                gaps.setdefault('july1', []).extend(hgaps)
        if rid == 425 and isinstance(values.get('participants'), dict) and values['participants'].get('next_entrants'):
            values['qualification'] = {'next_entrants': values['participants']['next_entrants']}
            gaps.pop('qualification', None)
        # calendar/expiry/evolution answer notes
        if cala or sca:
            qgaps = [g for g in qgaps if 'annual renewal/expiry' not in g]
            if 'seasonChange' not in values:
                gaps.setdefault('seasonChange', []).append(
                    'CONVERSION: answer %s / %s / %s; exact expiry date still not certified (decision/codice CE)' % (
                        cala.get('season_cycle'), cala.get('typical_window'), cala.get('renewal_trigger')))
            else:
                gaps.pop('seasonChange', None)
            if cala.get('template_policy') or sca:
                gaps['calendar'] = [g for g in gaps.get('calendar', [])
                                    if 'GAME_TEMPLATE_2026 reference' not in g]
            if isinstance(cala.get('official_2028_dates'), str):
                gaps['calendar'] = ['CONVERSION: answer official_2028_dates=%s; 2024 archive calendar and 2028 window in dossier are reference only' % cala['official_2028_dates']]
        eva = ans.get('evolution') if isinstance(ans.get('evolution'), dict) else None
        if eva:
            # evolution is the approved human summary of the format (not a CE field):
            # keep it as source evidence, never as an unmapped blocking dependency.
            gaps.pop('evolution', None)
        if rid == 530 and isinstance(ans.get('participants'), dict):
            pass
        # adjust qualification gaps wording to mark data present / answer read
        if qual:
            qgaps = [g for g in qgaps if 'Copa America 2028 qualification' not in g]
            if rid == 530:
                # user 22/12/2026: publish now with the 6 CONCACAF guest
                # places empty; qualification field stays unapproved/P for now.
                qgaps = [g for g in qgaps if 'Gold Cup' not in g and 'CONCACAF' not in g and 'CONMEBOL automatic 10' not in g]
            else:
                if isinstance(qual.get('concacaf_routes'), str):
                    qgaps.append('qualification: Copa America 2028 CONMEBOL automatic 10; CONCACAF guests 6 routed via %s (Gold Cup integration next)' % qual['concacaf_routes'])
                if isinstance(qual.get('conmebol_routes'), str):
                    qgaps.append('qualification: Copa America CONMEBOL %s' % qual['conmebol_routes'])
        qgaps = [g for g in qgaps if 'july1: 2026 edition history' not in g and 'seasonChange:' not in g and 'CONVERSION: initial 2026 state' not in g]
        # dossier 2026 history presence -> conversion status, not missing data
        cuthist = 0
        if isinstance(sec.get('cutoff'), dict):
            ms = sec['cutoff'].get('matches') if isinstance(sec['cutoff'].get('matches'), list) else []
            cuthist = len(ms)
        if not cuthist and isinstance(sec.get('research20261210'), dict):
            q = sec['research20261210']
            cuthist = len(q.get('preliminary') or []) + len(q.get('groupMatches') or [])
        if cuthist and 'july1' not in gaps:
            pass
    if rid == 425 and isinstance(values.get('calendar'), dict):
        fe_year = int(sec.get('firstPlayableEdition') or 2027)
        def _shift(d):
            return ('%04d' % fe_year) + d[4:] if isinstance(d, str) and len(d) == 10 and d[:4] == '2026' else d
        for _cp in values['calendar'].get('phases', {}).values():
            _alld = []
            for _k in ('first_edition_days', 'first_edition_tie_days', 'first_edition_group_days'):
                if isinstance(_cp.get(_k), list):
                    if _k == 'first_edition_group_days':
                        _cp[_k] = [[_shift(x) for x in row] if isinstance(row, list) else _shift(row) for row in _cp[_k]]
                        _alld += [x for row in _cp[_k] if isinstance(row, list) for x in row]
                    else:
                        _cp[_k] = [_shift(x) for x in _cp[_k]]
                        _alld += _cp[_k]
            if _alld and isinstance(_cp.get('window'), dict):
                _cp['window']['weekdays'] = _weekdays_from_dates(_alld)
    if isinstance(values.get('format'), dict):
        for ph in values['format'].get('phases', []):
            if isinstance(ph, dict) and ph.get('kind') == 'KNOCKOUT' and ph.get('pairing') != 'LISTED':
                if ph.get('higher_home') not in (1, 2):
                    ph['higher_home'] = 1
            if isinstance(ph, dict) and ph.get('missing'):
                fgaps.append('MODULE_UNSUPPORTED: phase %s: %s' % (ph.get('name'), ph['missing']))
    if fgaps:
        gaps['format'] = gaps.get('format', []) + fgaps
    if qgaps:
        gaps['qualification'] = qgaps
    return {'values': values, 'gaps': gaps, 'meta': meta, 'phase_names': phase_names,
            'fmt': fmt, 'answers': ans_doc}


_DOSSIER_CLUBS={}
_DOSSIER_TEAM_FILES={}
def _dossier_records(sec):
    """Identity maps carried by a dossier section: {label: record}."""
    out={}
    if not isinstance(sec,dict): return out
    ca=sec.get('closureAudit20261210') if isinstance(sec.get('closureAudit20261210'),dict) else None
    if isinstance(ca,dict):
        recs=((ca.get('identity') or {}).get('records')) if isinstance(ca.get('identity'),dict) else None
        if isinstance(recs,dict): out.update(recs)
        ct=ca.get('cutoff') if isinstance(ca.get('cutoff'),dict) else None
        if isinstance(ct,dict) and isinstance(ct.get('teams'),dict): out.update(ct['teams'])
    ct=sec.get('cutoff') if isinstance(sec.get('cutoff'),dict) else None
    if isinstance(ct,dict) and isinstance(ct.get('teams'),dict): out.update(ct['teams'])
    for k in ('research20261210','referenceAudit20261210','sportingResearchClosure20261210'):
        q=sec.get(k)
        if isinstance(q,dict) and isinstance(q.get('identity'),dict) and isinstance(q['identity'].get('records'),dict):
            out.update(q['identity']['records'])
    lc=sec.get('libertadoresCutoff') if isinstance(sec.get('libertadoresCutoff'),dict) else None
    # Libertadores: cutoff.teams lives under cutoff of the same section? already
    return out

def _dossier_team_doc(sp):
    if sp not in _DOSSIER_TEAM_FILES:
        try: _DOSSIER_TEAM_FILES[sp]=json.loads((ROOT/sp).read_text(encoding='utf-8-sig'))
        except (OSError,ValueError): _DOSSIER_TEAM_FILES[sp]=None
    return _DOSSIER_TEAM_FILES[sp]

def dossier_club_keys(sec):
    """Resolve dossier identity records (uuid/sourcePath or countryNumber/ordinal/sourcePath)
    to CE native club keys country:ordinal (1-based native team file key). No club is created."""
    key=id(sec)
    if key in _DOSSIER_CLUBS: return _DOSSIER_CLUBS[key]
    out={}; bad=[]
    recs=_dossier_records(sec)
    for short,r in recs.items():
        if not isinstance(r,dict): continue
        uid=r.get('uuid'); sp=r.get('sourcePath')
        if not isinstance(sp,str): bad.append(short); continue
        doc=_dossier_team_doc(sp)
        if not isinstance(doc,dict) or not isinstance(doc.get('country'),int): bad.append(short); continue
        cn=doc.get('country'); hit=None
        if isinstance(uid,str):
            for t in doc.get('teams',[]):
                if t.get('uuid')==uid:
                    o=(t.get('team') or {}).get('team_ordinal')
                    if isinstance(o,int): hit=o
                    break
        else:
            o=r.get('ordinal')
            if isinstance(o,int) and r.get('countryNumber') in (None,cn):
                for t in doc.get('teams',[]):
                    if (t.get('team') or {}).get('team_ordinal')==o: hit=o; break
        if hit is None or not isinstance(cn,int): bad.append(short); continue
        out[short]='%d:%d'%(cn,hit+1)
    res={'clubs':out,'unresolved':bad,'records':recs}
    _DOSSIER_CLUBS[key]=res
    return res

def _dossier_field_states(sec, row):
    """Field states from the collected dossier matrices (latest audit wins),
    never promoting a state: they are copied as declared by research."""
    out = dict(row.get('operationalFields') or row.get('fields') or {})
    if not isinstance(sec, dict):
        return out
    blocks = []
    if isinstance(sec.get('matrixCandidate'), dict): blocks.append(sec['matrixCandidate'])
    for k, sub in (('research20261210', 'matrix'), ('regulationAndCalendarAudit20261210', 'matrix'),
                   ('closureAudit20261210', 'matrix'), ('sportingResearchClosure20261210', 'matrix'),
                   ('referenceAudit20261210', 'matrix')):
        q = sec.get(k)
        if isinstance(q, dict) and isinstance(q.get(sub), dict):
            blocks.append(q[sub])
    for b in blocks:
        for k, v in b.items():
            if k in ('name','identity','participants','format','regulation','roundDates','competitionDays',
                     'calendar','movement','qualification','july1','evolution','seasonChange') and v in ('V','P','I','NA','?'):
                out[k] = v
    return out


def international_audit(row):
    """Generic adapter: candidate dossier section -> pilotResearchAudit.
    Only preserves/normalizes facts already labelled in the dossier; no values
    are invented and no fixture/club identity is manufactured."""
    sec,info=_international_section(row)
    if not sec: return None
    tid=row.get('technicalIdentity') or {}
    cat=tid.get('category')
    if cat not in CATEGORY: return None
    fields=_dossier_field_states(sec,row)
    for k in ('name','identity','participants','format','regulation','roundDates','competitionDays','qualification','movement','july1','evolution','seasonChange'):
        if k not in fields:
            fields[k]=row.get('fields',{}).get(k,'?')
    # research payloads, kept as evidence; the existing audit adapter caps everything not CE-mappable
    fmt=sec.get('format')
    if not isinstance(fmt,dict):
        for a in ('research20261210','regulationAndCalendarAudit20261210','closureAudit20261210'):
            q=sec.get(a)
            if isinstance(q,dict) and isinstance(q.get('format'),dict): fmt=q['format'];break
    reg={}
    m,gap=dossier_rule_match(sec)
    if m: reg['match']=m
    calendar=sec.get('calendar')
    conf=confederation(row)
    ccode={'CONMEBOL':200,'UEFA':201,'CONCACAF':202,'CAF':203,'AFC':204,'OFC':205,'FIFA':200}.get(conf)
    sec_ident=sec.get('identity') if isinstance(sec.get('identity'),dict) else {}
    ident_val=({'name':str(row.get('name') or '').upper(),'country':ccode,
                'type':1 if cat=='SUPERCUP_OR_INTERCONTINENTAL' or 'RECOPA' in str(row.get('name','')).upper() else 2}
               if ccode is not None and row.get('name') else None)
    if isinstance(ident_val,dict) and isinstance(sec_ident.get('ceId'),int):
        ident_val['id']=sec_ident['ceId']
    alias=None
    if isinstance(sec_ident.get('rows'),list) and isinstance(sec_ident.get('canonicalCandidate'),int):
        canon=sec_ident['canonicalCandidate']
        if row.get('row') is not None and int(row.get('row'))!=canon:
            alias={'canonicalRow':canon,'reason':'alias row: same competition, native slot routing pending'}
    audit={
        'world':'2627','country':tid.get('country') or 'GLOBAL_2627','ceCountry':ccode,'season':'2026',
        'category':cat,'name':row.get('name'),
        'identity':ident_val,
        'alias':alias,
        'fields':fields,
        'participants':sec.get('participants') or sec.get('entrants'),
        'format':fmt,
        'regulation':reg if reg else (sec.get('regulation') or {}),
        'roundDates':calendar,
        'competitionDays':calendar,
        'qualification':sec.get('qualification'),
        'movement':sec.get('movement'),
        'evolution':sec.get('evolution') or sec.get('closureAudit20261210',{}).get('evolution'),
        'sources':{'dossier':_first_http(sec) or ('https://conmebol.com/'+info['file']+'#'+info['section'])},
        'legacySourcePointers':{k:{'path':['internationalDossier',info['file'],info['section']]} for k in fields},
        'legacyApprovedDecisionRefs':{},
        'internationalDossier':info,
        'resolvedNativeClubs':dossier_club_keys(sec),
    }
    return audit

def from_row(row, country):
    tid = row.get('technicalIdentity', {})
    cat = tid.get('category')
    if cat in LEAGUE_ROUTE or cat not in CATEGORY:
        return None
    states = dict(row.get('operationalFields', row.get('fields', {})) or {})
    import legacy_dossier
    if not any(row.get(k) for k in ('ceDefinitionCompilerInput','cupResearchInput','seededCupResearchInput','pilotResearchAudits','pilotResearchAudit')) and cat in CATEGORY:
        ia = international_audit(row)
        if ia:
            row = dict(row, pilotResearchAudit=ia)
            sec,_ = _international_section(row)
            if sec:
                conv=_dossier_conversion(sec, row.get('row'))
                if conv: row['_dossierConversion']=conv
    row = legacy_dossier.operational_row(ROOT,row)
    states = dict(row.get('operationalFields', row.get('fields', {})) or {})
    _ia0 = row.get('pilotResearchAudit')
    if isinstance(_ia0, dict) and _ia0.get('internationalDossier'):
        for _k, _v in (_ia0.get('fields') or {}).items():
            if _v in packets.STATES and _k in packets.FIELDS['competition']:
                states[_k] = _v
    d = normalize.derive(row)
    ia = row.get('pilotResearchAudit')
    if isinstance(ia, dict) and isinstance(ia.get('identity'), dict):
        d['values'].setdefault('identity', dict(ia['identity']))
    conv = row.get('_dossierConversion')
    if isinstance(conv, dict):
        for name, val in (conv.get('values') or {}).items():
            d['values'][name] = val
        convvals = conv.get('values') or {}
        generic_noise = {
            'evidenza fonte V; contratto operativo non ancora verificato',
            'evidenza fonte NA; contratto operativo non ancora verificato',
            'evidenza fonte V; contratto operativo non ancora verificato',
            'evidenza fonte NA; contratto operativo non ancora verificato',
            'evidenza revisionata P: non certificabile come valore CE completo',
            'evidenza revisionata I: non certificabile come valore CE completo',
            'dossier internazionale presente; valori CE da normalizzare',
            'date/campioni conservati; calendario completo di tutte le fasi e data di rinnovo non certificati',
            'formato conservato come evidenza; struttura di fase CE non dimostrata',
            'fasi convertite dalla tabella compatta dossier; qualificazioni/pairing da completare',
        }
        noise = {
            'format': ('formato conservato come evidenza; struttura di fase CE non dimostrata',
                       'evidenza fonte V; contratto operativo non ancora verificato',
                       'evidenza revisionata P: non certificabile come valore CE completo',
                       'evidenza revisionata I: non certificabile come valore CE completo',
                       'fasi convertite dalla tabella compatta dossier; qualificazioni/pairing da completare'),
            'calendar': ('date/campioni conservati; calendario completo di tutte le fasi e data di rinnovo non certificati',),
            'regulation': ('match override normalized only partially; source state prevents automatic publication',),
            'participants': ('evidenza fonte V; contratto operativo non ancora verificato',
                             'evidenza revisionata P: non certificabile come valore CE completo',
                             'evidenza revisionata I: non certificabile come valore CE completo',
                             'elenco di nomi: non sono binding UUID/slot nativi CE',
                             'participants: identity records missing in dossier'),
        }
        for name, val in convvals.items():
            if name in noise and name in d.get('unmapped', {}):
                d['unmapped'][name] = [u for u in d['unmapped'][name] if u not in noise[name]]
                if name == 'regulation' and isinstance(val, dict) and isinstance(val.get('match'), dict):
                    d['unmapped'][name] = [u for u in d['unmapped'][name]
                                           if not str(u).startswith(('missing exact match limit', 'unmapped match rule', 'bench range'))]
        for name in list(d.get('unmapped', {})):
            d['unmapped'][name] = [u for u in d['unmapped'][name] if u not in generic_noise]
        for name, gaps in (conv.get('gaps') or {}).items():
            if gaps:
                d.setdefault('unmapped', {}).setdefault(name, []).extend(gaps)
        ad = conv.get('answers') if isinstance(conv.get('answers'), dict) else None
        if ad and ad.get('_file'):
            d.setdefault('sources', []).append({'ref': 'gap_answers:' + str(ad.get('_file'))})
        alias = (ia or {}).get('alias') if isinstance(ia, dict) else None
        if isinstance(alias, dict):
            d.setdefault('unmapped', {}).setdefault('identity', []).append(
                'alias della riga %s: stessa competizione; pubblicare solo la riga canonica' % alias.get('canonicalRow'))
    if row.get('legacyOperationalBlocker'):
        d['unmapped'].setdefault('format',[]).append(row['legacyOperationalBlocker'])
    reviewed, srcs, unmapped = d['values'], d['sources'], {k: v for k, v in d.get('unmapped', {}).items() if v}
    evidence, decisions = research_evidence(row, d)
    import blocks
    for why in blocks.parity(reviewed):   # scripts and CE must agree: nothing the engine would not accept
        for name in ('format', 'participants'):
            if name in reviewed:
                unmapped.setdefault(name, []).append('script/CE parity: ' + why)
    # the packet 'calendar' is the matrix pair roundDates + competitionDays (both must agree)
    if 'calendar' in reviewed:
        pair = (states.get('roundDates'), states.get('competitionDays'))
        if 'calendar' not in states or pair[0] in packets.STATES or pair[1] in packets.STATES:
            states['calendar'] = 'V' if pair == ('V', 'V') else ('P' if 'P' in pair or 'V' in pair else states.get('calendar', '?'))
    fields = {}
    for name in packets.FIELDS['competition']:
        st = states.get(name)
        if st not in packets.STATES:
            continue
        f = {'state': st}
        if name in reviewed:
            f['value'] = reviewed[name]
            f['sources'] = srcs
            if name in unmapped and st == 'V':   # a mechanism the CE lacks: never published as complete
                f['state'] = 'P'
                f['matrixState'] = 'V'
            if name in unmapped:
                f['unmapped'] = unmapped[name]
        elif name in reviewed_cover(reviewed) and st == 'V':
            f['value'] = 'covered by field ' + reviewed_cover(reviewed)[name]   # text, never merged
            f['sources'] = srcs
        elif st == 'V':
            f['state'] = '?'   # V in the matrix but no normalized value: not compilable (kept as gap)
            f['matrixState'] = 'V'
            if name in unmapped:
                f['unmapped'] = unmapped[name]
        if name in unmapped:
            f['unmapped'] = unmapped[name]  # include incomplete research even when no normalized value exists
        fields[name] = f
    if 'calendar' in reviewed:
        for _nm in ('roundDates', 'competitionDays'):
            if _nm in fields and fields[_nm].get('state') != 'NA':
                fields[_nm]['value'] = 'covered by field calendar'
                fields[_nm]['sources'] = srcs
    if 'identity' in reviewed and fields.get('identity'):
        # the matrix keeps identity P only because the numeric CE id is absent; the id is assigned
        # deterministically (ids.py) and the name field carries the verification
        if states.get('name') == 'V' and 'country' in reviewed['identity'] and 'identity' not in unmapped:
            fields['identity']['state'] = 'V'
            fields['identity']['identityBasis'] = 'name V; numeric id assigned by ids.py'
    # calendar is split in the matrix (roundDates/competitionDays); keep it explicit
    return {'schema': packets.SCHEMA, 'domain': 'competition', 'world': row['world'],
            'season': '2026-27' if row['world'] == '2627' else '1996-97',
            'identity': {'key': '%s:%s:%s' % (row['world'], country, row.get('row')), 'category': CATEGORY[cat],
                         'confederation': confederation(row), 'country': tid.get('country') or country,
                         'researchCategory': cat, 'row': row.get('row'),
                         'technicalKey': ':'.join(str(x) for x in (row['world'], tid.get('country'), cat, tid.get('id'), tid.get('detail') or ''))},
            'fields': fields, 'researchEvidence': evidence, 'researchDecisionRefs': decisions,
            'provenance': {'producer': 'matrix:' + str(row.get('inventoryPath'))},
            '_name': row.get('name')}


def embedded_packet(row, emb):
    tid = row.get('technicalIdentity', {})
    d = emb['definition']
    return {'schema': packets.SCHEMA, 'domain': 'competition', 'world': row['world'],
            'season': '2026-27' if row['world'] == '2627' else '1996-97',
            'identity': {'key': '%s:%s:EMB:%d' % (row['world'], tid.get('country'), d['id']), 'category': 'PLAYOFF',
                         'confederation': 'NATIONAL', 'country': tid.get('country'), 'researchCategory': 'EMBEDDED_FAMILY',
                         'row': row.get('row'), 'technicalKey': '%s:%s:EMB:%d' % (row['world'], tid.get('country'), d['id'])},
            'fields': normalize.embedded_fields(emb),
            'provenance': {'producer': 'matrix-embedded:' + str(row.get('inventoryPath'))},
            '_name': d.get('name'), '_wildcardName': emb['extra'].get('wildcardName'),
            '_upperDivision': emb['extra'].get('upperDivision')}


def semantic_signature(packet):
    """Compare executable claims, not duplicate source annotations or row origins."""
    from verified_inputs import value_digest
    identity=packet['identity']
    return value_digest({
        'world':packet['world'],'season':packet['season'],
        'identity':{k:identity.get(k) for k in ('key','category','confederation','country')},
        'fields':{k:{n:v[n] for n in ('state','value','unmapped','matrixState') if n in v}
                  for k,v in packet['fields'].items()},
        'approvedPartial':packet.get('approvedPartial',[]),
        'wildcard':packet.get('_wildcardName'),'upperDivision':packet.get('_upperDivision')})


def reconcile_packets(records):
    """One exact key. Conflicting claims remain a blocked record, never first/last wins."""
    from copy import deepcopy
    groups={}
    for origin,packet in records:
        groups.setdefault((packet['world'],packet['season'],packet['identity']['key']),[]).append((origin,packet))
    out=[]
    for items in groups.values():
        origin,packet=items[0]
        value=deepcopy(packet)
        sig=semantic_signature(value)
        conflict=[str(p) for p,q in items[1:] if semantic_signature(q)!=sig or q.get('_dependencyErrors')]
        if conflict:
            value.setdefault('_dependencyErrors',[]).append('conflicting exact CE packet claims: '+', '.join([str(origin)]+conflict))
        out.append((origin,value))
    return out



def international_dossier_index():
    """Read collected international candidate dossiers (CONMEBOL and future
    equivalent files) and index their competition sections by world row."""
    idx={}
    base=ROOT/'SWOS_Roster_Research/results_2627/competition_candidates'
    if not base.is_dir(): return idx
    for path in sorted(base.glob('*.json')):
        try:
            d=json.loads(path.read_text(encoding='utf-8-sig'))
        except (OSError,ValueError): continue
        if not isinstance(d,dict) or d.get('schema')!='SWOS_COMPETITION_CANDIDATE_RESEARCH_V1':
            continue
        fam=str(d.get('family') or path.stem)
        for key,sec in d.items():
            if not isinstance(sec,dict): continue
            rows=[]
            if type(sec.get('row')) is int: rows=[sec['row']]
            ident=sec.get('identity')
            if isinstance(ident,dict) and isinstance(ident.get('rows'),list):
                rows=list(ident['rows'])
            if not rows: continue
            statuses=[]
            for sk in ('matrixCandidate','closureAudit20261210','regulationAndCalendarAudit20261210',
                       'research20261210','referenceAudit20261210','sportingResearchClosure20261210'):
                sv=sec.get(sk)
                if isinstance(sv,dict) and isinstance(sv.get('status'),str): statuses.append(sv['status'])
            info={'family':fam,'file':path.name,'section':key,'rows':rows,
                  'statuses':statuses,'hasMatrixCandidate':isinstance(sec.get('matrixCandidate'),dict)}
            for r in rows: idx.setdefault((str(d.get('world') or '2627'),int(r)),[]).append(info)
    return idx

INTERNATIONAL_CATEGORIES=('CONTINENTAL_CLUB','INTERCONTINENTAL_CLUB','NATIONAL_TEAM')

def attach_international_dossiers(packets_list):
    idx=international_dossier_index()
    if not idx: return packets_list
    for p in packets_list:
        ident=p.get('identity') or {}
        if ident.get('category') not in INTERNATIONAL_CATEGORIES: continue
        row=ident.get('row')
        if row is None: continue
        infos=idx.get((str(p.get('world')),int(row)))
        if not infos: continue
        ev=p.setdefault('researchEvidence',{})
        ev['internationalDossier']=infos
        # Dossier sections are research evidence; executable CE values are
        # carried by the dossier conversion above (no generic missing note).
    return packets_list

def all_packets(countries=None, row_overrides=None):
    from matrix_storage import raw, read_country
    m = raw(MATRIX)
    out = []
    seen=set()
    for country in m['rowShards']:
        if countries is not None and country not in countries:
            continue
        for row in read_country(MATRIX, country):
            row=(row_overrides or {}).get(row['row'],row)
            seen.add(row['row'])
            p = from_row(row, country)
            if p:
                out.append((str(country)+':'+str(row.get('row')),p))
            for emb in normalize.embedded_definitions(row):   # same definition in several rows: one packet
                ep = embedded_packet(row, emb)
                out.append((str(country)+':'+str(row.get('row')),ep))
    # Read-time candidates planned by the same registry may not yet be in
    # the persisted shard. Compile them exactly as an APPLY would.
    for rid,row in (row_overrides or {}).items():
        country=row.get('technicalIdentity',{}).get('country')
        if rid in seen or (countries is not None and country not in countries):
            continue
        p=from_row(row,country)
        if p:
            out.append((str(country)+':'+str(rid),p))
    return attach_international_dossiers([p for _,p in reconcile_packets(out)])


def selftest():
    from copy import deepcopy
    p={'world':'2627','season':'2026-27','identity':{'key':'K','category':'PLAYOFF','country':'ITA','confederation':'NATIONAL'},
       'fields':{'format':{'state':'V','value':{'legs':2},'sources':[{'ref':'one'}]}}}
    q=deepcopy(p);q['fields']['format']['sources']=[{'ref':'two'}]
    assert len(reconcile_packets([('a',p),('b',q)]))==1 and not reconcile_packets([('a',p),('b',q)])[0][1].get('_dependencyErrors')
    q['fields']['format']['value']['legs']=1
    assert reconcile_packets([('a',p),('b',q)])[0][1]['_dependencyErrors']
    a = {'fields': {'participants':'V', 'format':'P'}, 'participants': {'names':['A','B']},
         'format': {'teams':2}, 'legacySourcePointers': {'participants.names': {'path':['source']}},
         'legacyApprovedDecisionRefs': {'cycle':{'sha256':'example'}}}
    d = {'research': {'participants':a['participants'], 'format':a['format']}, 'sources':[{'url':'https://example.org'}]}
    ev, decisions = research_evidence({'pilotResearchAudits':[a]}, d)
    assert ev['participants']['state'] == 'V' and ev['format']['state'] == 'P'
    assert ev['participants']['sourcePointers'][0]['participants.names']['path'] == ['source']
    assert decisions == a['legacyApprovedDecisionRefs']
    b = deepcopy(a); b['participants']['names'] = ['A','C']
    b['legacyApprovedDecisionRefs'] = {}
    ev, decisions = research_evidence({'pilotResearchAudits':[a,b]}, d)
    assert 'participants' not in ev and not decisions
    ps = all_packets()
    for p in ps:
        q = {k: v for k, v in p.items() if not k.startswith('_')}
        for f in q['fields'].values():   # validate tolerates the bookkeeping key
            f.pop('matrixState', None)
        packets.validate(q)
    cats = {}
    for p in ps:
        cats[p['identity']['category']] = cats.get(p['identity']['category'], 0) + 1
    print('PASS matrix packets=%d %s' % (len(ps), cats))
    return ps


if __name__ == '__main__':
    selftest()
