"""Offline EFEM bookmark archives -> existing country research Store; no native binding."""
import base64
import gzip
import hashlib
import json
import re
import tempfile
import os
from collections import defaultdict
from copy import deepcopy
from datetime import date
from pathlib import Path
from urllib.parse import urlsplit, parse_qs, unquote, urljoin

from efem_roster_source import (VERSION, CLUB, PLAYER, CLUB_FIELDS, PLAYER_FIELDS, FM_CLUB, FM_PLAYER, present, uid, selected,
    put, norm, verified_club_name, fields_from_lines, CLUB_LABELS, PLAYER_LABELS, club_missing,
    roster_gap, club_query, status, query_record, current_or_fallback, target_aliases, target_alias_for, membership)
from fm_roster_source import DOM, entity, HOSTS
from roster_storage import atomic
from efem_assets import stored_crest, image_format, save_coach

CLUB_MAP = dict(CLUB_LABELS, **{'youth coaching':'coaching','weekly wage budget':'wageBudget',
    'efem score':'efemScore','player rating':'playerRating','staff rating':'staffRating'})
CLUB_MAP = {k:v for k,v in CLUB_MAP.items() if k not in ('players','staff')}
PLAYER_MAP = dict(PLAYER_LABELS, **{'potential ability':'pa','weekly wage':'wage','date of birth':'dateOfBirth',
    'dob':'dateOfBirth','contract expires':'contract','contract end':'contract','contract until':'contract',
    'height':'height','weight':'weight','preferred foot':'foot','foot':'foot','current club':'club',
    'maximum potential':'maxPotential','predicted potential':'predictedPotential'})
STAFF_MAP = dict(PLAYER_MAP, **{'job':'job','staff role':'job','reputation':'reputation'})
EXTRA_PLAYER = ('dateOfBirth','maxPotential','height','weight','foot','physicalAttributes','technicalAttributes','mentalAttributes')
ATTR_LABELS = {
    'physicalAttributes':('acceleration','agility','balance','jumping reach','natural fitness','pace','stamina','strength'),
    'technicalAttributes':('corners','crossing','dribbling','finishing','first touch','free kick taking','heading','long shots','long throws','marking','passing','penalty taking','tackling','technique'),
    'mentalAttributes':('aggression','anticipation','bravery','composure','concentration','decisions','determination','flair','leadership','off the ball','positioning','teamwork','vision','work rate'),
    'goalkeepingAttributes':('aerial reach','command of area','communication','eccentricity','handling','kicking','one on ones','reflexes','rushing out','tendency to punch','throwing'),
}
NUMERIC = {'age','ca','pa','maxPotential','predictedPotential','efemScore','reputation','training','youth','coaching','recruit','totalFacilities','youthIntake','playerRating','staffRating','stadiumCapacity'}
MONEY = {'squadValue','averagePlayerValue','transferBudget','wageBudget','wage','value','estimatedBuyPrice','recommendedBuyPrice'}


def pages(record, section):
    return record.get('sections',{}).get(section,{}).get('pages',[])


def title(record):
    return str(record.get('title','')).split(' - Football Manager',1)[0].strip()


def catalogue_scope(obj):
    """Explicit male national catalogue exported even from an individual club page."""
    if obj.get('schema')!='EFEM_NATION_CLUBS_V1' or not obj.get('catalogueSource'):
        return None
    url=obj['catalogueSource']; country=obj.get('catalogueCountry'); ident=obj.get('catalogueNationId')
    if not isinstance(url,str) or not isinstance(country,str) or not country.strip() or not isinstance(ident,str) or not ident.isdigit():
        raise ValueError('Invalid EFEM catalogue scope')
    p=urlsplit(url); q=parse_qs(p.query)
    if (p.scheme!='https' or p.hostname not in ('efem.club','www.efem.club') or p.username or p.password or
        p.port not in (None,443) or p.path.rstrip('/')!='/clubs' or
        [x.casefold() for x in q.get('gender',[])]!=['male'] or
        len(q.get('filters',[]))!=1 or not q['filters'][0].startswith('nation.c.') or
        norm(title(obj))!=norm(country) or obj.get('edition')!=VERSION):
        raise ValueError('Invalid EFEM national male catalogue')
    filter_name=norm(q['filters'][0][9:])
    if filter_name!=norm(country):
        # The catalogue widget can export a partially typed nation filter.
        # It is not identity evidence on its own: require the exact declared
        # nation and every selected male club's validated national ID.
        if len(filter_name)<3 or not norm(country).startswith(filter_name) or not catalogue_target_rows(obj,(country,ident)):
            raise ValueError('Invalid EFEM national male catalogue')
    return country,ident


def catalogue_target_name(row):
    """Exporter may concatenate two identical display labels in the same row."""
    name=' '.join(str(row.get('name') or '').split()); words=name.split(); half=len(words)//2
    if half and len(words)==2*half and words[:half]==words[half:]:
        name=' '.join(words[:half])
    return name


def catalogue_target_rows(obj,scope):
    country,ident=scope
    result={}
    for row in obj.get('targets',[]):
        if not isinstance(row,dict):raise ValueError('Invalid EFEM catalogue target')
        cid=str(row.get('id','')); url=row.get('url',''); name=catalogue_target_name(row)
        if (not name or uid(url,'clubs')!=cid or str(row.get('countryId'))!=ident or
            norm(row.get('country'))!=norm(country) or str(row.get('gender','')).casefold()!='male' or
            row.get('patch') not in (None,VERSION)):
            raise ValueError('Invalid EFEM catalogue target scope: '+cid)
        if cid in result and result[cid]!=row:raise ValueError('Conflicting EFEM catalogue target: '+cid)
        result[cid]=row
    return result


def header_key(text):
    return ' '.join(re.sub('[↕↑↓]','',str(text)).lower().split())


def read_archive(path):
    path=Path(path)
    with path.open('rb') as f: magic=f.read(2)
    raw=path.read_bytes()
    # No execution of saved HTML or scripts. GZIP and plain JSON share one reader.
    payload=gzip.decompress(raw) if magic==b'\x1f\x8b' else raw
    obj=json.loads(payload.decode('utf-8-sig'))
    if not isinstance(obj,dict):raise ValueError('Archivio JSON non valido')
    from bookmark_formats import FM_SCHEMA, STAFF_SCHEMA, fm_scope, staff_view
    from sortitoutsi_bookmark import SCHEMA as SORT_SCHEMA, STAFF_SCHEMA as SORT_STAFF_SCHEMA, validate as sort_validate, validate_staff
    if obj.get('schema')=='SWOS_IMPORT_V1':
        from bookmark_formats import standard_validate
        standard_validate(obj)
        return obj,hashlib.sha256(raw).hexdigest()
    if obj.get('schema')==SORT_STAFF_SCHEMA:
        validate_staff(obj)
        return obj,hashlib.sha256(raw).hexdigest()
    if obj.get('schema')==SORT_SCHEMA:
        sort_validate(obj)
        return obj,hashlib.sha256(raw).hexdigest()
    if obj.get('schema')==FM_SCHEMA:
        fm_scope(obj)
        return obj,hashlib.sha256(raw).hexdigest()
    if obj.get('schema')==STAFF_SCHEMA:obj=staff_view(obj)
    if obj.get('edition')!=VERSION:
        raise ValueError('Archivio EFEM 27.0.0 richiesto')
    if obj.get('schema')=='SWOS_GAP_WORKLIST_V1':
        if not isinstance(obj.get('observations',[]),list):raise ValueError('Osservazioni complementari non valide')
    elif 'clubs' in obj:
        if not isinstance(obj['clubs'],list) or obj.get('schema')!='EFEM_NATION_CLUBS_V1':raise ValueError('Schema nazionale non riconosciuto')
    elif not isinstance(obj.get('sections'),dict) or not uid(obj.get('source',''),'clubs'):
        raise ValueError('Schema club non riconosciuto')
    return obj,hashlib.sha256(raw).hexdigest()


