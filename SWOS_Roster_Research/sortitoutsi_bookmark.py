"""Offline Sortitoutsi v1.1 export adapter; same FM research Store, no native binding."""
from collections import defaultdict
from copy import deepcopy
from urllib.parse import urlsplit, unquote
import re
from fm_roster_source import entity, safe, norm, observe, ALIASES
from efem_roster_source import present, FM_CLUB, FM_PLAYER

SCHEMA = 'SWOS_SORTITOUTSI_COMP_CLUBS_V1'
STAFF_SCHEMA = 'SWOS_SORTITOUTSI_STAFF_V1'


def route(url, kind, ident):
    return (isinstance(ident,str) and ident.isdigit()
            and isinstance(url,str) and bool(safe(url,url))
            and urlsplit(url).hostname in ('sortitoutsi.net','www.sortitoutsi.net')
            and entity(url,kind)==ident)


def validate(obj):
    if (obj.get('schema')!=SCHEMA or obj.get('source')!='Sortitoutsi'
            or obj.get('edition')!='FM27' or not route(obj.get('nationUrl'),'nations',obj.get('nationUid'))
            or not isinstance(obj.get('competitions'),list)):
        raise ValueError('Invalid Sortitoutsi FM27 nation envelope')
    seen=set()
    for c in obj['competitions']:
        if (not isinstance(c,dict) or not route(c.get('url'),'competitions',c.get('uid'))
                or c['uid'] in seen or c.get('gender')!='mens' or not present(c.get('name'))
                or not isinstance(c.get('clubs'),list)):
            raise ValueError('Invalid or ambiguous Sortitoutsi competition scope')
        seen.add(c['uid'])
        clubs=set()
        for row in c['clubs']:
            if (not isinstance(row,dict) or not route(row.get('url'),'clubs',row.get('uid'))
                    or not present(row.get('name')) or row['uid'] in clubs):
                raise ValueError('Invalid or duplicate Sortitoutsi club observation')
            clubs.add(row['uid'])
    return obj


def matches(obj,code,country):
    validate(obj)
    # No provider nation UID -> FIFA equivalence by number. An exact nation
    # page label (slug) is a source lead; uncertain labels remain unassigned.
    parts=urlsplit(obj['nationUrl']).path.strip('/').split('/')
    return len(parts)==4 and norm(unquote(parts[-1]))==norm(country)


def facts(rows,allowed):
    from efem_bookmark import unique_fields
    pairs=[]
    for row in rows:
        if not isinstance(row,dict) or not isinstance(row.get('label'),str):
            continue
        label=row['label'].strip().casefold().rstrip(':')
        dest={'capacity':'stadiumCapacity','colours':'kitColors','colors':'kitColors','expires':'contract'}.get(label,ALIASES.get(label))
        if dest in allowed:
            pairs.append((dest,row.get('value')))
    return unique_fields(pairs)


