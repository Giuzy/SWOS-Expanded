"""Offline adapters for saved favorite formats; raw observations, not game ratings."""
from collections import defaultdict
from copy import deepcopy
import re
from urllib.parse import parse_qs, urlsplit

from efem_roster_source import VERSION, present, selected, uid, old_fm_facts, reuse_facts
from fm_roster_source import entity, norm, observe, safe

FM_SCHEMA = 'SWOS_FMBLOG_COMP_CLUBS_V1'
STAFF_SCHEMA = 'EFEM_CLUB_STAFF_EVIDENCE_V1'
from sortitoutsi_bookmark import SCHEMA as SORT_SCHEMA, STAFF_SCHEMA as SORT_STAFF_SCHEMA
# The one standard export every bookmarklet writes from now on (docs/DATA_COMPILER.md).
STANDARD_SCHEMA = 'SWOS_IMPORT_V1'
SCHEMAS = (STANDARD_SCHEMA, FM_SCHEMA, STAFF_SCHEMA, SORT_SCHEMA, SORT_STAFF_SCHEMA, 'EFEM_NATION_CLUBS_V1', 'SWOS_GAP_WORKLIST_V1')


def standard_url(provider, url):
    """https on the declared provider's own sites; no credentials or ports."""
    hosts = {'EFEM': ('efem.club', 'www.efem.club'),
             'FM': ('footballmanagerblog.org', 'www.footballmanagerblog.org', 'sortitoutsi.net',
                    'www.sortitoutsi.net', 'fminside.net', 'www.fminside.net')}[provider]
    p = urlsplit(url)
    return p.scheme == 'https' and p.hostname in hosts and not p.username and not p.password and p.port is None


def standard_validate(obj):
    """provider EFEM (current edition only) or FM (any FM27 site); scope is the FIFA code."""
    if obj.get('schema') != STANDARD_SCHEMA or obj.get('provider') not in ('EFEM', 'FM'):
        raise ValueError('SWOS_IMPORT_V1: provider EFEM or FM required')
    edition = obj.get('edition')
    if not isinstance(edition, str) or (obj['provider'] == 'EFEM' and edition != VERSION) or not re.fullmatch(r'27\.\d+\.\d+', edition):
        raise ValueError('SWOS_IMPORT_V1: current database edition required')
    if not isinstance(obj.get('country'), str) or not re.fullmatch(r'[A-Z]{3}', obj['country']):
        raise ValueError('SWOS_IMPORT_V1: FIFA country code required')
    if not present(obj.get('exporter')) or not isinstance(obj.get('clubs'), list):
        raise ValueError('SWOS_IMPORT_V1: exporter and clubs required')
    seen = set()
    for club in obj['clubs']:
        players = club.get('players', []) if isinstance(club, dict) else None
        if not isinstance(players, list):
            raise ValueError('SWOS_IMPORT_V1: invalid club')
        for row, kind in [(club, 'club')] + [(x, 'player') for x in players]:
            if (not isinstance(row, dict) or not isinstance(row.get('id'), str) or not row['id'].strip()
                    or not present(row.get('name')) or not isinstance(row.get('url'), str)
                    or not standard_url(obj['provider'], row['url'])
                    or not isinstance(row.get('fields', {}), dict)
                    or any(not isinstance(v, str) for v in row.get('fields', {}).values())):
                raise ValueError('SWOS_IMPORT_V1: %s needs id, name, https url and text fields' % kind)
        if club['id'] in seen:
            raise ValueError('SWOS_IMPORT_V1: duplicate club id')
        seen.add(club['id'])
    return obj