def valid_value(key,value):
    if not isinstance(value,str):return None
    value=' '.join(value.split())
    if not present(value):return None
    if key in NUMERIC and not re.fullmatch(r'\d[\d,.]*(?:\s*seats)?',value,re.I):return None
    if key in MONEY and not re.fullmatch(r'(?:[£€$]\s*)?\d[\d,.]*(?:\s*[kKmMbB])?(?:\s*(?:per week|/week|p/w))?',value,re.I):return None
    if key in ('dateOfBirth','contract') and re.match(r'^(?:0001|1900)-',value):return None
    if key=='dateOfBirth':
        try:
            if date.fromisoformat(value).year<1900:return None
        except ValueError:return None
    if key=='height' and not re.fullmatch(r'\d{2,3}(?:\s*cm)?',value,re.I):return None
    if key=='weight' and not re.fullmatch(r'\d{2,3}(?:\s*kg)?',value,re.I):return None
    return value


def unique_fields(observations):
    vals=defaultdict(set)
    for key,value in observations:
        v=valid_value(key,value)
        if v is not None:vals[key].add(v)
    return {k:next(iter(v)) for k,v in vals.items() if len(v)==1}


def table_rows(snapshots, kind, name_header, aliases, *, loan_sink=None):
    for page in snapshots:
        for table in page.get('tables',[]):
            if not table:continue
            headers=[header_key(c.get('text','')) for c in table[0]]
            if name_header not in headers:continue
            idx=headers.index(name_header)
            for row in table[1:]:
                if idx>=len(row):continue
                cell=row[idx];name=cell.get('text','').strip()
                links={uid(x,kind):x for x in cell.get('links',[]) if isinstance(x,str) and uid(x,kind)}
                if len(links)!=1 or not present(name):continue
                ident,url=next(iter(links.items()));items=[]
                contexts={k:header_key(c.get('text','')) for k,c in zip(headers,row)}
                if contexts.get('gender') in ('female','women','woman') or contexts.get('squad') in ('youth','under 19','under 21','reserve','reserves','b team'):continue
                loan_fields=('loan from','loan to','on loan','loan expires','loan end')
                if kind=='players' and any(contexts.get(k) and contexts[k] not in ('no','none','-','n/a') for k in loan_fields):
                    if loan_sink is not None:
                        # Keep explicit raw labels/links, not an inferred owning or registered club.
                        facts=[{'field':key,'value':c.get('text',''),'links':list(c.get('links',[]))}
                               for key,c in zip(headers,row) if key in loan_fields or key in ('club','team','contract','contract expires')]
                        loan_sink.append({'source':'EFEM','sourceId':ident,'name':name,'profileUrl':url,
                                          'fields':facts,'version':VERSION,'scope':'LOAN_OBSERVATION_NOT_REGISTRATION_OR_RETURN'})
                    continue
                for key,c in zip(headers,row):
                    dst=aliases.get(key)
                    if not dst:continue
                    val=c.get('text','')
                    if dst=='nationality' and not val.strip():
                        val=' / '.join(i.get('alt','').removesuffix(' Flag') for i in c.get('images',[]) if i.get('alt'))
                    items.append((dst,val))
                yield ident,url,name,unique_fields(items),cell


def explicit_fields(snapshots,mapping):
    items=[]
    for snap in snapshots:
        items.extend(fields_from_lines(snap.get('text',''),mapping).items())
    return unique_fields(items)


def club_header(record):
    h=record.get('clubHeader',{}).get('html','')
    if not h:
        for section in ('Overview','Infrastructure','Players','Staff'):
            for p in pages(record,section):
                nodes=[n for n in DOM(p.get('html','')).root.walk() if n.attrs.get('id')=='club-header-card']
                if nodes:return nodes[0]
    return DOM(h).root if h else None


def country_matches(header,country):
    if header is None:return False
    return any(re.match(r'^/nations/(?:27\.0\.0/)?\d+',urlsplit(a.attrs.get('href','')).path) and
               norm(a.txt())==norm(country) for a in header.walk('a'))


def crest_candidate(cell,ident,name):
    # The observed EFEM Next image wraps the public logo URL. Do not fetch it here.
    candidates=[]
    for img in cell.get('images',[]):
        url=img.get('url','');alt=img.get('alt','');parts=urlsplit(url)
        if parts.scheme!='https' or parts.hostname not in ('efem.club','www.efem.club') or parts.username or parts.password:continue
        original=parse_qs(parts.query).get('url',[url])[0] if parts.path=='/_next/image' else url
        if (verified_club_name(alt,name) or norm(alt)==norm(name+' logo') or norm(alt)==norm(name+' crest')) and re.search(r'/logos/'+re.escape(ident)+r'\.(?:png|webp|jpg)$',unquote(urlsplit(original).path),re.I):
            candidates.append((original,img))
    if len({u for u,_ in candidates})!=1:return None
    return next((i for _,i in candidates if i.get('data')),candidates[0][1])


def scoped_target(target, *, publication=False):
    """Use the existing research catalogue, never the entire EFEM nation list.
    Native/pool/approved expansion takes precedence over unrelated nominal leads.
    For a country without native clubs, its existing nominal catalogue is the scope.
    """
    targets=target.get('targets',{})
    active={k:v for k,v in targets.items() if k.startswith(('native:','pool:','research:'))}
    # The fallback is useful for source collection, not authorization to
    # create a game club. Archive-only candidates remain in the Store.
    return dict(target,targets=active if publication else
                (active or {k:v for k,v in targets.items() if k.startswith('candidate:')}))


def name_key(name,code):
    value=re.sub(r'\s*\('+re.escape(code)+r'\)\s*$','',str(name or ''),flags=re.I)
    # Conventional terminal designations only; never strip B, academy, city or gender.
    value=re.sub(r'^Club\s+','',value,flags=re.I)
    return re.sub(r'\s+(?:FC|FBC|SC|Football Club|Fútbol Club|Sporting Club)\s*$','',value,flags=re.I).strip()


def matches_name(a,b,code):
    return verified_club_name(name_key(a,code),name_key(b,code))