def merge(cp,code,country,obj,sha,out,target,aliases=None):
    from efem_bookmark import Batch, allowed_clubs, scoped_target, matches_name
    if not matches(obj,code,country):
        raise ValueError('Sortitoutsi country not exactly identified')
    rows=defaultdict(list); leads={}; conflicts=set()
    for c in obj['competitions']:
        for club in c['clubs']:
            cid=club['uid']; name=club['name']; url=club['url']
            if re.search(r'\b(?:women|womens|female|under[- ]?\d+|u[- ]?\d{2}|reserves|youth|academy)\b',name,re.I):
                continue
            if cid in leads and not matches_name(leads[cid][1],name,code):
                conflicts.add(cid)
            leads[cid]=(url,name,{})
            rows[cid].append((c,club))
    allowed=set(allowed_clubs(cp,code,scoped_target(target),leads,aliases or {}))-conflicts
    old=cp.data.get('fmResearch',{}).get(code,{})
    batch=Batch({'fmResearch':{code:deepcopy(old)}})
    store=batch.data['fmResearch']; comps=set(); count=0
    for cid in sorted(allowed):
        for c,club in rows[cid]:
            profile=club.get('profile')
            name=club['name']; url=club['url']; fields={}; players={}
            valid=(isinstance(profile,dict) and profile.get('uid')==cid
                   and route(profile.get('url'),'clubs',cid)
                   and profile.get('sourceNationUid')==obj['nationUid']
                   and profile.get('countryProof')=='NATION_LINK_PRESENT'
                   and (any(matches_name(n,name,code) for n in profile.get('sourceNames',[]) if isinstance(n,str))))
            if valid:
                fields=facts(profile.get('details',[]),FM_CLUB-{'manager','chairman'})
                # Only first-team, explicitly linked, non-loan rows may supply
                # missing facts to an already identified EFEM player.
                seen=set(); ambiguous=set()
                for p in profile.get('players',[]):
                    if (not isinstance(p,dict) or not route(p.get('url'),'players',p.get('uid'))
                            or p.get('clubUid')!=cid or not matches_name(p.get('clubName',''),name,code)
                            or p.get('rosterScope')!='FIRST_TEAM_EXPLICIT' or present(p.get('loanExpires'))
                            or str(p.get('assignment','')).casefold() not in ('first team','senior')
                            or not present(p.get('name'))):
                        continue
                    pid=p['uid']
                    if pid in seen:
                        ambiguous.add(pid);continue
                    seen.add(pid)
                    pf=facts(p.get('raw',[]),FM_PLAYER-{'name','club','clubSourceId','squadAssignment'})
                    pf.update(name=p['name'],club=name,squadAssignment=p['assignment'])
                    players[p['url']]={'id':pid,'fields':pf}
                players={u:p for u,p in players.items() if p['id'] not in ambiguous}
                roles=defaultdict(set)
                for person in profile.get('roles',[]):
                    if (isinstance(person,dict) and route(person.get('url'),'players',person.get('uid'))
                            and person.get('clubUid')==cid and present(person.get('name'))):
                        role=person.get('kind')
                        if role=='coach' and str(person.get('role','')).casefold() in ('manager (first team)','head coach (first team)'):
                            roles['manager'].add(person['name'])
                        elif role=='chairman' and str(person.get('role','')).casefold()=='chairman':
                            roles['chairman'].add(person['name'])
                fields.update({k:next(iter(v)) for k,v in roles.items() if len(v)==1})
            observe(batch,store,code,url,{'id':cid,'name':name,'fields':fields,'players':players,
                'sourceNation':country,'catalogUrl':obj['nationUrl'],'rosterScope':'SOURCE_OBSERVATION_NOT_CUTOFF',
                'bookmarkEvidence':{'schema':SCHEMA,'nationUid':obj['nationUid'],'edition':obj['edition'],
                    'scope':'RAW_COMPLEMENTARY_OBSERVATION_NOT_NATIVE_BINDING','club':club,
                    'competitionUid':c['uid'],'competitionUrl':c['url']}})
            comps.add(c['uid']);count+=1
    for c in obj['competitions']:
        if c['uid'] in comps:
            observe(batch,store,code,c['url'],{'id':c['uid'],'name':c['name'],'fields':{},'players':{},
                'bookmarkEvidence':{'schema':SCHEMA,'nationUid':obj['nationUid'],'edition':obj['edition'],
                    'scope':'SOURCE_COMPETITION_NOT_CERTIFIED_FORMAT_OR_MEMBERSHIP',
                    'competition':{k:v for k,v in c.items() if k!='clubs'}}})
    updated=store[code]
    if updated!=old:cp.update(cp.ensure(cp.data,'fmResearch',{}),**{code:updated})
    cp.save(force=True)
    print('RESULT SORTITOUTSI BOOKMARK',code,'clubs',len(allowed),'observations',count,
          'competitions',len(comps),'unbound',len(leads)-len(allowed),'SHA256',sha,flush=True)
    return len(allowed),len(comps)


def validate_staff(obj):
    if (obj.get('schema')!=STAFF_SCHEMA or obj.get('source')!='Sortitoutsi'
            or obj.get('edition')!='FM27' or not isinstance(obj.get('nationUid'),str)
            or not obj['nationUid'].isdigit() or not isinstance(obj.get('roles'),list)
            or not isinstance(obj.get('unboundRoleLabels'),list)):
        raise ValueError('Invalid Sortitoutsi staff envelope')
    for row in obj['roles']:
        if (not isinstance(row,dict) or not route(row.get('url'),'players',row.get('uid'))
                or not isinstance(row.get('clubUid'),str) or not row['clubUid'].isdigit()
                or not present(row.get('name')) or not present(row.get('clubName'))
                or row.get('kind') not in ('coach','chairman')):
            raise ValueError('Invalid Sortitoutsi staff identity')
    for row in obj['unboundRoleLabels']:
        if (not isinstance(row,dict) or not route(row.get('sourceUrl'),'clubs',row.get('clubUid'))
                or not present(row.get('clubName'))):
            raise ValueError('Invalid Sortitoutsi unbound staff label')
    return obj


def known_staff_clubs(cp,code,country,obj):
    """The staff export lacks nationUrl: require prior scoped club observation."""
    from efem_bookmark import matches_name
    validate_staff(obj)
    result=defaultdict(list)
    for url,snaps in cp.data.get('fmResearch',{}).get(code,{}).items():
        for rec in snaps.values():
            ev=rec.get('bookmarkEvidence') or {}
            cid=rec.get('id')
            if (ev.get('schema')==SCHEMA and ev.get('nationUid')==obj['nationUid']
                    and rec.get('sourceNation')==country and route(url,'clubs',cid)):
                result[cid].append((url,rec.get('name')))
    return {cid:rows for cid,rows in result.items()
            if rows and all(matches_name(rows[0][1],name,code) for _,name in rows)}