def merge_standard(cp,code,country,obj,sha,out,target,aliases=None):
    """Scoped clubs and their squads through the one existing writer (field policy applies)."""
    from efem_bookmark import allowed_clubs, scoped_target
    from efem_roster_source import put
    standard_validate(obj)
    if obj['country'] != code:
        raise ValueError('SWOS_IMPORT_V1 country mismatch')
    clubs = {c['id']: (c['url'], c['name'], {}) for c in obj['clubs']}
    allowed = allowed_clubs(cp,code,scoped_target(target),clubs,aliases or {})
    source = obj['provider']
    players = 0
    for club in obj['clubs']:
        if club['id'] not in allowed:
            continue
        put(cp,code,'clubs',club['id'],club['url'],dict(club.get('fields', {}), name=club['name']),source)
        for p in club.get('players', []):
            values = dict(p.get('fields', {}), name=p['name'], clubSourceId=club['id'])
            if source == 'FM':
                values['club'] = club['name']
            put(cp,code,'players',p['id'],p['url'],values,source)
            players += 1
    cp.save(force=True)
    print('RESULT STANDARD BOOKMARK', code, 'clubs', len(allowed), 'player rows', players,
          'unbound', len(clubs)-len(allowed), 'SHA256', sha, flush=True)
    return len(allowed), players


def fm_route(url, kind, ident):
    if not isinstance(ident,str) or not ident.isdigit() or not isinstance(url,str) or not safe(url,url):
        return False
    p = urlsplit(url)
    return (p.hostname in ('footballmanagerblog.org','www.footballmanagerblog.org')
            and entity(url,kind)==str(ident)
            and bool(re.fullmatch(r'/database/fm27/'+kind+r'/\d+(?:-[^/]+)?/?',p.path)))


def fm_scope(obj):
    """The selected national catalogue is evidence, not the file name."""
    version = obj.get('databaseVersion')
    if obj.get('source')!='FM Blog' or not isinstance(version,str) or not re.fullmatch(r'27\.\d+\.\d+',version):
        raise ValueError('FM Blog current database version required')
    nid = obj.get('nationUid'); url = obj.get('catalogueUrl')
    if not isinstance(nid,str) or not nid.isdigit() or not isinstance(url,str) or not safe(url,url):
        raise ValueError('Invalid FM Blog catalogue identity')
    p = urlsplit(url)
    if p.hostname not in ('footballmanagerblog.org','www.footballmanagerblog.org') or p.path.rstrip('/')!='/database/fm27/competitions' or parse_qs(p.query).get('nationUid')!=[nid]:
        raise ValueError('FM Blog catalogue country mismatch')
    scopes = set()
    for key in ('catalogue','competitions'):
        rows = obj.get(key)
        if not isinstance(rows,list):raise ValueError('Invalid FM Blog '+key)
        for c in rows:
            if not isinstance(c,dict) or c.get('nationUid')!=nid or not fm_route(c.get('url'),'competitions',c.get('uid')):
                raise ValueError('Invalid FM Blog competition identity')
            code,name=c.get('nation'),c.get('countryName')
            if not isinstance(code,str) or not re.fullmatch(r'[A-Z]{3}',code) or not present(name):
                raise ValueError('FM Blog competition country missing')
            if key=='competitions' and not isinstance(c.get('clubs'),list):
                raise ValueError('Invalid FM Blog club list')
            scopes.add((code,name))
    if len(scopes)!=1:raise ValueError('Ambiguous FM Blog country scope')
    return next(iter(scopes))


def fm_matches(obj,code,country):
    actual,name=fm_scope(obj)
    return actual==code and norm(name)==norm(country)


def staff_view(obj):
    """Adapt explicit staff pages to the existing EFEM reader, not to full rosters."""
    if obj.get('edition')!=VERSION or not present(obj.get('country')) or not isinstance(obj.get('clubs'),list):
        raise ValueError('Invalid EFEM staff archive')
    clubs=[]
    for c in obj['clubs']:
        if not isinstance(c,dict) or c.get('edition')!=VERSION or uid(c.get('source',''),'clubs')!=str(c.get('id')):
            raise ValueError('Invalid EFEM staff club identity')
        header=c.get('header') or {}
        if not isinstance(header,dict):raise ValueError('Invalid EFEM staff header')
        sections={k:c[v] for k,v in (('Staff','staff'),('Overview','overview')) if isinstance(c.get(v),dict)}
        clubs.append(dict(c,clubHeader=header,crestCandidates=header.get('images',[]),sections=sections))
    return dict(obj,schema='EFEM_NATION_CLUBS_V1',sourceSchema=STAFF_SCHEMA,clubs=clubs)