def bookmark_alias_matches(target_row,cid,name,code):
    alias=target_row.get('bookmarkAlias')
    return bool(alias and alias['sourceId']==cid and
                any(matches_name(n,name,code) for n in alias['sourceNames']))


def stored_bookmark_names(row,cid):
    return [n['name'] for n in row.get('bookmarkNames',[])
            if isinstance(n,dict) and n.get('edition')==VERSION and
            uid(n.get('url',''),'clubs')==cid and isinstance(n.get('name'),str)]


def target_matches(cp,code,target,cid,name,aliases,profile_names=()):
    found=[]
    old=cp.data.get('efemResearch',{}).get(code,{}).get('clubs:'+cid,{})
    known_name=selected(old,'name')
    saved=stored_bookmark_names(old,cid)
    variants=[name,*profile_names]
    if any(matches_name(n,name,code) for n in [known_name,*saved]):
        variants.extend(saved)
    for t in target['targets'].values():
        label=t['name'];rec=query_record(cp,code,club_query(label));known=rec.get('clubSourceId')
        alias=target_alias_for(aliases,code,label,target)
        if known and str(known)!=cid:continue
        if alias and alias[2]!=cid:continue
        if t.get('bookmarkAlias'):
            if any(bookmark_alias_matches(t,cid,n,code) for n in variants):found.append(label)
            continue
        if (known and str(known)==cid and any(matches_name(known_name,n,code) for n in variants)) or (alias and alias[2]==cid and any(matches_name(alias[0],n,code) for n in variants)) or any(matches_name(label,n,code) for n in variants):
            found.append(label)
    return sorted(set(found))


def allowed_clubs(cp,code,target,clubs,aliases,profile_names=None):
    # Reject both one-to-many and many-to-one claims, not just duplicate UIDs.
    reverse=defaultdict(set);forward={}
    for cid,(_,name,_) in clubs.items():
        labels=target_matches(cp,code,target,cid,name,aliases,(profile_names or {}).get(cid,()));forward[cid]=labels
        for label in labels:reverse[label].add(cid)
    return {cid:labels for cid,labels in forward.items() if len(labels)==1 and all(len(reverse[label])==1 for label in labels)}


class Batch:
    def __init__(self,data):self.data=data
    def ensure(self,owner,key,default):return owner.setdefault(key,default)
    def append(self,owner,value):owner.append(value)
    def save(self):return False


def structured_club_fields(record,cid):
    """Only labelled same-edition evidence attached to the exact source club."""
    fields=record.get('clubFields') or {}
    evidence=record.get('fieldEvidence') or {}
    conflicts=record.get('directConflicts') or {}
    if not all(isinstance(x,dict) for x in (fields,evidence,conflicts)):
        raise ValueError('Malformed structured club fields')
    result={}
    for k,value in fields.items():
        e=evidence.get(k)
        if k not in CLUB_FIELDS or k in conflicts or not isinstance(e,dict):continue
        if (e.get('edition')!=VERSION or uid(e.get('source',''),'clubs')!=cid or
                e.get('value')!=value):continue
        section=e.get('section')
        if section!='Public structured club' and not (section=='Public structured staff' and k in ('manager','chairman')):
            continue
        v=valid_value(k,value)
        if v is not None:result[k]=v
    return result