def merge_staff(cp,code,country,obj,sha):
    from efem_bookmark import Batch, matches_name
    known=known_staff_clubs(cp,code,country,obj)
    old=cp.data.get('fmResearch',{}).get(code,{})
    batch=Batch({'fmResearch':{code:deepcopy(old)}})
    store=batch.data['fmResearch']; grouped=defaultdict(list); labels=defaultdict(list)
    for row in obj['roles']:
        cid=row['clubUid']
        if cid in known and matches_name(known[cid][0][1],row['clubName'],code):
            grouped[cid].append(row)
    for row in obj['unboundRoleLabels']:
        cid=row['clubUid']
        if cid in known and matches_name(known[cid][0][1],row['clubName'],code):
            labels[cid].append(row)
    for cid in sorted(set(grouped)|set(labels)):
        url,name=known[cid][0]; roles=grouped[cid]; values=defaultdict(set)
        for row in roles:
            role=str(row.get('role','')).casefold()
            if row['kind']=='coach' and role in ('manager (first team)','head coach (first team)'):
                values['manager'].add((row['uid'],row['name']))
            elif row['kind']=='chairman' and role=='chairman':
                values['chairman'].add((row['uid'],row['name']))
        # Distinct people with identical names are not one coach.
        fields={k:next(iter(v))[1] for k,v in values.items() if len(v)==1}
        observe(batch,store,code,url,{'id':cid,'name':name,'fields':fields,'players':{},
            'sourceNation':country,'rosterScope':'STAFF_ONLY_NOT_NATIVE_APPOINTMENT',
            'bookmarkEvidence':{'schema':STAFF_SCHEMA,'nationUid':obj['nationUid'],
                'scope':'SOURCE_STAFF_OBSERVATION_NOT_CUTOFF_OR_NATIVE_BINDING',
                'roles':roles,'unboundRoleLabels':labels[cid]}})
    updated=store[code]
    if updated!=old:cp.update(cp.ensure(cp.data,'fmResearch',{}),**{code:updated})
    cp.save(force=True)
    count=len(set(grouped)|set(labels))
    print('RESULT SORTITOUTSI STAFF',code,'clubs',count,'unbound rows',
          len(obj['roles'])+len(obj['unboundRoleLabels'])-sum(map(len,grouped.values()))-sum(map(len,labels.values())),
          'SHA256',sha,flush=True)
    return count


def selftest():
    from efem_bookmark import Batch
    from tempfile import TemporaryDirectory
    from pathlib import Path
    base='https://sortitoutsi.net/football-manager-2027/'
    obj={'schema':SCHEMA,'source':'Sortitoutsi','edition':'FM27','nationUid':'117',
         'nationUrl':base+'nation/117/jordan','competitions':[
             {'uid':'1','name':'League','gender':'mens','url':base+'competition/1/league','clubs':[
                 {'uid':'42','name':'Alpha','url':base+'team/42/alpha','raw':[{'label':'CA','value':'99'}]}]}]}
    class CP(Batch):
        def update(self,owner,**values):owner.update(values)
        def save(self,force=False):return False
    cp=CP({});target={'targets':{'native:a':{'name':'Alpha'}}}
    assert matches(obj,'JOR','Jordan') and not matches(obj,'ITA','Italy')
    assert facts([{'label':'CA','value':'99'},{'label':'Capacity','value':'2500'}],FM_CLUB)=={'stadiumCapacity':'2500'}
    with TemporaryDirectory() as td:
        assert merge(cp,'JOR','Jordan',obj,'test',Path(td),target)==(1,1)
        staff={'schema':STAFF_SCHEMA,'source':'Sortitoutsi','edition':'FM27','nationUid':'117',
               'roles':[{'uid':'55','url':base+'person/55/jane','name':'Jane','clubUid':'42',
                         'clubName':'Alpha','kind':'coach','role':'Manager (First Team)'}],
               'unboundRoleLabels':[]}
        assert not known_staff_clubs(cp,'ITA','Italy',staff)
        assert merge_staff(cp,'JOR','Jordan',staff,'staff')==1
        snapshot=deepcopy(cp.data)
        assert merge_staff(cp,'JOR','Jordan',staff,'staff')==1 and cp.data==snapshot
        assert merge(cp,'JOR','Jordan',obj,'test',Path(td),target)==(1,1)
        assert cp.data==snapshot
        bad=deepcopy(obj);bad['competitions'][0]['gender']='women'
        try:validate(bad)
        except ValueError:pass
        else:raise AssertionError('foreign gender admitted')
    print('PASS Sortitoutsi archive: exact scope, raw evidence, no-op, FM factual allowlist')