def merge_fmblog(cp,code,country,obj,sha,out,target,aliases=None):
    from efem_bookmark import Batch, allowed_clubs, matches_name, scoped_target, valid_value
    if not fm_matches(obj,code,country):raise ValueError('FM Blog archive country mismatch')
    clubs={}; conflicts=set(); rows=defaultdict(list)
    for c in obj['competitions']:
        for club in c['clubs']:
            if not isinstance(club,dict):continue
            cid=club.get('uid');name=club.get('name');url=club.get('url')
            # Linked squads are not new independent clubs. Legacy direct club URLs
            # are leads only, even when entityKind was not exported yet.
            if club.get('entityKind') not in (None,'CLUB') or club.get('parentClubUid') or not present(name) or not fm_route(url,'clubs',cid):continue
            if club.get('competitionUid') not in (None,c['uid']):continue
            if cid in clubs and not matches_name(clubs[cid][1],name,code):conflicts.add(cid)
            clubs[cid]=(url,name,{})
            rows[cid].append((c,club))
    allowed=allowed_clubs(cp,code,scoped_target(target),clubs,aliases or {})
    accepted=set(allowed)-conflicts
    old=cp.data.get('fmResearch',{}).get(code,{})
    batch=Batch({'fmResearch':{code:deepcopy(old)}})
    observed=batch.data['fmResearch']; staff=defaultdict(list)
    for key in ('coaches','chairmen'):
        for r in obj.get(key,[]) or []:
            if isinstance(r,dict) and r.get('clubUid') in accepted:staff[r['clubUid']].append(r)
    competition_ids=set(); count=0
    for cid in sorted(accepted):
        for c,club in rows[cid]:
            name,url=club['name'],club['url'];profile=club.get('profile') or {}
            valid_profile=(isinstance(profile,dict) and str(profile.get('uid'))==str(cid) and fm_route(profile.get('url'),'clubs',cid) and norm(profile.get('sourceTitle',''))==norm(name))
            fields={}
            # Only admitted, unambiguous factual fields enter the old FM fallback.
            # All CA/PA/REP/kit/stadium raw labels are kept in bookmarkEvidence.
            candidates=[club]+([profile] if valid_profile else [])
            for k,rawkey in (('wageBudget','wageBudget'),('stadiumCapacity','stadiumCapacity')):
                vals={v for x in candidates if x.get(rawkey) is not None and (v:=valid_value(k,str(x[rawkey]))) is not None}
                if len(vals)==1:fields[k]=next(iter(vals))
            crest=club.get('crestUrl')
            if isinstance(crest,str):
                u=urlsplit(crest)
                if u.scheme=='https' and u.hostname=='media.footballmanagerblog.org' and not u.username and not u.password and u.port in (None,443) and re.search(r'/clubs/'+re.escape(str(cid))+r'\.(?:png|webp|jpg)$',u.path,re.I):fields['crest']=crest
            record={'id':str(cid),'name':name,'fields':fields,'players':{},'catalogUrl':obj['catalogueUrl'],
                    'sourceNation':country,'rosterScope':'NO_PLAYER_ROWS_IN_CLUB_EXPORT',
                    'bookmarkEvidence':{'schema':FM_SCHEMA,'databaseVersion':obj['databaseVersion'],
                        'scope':'SOURCE_OBSERVATION_NOT_CUTOFF_OR_NATIVE_BINDING','club':club,
                        'competitionUid':c['uid'],'competitionUrl':c['url'],'staff':staff[cid]}}
            observe(batch,observed,code,url,record);count+=1
            competition_ids.add(c['uid'])
    for c in obj['catalogue']+obj['competitions']:
        if c['uid'] not in competition_ids:continue
        record={'id':c['uid'],'name':c.get('name'),'fields':{},'players':{},
                'bookmarkEvidence':{'schema':FM_SCHEMA,'databaseVersion':obj['databaseVersion'],
                    'scope':'SOURCE_COMPETITION_NOT_CERTIFIED_FORMAT_OR_MEMBERSHIP',
                    'competition':{k:v for k,v in c.items() if k!='clubs'}}}
        observe(batch,observed,code,c['url'],record)
    updated=observed[code]
    if updated!=old:cp.update(cp.ensure(cp.data,'fmResearch',{}),**{code:updated})
    cp.save(force=True)
    print('RESULT FM BLOG BOOKMARK',code,'clubs',len(accepted),'club observations',count,
          'competitions',len(competition_ids),'unbound',len(clubs)-len(accepted),'archive SHA256',sha,flush=True)
    return len(accepted),len(competition_ids)