def merge_archive(cp,code,country,obj,sha,out,target,root=None,aliases=None):
    """Trust actual male roster rows in the selected current edition; defer only contradictions."""
    out=Path(out);nation=uid(obj.get('source',''),'nations');national='clubs' in obj
    if national and nation and (str(obj.get('nationId',nation))!=nation or norm(title(obj))!=norm(country)):
        raise ValueError('Archivio nazionale non corrisponde allo Stato selezionato')
    scope=catalogue_scope(obj)
    if scope and norm(scope[0])!=norm(country):
        raise ValueError('Archivio nazionale non corrisponde allo Stato selezionato')
    if national and not scope and not nation and not uid(obj.get('source',''),'clubs'):
        raise ValueError('Origine archivio non riconosciuta')
    target=scoped_target(target);aliases=aliases or {}
    own=deepcopy(cp.data.get('efemResearch',{}).get(code,{}));batch=Batch({'efemResearch':{code:own}})
    notes=[];clubs={};people=defaultdict(list);staff=defaultdict(list);managers={};crests={};bad_clubs=set();loans=defaultdict(list);profile_names=defaultdict(list);profile_records=defaultdict(list)
    selected_ids={str(t.get('id')) for t in obj.get('targets',[]) if uid(t.get('url',''),'clubs')==str(t.get('id'))}
    for cid,url,name,values,cell in table_rows((obj.get('listing') or {}).get('pages',[]) if nation else [],'clubs','club',CLUB_MAP):
        if selected_ids and cid not in selected_ids:continue
        if cid in clubs and not matches_name(clubs[cid][1],name,code):bad_clubs.add(cid);continue
        clubs[cid]=(url,name,values);crest=crest_candidate(cell,cid,name)
        if crest:crests[cid]=crest
    if scope:
        for cid,t in catalogue_target_rows(obj,scope).items():
            values=t.get('listingMetrics') or {}
            vals={k:v for k,value in values.items() if k in CLUB_FIELDS and (v:=valid_value(k,value)) is not None}
            clubs[cid]=(t['url'],catalogue_target_name(t),vals)
    elif national and nation:
        for t in obj.get('targets',[]):
            cid=str(t.get('id',''));url=t.get('url','');name=t.get('name','')
            if uid(url,'clubs')==cid and present(name):clubs.setdefault(cid,(url,name,{}))
    for c in obj.get('clubs',[]) if national else [obj]:
        url=c.get('source','');cid=uid(url,'clubs');name=title(c)
        if not cid or c.get('edition')!=VERSION or not name:
            notes.append('Club UID/edizione mancante: '+str(url));continue
        head=club_header(c)
        if (head is not None and not country_matches(head,country)) or (head is None and cid not in clubs):
            notes.append('Paese del club non corrispondente/non esposto: '+name);continue
        if scope and cid not in clubs:
            notes.append('Club non presente nel catalogo nazionale esportato '+cid);continue
        profile_name=name
        same_scope=bool(scope and head is not None and any(
            uid(urljoin(url,a.attrs.get('href','')),'nations')==scope[1] and
            norm(a.txt())==norm(country) for a in head.walk('a')))
        if cid in clubs and not matches_name(clubs[cid][1],name,code):
            # Same exact source UID and national UID, not fuzzy name matching.
            if not same_scope:
                notes.append('Conflitto nome club '+cid);continue
        if same_scope:
            if profile_name not in profile_names[cid]:profile_names[cid].append(profile_name)
            record={'name':profile_name,'url':url,'edition':VERSION}
            if record not in profile_records[cid]:profile_records[cid].append(record)
        if scope and cid in clubs:name=clubs[cid][1]
        vals=explicit_fields(pages(c,'Overview')+pages(c,'Infrastructure'),CLUB_MAP)
        if scope:
            for k in c.get('directConflicts') or {}:vals.pop(k,None)
            for k,v in structured_club_fields(c,cid).items():
                if k not in vals or vals[k]==v:vals[k]=v
                else:
                    notes.append('Conflitto campo strutturato '+cid+' '+k)
                    vals.pop(k,None)
        old=clubs.get(cid,('','',{}))[2];clubs[cid]=(url,name,dict(old,**vals))
        imgs=list(c.get('crestCandidates',[]))
        if head is not None:imgs.extend({'alt':i.attrs.get('alt',''),'url':urljoin(url,i.attrs.get('src',''))} for i in head.walk('img'))
        crest=crest_candidate({'images':imgs},cid,name)
        if not crest and same_scope:
            crest=crest_candidate({'images':imgs},cid,profile_name)
        if crest:crests[cid]=crest
        for pid,purl,pname,fields,_ in table_rows(pages(c,'Players'),'players','name',PLAYER_MAP,loan_sink=loans[cid]):
            people[pid].append((cid,purl,pname,fields))
        for sid,surl,sname,fields,_ in table_rows(pages(c,'Staff'),'staff','name',STAFF_MAP):
            staff[cid].append((sid,surl,sname,fields))
    if not national and not clubs:raise ValueError('Club non corrisponde allo Stato selezionato')
    allowed={cid:labels for cid,labels in allowed_clubs(cp,code,target,clubs,aliases,profile_names).items() if cid not in bad_clubs}
    excluded=set(clubs)-set(allowed)
    for cid in sorted(excluded):print('EFEM BOOKMARK FUORI CATALOGO / IDENTITA AMBIGUA',cid,clubs[cid][1],flush=True)
    def add(kind,ident,url,values):
        old=own.get(kind+':'+ident,{})
        # Add only missing values; retain a known EFEM or FM fact and flag disagreement.
        additions={}
        for k,v in values.items():
            current=selected(old,k)
            if not present(current):additions[k]=v;continue
            if k in ATTR_LABELS:
                try:a,b=json.loads(current),json.loads(v)
                except ValueError:continue
                if isinstance(a,dict) and isinstance(b,dict):
                    merged=dict(b,**a)
                    if merged!=a:additions[k]=json.dumps(merged,ensure_ascii=False,sort_keys=True)
            elif current!=v:notes.append('Valore esistente conservato '+kind+':'+ident+' '+k)
        return put(batch,code,kind,ident,url,additions,'EFEM')
    accepted=set()
    for cid,(url,name,vals) in clubs.items():
        if cid not in allowed:continue
        old=own.get('clubs:'+cid,{})
        if present(selected(old,'name')) and not matches_name(selected(old,'name'),name,code):
            notes.append('Conflitto UID club '+cid);continue
        if any('clubs:'+cid in rows for c,rows in cp.data.get('efemResearch',{}).items() if c!=code):
            notes.append('UID club presente in altro Stato '+cid);continue
        add('clubs',cid,url,dict(vals,name=name));accepted.add(cid)
        if profile_records.get(cid):
            records=own['clubs:'+cid].setdefault('bookmarkNames',[])
            for record in profile_records[cid]:
                if record not in records:records.append(record)
        if cid in crests:
            im=crests[cid];add('clubs',cid,url,{'crest':im['url']})
            data=im.get('data','')
            match=re.fullmatch(r'data:(image/(?:png|jpeg|webp));base64,(.+)',data)
            if match and len(data)<=6*1024*1024:
                try:
                    raw=base64.b64decode(match[2],validate=True);ext=image_format(raw,match[1])
                    if ext:
                        digest=hashlib.sha256(raw).hexdigest();rel=f'crests/{code}/{cid}/{digest}.{ext}';path=out/rel
                        if not path.resolve().is_relative_to(out.resolve()):raise ValueError('Percorso stemma non valido')
                        if not path.exists():
                            path.parent.mkdir(parents=True,exist_ok=True)
                            with tempfile.NamedTemporaryFile(dir=path.parent,delete=False) as f:
                                tmp=Path(f.name);f.write(raw);f.flush();os.fsync(f.fileno())
                            try:
                                if not path.exists():os.replace(tmp,path)
                            finally:tmp.unlink(missing_ok=True)
                        if stored_crest(out,rel,digest,code,cid) and not stored_crest(out,selected(own['clubs:'+cid],'crestFile'),selected(own['clubs:'+cid],'crestSha256'),code,cid):
                            put(batch,code,'clubs',cid,url,{'crestFile':rel,'crestSha256':digest},'EFEM')
                except (OSError,ValueError) as e:notes.append('Stemma '+cid+': '+str(e))
    loan_ids=set()
    for cid in sorted(accepted):
        if not loans.get(cid):continue
        records=own['clubs:'+cid].setdefault('bookmarkLoanObservations',[])
        for row in loans[cid]:
            fact=dict(row,listingClubSourceId=cid,listingClubUrl=clubs[cid][0],archiveSha256=sha,country=code)
            if fact not in records:records.append(fact)
            loan_ids.add(row['sourceId'])
    profiles=defaultdict(list)
    for p in obj.get('profiles',[]):
        kind=p.get('kind');pid=str(p.get('id',''))
        if kind in ('players','staff') and uid(p.get('source',''),kind)==pid and p.get('edition')==VERSION:profiles[(kind,pid)].append(p)
    def profile_values(kind,pid,name,cid):
        result=[];urls=set()
        for p in profiles.get((kind,pid),[]):
            if norm(title(p))!=norm(name) or {uid(x,'clubs') for x in p.get('clubSources',[])}!={cid}:
                notes.append('Conflitto profilo '+kind+':'+pid);continue
            snaps=list(p.get('sections',{}).values());fields=explicit_fields(snaps,PLAYER_MAP if kind=='players' else STAFF_MAP)
            if present(fields.get('club')) and not matches_name(fields['club'],clubs[cid][1],code):
                notes.append('Club esplicito diverso nel profilo '+pid);continue
            fields.pop('club',None);fields.pop('name',None)
            # Store only explicitly labelled attribute scores, never the whole page as one filled field.
            for section,snap in p.get('sections',{}).items():
                for group,labels in ATTR_LABELS.items():
                    attrs=explicit_fields([snap],{k:k for k in labels})
                    attrs={k:v for k,v in attrs.items() if re.fullmatch(r'\d+(?:\.\d+)?',v)}
                    for k,v in attrs.items():result.append(('attribute:'+group+':'+k,v))
            result.extend(fields.items());urls.add(p['source'])
        values=unique_fields(result);groups=defaultdict(dict)
        for k in list(values):
            if k.startswith('attribute:'):
                _,group,label=k.split(':',2);groups[group][label]=values.pop(k)
        for group,attrs in groups.items():values[group]=json.dumps(attrs,ensure_ascii=False,sort_keys=True)
        return values,(next(iter(urls)) if len(urls)==1 else None)
    for pid,rows in people.items():
        if pid in loan_ids:
            notes.append('Prestito/registrazione da verificare '+pid);continue
        pairs={(cid,norm(name)) for cid,_,name,_ in rows}
        if len(pairs)!=1:
            notes.append('Conflitto UID giocatore '+pid);continue
        cid,url,name,_=rows[0];old=own.get('players:'+pid,{})
        if cid not in accepted:continue
        if (present(selected(old,'clubSourceId')) and selected(old,'clubSourceId')!=cid) or (present(selected(old,'name')) and norm(selected(old,'name'))!=norm(name)):
            notes.append('Conflitto UID giocatore esistente '+pid);continue
        if any('players:'+pid in rows0 and selected(rows0['players:'+pid],'clubSourceId') not in (None,cid) for c,rows0 in cp.data.get('efemResearch',{}).items() if c!=code):
            notes.append('UID giocatore presente in altro Stato '+pid);continue
        vals=unique_fields((k,v) for _,_,_,f in rows for k,v in f.items())
        detail,detail_url=profile_values('players',pid,name,cid)
        # The roster proves membership; a profile conflict cannot replace it.
        add('players',pid,url,dict(vals,name=name,club=clubs[cid][1],clubSourceId=cid))
        birth=selected(old,'dateOfBirth')
        if detail_url and present(birth) and present(detail.get('dateOfBirth')) and birth!=detail['dateOfBirth']:
            notes.append('Conflitto DOB profilo '+pid)
        elif detail_url:add('players',pid,detail_url,detail)
    for cid,rows in staff.items():
        if cid not in accepted:continue
        row=own['clubs:'+cid];records=row.setdefault('bookmarkStaff',{})
        for sid,url,name,fields in rows:
            detail,detail_url=profile_values('staff',sid,name,cid)
            vals=dict(fields,**detail);old=records.get(sid,{})
            if old and norm(old.get('name',''))!=norm(name):notes.append('Conflitto UID staff '+sid);continue
            rec={'name':name,'url':url,'version':VERSION,'fields':dict(vals,**old.get('fields',{}))}
            if detail_url:rec['profileUrl']=detail_url
            elif 'profileUrl' in old:rec['profileUrl']=old['profileUrl']
            records[sid]=rec
        for job,field in (({'manager','head coach','first team manager'},'manager'),({'chairman','president'},'chairman')):
            matches=[(sid,r) for sid,r in records.items() if r['fields'].get('job','').casefold() in job]
            if len(matches)==1:
                sid,r=matches[0];add('clubs',cid,r['url'],{field:r['name']})
                if field=='manager':managers[cid]=(sid,r)
    # Publish through the same Store/Checkpoint, once per archive, not per player.
    owners=cp.ensure(cp.data,'efemResearch',{})
    cp.update(owners,**{code:own});cp.save(force=True)
    if root is not None:
        for cid,(sid,r) in managers.items():
            if present(selected(own['clubs:'+cid],'managerRecordId')) or selected(own['clubs:'+cid],'manager')!=r['name']:continue
            try:
                manager_id=save_coach(root,code,cid,clubs[cid][1],r['name'],sid,r['url'],'EFEM',birth=r['fields'].get('dateOfBirth'))
                put(cp,code,'clubs',cid,r['url'],{'managerRecordId':manager_id,'managerStaffId':sid},'EFEM')
            except (OSError,ValueError) as e:notes.append('Allenatore '+cid+': '+str(e))
        cp.save(force=True)
    # Map the actual catalogue labels for the existing scheduler/report. This is
    # a lookup association only, not a native player or club binding.
    for cid in sorted(accepted):
        for label in allowed[cid]:
            rec=query_record(cp,code,club_query(label))
            if rec.get('clubSourceId')==cid:continue
            status(cp,code,club_query(label),'DEFERRED','Bookmark EFEM current source; remaining fields/roster to check',cid)
    cp.save(force=True)
    print('RESULT EFEM BOOKMARK',code,'club',len(accepted),'player UID',sum(len(membership(own,cid)) for cid in accepted),'fuori catalogo',len(excluded),'note',len(notes),'archive SHA256',sha,flush=True)
    for note in notes:print('EFEM BOOKMARK REVIEW',note,flush=True)
    return notes


def source_order(kind,field):
    if field in ('wage','wageBudget','contract'):
        return ['EFEM_CURRENT','FM_BLOG','FM_INSIDE','SORTITOUTSI','OFFICIAL','TRANSFERMARKT_MANUAL','EFEM_HISTORY']
    if field in ('kitColors','kitPattern'):
        return ['EFEM_CURRENT','KIT_ARCHIVE','OFFICIAL','SORTITOUTSI','EFEM_HISTORY']
    if field in ('crest','crestFile','crestSha256'):
        return ['EFEM_CURRENT','OFFICIAL','SORTITOUTSI','WIKIDATA','EFEM_HISTORY']
    if field in ('roster','club','clubSourceId','name','nationality','position','age','dateOfBirth','height','weight','foot','manager','managerRecordId','chairman','stadiumCapacity','tactic'):
        return ['EFEM_CURRENT','OFFICIAL','GSA','SOCCERWAY','TRANSFERMARKT_MANUAL','FM_BLOG','FM_INSIDE','SORTITOUTSI','EFEM_HISTORY']
    return ['EFEM_CURRENT','EFEM_HISTORY']


COMPLEMENT_FIELDS={'coach':'manager','tactics':'tactic','recruitment':'recruit','capacity':'stadiumCapacity',
    'currentClub':'club','dob':'dateOfBirth','physical':'physicalAttributes','technical':'technicalAttributes',
    'mental':'mentalAttributes','goalkeeping':'goalkeepingAttributes'}
COMPLEMENT_HOSTS={'EFEM':'efem.club','FM_BLOG':'footballmanagerblog.org','FM_INSIDE':'fminside.net',
    'SORTITOUTSI':'sortitoutsi.net','TRANSFERMARKT':'transfermarkt.com','GSA':'globalsportsarchive.com',
    'SOCCERWAY':'soccerway.com','KIT_ARCHIVE':'footballkitarchive.com','WIKIDATA':'wikidata.org','OFFICIAL':None}


def complement_plan(obj):
    """Return exact requested entity/field pairs, or None for legacy envelopes."""
    if 'entities' not in obj:
        return None
    if not isinstance(obj['entities'],list):
        raise ValueError('Invalid complement plan entities')
    plan={}
    for e in obj['entities']:
        if not isinstance(e,dict) or not isinstance(e.get('key'),str) or not e['key']:
            raise ValueError('Invalid complement plan key')
        key=e['key'];key='clubs:'+key[5:] if key.startswith('club:') else key
        gaps=e.get('gaps')
        if key in plan or not isinstance(gaps,list) or any(not isinstance(k,str) for k in gaps):
            raise ValueError('Duplicate or invalid complement plan gaps: '+key)
        plan[key]=dict(e,gaps={COMPLEMENT_FIELDS.get(k,k) for k in gaps})
    return plan