def fill_fm_gaps(cp,code,out,target,aliases=None):
    """After all files: fill only uncontested facts of known, scoped EFEM clubs."""
    from efem_bookmark import Batch, allowed_clubs, scoped_target
    own=cp.data.get('efemResearch',{}).get(code,{})
    clubs={r['id']:('',selected(r,'name'),{}) for r in own.values() if r['kind']=='clubs' and present(selected(r,'name'))}
    allowed=allowed_clubs(cp,code,scoped_target(target),clubs,aliases or {})
    batch=Batch({'efemResearch':{code:deepcopy(own)}})
    prior=old_fm_facts(out,cp,code)
    # Only same-UID documented name variants may bridge source spellings.
    from efem_bookmark import bookmark_alias_matches, matches_name, stored_bookmark_names
    for cid in sorted(allowed):
        names=[t for t in target['targets'].values() if t['name'] in allowed[cid]]
        saved=stored_bookmark_names(own['clubs:'+cid],cid)
        current=clubs[cid][1]
        prior[0][cid]=[(current if (any(matches_name(n,s,code) for s in saved) or
                            any(bookmark_alias_matches(t,cid,current,code) and bookmark_alias_matches(t,cid,n,code)
                                for t in names)) else n,url,v)
                       for n,url,v in prior[0].get(cid,[])]
        reuse_facts(batch,code,cid,current,[],prior)
    updated=batch.data['efemResearch'][code]
    additions=[]
    for cid in sorted(allowed):
        key='clubs:'+cid
        for field in sorted(updated[key].get('fields',{})):
            if not present(selected(own[key],field)) and present(selected(updated[key],field)):
                additions.append((cid,clubs[cid][1],field))
    if updated!=own:cp.update(cp.ensure(cp.data,'efemResearch',{}),**{code:updated})
    cp.save(force=True)
    for cid,name,field in additions:
        print('FM GAP FILLED',code,cid,name,field,flush=True)
    print('RESULT FM GAP FILL',code,'new fields',len(additions),'clubs',len({x[0] for x in additions}),flush=True)
    return len(additions)