def merge_complement(cp,code,country,obj,sha,out,target,aliases=None):
    """Import the earlier complementary favorite's evidence into the same Store.
    Exact FM/EFEM UID + current edition + matching name evidence can fill allowed
    fields. Other-provider IDs are not EFEM IDs; preserve candidates without false
    identity or provider attribution. No current field overwrite.
    """
    if norm(obj.get('country')) not in (norm(code),norm(country)):
        raise ValueError('File lacune di uno Stato diverso')
    own=deepcopy(cp.data.get('efemResearch',{}).get(code,{}));batch=Batch({'efemResearch':{code:own}})
    clubs={r['id']:('',selected(r,'name'),{}) for r in own.values() if r['kind']=='clubs' and present(selected(r,'name'))}
    scope=allowed_clubs(cp,code,scoped_target(target),clubs,aliases or {})
    entities=complement_plan(obj)
    added=held=ignored=0
    for o in obj.get('observations',[]):
        if not isinstance(o,dict):ignored+=1;continue
        key=str(o.get('key',''));key='clubs:'+key[5:] if key.startswith('club:') else key
        row=own.get(key);kind=row.get('kind') if row else None
        if not row or (kind=='clubs' and row['id'] not in scope) or (kind=='players' and selected(row,'clubSourceId') not in scope):ignored+=1;continue
        field=COMPLEMENT_FIELDS.get(o.get('field'),o.get('field'))
        if entities is not None and (key not in entities or field not in entities[key]['gaps']):
            ignored+=1;continue
        source=o.get('source')
        allowed=set(CLUB_FIELDS if kind=='clubs' else PLAYER_FIELDS) if source=='EFEM' else (FM_CLUB if kind=='clubs' else FM_PLAYER|{'dateOfBirth','height','weight','foot'})
        if not isinstance(field,str) or field not in allowed or field in ('clubSourceId','squadAssignment','managerRecordId','crestFile','crestSha256','managerStaffId','managerBirth') or present(selected(row,field)):
            ignored+=1;continue
        url=o.get('url');value=valid_value(field,o.get('value'))
        if source not in COMPLEMENT_HOSTS or not isinstance(url,str) or value is None:ignored+=1;continue
        try:
            u=urlsplit(url);host=COMPLEMENT_HOSTS[source]
            if u.scheme!='https' or not u.hostname or u.username or u.password or u.port not in (None,443) or (host and not (u.hostname==host or u.hostname.endswith('.'+host))):
                ignored+=1;continue
        except ValueError:ignored+=1;continue
        sid=o.get('sourceEntityId');asof=o.get('asOf');proof=o.get('identityEvidence')
        if not all(present(v) for v in (sid,asof,proof)):ignored+=1;continue
        e=(entities or {}).get(key,{});name=selected(row,'name')
        if present(e.get('name')) and norm(e['name'])!=norm(name):ignored+=1;continue
        if kind=='players' and e.get('clubSourceId') is not None and str(e['clubSourceId'])!=selected(row,'clubSourceId'):
            ignored+=1;continue
        # Never turn external market values or ratings into EFEM values.
        exact=(str(sid)==row['id'] and norm(name) in norm(proof))
        same_club=(kind=='clubs' or (present(selected(row,'club')) and norm(selected(row,'club')) in norm(proof)))
        if exact and same_club and source=='EFEM' and uid(url,kind)==row['id'] and asof==VERSION:
            if put(batch,code,kind,row['id'],url,{field:value},'EFEM'):added+=1
            continue
        if exact and same_club and source in ('FM_BLOG','FM_INSIDE','SORTITOUTSI') and u.hostname in HOSTS and entity(url,kind)==row['id'] and asof in ('FM27','27.0.0','2026/27','2026-27') and field in (FM_CLUB if kind=='clubs' else FM_PLAYER):
            if put(batch,code,kind,row['id'],url,{field:value},'FM'):added+=1
            continue
        candidates=row.setdefault('bookmarkComplementary',{}).setdefault(field,[])
        obs={'source':source,'url':url,'value':value,'sourceEntityId':sid,'asOf':asof,'identityEvidence':proof,'scope':'OTHER_SOURCE_ID_NOT_YET_BOUND'}
        if obs not in candidates:candidates.append(obs);held+=1
    owners=cp.ensure(cp.data,'efemResearch',{});cp.update(owners,**{code:own});cp.save(force=True)
    print('RESULT EFEM COMPLEMENT',code,'added',added,'candidate',held,'ignored',ignored,'archive SHA256',sha,flush=True)
    return added,held,ignored


def native_roster_gaps(target):
    """Report only observed native capacity/placeholder gaps, not provider roster length."""
    rows=[]
    for key,t in sorted(target['targets'].items()):
        if not key.startswith('native:') or 'occupiedSlots' not in t:
            continue
        occupied,real,tests,exact=t['occupiedSlots'],t['realSlots'],t['testSlots'],t['exactTestSlots']
        if any(type(n) is not int or n<0 for n in (occupied,real,tests,exact)) or real+tests!=occupied or exact>tests:
            raise ValueError('inconsistent native roster counts: '+key)
        if occupied>=30 and not tests and occupied==30:
            continue
        rows.append({'clubKey':key[7:],'name':t['name'],'occupiedSlots':occupied,
                     'realSlots':real,'placeholderSlots':tests,'exactTestSlots':exact,
                     'freeSlots':max(0,30-occupied),'missingRealSlots':max(0,30-real),
                     'overflowSlots':max(0,occupied-30),
                     'scope':'NATIVE_SLOT_COUNTS_NOT_PLAYER_IDENTITY_PROOF'})
    return rows


def worklist(cp,code,country,target,out,aliases=None,root=None):
    own=cp.data.get('efemResearch',{}).get(code,{});entities=[];target=scoped_target(target);aliases=aliases or {}
    clubs={r['id']:('',selected(r,'name'),{}) for r in own.values() if r['kind']=='clubs' and present(selected(r,'name'))}
    allowed=allowed_clubs(cp,code,target,clubs,aliases)
    for key,row in sorted(own.items()):
        kind=row['kind'];ident=row['id'];name=selected(row,'name');url=next((o['url'] for o in row.get('fields',{}).get('name',[]) if o.get('url')),None)
        if not name:continue
        if kind=='clubs' and ident not in allowed:continue
        if kind=='players' and selected(row,'clubSourceId') not in allowed:continue
        if kind=='clubs':
            gaps=club_missing(row,out,code);unique,quota=roster_gap(own,ident)
            if quota:gaps.add('roster')
        else:
            gaps={k for k in set(PLAYER)|set(EXTRA_PLAYER)|{'clubSourceId'} if not current_or_fallback(row,k)}
            # Attribute groups are only complete if all the expected labelled values are present.
            for group,labels in ATTR_LABELS.items():
                if group=='goalkeepingAttributes' and not re.search(r'\b(?:GK|GOALKEEPER)\b',selected(row,'position') or '',re.I):continue
                try:attrs=json.loads(selected(row,group) or '{}')
                except ValueError:attrs={}
                if not isinstance(attrs,dict) or not set(labels)<=set(attrs):gaps.add(group)
            quota=None
        if gaps:
            fields={k:source_order(kind,k) for k in sorted(gaps)}
            entities.append({'key':key,'kind':kind,'id':ident,'name':name,'url':url,'clubSourceId':selected(row,'clubSourceId'),'rosterGapTo30':quota,'gaps':sorted(gaps),'sourcesByField':fields,
                'complementaryCandidates':{k:v for k,v in row.get('bookmarkComplementary',{}).items() if k in gaps}})
    for name in sorted({t['name'] for t in target['targets'].values()}):
        if any(name in labels for labels in allowed.values()):continue
        entities.append({'key':'catalogue:'+name,'kind':'clubLead','name':name,'gaps':['identity','roster'],'sourcesByField':{'identity':source_order('clubs','roster'),'roster':source_order('clubs','roster')}})
    path=Path(out)/'sources'/'bookmark_gaps'/f'{code}.json'
    document={'schema':'SWOS_GAP_WORKLIST_V1','edition':VERSION,'country':code,'countryName':country,'scope':'ONLY_RESIDUAL_CATALOGUE_RESEARCH_GAPS_NOT_NATIVE_BINDING','producer':'SWOS_IMPORTER','fieldVocabulary':'EFEM_RESEARCH_V1','catalogueTargets':sorted({t['name'] for t in target['targets'].values()}),'entities':entities}
    document['nativeRosterGaps']=native_roster_gaps(target)
    document['loanReview']=[obs for cid in sorted(allowed) for obs in own.get('clubs:'+cid,{}).get('bookmarkLoanObservations',[])]
    if root is not None:
        import sys
        folder=str(Path(root).resolve()/'tools/competition_research')
        if folder not in sys.path:sys.path.insert(0,folder)
        import country_gaps
        document['matrixGaps']=country_gaps.build(root,code)
    atomic(path,document)
    print('RESULT EFEM GAP WORKLIST',code,len(entities),'entities',sum(len(e['gaps']) for e in entities),'fields',path,flush=True)
    return path