def selftest():
    from tempfile import TemporaryDirectory
    from pathlib import Path
    from efem_bookmark import Batch
    from efem_roster_source import put
    class CP(Batch):
        def update(self,owner,**values):owner.update(values)
        def save(self,force=False):return False
    base='https://www.footballmanagerblog.org/database/fm27/'
    club={'uid':'42','name':'Alpha','url':base+'clubs/42-alpha','entityKind':'CLUB','wageBudget':'£500','ca':78,'pa':90,'reputation':60}
    comp={'uid':'1','name':'League','url':base+'competitions/1-league','nation':'JOR','nationUid':'117','countryName':'Jordan','ca':50}
    obj={'schema':FM_SCHEMA,'source':'FM Blog','databaseVersion':'27.1.1','nationUid':'117','catalogueUrl':base+'competitions?nationUid=117','catalogue':[comp],
         'competitions':[dict(comp,clubs=[club,dict(club,uid='43',url=base+'clubs/43-beta',name='Beta',entityKind='LINKED_SQUAD')])]}
    cp=CP({});target={'targets':{'native:a':{'name':'Alpha'},'native:b':{'name':'Beta'}}}
    with TemporaryDirectory() as td:
        out=Path(td);before=deepcopy(obj)
        put(cp,'JOR','clubs','42','https://efem.club/clubs/42-Alpha',{'name':'Alpha','ca':'120'},'EFEM')
        assert merge_fmblog(cp,'JOR','Jordan',obj,'sha',out,target)==(1,1)
        assert obj==before
        records=cp.data['fmResearch']['JOR'];r=next(iter(records[club['url']].values()))
        assert r['bookmarkEvidence']['club']['ca']==78 and 'ca' not in r['fields']
        assert base+'clubs/43-beta' not in records
        assert selected(cp.data['efemResearch']['JOR']['clubs:42'],'wageBudget') is None
        assert fill_fm_gaps(cp,'JOR',out,target)==1
        assert selected(cp.data['efemResearch']['JOR']['clubs:42'],'wageBudget')=='£500'
        assert selected(cp.data['efemResearch']['JOR']['clubs:42'],'ca')=='120'
        prior=deepcopy(cp.data)
        merge_fmblog(cp,'JOR','Jordan',obj,'sha',out,target);assert fill_fm_gaps(cp,'JOR',out,target)==0
        assert cp.data==prior
        try:merge_fmblog(cp,'ITA','Italy',obj,'sha',out,target)
        except ValueError:pass
        else:raise AssertionError('foreign country accepted')
        assert cp.data==prior
        std={'schema':STANDARD_SCHEMA,'provider':'EFEM','edition':VERSION,'country':'JOR','exporter':'test 1',
             'clubs':[{'id':'42','name':'Alpha','url':'https://efem.club/clubs/42-Alpha','fields':{'stadiumCapacity':'900'},
                       'players':[{'id':'7','name':'One Player','url':'https://efem.club/players/7-One',
                                   'fields':{'nationality':'Jordan','dateOfBirth':'2000-01-02'}}]},
                      {'id':'99','name':'Unknown Town','url':'https://efem.club/clubs/99-U','fields':{}}]}
        assert merge_standard(cp,'JOR','Jordan',std,'sha2',out,target)==(1,1)
        own=cp.data['efemResearch']['JOR']
        assert selected(own['players:7'],'clubSourceId')=='42' and 'clubs:99' not in own
        again=deepcopy(cp.data);merge_standard(cp,'JOR','Jordan',std,'sha2',out,target);assert cp.data==again
        for bad in (dict(std,provider='X'),dict(std,country='ITA'),dict(std,edition='26.2.0'),
                    dict(std,clubs=std['clubs']+std['clubs'][:1])):
            try:merge_standard(cp,'JOR','Jordan',bad,'sha3',out,target)
            except ValueError:continue
            raise AssertionError('unsafe standard archive accepted')
        assert cp.data==again
        # A partial/conflicting second archive is not a new selected value.
        changed=deepcopy(obj);changed['competitions'][0]['clubs'][0]['wageBudget']='£900'
        merge_fmblog(cp,'JOR','Jordan',changed,'sha2',out,target);fill_fm_gaps(cp,'JOR',out,target)
        assert selected(cp.data['efemResearch']['JOR']['clubs:42'],'wageBudget')=='£500'
        x={'schema':STAFF_SCHEMA,'edition':VERSION,'country':'Jordan','source':'https://efem.club/clubs/42-Alpha',
           'clubs':[{'id':'42','edition':VERSION,'source':'https://efem.club/clubs/42-Alpha','header':{'html':'<a href="/nations/117-Jordan">Jordan</a>'},'staff':{'pages':[]}}]}
        adapted=staff_view(x)
        assert adapted['sourceSchema']==STAFF_SCHEMA and adapted['clubs'][0]['sections']=={'Staff':{'pages':[]}}
    print('PASS favorite formats: raw FM values, scope, linked squads, missing-only fields, no-op, staff adapter')