def selftest():
    """Offline regression: selected country/catalogue, valid partials, no-op, field policy."""
    from tempfile import TemporaryDirectory
    class TestCP(Batch):
        def update(self,owner,**values):owner.update(values)
        def save(self,force=False):return False
    def cell(text,links=(),images=()):return {'text':text,'links':list(links),'images':list(images)}
    def url(kind,ident,name):return 'https://efem.club/'+kind+'/'+ident+'-'+name
    c1,c2=url('clubs','42','Alpha'),url('clubs','43','Beta')
    p1=url('players','7','Real-Player')
    listing={'pages':[{'tables':[[[cell('CLUB'),cell('REPUTATION'),cell('TRANSFER BUDGET')],
        [cell('Alpha',[c1]),cell('60'),cell('£0')],[cell('Beta',[c2]),cell('50'),cell('£10k')]]]}]}
    club={'source':c1,'title':'Alpha - Football Manager 27','edition':VERSION,'sections':{
        'Infrastructure':{'pages':[{'text':'Training Facilities\n68\nYouth Coaching\n67\nAverage Wage Per Week\n200\nStadium Attendance\n1000','html':'','tables':[]}]},
        'Players':{'pages':[{'tables':[[[cell('NAME'),cell('NATIONALITIES'),cell('POSITIONS'),cell('AGE'),cell('WEEKLY WAGE')],
            [cell('Real Player',[p1]),cell('',images=[{'alt':'Jordan Flag'}]),cell('ST'),cell('23'),cell('£0')]]]}]}}}
    obj={'schema':'EFEM_NATION_CLUBS_V1','edition':VERSION,'source':url('nations','117','Jordan'),
         'title':'Jordan - Football Manager 27','nationId':'117','listing':listing,'clubs':[club],
         'targets':[{'id':'42','url':c1,'name':'Alpha'},{'id':'43','url':c2,'name':'Beta'}],
         'profiles':[{'kind':'players','id':'7','source':p1,'edition':VERSION,'title':'Real Player - Football Manager 27',
                      'clubSources':[c1],'sections':{'Initial':{'text':'Current Ability\n95\nMax Potential\n110\nHeight\n180 cm\nDate of Birth\n2003-01-02\nAcceleration\n11'}}}]}
    target={'name':'Jordan','targets':{'native:a':{'name':'Alpha','occupiedSlots':30,'realSlots':8,'testSlots':22,'exactTestSlots':20},'candidate:b':{'name':'Beta'}}}
    native_gaps=native_roster_gaps(target)
    assert native_gaps[0]['freeSlots']==0 and native_gaps[0]['missingRealSlots']==22
    assert native_gaps[0]['exactTestSlots']==20
    full={'targets':{'native:a':{'name':'Alpha','occupiedSlots':30,'realSlots':30,'testSlots':0,'exactTestSlots':0}}}
    assert native_roster_gaps(full)==[]
    with TemporaryDirectory() as td:
        out=Path(td);cp=TestCP({'efemResearch':{'POR':{'preserved':True}}})
        path=out/'source.json.gz';path.write_bytes(gzip.compress(json.dumps(obj).encode()))
        payload,sha=read_archive(path);assert payload==obj
        merge_archive(cp,'JOR','Jordan',payload,sha,out,target)
        own=cp.data['efemResearch']['JOR'];assert set(own)=={'clubs:42','players:7'}
        assert cp.data['efemResearch']['POR']=={'preserved':True}
        r=own['clubs:42'];p=own['players:7']
        assert selected(r,'transferBudget')=='£0' and selected(r,'training')=='68'
        assert selected(r,'wageBudget') is None and selected(r,'stadiumCapacity') is None
        assert selected(p,'clubSourceId')=='42' and selected(p,'nationality')=='Jordan' and selected(p,'wage')=='£0'
        assert selected(p,'ca')=='95' and selected(p,'height')=='180 cm'
        old=deepcopy(cp.data);merge_archive(cp,'JOR','Jordan',payload,sha,out,target);assert cp.data==old
        w=json.loads(worklist(cp,'JOR','Jordan',target,out).read_text(encoding='utf-8'));assert len(w['entities'])==2
        assert w['catalogueTargets']==['Alpha'] and next(e for e in w['entities'] if e['kind']=='clubs')['rosterGapTo30']==29
        assert w['nativeRosterGaps']==native_gaps
        assert 'training' not in next(e for e in w['entities'] if e['kind']=='clubs')['gaps']
        assert 'physicalAttributes' in next(e for e in w['entities'] if e['kind']=='players')['gaps']
        bad=deepcopy(obj);bad['edition']='26.0.0';path.write_bytes(gzip.compress(json.dumps(bad).encode()))
        try:read_archive(path)
        except ValueError:pass
        else:raise AssertionError('wrong edition accepted')
        try:merge_archive(cp,'POR','Portugal',payload,sha,out,target)
        except ValueError:pass
        else:raise AssertionError('wrong nation accepted')
        assert cp.data==old
        loan_obj=deepcopy(obj);table=loan_obj['clubs'][0]['sections']['Players']['pages'][0]['tables'][0]
        table[0].append(cell('Loan From'));table[1].append(cell('No'))
        table.append([cell('Loan Player',[url('players','8','Loan-Player')]),cell('Jordan'),cell('ST'),cell('22'),cell('£10'),cell('Beta',[c2])])
        merge_archive(cp,'JOR','Jordan',loan_obj,'loan-fixture',out,target)
        own=cp.data['efemResearch']['JOR'];assert 'players:8' not in own
        loan=own['clubs:42']['bookmarkLoanObservations'][0]
        assert loan['sourceId']=='8' and loan['fields'][0]['value']=='Beta' and loan['listingClubSourceId']=='42'
        prior=deepcopy(cp.data);merge_archive(cp,'JOR','Jordan',loan_obj,'loan-fixture',out,target);assert cp.data==prior
        review=json.loads(worklist(cp,'JOR','Jordan',target,out).read_bytes());assert review['loanReview']==[loan]
        obs={'schema':'SWOS_GAP_WORKLIST_V1','edition':VERSION,'country':'JOR','observations':[
            {'key':'club:42','field':'wageBudget','value':'£500','source':'FM_BLOG','url':'https://www.footballmanagerblog.org/database/fm27/clubs/42-Alpha','sourceEntityId':'42','asOf':'FM27','identityEvidence':'Alpha Jordan'},
            {'key':'club:42','field':'ca','value':'99','source':'FM_BLOG','url':'https://www.footballmanagerblog.org/database/fm27/clubs/42-Alpha','sourceEntityId':'42','asOf':'FM27','identityEvidence':'Alpha Jordan'}]}
        assert merge_complement(cp,'JOR','Jordan',obs,'test',out,target)==(1,0,1)
        assert selected(cp.data['efemResearch']['JOR']['clubs:42'],'wageBudget')=='£500'
        assert selected(cp.data['efemResearch']['JOR']['clubs:42'],'ca') is None
        # A returning worklist may only fill its requested, still-missing fields.
        requested=dict(w,observations=[dict(obs['observations'][0],field='stadiumCapacity',value='1000')])
        requested['entities']=[dict(e,gaps=['wageBudget']) for e in w['entities']]
        prior=deepcopy(cp.data)
        assert merge_complement(cp,'JOR','Jordan',requested,'test',out,target)==(0,0,1)
        assert cp.data==prior
        requested['entities']=[dict(e,gaps=['stadiumCapacity']) for e in w['entities']]
        assert merge_complement(cp,'JOR','Jordan',requested,'test',out,target)==(1,0,0)
        prior=deepcopy(cp.data)
        assert merge_complement(cp,'JOR','Jordan',requested,'test',out,target)==(0,0,1)
        assert cp.data==prior
        requested['entities'].append(dict(requested['entities'][0]))
        try:merge_complement(cp,'JOR','Jordan',requested,'test',out,target)
        except ValueError:pass
        else:raise AssertionError('duplicate gap key accepted')
        assert cp.data==prior
        modern={'schema':'EFEM_NATION_CLUBS_V1','edition':VERSION,
                'source':c1,'title':'Jordan - Football Manager 27',
                'catalogueSource':'https://efem.club/clubs?filters=nation.c.jordan&gender=Male',
                'catalogueCountry':'Jordan','catalogueNationId':'117',
                'targets':[{'id':'42','url':c1,'name':'Alpha Alpha','country':'Jordan',
                            'countryId':'117','gender':'male','listingMetrics':{'reputation':'60'}},
                           {'id':'43','url':c2,'name':'Beta','country':'Jordan',
                            'countryId':'117','gender':'male'}],
                'clubs':[dict(club,title='Club Alpha - Football Manager 27',sections={'Infrastructure':club['sections']['Infrastructure']})]}
        scope=catalogue_scope(modern)
        assert scope==('Jordan','117') and catalogue_target_name(modern['targets'][0])=='Alpha'
        truncated=dict(modern,catalogueSource=modern['catalogueSource'].replace('nation.c.jordan','nation.c.jord'))
        assert catalogue_scope(truncated)==scope
        for wrong in (dict(truncated,targets=[]),dict(truncated,catalogueSource=modern['catalogueSource'].replace('nation.c.jordan','nation.c.brazil'))):
            try:catalogue_scope(wrong)
            except ValueError:pass
            else:raise AssertionError('Unconfirmed nation filter accepted')

        current=TestCP({})
        merge_archive(current,'JOR','Jordan',modern,'modern',out,
                      {'targets':{'research:a':{'name':'Alpha'},'research:b':{'name':'Beta'}}})
        assert set(current.data['efemResearch']['JOR'])=={'clubs:42','clubs:43'}
        assert selected(current.data['efemResearch']['JOR']['clubs:42'],'training')=='68'
        assert selected(current.data['efemResearch']['JOR']['clubs:42'],'reputation')=='60'
        assert selected(current.data['efemResearch']['JOR']['clubs:43'],'name')=='Beta'
        old_current=deepcopy(current.data)
        for k,v in (('gender','female'),('countryId','999'),('country','Brazil')):
            wrong=deepcopy(modern);wrong['targets'][0][k]=v
            try:merge_archive(current,'JOR','Jordan',wrong,'bad',out,{'targets':{'research:a':{'name':'Alpha'}}})
            except ValueError:pass
            else:raise AssertionError('foreign or female catalogue target accepted')
        assert current.data==old_current
        profile=dict(club,clubFields={'training':'82','reputation':'50','ca':'99'},
                     fieldEvidence={'training':{'value':'82','section':'Public structured club','source':c1,'edition':VERSION},
                                    'reputation':{'value':'50','section':'Public structured club','source':c2,'edition':VERSION},
                                    'ca':{'value':'99','section':'Public structured club','source':c1,'edition':VERSION}},
                     directConflicts={'ca':['99','98']})
        assert structured_club_fields(profile,'42')=={'training':'82'}
        alias={'bookmarkAlias':{'sourceId':'42','sourceNames':['Alpha full']}}
        assert bookmark_alias_matches(alias,'42','Alpha full','JOR')
        assert not bookmark_alias_matches(alias,'43','Alpha full','JOR')
        empty=TestCP({})
        clubs={'42':(c1,'Short',{})}
        assert allowed_clubs(empty,'JOR',{'targets':{'a':{'name':'Full'}}},clubs,{}, {'42':['Full']})=={'42':['Full']}
        assert allowed_clubs(empty,'JOR',{'targets':{'a':{'name':'Full'},'b':{'name':'Short'}}},clubs,{}, {'42':['Full']})=={}
        # No catalogue candidate may override an active target scope.
        assert set(scoped_target(target)['targets'])=={'native:a'}
        archive={'targets':{'candidate:raw':{'name':'Unselected Club'}}}
        assert scoped_target(archive)['targets']
        assert not scoped_target(archive,publication=True)['targets']
    print('PASS EFEM bookmark: scope, partial archive, profile, GZIP, field gap, no-op, edition and source guards')
