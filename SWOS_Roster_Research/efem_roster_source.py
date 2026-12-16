"""EFEM 27.0.0 first; FM facts only. Research evidence, not native roster binding."""
import hashlib
import importlib.util
import json
import math
import time
import xml.etree.ElementTree as ET
import csv
import re
import urllib.parse as u
import urllib.request
import urllib.error
import urllib.robotparser
from pathlib import Path
from collections import defaultdict
from fm_roster_source import (CLUB, PLAYER, clean, norm, known, plan, Pages,
                              club_page, player_page, entity, page_identity, DOM, club_subpages, page_next,
                              INDEXES, catalog, country_subpages, provider, SORT, SORT_PREFIX)
from efem_assets import CrestDownloader, image_url, stored_crest, save_coach
from roster_storage import query_status_record, StorageFailure
from research_status import report
from efem_fallback_policy import (usable_historical, current_or_fallback, valid_birth,
                                  PLAYER_ESTIMATES, matching_current_identity, current_identity_value, same_uid_person_name)

VERSION="27.0.0"
# Only explicitly advertised older editions, newest first; never alias to VERSION.
HISTORICAL_SCOPE="HISTORICAL_FALLBACK_NOT_CURRENT_MEMBERSHIP_OR_NATIVE_BINDING"
SITE="https://efem.club"
CLUB_FIELDS=CLUB+("name","playerRating","playerPotentialRating","fmPotential","efemScore","staffRating",
    "totalFacilities","youthIntake","averagePlayerValue","coachAbility","tacticRatings","recommendedTactic",
    "crestFile","crestSha256","managerStaffId","managerBirth","managerRecordId","moneyBasis","providerRosterCount")
PLAYER_FIELDS=PLAYER+("maxPotential","predictedPotential","efemScore","estimatedBuyPrice","recommendedBuyPrice",
    "dateOfBirth","positionProficiency","valueBasis","moneyBasis","contractRaw","clubSourceId","squadAssignment",
    "height","weight","foot","physicalAttributes","technicalAttributes","mentalAttributes","goalkeepingAttributes")
FM_CLUB={"name","manager","crest","kitColors","kitPattern","tactic","chairman","wageBudget","stadiumCapacity",
    "crestFile","crestSha256","managerRecordId"}
FM_PLAYER={"name","club","nationality","position","age","wage","contract","clubSourceId","squadAssignment"}
CLUB_REQUIRED=set(CLUB)|{"crestFile","managerRecordId"}
PLAYER_REQUIRED=set(PLAYER)|{"clubSourceId"}
ROSTER_GOAL=30
QUERY_REV=":v2:"
CLUB_LABELS={"manager":"manager","head coach":"manager","chairman":"chairman","president":"chairman",
 "club colours":"kitColors","club colors":"kitColors","kit pattern":"kitPattern","preferred tactic":"tactic",
 "current ability":"ca","potential ability":"pa","reputation":"reputation","training facilities":"training",
 "youth facilities":"youth","junior coaching":"coaching","youth recruitment":"recruit",
 "total player value":"squadValue","squad value":"squadValue","transfer budget":"transferBudget",
 "wage budget":"wageBudget","stadium capacity":"stadiumCapacity","ground capacity":"stadiumCapacity",
 "preferred formation":"tactic","players":"playerRating","staff":"staffRating","total facilities":"totalFacilities",
 "youth intakes":"youthIntake","average player value":"averagePlayerValue"}
PLAYER_LABELS={"name":"name","club":"club","current club":"club","nationality":"nationality","nationalities":"nationality",
 "position":"position","positions":"position","age":"age","current ability":"ca","max potential":"maxPotential",
 "maximum potential":"maxPotential","potential ability":"maxPotential","predicted potential":"predictedPotential",
 "efem score":"efemScore","efem value":"value","estimated buy price":"estimatedBuyPrice",
 "recommended buy price":"recommendedBuyPrice","wage":"wage","wage per week":"wage",
 "contract expiry":"contract","contract expiry date":"contract"}
UNKNOWN_EXTRA={"loading","data could not be loaded","not disclosed","unavailable efem"}

def present(v):
    return known(v) and v.strip().casefold() not in UNKNOWN_EXTRA

def uid(url,kind):
    try:
        x=u.urlsplit(url)
        if x.scheme!="https" or x.hostname not in ("efem.club","www.efem.club") or x.username or x.password or x.port not in (None,443):return None
        m=re.fullmatch(r"/"+kind+r"/(?:(\d+\.\d+\.\d+)/)?(\d+)(?:-[^/]+)?/?",x.path)
        if m and m.group(1) in (None,VERSION):return m.group(2)
    except ValueError:pass
    return None

def selected(row,k):
    history=row.get("fields",{}).get(k,[])
    for source in ("EFEM","FM"):
        for o in reversed(history):
            if o["source"]==source:return o["value"]
    return None

def missing(row,keys):
    return {k for k in keys if not present(selected(row,k))}

def put(cp,code,kind,ident,url,values,source):
    allowed=(CLUB_FIELDS if kind=="clubs" else PLAYER_FIELDS) if source=="EFEM" else (FM_CLUB if kind=="clubs" else FM_PLAYER)
    cleanvals={k:clean(v) for k,v in values.items() if k in allowed and present(v)}
    if not cleanvals:return False
    owners=cp.ensure(cp.data,"efemResearch",{})
    own=cp.ensure(owners,code,{})
    row=cp.ensure(own,kind+":"+ident,{"kind":kind,"id":ident,"version":VERSION,
                                      "scope":"SOURCE_ID_CANDIDATE_NOT_JULY1_OR_NATIVE_BINDING","fields":{}})
    if row["version"]!=VERSION:raise ValueError("EFEM version mismatch in stored evidence")
    changed=False
    for k,v in cleanvals.items():
        current=selected(row,k)
        if source=="FM" and present(current):continue
        history=row["fields"].get(k,[])
        # Same EFEM value and source is a no-op; an equal FM value may be corroborated
        # without rewriting the effective value when EFEM first becomes available.
        if current==v and any(o["source"]==source for o in history[-1:]):continue
        history=cp.ensure(row["fields"],k,[])
        cp.append(history,{"source":source,"value":v,"url":url,"version":VERSION if source=="EFEM" else "FM27"})
        changed=True
    if changed:cp.save()
    return changed

def status(cp,code,key,state,reason="",clubid=None):
    statuses=cp.ensure(cp.data,"efemQueryStatus",{})
    digest=hashlib.sha256((VERSION+"|"+code+"|"+key).encode()).hexdigest()
    value={"phase":"EFEM "+code+" "+key,"status":state}
    if reason:value["reason"]=str(reason)[:400]
    if clubid is not None:value["clubSourceId"]=clubid
    prior=statuses.get(digest)
    if prior:prior={k:v for k,v in prior.items() if k!="lastAttempt"}
    result=query_status_record(value,prior)
    if key.startswith("club"+QUERY_REV) or key.startswith("history:"):result["lastAttempt"]=time.time_ns()
    cp.update(statuses,**{digest:result})
    cp.save()

def query_record(cp,code,key):
    digest=hashlib.sha256((VERSION+"|"+code+"|"+key).encode()).hexdigest()
    return cp.data.get("efemQueryStatus",{}).get(digest,{})

def done(cp,code,key):
    return query_record(cp,code,key).get("status")=="COMPLETED"

def club_query(name):return "club"+QUERY_REV+name
def player_query(pid,cid):return "player"+QUERY_REV+pid+":"+cid

def attempt_order(cp,code,name):
    return query_record(cp,code,club_query(name)).get("lastAttempt",0)

def ordered_target_names(cp,code,target):
    priorities={}
    for t in target["targets"].values():
        name=t["name"]
        priorities[name]=min(priorities.get(name,1),t.get("researchPriority",1))
    return sorted(priorities,key=lambda n:(attempt_order(cp,code,n),priorities[n],str.casefold(n)))

def initial_current_sweep(cp,code,names):
    return any(not attempt_order(cp,code,n) for n in names)

def fields_from_lines(text,labels):
    # Explicit labels only, not tactical recommendations, Youth Intakes != Youth Facilities.
    lines=[clean(v) for v in text.splitlines() if clean(v)]
    result={}
    for i,line in enumerate(lines):
        for label,k in labels.items():
            low=line.casefold()
            v=None
            if low.rstrip(":")==label and i+1<len(lines):
                j=i+1
                while j<len(lines) and lines[j].casefold() in ("i","info","ⓘ"):j+=1
                v=lines[j] if j<len(lines) else None
                if v and v.casefold().rstrip(":") in labels:v=None
            elif low.startswith(label+":"):
                v=line[len(label)+1:].strip()
            elif low.startswith(label+" "):
                tail=line[len(label):].strip()
                # Inline numeric fields only; avoid prose labels e.g. 'Players in ...'.
                if re.match(r"^(?:[£€$]\s*)?\d|^Not For Sale$|^N/A$",tail,re.I):v=tail
            if present(v):
                if k in result and result[k]!=v:
                    # Multiple conflicting observations in one page: no selection.
                    result[k]=None
                elif k not in result:result[k]=v
    return {k:v for k,v in result.items() if present(v)}

class Deferred(RuntimeError):pass
class CatalogueUnavailable(Deferred):pass


def public_parser():
    path=Path(__file__).resolve().parents[1]/"tools/data_compiler/efem_collect.py"
    spec=importlib.util.spec_from_file_location("swos_efem_public_parser",path)
    mod=importlib.util.module_from_spec(spec);spec.loader.exec_module(mod)
    return mod


def sitemap_document(xml):
    root=ET.fromstring(xml)
    kind=root.tag.rsplit('}',1)[-1]
    if kind not in ('urlset','sitemapindex'):raise ValueError('Unexpected sitemap root: '+kind)
    tag='url' if kind=='urlset' else 'sitemap'
    urls=[node.text.strip() for entry in root if entry.tag.rsplit('}',1)[-1]==tag
          for node in entry if node.tag.rsplit('}',1)[-1]=='loc' and node.text and node.text.strip()]
    return kind,urls

def club_sitemap_route(url):
    try:
        p=u.urlsplit(url)
        return (p.scheme=='https' and p.hostname in ('efem.club','www.efem.club') and
                not p.username and not p.password and p.port in (None,443) and
                not p.query and not p.fragment and
                bool(re.fullmatch(r'/(?:sitemap(?:_index)?\.xml|clubs/sitemap(?:/[0-9]+)?\.xml)',p.path)))
    except ValueError:return False

def sitemap_club_version(url):
    # Classification only: never relax uid()'s current-edition gate.
    try:
        p=u.urlsplit(url)
        if (p.scheme!="https" or p.hostname not in ("efem.club","www.efem.club") or
                p.username or p.password or p.port not in (None,443) or p.query or p.fragment):return None
        m=re.fullmatch(r"/clubs/(?:(\d+\.\d+\.\d+)/)?(\d+)(?:-[^/]+)?/?",p.path)
        if m:return m.group(1) or "unversioned"
    except ValueError:pass
    return None

def older_edition(version):
    return bool(isinstance(version,str) and re.fullmatch(r'\d+\.\d+\.\d+',version)
                and tuple(map(int,version.split('.')))<tuple(map(int,VERSION.split('.'))))

def edition_order(versions):
    return sorted((v for v in versions if older_edition(v)),key=lambda v:tuple(map(int,v.split('.'))),reverse=True)

def historical_uid(url,kind,version):
    if not older_edition(version):return None
    try:
        p=u.urlsplit(url)
        if (p.scheme!='https' or p.hostname not in ('efem.club','www.efem.club') or
                p.username or p.password or p.port not in (None,443) or p.query or p.fragment):return None
        m=re.fullmatch(r'/'+kind+r'/'+re.escape(version)+r'/(\d+)(?:-[^/]+)?/?',p.path)
        return m.group(1) if m else None
    except ValueError:return None

def sitemap_clubs(xml):
    kind,urls=sitemap_document(xml)
    if kind!='urlset':raise ValueError('Not a club urlset')
    result={}
    for href in urls:
        if sitemap_club_version(href) not in ('unversioned',VERSION):continue
        ident=uid(href,"clubs")
        if not ident:continue
        slug=u.unquote(u.urlsplit(href).path.rstrip('/').rsplit('/',1)[-1])
        if slug.startswith(ident+'-'):result[href]=norm(slug[len(ident)+1:])
        elif slug==ident:result[href]=''
    return result

def public_primary(rows):
    # Identical/subset summaries are not conflicting primary records.
    for candidate in rows:
        if all(all(k in candidate and candidate[k]==v for k,v in row.items()) for row in rows):
            return candidate
    return None


def public_club_identity(parser,html,ident,code,version=VERSION,diagnostics=None):
    rows=[o for o in parser.values(parser.payload(html),'club')
          if isinstance(o,dict) and str(o.get('clubId'))==ident]
    positive=[]
    if diagnostics is not None and not rows:diagnostics.append("no structured club object for UID "+str(ident))
    for o in rows:
        nation=o.get('nation') if isinstance(o.get('nation'),dict) else {}
        observed_version,gender,country=o.get('gameVersion'),o.get('gender'),nation.get('nationCode')
        if diagnostics is not None:diagnostics.append("version="+str(observed_version)+" gender="+str(gender)+" nation="+str(country))
        if observed_version not in (None,version) or gender not in (None,'Male') or country not in (None,code):return None
        if (observed_version,gender,country)==(version,'Male',code):positive.append(o)
    result=public_primary(positive)
    if diagnostics is not None and positive and result is None:diagnostics.append("conflicting primary objects")
    return result

def load_public_sitemaps(get,emit,advertised=(),history=None):
    # Inspect all eight historical probes; follow advertised club sitemap indexes.
    # Empty/unavailable shards are not evidence of absence.
    index={};missing=[];ready=0;valid=0;historical=0;seen=set();versions=defaultdict(int)
    probes=[SITE+'/clubs/sitemap/'+str(i)+'.xml' for i in range(8)]
    queue=list(probes)+[v for v in (advertised or ()) if club_sitemap_route(v)]
    while queue and len(seen)<64:
        url=queue.pop(0)
        if url in seen:continue
        seen.add(url)
        slot=probes.index(url) if url in probes else None
        phase='EFEM sitemap '+(str(slot) if slot is not None else url)
        try:
            xml=get(url)
            kind,locs=sitemap_document(xml)
            if kind=='sitemapindex':
                children=[v for v in locs if club_sitemap_route(v)]
                queue.extend(v for v in children if v not in seen and v not in queue)
                emit(phase,'INDEX',str(len(locs))+' locations; '+str(len(children))+' eligible child routes')
                if slot is not None:
                    valid+=1
                    if not children:missing.append(slot)
                continue
            entries=sitemap_clubs(xml)
            editions=defaultdict(int)
            for loc in locs:
                edition=sitemap_club_version(loc)
                editions[edition or 'unsupported']+=1
                if history is not None and older_edition(edition):
                    ident=historical_uid(loc,"clubs",edition)
                    if ident:
                        slug=u.unquote(u.urlsplit(loc).path.rstrip('/').rsplit('/',1)[-1])
                        history.setdefault(edition,{})[loc]=norm(slug[len(ident)+1:]) if slug.startswith(ident+'-') else ''
            if slot is not None:
                for edition,count in editions.items():versions[edition]+=count
            older=sum(count for edition,count in editions.items() if older_edition(edition))
            unsupported=sum(count for edition,count in editions.items() if edition not in ('unversioned',VERSION) and not older_edition(edition))
            reason=(str(len(locs))+' XML locations; '+str(len(entries))+' current-edition URL leads; '+
                    str(older)+' historical-edition URLs; '+str(unsupported)+' unsupported; versions '+
                    ', '.join(k+'='+str(v) for k,v in sorted(editions.items()))+
                    '; '+str(len(xml.encode('utf-8')))+' bytes')
            if slot is not None:valid+=1
            if locs and not entries and older==len(locs):
                if slot is not None:historical+=1
                emit(phase,'HISTORICAL',reason+'; separate historical fallback catalogue')
                continue
            if locs and not entries:
                reason+='; first location path '+u.urlsplit(locs[0]).path[:180]
        except urllib.error.HTTPError as e:
            if e.code not in (404,410):raise
            entries={};reason='HTTP '+str(e.code)
        except (ET.ParseError,ValueError) as e:
            entries={};reason='invalid sitemap: '+str(e)[:160]
        if entries:
            index.update(entries)
            if slot is not None:ready+=1
            emit(phase,'READY',reason)
        else:
            if slot is not None:missing.append(slot)
            emit(phase,'DEFERRED',reason+'; no usable club URLs (not proof of absence)')
    emit('EFEM numbered sitemap coverage','READY' if valid==8 and index and not missing and not queue else 'PARTIAL',
         str(valid)+'/8 valid XML; '+str(ready)+' current-edition numbered shards; '+
         str(historical)+' historical-only numbered shards; '+str(len(missing))+' unresolved numbered shards; '+
         str(len(seen))+' distinct routes checked; '+str(len(index))+' current club URL leads; '+
         str(len(queue))+' index routes not checked; numbered edition counts '+
         ', '.join(k+'='+str(v) for k,v in sorted(versions.items())))
    if not index:raise CatalogueUnavailable('No usable public club sitemap')
    return index,sorted(missing)


def public_names(row):
    return [clean(row[k]) for k in ('name','shortName','fullName','clubName','longName') if present(row.get(k))]


def club_name_key(name):
    words=re.findall(r"\w+",str(name).casefold())
    words=["united" if w=="utd" else w for w in words]
    if words[-2:]==["football","club"]:words=words[:-2]
    elif words[-1:] in (["fc"],["fclub"]):words=words[:-1]
    return norm(" ".join(words))


def verified_club_name(a,b):
    # Only conventional suffix/abbreviation equivalence. No fuzzy identity.
    return bool(a and b and norm(a) and (norm(a)==norm(b) or (club_name_key(a) and club_name_key(a)==club_name_key(b))))


def public_name_matches(row,name):
    if any(verified_club_name(n,name) for n in public_names(row)):return True
    # Provider's explicit short name can carry its own three-letter country
    # disambiguator, e.g. Life FC (CAM). Only strip a terminal qualifier
    # confirmed by the SAME structured male club's nation, not free text.
    nation=row.get("nation") if isinstance(row.get("nation"),dict) else {}
    code=nation.get("nationCode")
    short=row.get("shortName")
    if row.get("gender")!="Male" or not isinstance(code,str) or not re.fullmatch(r"[A-Z]{3}",code) or not isinstance(short,str):return False
    m=re.fullmatch(r"(.+?)\s*\("+re.escape(code)+r"\)",short)
    return bool(m and verified_club_name(m.group(1),name))


def sitemap_candidates(index,name):
    wanted={norm(name),club_name_key(name)}-{""}
    first=norm(str(name).split()[0]) if str(name).split() else ""
    tail=norm(str(name).split()[-1]) if len(str(name).split())>1 else ""
    tokens=[norm(w) for w in str(name).split() if len(norm(w))>=4]
    exact=[];near=[]
    for url,slug in index.items():
        if slug in wanted or (slug.endswith("fc") and slug[:-2] in wanted):exact.append(url)
        elif (len(slug)>=5 and any(w.startswith(slug) or slug.startswith(w) for w in wanted)
              or len(first)>=4 and slug==first
              or len(tail)>=5 and slug.endswith(tail)
              or len(slug)>=5 and any(slug==t for t in tokens)):near.append(url)
    # A bounded broader discovery only: every candidate still needs explicit
    # male/version/nation and exact provider name equivalence.
    if len(exact)>12:raise Deferred("Ambiguous exact public club routes")
    return exact+near[:max(0,12-len(exact))] if len(near)<=24 else exact


def route_leads(root):
    path=Path(root)/"docs/competition_research/EFEM_CLUB_ROUTE_LEADS.json"
    if not path.exists():return {}
    doc=json.loads(path.read_text(encoding="utf-8-sig"))
    if doc.get("version")!=VERSION:raise ValueError("EFEM route leads version mismatch")
    out=defaultdict(list)
    for row in doc["leads"]:
        code=row["country"];name=row["name"];url=row["url"]
        if not re.fullmatch(r"[A-Z]{3}",code) or not present(name) or not uid(url,"clubs"):
            raise ValueError("Invalid EFEM public route lead")
        out[code].append((name,url))
    return out


def target_aliases(root):
    path=Path(root)/"docs/competition_research/EFEM_CLUB_ROUTE_LEADS.json"
    if not path.exists():return {}
    doc=json.loads(path.read_text(encoding="utf-8-sig"))
    if doc.get("version")!=VERSION:raise ValueError("EFEM target aliases version mismatch")
    out=defaultdict(dict)
    for row in doc.get("targetAliases",[]):
        code,label,source,url,native=(row[k] for k in ("country","targetName","sourceName","url","nativeUuid"))
        ident=uid(url,"clubs")
        if (not re.fullmatch(r"[A-Z]{3}",code) or not present(label) or not present(source) or not ident
                or not re.fullmatch(r"[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}",native)
                or not present(row.get("evidence"))):
            raise ValueError("Invalid EFEM target alias")
        key=norm(label)
        if key in out[code]:raise ValueError("Duplicate EFEM target alias")
        out[code][key]=(source,url,ident,native)
    return out

def target_alias_for(aliases,code,name,target):
    # The explicit mapping is a lookup hint scoped to the existing native UUID.
    # No generic truncated-name matching and no alias-based player membership.
    row=aliases.get(code,{}).get(norm(name))
    if row and same_name(target["targets"].get("native:"+row[3],{}).get("name"),name):return row
    return None

def public_scalar(value):
    # Keep provider numbers unscaled; never coerce booleans or structures.
    if isinstance(value,(int,float)) and not isinstance(value,bool) and (isinstance(value,int) or math.isfinite(value)):return str(value)
    return clean(value) if present(value) else None


def public_fields(row,mapping):
    return {dst:v for src,dst in mapping.items() if (v:=public_scalar(row.get(src))) is not None}


def consistent(row,keys):
    vals={public_scalar(row.get(k)) for k in keys}-{None}
    return next(iter(vals)) if len(vals)==1 else None


def public_crest(row,html=""):
    direct=set()
    for key in ("crestUrl","logoUrl","clubLogoUrl","badgeUrl","crest","logo","badge"):
        val=row.get(key)
        if isinstance(val,dict):val=val.get("url") or val.get("src")
        url=image_url(val)
        if url:direct.add(url)
    if len(direct)==1:return next(iter(direct))
    if direct:return None
    if not html:return None
    aliases={norm(n) for n in public_names(row)}
    ident=str(row.get("clubId",""))
    found=set()
    for img in DOM(html).root.walk("img"):
        alt=norm(img.attrs.get("alt",""))
        if alt not in aliases and not any(alt==n+suffix or alt==suffix+n for n in aliases for suffix in ("logo","crest","badge")):continue
        for key in ("src","data-src"):
            url=image_url(img.attrs.get(key))
            if url and re.search(r"(?<!\d)"+re.escape(ident)+r"(?!\d)",u.unquote(u.urlsplit(url).path)):
                found.add(url)
    return next(iter(found)) if len(found)==1 else None


def public_club_values(row,html=""):
    fields=public_fields(row,{'reputation':'reputation','trainingFacilities':'training',
        'youthFacilities':'youth','youthCoaching':'coaching','youthRecruitment':'recruit',
        'youthIntakeRating':'youthIntake','facilitiesRating':'totalFacilities','totalFacilities':'totalFacilities',
        'playerRating':'playerRating','playerPotentialRating':'playerPotentialRating',
        'fmPotential':'fmPotential','efemScore':'efemScore','staffRating':'staffRating',
        'coachAbility':'coachAbility','averageRecommendedBuyPrice':'averagePlayerValue',
        'totalPlayers':'providerRosterCount','currentAbility':'ca','wageBudget':'wageBudget',
        'transferBudget':'transferBudget','totalPlayerRecommendedBuyPrice':'squadValue'})
    names=public_names(row)
    if names:fields['name']=names[0]
    pa=consistent(row,("potentialAbility","maxPotentialAbility"))
    if pa is not None:fields["pa"]=pa
    for dst,keys in (("tactic",("preferredTactic","preferredFormation")),
                     ("manager",("managerName","headCoachName")),
                     ("chairman",("chairmanName","presidentName")),
                     ("kitColors",("kitColors","kitColours")),
                     ("kitPattern",("kitPattern",))):
        val=consistent(row,keys)
        if val is not None:fields[dst]=val
    stadium=row.get("stadium") if isinstance(row.get("stadium"),dict) else {}
    caps={public_scalar(v) for v in (row.get("stadiumCapacity"),row.get("groundCapacity"),stadium.get("capacity"))}-{None}
    if len(caps)==1:fields["stadiumCapacity"]=next(iter(caps))
    formations={"formation433Rating":"4-3-3","formation442Rating":"4-4-2","formation4231Rating":"4-2-3-1",
                "formation352Rating":"3-5-2","formation343Rating":"3-4-3","formation442DiamondRating":"4-4-2 Diamond"}
    scores={name:row[k] for k,name in formations.items() if isinstance(row.get(k),(int,float))
            and not isinstance(row[k],bool) and math.isfinite(row[k])}
    if scores:
        fields["tacticRatings"]=json.dumps(scores,sort_keys=True,separators=(",",":"))
        fields["recommendedTactic"]=" / ".join(sorted(k for k,v in scores.items() if v==max(scores.values())))
    explicit=consistent(row,("recommendedTactic","recommendedFormation"))
    if explicit:fields["recommendedTactic"]=explicit
    crest=public_crest(row,html)
    if crest:fields["crest"]=crest
    if any(k in fields for k in ("wageBudget","transferBudget","squadValue","averagePlayerValue")):
        fields["moneyBasis"]="EFEM original provider amounts; currency not inferred"
    return fields


def public_manager(parser,html):
    lists=[v for v in parser.values(parser.payload(html),"staff") if isinstance(v,list) and v
           and all(isinstance(r,dict) and "staffId" in r for r in v)]
    if not lists or any(v!=lists[0] for v in lists[1:]):return {}
    return manager_from_rows(lists[0])


def manager_from_rows(rows):
    managers={}
    for row in rows:
        jobs={norm(row.get(k)) for k in ("job","clubJob") if present(row.get(k))}
        # Assistant manager, director, youth coach etc. are not first-team managers.
        if not jobs or not jobs<={"manager","headcoach","firstteammanager","firstteamheadcoach"}:continue
        ident=str(row.get("staffId",""));name=row.get("name")
        if not ident.isdigit() or not present(name):continue
        if ident in managers and managers[ident]!=row:return {}
        managers[ident]=row
    if len(managers)!=1:return {}
    ident,row=next(iter(managers.items()))
    result={"manager":clean(row["name"]),"managerStaffId":ident}
    birth=row.get("dateOfBirth")
    if isinstance(birth,str) and re.fullmatch(r"(?:19|20)\d{2}-\d{2}-\d{2}",birth):
        result["managerBirth"]=birth
    return result


def public_player_id(row):
    ids={str(row[k]) for k in ("id","playerId") if row.get(k) is not None}
    return next(iter(ids)) if len(ids)==1 and next(iter(ids)).isdigit() else None


def public_roster_rows(rows,cid,clubrow=None,version=VERSION):
    """The actual 27.0.0 roster schema has id/clubName, not row gender/clubId.
    A positively identified club page scopes its own unique list. Explicit
    contradictions, duplicate identities and unresolved loans never count."""
    aliases={norm(n) for n in public_names(clubrow or {})}
    scoped=bool(aliases and str(clubrow.get("clubId"))==cid
                and clubrow.get("gameVersion")==version and clubrow.get("gender")=="Male")
    roster={};records={};seen={};conflicts=set()
    for row in rows:
        pid=public_player_id(row)
        names=[clean(row[k]) for k in ("name","fullName","playerName") if present(row.get(k))]
        if not pid or not names:continue
        assignment=row.get("squadAssignment") or row.get("teamAssignment")
        if present(assignment) and not senior_assignment(assignment):continue
        if pid in seen and seen[pid]!=row:conflicts.add(pid)
        seen[pid]=row
        club=row.get("club") if isinstance(row.get("club"),dict) else {}
        ids={str(v) for v in (row.get("clubId"),club.get("clubId")) if v is not None}
        genders={v for v in (row.get("gender"),club.get("gender")) if v is not None}
        versions={v for v in (row.get("gameVersion"),club.get("gameVersion")) if v is not None}
        if (genders and genders!={"Male"}) or (versions and versions!={version}):continue
        label=row.get("clubName")
        label_match=present(label) and norm(label) in aliases
        loan=row.get("loanClub")
        loan_id=str(loan.get("clubId","")) if isinstance(loan,dict) else ""
        loan_unresolved=bool(loan or row.get("loanFrom"))
        if scoped and present(label) and not label_match and loan_id!=cid:continue
        if ids and ids!={cid} and not (scoped and loan_id==cid):continue
        if scoped and not label_match and not ids and loan_id!=cid:continue
        href=SITE+"/players/"+(version+"/" if version!=VERSION else "")+pid+"-"+u.quote(names[0].replace(" ","-"),safe="-")
        roster[pid]=(href,names[0])
        strict=ids=={cid} and row.get("gender")=="Male" and row.get("gameVersion")==version
        contextual=scoped and label_match and (not ids or ids=={cid})
        if (strict or contextual) and not loan_unresolved:records[pid]=row
    for pid in conflicts:
        roster.pop(pid,None);records.pop(pid,None)
    return roster,records


def public_roster(parser,html,cid,clubrow=None,version=VERSION):
    lists=[v for v in parser.values(parser.payload(html),"players") if isinstance(v,list) and v
           and all(isinstance(r,dict) and "dateOfBirth" in r and public_player_id(r) for r in v)]
    if not lists or any(v!=lists[0] for v in lists[1:]):return {},{}
    roster,records=public_roster_rows(lists[0],cid,clubrow,version)
    if older_edition(version):
        links=historical_player_links(html,version)
        for pid,(href,name) in list(roster.items()):
            if pid in links:roster[pid]=(links[pid],name)
    return roster,records


def historical_player_links(html,version):
    matches=defaultdict(set)
    if not older_edition(version):return {}
    for a in DOM(html).root.walk("a"):
        url=u.urljoin(SITE+"/",a.attrs.get("href",""))
        ident=historical_uid(url,"players",version)
        if ident:matches[ident].add(url)
    return {pid:next(iter(urls)) for pid,urls in matches.items() if len(urls)==1}


def player_page_edition(html,pid):
    """Independent page evidence, not the requested URL. Fail closed on ambiguity.
    A canonical URL explicitly naming the patch and same UID or a selected
    patch option plus same-UID canonical URL can establish edition; title
    must corroborate the Football Manager major. No inferred patch from FM26."""
    dom=DOM(html).root
    versions=set()
    canonical=[]
    for link in dom.walk("link"):
        if "canonical" not in link.attrs.get("rel","").casefold().split():continue
        href=u.urljoin(SITE+"/",link.attrs.get("href",""))
        try:
            p=u.urlsplit(href)
            if (p.scheme!="https" or p.hostname not in ("efem.club","www.efem.club") or
                    p.username or p.password or p.port not in (None,443) or p.query or p.fragment):return None
            m=re.fullmatch(r"/players/(?:(\d+\.\d+\.\d+)/)?(\d+)(?:-[^/]+)?/?",p.path)
            if not m or m.group(2)!=pid:return None
            canonical.append(href)
            if m.group(1):versions.add(m.group(1))
        except ValueError:return None
    if not canonical or len(set(canonical))!=1:return None
    for select in dom.walk("select"):
        options=list(select.walk("option"))
        patches=[o for o in options if re.fullmatch(r"\d+\.\d+\.\d+",o.attrs.get("value",""))]
        if len(patches)<2:continue
        chosen=[o for o in options if "selected" in o.attrs]
        if len(chosen)!=1 or chosen[0] not in patches:return None
        versions.add(chosen[0].attrs["value"])
    if len(versions)!=1:return None
    version=next(iter(versions))
    title=" ".join(t.txt() for t in dom.walk("title"))
    major=version.split(".")[0]
    if not re.search(r"\b(?:FM\s*|Football Manager\s+)"+re.escape(major)+r"\b",title,re.I):return None
    return version


def public_player_identity(parser,html,pid,cid,version=VERSION,diagnostics=None):
    rows=[r for r in parser.values(parser.payload(html),"player") if isinstance(r,dict) and public_player_id(r)==pid]
    positive=[]
    if diagnostics is not None and not rows:diagnostics.append("no structured player object for UID "+str(pid))
    page_version=player_page_edition(html,pid) if any(r.get("gameVersion") is None for r in rows) else None
    for row in rows:
        club=row.get("club") if isinstance(row.get("club"),dict) else {}
        current=row.get("currentClub") if isinstance(row.get("currentClub"),dict) else {}
        current_ids={str(v) for v in (row.get("currentClubId"),current.get("clubId")) if v is not None}
        ids=current_ids or {str(v) for v in (row.get("clubId"),club.get("clubId")) if v is not None}
        versions={v for v in (row.get("gameVersion"),club.get("gameVersion")) if v is not None}
        genders={v for v in (row.get("gender"),club.get("gender")) if v is not None}
        if diagnostics is not None:
            diagnostics.append("version="+str(row.get("gameVersion"))+" gender="+str(row.get("gender"))+
                               " club IDs="+",".join(sorted(ids))+" nested versions="+",".join(sorted(map(str,versions)))+
                               " nested genders="+",".join(sorted(map(str,genders))))
        if (ids and ids!={cid}) or (versions and versions!={version}) or (genders and genders!={"Male"}):return None
        if (row.get("loanClub") or row.get("loanFrom")) and current_ids!={cid}:
            if diagnostics is not None:diagnostics.append("loan unresolved")
            continue
        observed=row.get("gameVersion")
        if observed is None:
            if diagnostics is not None:diagnostics.append("independent page edition="+str(page_version))
            if page_version==version:observed=page_version
        if observed==version and row.get("gender")=="Male" and ids=={cid}:positive.append(row)
    result=public_primary(positive)
    if diagnostics is not None and positive and result is None:diagnostics.append("conflicting primary objects")
    return result


def public_player_values(row,name,clubname,cid=None):
    fields=public_fields(row,{"currentAbility":"ca","maxPotentialAbility":"maxPotential",
        "predictedPotentialAbility":"predictedPotential","efemScore":"efemScore","age":"age",
        "dateOfBirth":"dateOfBirth","wagePerWeek":"wage","askingPrice":"estimatedBuyPrice",
        "recommendedBuyPrice":"recommendedBuyPrice"})
    if "maxPotential" in fields:fields["pa"]=fields["maxPotential"]
    if "recommendedBuyPrice" in fields:
        fields["value"]=fields["recommendedBuyPrice"]
        fields["valueBasis"]="EFEM recommendedBuyPrice; provider estimate, not FM market value"
    if any(k in fields for k in ("wage","estimatedBuyPrice","recommendedBuyPrice")):
        fields["moneyBasis"]="EFEM original provider amounts; wage per week; currency not inferred"
    contract=public_scalar(row.get("contractExpiryDate"))
    if contract is not None:
        if re.match(r"^(?:0001|1900)-",contract):fields["contractRaw"]=contract
        else:fields["contract"]=contract
    nationality=row.get("primaryNationality")
    if isinstance(nationality,dict):
        nation=public_scalar(nationality.get("name"))
        if nation:fields["nationality"]=nation
    for k in ("position","nationality"):
        if present(row.get(k)):fields[k]=clean(row[k])
    proficiency=row.get("positionProficiency")
    if isinstance(proficiency,dict):
        known_positions={"gk","lb","cb","rb","dm","lwb","rwb","lm","cm","rm","lw","am","rw","st"}
        scores={k:v for k,v in proficiency.items() if k in known_positions and isinstance(v,(int,float))
                and not isinstance(v,bool) and math.isfinite(v)}
        if scores:
            fields["positionProficiency"]=json.dumps(scores,sort_keys=True,separators=(",",":"))
            natural=sorted(k.upper() for k,v in scores.items() if v==100)
            if natural and "position" not in fields:fields["position"]=", ".join(natural)
    fields["name"]=name;fields["club"]=clubname
    if cid is not None:fields["clubSourceId"]=cid
    return fields


def selected_observation(row,k):
    for source in ("EFEM","FM"):
        for o in reversed(row.get("fields",{}).get(k,[])):
            if o.get("source")==source and present(o.get("value")):return o
    return {}


def membership(own,cid):
    return {r["id"]:r for r in own.values() if r.get("kind")=="players"
            and selected(r,"clubSourceId")==cid and present(selected(r,"name"))
            and present(selected(r,"club"))}


def roster_gap(own,cid):
    # Same spelling under multiple source IDs is a review group, not two players.
    groups=defaultdict(list)
    for pid,row in membership(own,cid).items():groups[norm(selected(row,"name"))].append(pid)
    unique={ids[0] for ids in groups.values() if len(ids)==1}
    return unique,max(0,ROSTER_GOAL-len(unique))


def club_missing(row,out,code):
    gaps=missing(row,CLUB_REQUIRED)
    if not stored_crest(out,selected(row,"crestFile"),selected(row,"crestSha256"),code,row.get("id")):gaps.add("crestFile")
    return gaps


def player_club_filter(page):
    # Observed Windows DOM: two Club inputs, only one inside Player filters.
    scoped=page.get_by_label("Player filters",exact=True).get_by_placeholder("Club",exact=True).filter(visible=True)
    broad=page.get_by_placeholder("Club",exact=True).filter(visible=True)
    deadline=time.monotonic()+12
    while time.monotonic()<deadline:
        if scoped.count()==1:return scoped
        if scoped.count()==0 and broad.count()==1:return broad
        page.wait_for_timeout(250)
    raise Deferred("Players Club filter unresolved: scoped="+str(scoped.count())+" visible="+str(broad.count()))


class Browser:
    def __init__(self,budget):
        self.budget=budget
        self.catalogue_disabled=False
        self.sitemap_index=None
        self.sitemap_missing=[]
        self.historical_index={}
        self.historical_ids={}
        self.route_leads={}
        self.public_packets={}
        self.public_players={}
        self.public_mode=False
        self.parser=None
        self.crest_downloader=CrestDownloader()
        self.robot=urllib.robotparser.RobotFileParser()
        req=urllib.request.Request(SITE+"/robots.txt",headers={"User-Agent":"SWOS-Expanded-Roster-Research"})
        try:
            with urllib.request.urlopen(req,timeout=12) as res:
                self.robot.parse(res.read().decode("utf-8","replace").splitlines())
        except urllib.error.HTTPError as e:
            if e.code!=404:raise
            self.robot.parse([])
        from playwright.sync_api import sync_playwright
        self.pw=sync_playwright().start()
        self.browser=None
        try:
            for channel in ("msedge","chrome"):
                try:self.browser=self.pw.chromium.launch(channel=channel,headless=True);break
                except Exception:continue
            if self.browser is None:raise Deferred("Edge/Chrome installato non disponibile")
            self.page=self.browser.new_page(user_agent="SWOS-Expanded-Roster-Research")
            self.page.set_default_timeout(12000)
        except BaseException:
            self.close()
            raise
    def close(self):
        try:
            if self.browser:self.browser.close()
        finally:self.pw.stop()
    def spend(self):
        if self.budget<=0:raise Deferred("Page budget; resume next run")
        self.budget-=1
    def go(self,url):
        if not self.robot.can_fetch("SWOS-Expanded-Roster-Research",url):raise Deferred("robots.txt disallows access")
        self.spend()
        self.page.goto(url,wait_until="domcontentloaded",timeout=30000)
        self.page.wait_for_timeout(900)
        if u.urlsplit(self.page.url).hostname not in ("efem.club","www.efem.club"):raise Deferred("Unexpected redirect")
        self.version()
    def version(self):
        p=self.page
        selector=p.locator('select').filter(has=p.locator('option[value="'+VERSION+'"]'))
        if selector.count()==1:
            if selector.input_value()!=VERSION:
                selector.select_option(VERSION)
                p.wait_for_timeout(1000)
            if selector.input_value()!=VERSION:raise Deferred("EFEM database version not selected")
        elif "/"+VERSION+"/" not in u.urlsplit(p.url).path:
            raise Deferred("EFEM version selector not verified")
        if not re.search(r"\b(?:FM\s*27|Football Manager 27)\b",p.title(),re.I):raise Deferred("Not FM27 page")
        if re.search(r"access denied|verify you are human|just a moment",p.title(),re.I):raise Deferred("Access challenge not bypassed")
    def links(self,kind,scope=None):
        scope=scope or self.page
        found={}
        for a in scope.locator("a[href]").all():
            href=u.urljoin(self.page.url,a.get_attribute("href") or "")
            ident=uid(href,kind)
            if ident:found.setdefault(ident,(href,clean(a.inner_text())))
        return found
    def male_filter(self):
        p=self.page
        pattern=re.compile(r'^Male$',re.I)
        male=p.get_by_role('button',name=pattern).or_(p.get_by_role('radio',name=pattern)).or_(p.get_by_role('tab',name=pattern)).filter(visible=True)
        deadline=time.monotonic()+12
        try:
            while time.monotonic()<deadline:
                options=[x for x in p.locator('select').all() if x.is_visible() and
                         x.get_by_role('option',name=pattern).count()==1 and
                         x.get_by_role('option',name=re.compile(r'^Female$',re.I)).count()==1]
                if male.count()==1 and not options:
                    male.click(timeout=12000);return
                if len(options)==1 and male.count()==0:
                    option=options[0].get_by_role('option',name=pattern)
                    value=option.get_attribute('value')
                    if value is None:raise CatalogueUnavailable('Male option has no explicit value')
                    options[0].select_option(value=value)
                    if options[0].input_value()!=value:raise CatalogueUnavailable('Male option not selected')
                    return
                p.wait_for_timeout(250)
            raise CatalogueUnavailable('No unique Male control after hydration')
        except Exception as e:raise CatalogueUnavailable('Male filter unavailable after hydration: '+str(e)[:250]) from e

    def catalogue_male_rows(self):
        # Explicit Gender columns can be used as lookup leads, never as
        # substitutes for the positive profile identity check.
        for table in self.page.locator('table').all():
            headers=table.locator('tr').first.locator('th,td').all_inner_texts()
            if 'gender' in [clean(x).casefold() for x in headers]:return True
        return False

    def public_get(self,url):
        if not self.robot.can_fetch('SWOS-Expanded-Roster-Research',url):raise CatalogueUnavailable('robots.txt disallows public route')
        self.spend();time.sleep(1.0)
        req=urllib.request.Request(url,headers={'User-Agent':'SWOS-Expanded-Roster-Research'})
        with urllib.request.urlopen(req,timeout=20) as res:
            if u.urlsplit(res.geturl()).hostname not in ('efem.club','www.efem.club'):raise CatalogueUnavailable('Unexpected public redirect')
            if not self.robot.can_fetch('SWOS-Expanded-Roster-Research',res.geturl()):raise CatalogueUnavailable('Redirect route disallowed')
            html=res.read().decode('utf-8','replace')
            title=re.search(r'<title[^>]*>(.*?)</title>',html,re.I|re.S)
            if title and re.search(r'access denied|verify you are human|just a moment|captcha',title.group(1),re.I):
                raise CatalogueUnavailable('EFEM access challenge; not bypassed')
            return html

    def ensure_catalogue(self):
        if self.sitemap_index is None:
            try:
                self.sitemap_index,self.sitemap_missing=load_public_sitemaps(self.public_get,report,self.robot.site_maps() or (),self.historical_index)
                self.parser=public_parser()
                for version,index in self.historical_index.items():
                    ids=defaultdict(list)
                    for url in index:ids[historical_uid(url,"clubs",version)].append(url)
                    self.historical_ids[version]=ids
            except Exception as e:raise CatalogueUnavailable('Public club catalogue unavailable: '+str(e)[:250]) from e
            report('EFEM public club catalogue','PARTIAL' if self.sitemap_missing else 'READY',
                   str(len(self.sitemap_index))+' current-edition public URL leads; unresolved numbered shards '+str(self.sitemap_missing)+'; profile version/gender/nation/UID/name verification still required')
            report('EFEM historical catalogues','READY' if self.historical_index else 'DEFERRED',
                   '; '.join(v+': '+str(len(self.historical_index[v]))+' URL leads' for v in edition_order(self.historical_index)))

    def public_club_search(self,name,code):
        self.ensure_catalogue()
        self.public_packets.clear()
        leads=[url for label,url in self.route_leads.get(code,[]) if verified_club_name(label,name)]
        matches=list(dict.fromkeys(leads+sitemap_candidates(self.sitemap_index,name)))
        if len(matches)>16:raise Deferred("Ambiguous combined public club routes")
        if not matches:raise Deferred('No public club route in available shards; not proof of absence')
        if len(matches)>12:raise Deferred('Ambiguous public club routes')
        verified={};rejected=[]
        for url in matches:
            ident=uid(url,'clubs')
            try:html=self.public_get(url)
            except urllib.error.HTTPError as e:
                if e.code in (404,410):continue
                raise CatalogueUnavailable('Public club page unavailable: '+str(e)[:250]) from e
            except (urllib.error.URLError,TimeoutError) as e:raise CatalogueUnavailable('Public club page unavailable: '+str(e)[:250]) from e
            diagnostics=[]
            row=public_club_identity(self.parser,html,ident,code,diagnostics=diagnostics)
            if row is not None and public_name_matches(row,name):
                verified[ident]=url
                self.public_packets[url]=(row,html)
            else:
                rejected.append(ident+(" "+", ".join(diagnostics) if row is None else " name="+"/".join(public_names(row))))
        if len(verified)!=1:
            raise Deferred("Public club identity unresolved; verified IDs="+",".join(sorted(verified))+
                           "; rejected "+ "; ".join(rejected)[:240])
        return next(iter(verified.items()))

    def read_public_player(self,href,pid,cid,name,clubname):
        html=self.public_get(href)
        row=public_player_identity(self.parser,html,pid,cid)
        if row is None:raise Deferred('Public player ID/version/gender/club not corroborated')
        names=[row[k] for k in ('name','fullName','playerName') if present(row.get(k))]
        if not any(norm(n)==norm(name) for n in names):raise Deferred('Public player name not corroborated')
        return public_player_values(row,name,clubname,cid)

    def read_public_club(self,href,ident,name,code):
        _,html=self.public_packets.pop(href)
        row=public_club_identity(self.parser,html,ident,code)
        if row is None or not public_name_matches(row,name):raise Deferred('Public club version/gender/nation/name/UID mismatch')
        self.public_mode=True
        values=public_club_values(row,html)
        staff=public_manager(self.parser,html)
        if staff and ("manager" not in values or same_name(values["manager"],staff["manager"])):values.update(staff)
        elif staff:values.pop("manager",None)
        roster,records=public_roster(self.parser,html,ident,row)
        self.public_players={(ident,pid):(href,public_player_values(r,roster[pid][1],name,ident))
                             for pid,r in records.items()}
        report('EFEM public club '+code+' '+name,'FOUND',
               str(len(values))+' club fields; '+str(len(records))+' validated player rows; '+str(len(roster))+' detail routes')
        return values,roster

    def club_search(self,name,country,code):
        # The live Windows run proved the public sitemap route, not Male UI.
        try:return self.public_club_search(name,code)
        except CatalogueUnavailable:raise
        except Deferred as public_error:
            if self.catalogue_disabled:raise
            report("EFEM public lookup "+code+" "+name,"DEFERRED",str(public_error))
        if not self.catalogue_disabled:
            try:return self.player_catalogue_club(name)
            except Exception as e:
                report('EFEM Players catalogue','DEFERRED',str(e))
            try:return self.club_table_search(name,country)
            except CatalogueUnavailable as e:
                self.catalogue_disabled=True
                report('EFEM browser catalogue','DEFERRED',str(e))
            except Exception as e:
                report('EFEM Clubs catalogue','DEFERRED',str(e))
        raise Deferred("No verified public or browser club route")

    def club_table_search(self,name,country):
        self.go(SITE+"/clubs")
        p=self.page
        row_gender=False
        try:self.male_filter()
        except CatalogueUnavailable:
            if not self.catalogue_male_rows():raise
            row_gender=True
        table=None;idx=None;gender_idx=None
        for t in p.locator("table").all():
            headers=t.locator("tr").first.locator("th,td").all_inner_texts()
            keys=[re.sub(r"[^a-z ]","",x.casefold()).strip() for x in headers]
            for k in ("name","club"):
                if k in keys and ("reputation" in keys or "country" in keys or "nation" in keys):
                    if row_gender and 'gender' not in keys:continue
                    table=t;idx=keys.index(k);gender_idx=keys.index('gender') if 'gender' in keys else None;break
            if table is not None:break
        if table is None:raise Deferred("EFEM club table not available")
        filt=None
        for tr in table.locator("tr").all()[:3]:
            cells=tr.locator("th,td")
            if cells.count()>idx:
                inp=cells.nth(idx).locator("input")
                if inp.count()==1:filt=inp;break
        if filt is None:raise Deferred("Club name filter not located")
        filt.fill(name)
        p.wait_for_timeout(1500)
        if "data could not be loaded" in table.inner_text().casefold():raise Deferred("EFEM catalogue loading error")
        result={};matched=[]
        for tr in table.locator("tr").all():
            cells=tr.locator("th,td")
            if cells.count()<=idx:continue
            if gender_idx is not None and (cells.count()<=gender_idx or clean(cells.nth(gender_idx).inner_text()).casefold()!='male'):continue
            val=clean(cells.nth(idx).inner_text())
            if norm(val)!=norm(name):continue
            matched.append(tr)
            links=self.links("clubs",tr)
            if len(links)==1:
                ident,(href,_) = next(iter(links.items()))
                # Check association separately in club profile, never first same-name result.
                result[ident]=href
        if not result and len(matched)==1:
            self.spend();matched[0].click();p.wait_for_url(re.compile(r"/clubs/(?:\d+\.\d+\.\d+/)?\d+"),timeout=10000)
            self.version();ident=uid(p.url,"clubs")
            if ident:return ident,p.url
        if len(result)!=1:raise Deferred("Club name not uniquely linked in EFEM table (not absence)")
        return next(iter(result.items()))
    def player_catalogue_club(self,name):
        self.go(SITE+"/players")
        p=self.page
        try:self.male_filter()
        except CatalogueUnavailable:
            if not self.catalogue_male_rows():raise
        inp=player_club_filter(p)
        inp.fill(name);p.wait_for_timeout(1600)
        result={};playerlinks={};matched=[]
        for table in p.locator("table").all():
            keys=[re.sub(r"[^a-z ]","",x.casefold()).strip() for x in table.locator("tr").first.locator("th,td").all_inner_texts()]
            if "club" not in keys or "gender" not in keys:continue
            ci,gi=keys.index("club"),keys.index("gender")
            for tr in table.locator("tr").all():
                cells=tr.locator("th,td")
                if cells.count()<=max(ci,gi):continue
                if norm(cells.nth(ci).inner_text())!=norm(name) or clean(cells.nth(gi).inner_text()).casefold()!="male":continue
                matched.append(tr)
                result.update(self.links("clubs",cells.nth(ci)))
                playerlinks.update(self.links("players",tr))
        if len(result)==1:
            ident,(href,_) = next(iter(result.items()));return ident,href
        if not result and playerlinks:
            pid,(href,_)=next(iter(playerlinks.items()))
            self.go(href)
            if uid(p.url,"players")!=pid:raise Deferred("Player catalogue UID mismatch")
            clubs={cid:v for cid,v in self.links("clubs").items() if norm(v[1])==norm(name)}
            if len(clubs)==1:
                ident,(href,_)=next(iter(clubs.items()));return ident,href
        if not result and not playerlinks and matched:
            self.spend();matched[0].click();p.wait_for_url(re.compile(r"/players/(?:\d+\.\d+\.\d+/)?\d+"),timeout=10000)
            self.version()
            if uid(p.url,"players"):
                clubs={cid:v for cid,v in self.links("clubs").items() if norm(v[1])==norm(name)}
                if len(clubs)==1:
                    ident,(href,_)=next(iter(clubs.items()));return ident,href
        raise Deferred("Players catalogue did not expose a unique club UID")
    def club(self,href,ident,name,country,code):
        self.public_players={}
        self.public_mode=False
        if href in self.public_packets:return self.read_public_club(href,ident,name,code)
        # Exact prior UID or a browser-discovered route can use the same public reader.
        if self.parser is None:self.parser=public_parser()
        try:
            html=self.public_get(href)
            row=public_club_identity(self.parser,html,ident,code)
            if row is not None and public_name_matches(row,name):
                self.public_packets[href]=(row,html)
                return self.read_public_club(href,ident,name,code)
        except CatalogueUnavailable:raise
        except urllib.error.HTTPError as e:
            if e.code not in (404,410):raise CatalogueUnavailable("EFEM club HTTP "+str(e.code)) from e
        self.go(href)
        p=self.page
        if uid(p.url,"clubs")!=ident:raise Deferred("Club UID mismatch")
        if self.parser is None:self.parser=public_parser()
        row=public_club_identity(self.parser,p.content(),ident,code)
        if row is None:
            raise Deferred('Club structured version/gender/nation not corroborated')
        h=p.locator("h1")
        if h.count()!=1:raise Deferred("Club profile heading missing")
        body=p.locator("body").inner_text()
        # Positive structured identity remains mandatory for the browser fallback.
        if not public_name_matches(row,name):raise Deferred('Club structured name not corroborated')
        if norm(country) not in norm(body[:2500]):raise Deferred("Club association not corroborated")
        heading=clean(h.inner_text())
        if norm(name)!=norm(heading) and not any(norm(line)==norm(name) for line in body[:2500].splitlines()):
            # Club names may have an FC suffix in the full heading, but do not
            # accept arbitrary aliases or a different division on name alone.
            a=re.sub(r"(?i)\s+FC$","",name).strip()
            b=re.sub(r"(?i)\s+FC$","",heading).strip()
            if norm(a)!=norm(b):raise Deferred("Club heading not corroborated")
        values=public_club_values(row,p.content())
        for k,v in fields_from_lines(body,CLUB_LABELS).items():
            if k not in values:values[k]=v
        values["name"]=heading
        staff=public_manager(self.parser,p.content())
        if staff and ("manager" not in values or same_name(values["manager"],staff["manager"])):values.update(staff)
        elif staff:values.pop("manager",None)
        for label in ("Infrastructure","Staff"):
            tab=p.get_by_role("button",name=label,exact=True)
            if tab.count()==1:
                tab.click();p.wait_for_timeout(700)
                for k,v in fields_from_lines(p.locator("body").inner_text(),CLUB_LABELS).items():
                    if k not in values:values[k]=v
        tab=p.get_by_role("button",name="Players",exact=True)
        if tab.count()!=1:return values,{}
        tab.click();p.wait_for_timeout(1000)
        players={}
        for table in p.locator("table").all():players.update(self.links("players",table))
        if not players:
            for panel in p.get_by_role("tabpanel").all():
                if panel.is_visible():players.update(self.links("players",panel))
        # Never treat footer links or a tactical XI as a complete roster.
        return values,players
    def player(self,href,ident,clubid,name):
        self.go(href)
        p=self.page
        if uid(p.url,"players")!=ident:raise Deferred("Player UID mismatch")
        h=p.locator("h1")
        if h.count()!=1:raise Deferred("Player heading missing")
        full=clean(h.inner_text())
        text=p.locator("body").inner_text()
        if not re.search(r"(?m)^\s*Male\s*$",text):raise Deferred("Male player profile not verified")
        clubs=self.links("clubs")
        if clubid not in clubs or norm(name) not in norm(text[:2500]):raise Deferred("Player club UID/name not corroborated")
        values=fields_from_lines(text,PLAYER_LABELS)
        if not verified_club_name(values.get("club"),name):raise Deferred("Explicit current club label not corroborated")
        values["name"]=full;values["club"]=name;values["clubSourceId"]=clubid
        if present(values.get("maxPotential")):values["pa"]=values["maxPotential"]
        age=re.search(r"\b(\d{1,2}) yrs old\b",text)
        if age:
            values["age"]=age.group(1)
            tail=text[age.end():].lstrip()
            pos=re.match(r"((?:GK|CB|LB|RB|LWB|RWB|DM|CM|AM|LM|RM|LW|RW|ST)(?:(?:,\s*| +)(?:GK|CB|LB|RB|LWB|RWB|DM|CM|AM|LM|RM|LW|RW|ST))*)\b",tail)
            if pos and not present(values.get("position")):values["position"]=pos.group(1)
        return values

def fm_slug(name):
    return re.sub(r"[^A-Za-z0-9]+","-",name).strip("-")

def old_fm_facts(out,cp,code):
    """Read preserved FM observations as UID lookup hints, never as new EFEM ratings."""
    clubs=defaultdict(list);players=defaultdict(list);hints=defaultdict(set)
    for url,snaps in cp.data.get("fmResearch",{}).get(code,{}).items():
        if not entity(url,"clubs"):continue
        for record in snaps.values():
            cid=str(record.get("id",""));name=record.get("name","")
            if not cid.isdigit() or not name:continue
            clubs[cid].append((name,url,record.get("fields",{})))
            hints[norm(name)].add(cid)
            for href,row in record.get("players",{}).items():
                pid=str(row.get("id",""))
                if pid.isdigit():players[cid,pid].append((href,row.get("fields",{})))
    if code=="AUS":
        path=out/"fminside/AUS_FM27_roster_research_partial.csv"
        if path.exists():
            with path.open(encoding="utf-8-sig",newline="") as stream:
                for r in csv.DictReader(stream):
                    cid=r.get("fm_club_id","");pid=r.get("fm_player_id","");url=r.get("fm_club_page","");name=r.get("fm_club_name","")
                    if not cid.isdigit() or entity(url,"clubs")!=cid or not name:continue
                    hints[norm(name)].add(cid);hints[norm(r.get("candidate_club",""))].add(cid)
                    colors=" / ".join(x for x in (r.get("kit_primary_color"),r.get("kit_secondary_color")) if present(x))
                    clubs[cid].append((name,url,{"manager":r.get("manager"),"crest":r.get("crest_url"),"kitColors":colors,"kitPattern":r.get("kit_pattern"),"tactic":r.get("confirmed_tactic"),"chairman":r.get("chairman"),"wageBudget":r.get("fm_wage_budget")}))
                    if pid.isdigit():players[cid,pid].append((url,{"name":r.get("player_name"),"club":r.get("current_club"),"nationality":r.get("nationality"),"position":r.get("position"),"age":r.get("age"),"wage":r.get("fm_wage"),"contract":r.get("fm_contract"),"squadAssignment":r.get("fm_team_assignment")}))
    return clubs,players,hints

def same_name(a,b):
    return bool(a and b and norm(a)==norm(b))

def reuse_facts(cp,code,cid,name,roster,prior):
    clubs,players,_=prior
    own=cp.data.get("efemResearch",{}).get(code,{})
    # Select only uncontested raw values for a verified EFEM club/player UID.
    def unique(rows,allow):
        result={}
        for k in allow:
            values={v.get(k) for _,v in rows if present(v.get(k))}
            if len(values)==1:
                val=next(iter(values));result[k]=(next(url for url,v in rows if v.get(k)==val),val)
        return result
    clubrows=[(url,v) for oldname,url,v in clubs.get(cid,[]) if same_name(oldname,name)]
    for k,(url,value) in unique(clubrows,FM_CLUB).items():put(cp,code,"clubs",cid,url,{k:value},"FM")
    for pid in roster:
        row=own.get("players:"+pid,{})
        if not row or selected(row,"clubSourceId")!=cid:continue
        rows=[]
        for url,v in players.get((cid,pid),[]):
            if not same_name(v.get("name"),selected(row,"name")) or not same_name(v.get("club"),name):continue
            a,b=selected(row,"age"),v.get("age")
            if present(a) and present(b) and a!=b:continue
            rows.append((url,v))
        for k,(url,value) in unique(rows,FM_PLAYER).items():put(cp,code,"players",pid,url,{k:value},"FM")

def senior_assignment(value):
    return present(value) and norm(value) in {"firstteam","senior","seniorteam","firstsquad","seniorsquad"}


def fm_club_leads(pages,country,name):
    """Reuse the scoped FM27 nation catalogue; exact names only."""
    if not hasattr(pages,"nation_leads"):pages.nation_leads={}
    if country not in pages.nation_leads:
        roots=[];seen=set();queue=list(INDEXES)
        while queue and pages.budget>0 and len(seen)<12:
            url=queue.pop(0)
            if url in seen:continue
            seen.add(url)
            try:
                dom=pages.get(url)
                roots.extend(href for href,row in catalog(dom,url,"nations").items() if same_name(row["name"],country))
                queue.extend(v for v in page_next(dom,url) if v not in seen)
            except StorageFailure:raise
            except Exception as e:report("FM nation index","DEFERRED",str(e))
        seen=set();queue=list(dict.fromkeys(roots));leads=defaultdict(set)
        while queue and pages.budget>0 and len(seen)<24:
            url=queue.pop(0)
            if url in seen:continue
            seen.add(url)
            try:
                dom=pages.get(url)
                for href,row in catalog(dom,url,"clubs").items():
                    leads[norm(row["name"])].add(href)
                    leads[club_name_key(row["name"])].add(href)
                queue.extend(v for v in country_subpages(dom,url) if v not in seen)
                queue.extend(v for v in page_next(dom,url) if v not in seen)
            except StorageFailure:raise
            except Exception as e:report("FM nation "+country,"DEFERRED",str(e))
        pages.nation_leads[country]=leads
    result=set()
    for label,urls in pages.nation_leads[country].items():
        if label in (norm(name),club_name_key(name)):result.update(urls)
    return result


def fm_fallback(cp,code,clubid,name,country,pages,roster,prior,efem_verified=True,extra_urls=()):
    if efem_verified:reuse_facts(cp,code,clubid,name,roster,prior)
    own=cp.data.get("efemResearch",{}).get(code,{})
    clubrow=own.get("clubs:"+clubid,{})
    allowed_club=FM_CLUB-{"crestFile","crestSha256","managerRecordId"}
    factual_player=FM_PLAYER-{"squadAssignment"}
    _,gap=roster_gap(own,clubid)
    if efem_verified and not gap and not missing(clubrow,allowed_club) and not any(
            missing(own.get("players:"+pid,{}),factual_player) for pid in roster):return {}
    urls=list(extra_urls)+[url for oldname,url,_ in prior[0].get(clubid,[]) if same_name(oldname,name)]
    urls.extend(("https://fminside.net/clubs/9-fm-27/"+clubid+"-"+fm_slug(name),
                 "https://www.footballmanagerblog.org/database/fm27/clubs/"+clubid,
                 SORT+SORT_PREFIX+"team/"+clubid+"/"+fm_slug(name)))
    verified=False;failures=defaultdict(set);found=defaultdict(list)
    for url in dict.fromkeys(urls):
        if entity(url,"clubs")!=clubid:continue
        queue=[url];visited=set();parent_verified=False
        while queue and len(visited)<12:
            page=queue.pop(0)
            if page in visited or entity(page,"clubs")!=clubid:continue
            visited.add(page)
            try:
                dom=pages.get(page)
                record=club_page(dom,page,{"name":name,"fields":{}})
                headings=[clean(n.txt()) for n in dom.walk("h1")]
                is_sort=provider(page)=="Sortitoutsi"
                if is_sort:
                    headings=record.get("sourceNames",[])
                    if not same_name(record.get("sourceNation"),country):raise Deferred("Sortitoutsi nation not corroborated")
                    if not efem_verified:raise Deferred("Sortitoutsi-only identity: verify EFEM male club first")
                if not any(verified_club_name(x,name) for x in headings):
                    raise Deferred("FM club name not corroborated")
                if not is_sort and not parent_verified and norm(country) not in norm(dom.txt()[:4000]):
                    raise Deferred("FM club association not corroborated")
                if page_identity(dom,page,"clubs")!=clubid:raise Deferred("FM club UID mismatch")
                if not efem_verified and not parent_verified and not re.search(r"(?mi)^\s*Male\s*$",dom.txt("\n")):
                    raise Deferred("FM-only club Male identity not corroborated")
                parent_verified=True;verified=True
                club_values=dict(record["fields"],name=next(x for x in headings if verified_club_name(x,name)))
                put(cp,code,"clubs",clubid,page,club_values,"FM")
                for href,r in record["players"].items():
                    pid=str(r["id"]);f=r["fields"]
                    if not pid.isdigit() or not present(f.get("name")) or not same_name(f.get("club"),name):continue
                    if (href,f) not in found[pid]:found[pid].append((href,f))
                queue.extend(v for v in club_subpages(dom,page) if v not in visited)
                queue.extend(v for v in page_next(dom,page) if v not in visited and entity(v,"clubs")==clubid)
            except StorageFailure:raise
            except Exception as e:failures[provider(page)].add(str(e)[:160])
        # Consult further permitted providers; one partial roster is not closure.
    if not verified:
        reason='; '.join(str(host)+': '+', '.join(sorted(messages)) for host,messages in sorted(failures.items()))
        raise Deferred(reason or 'FM club not reachable')
    own=cp.data.get("efemResearch",{}).get(code,{})
    extra={}
    conflicts=set()
    for pid,observations in sorted(found.items()):
        names={norm(f["name"]) for _,f in observations}
        ages={f["age"] for _,f in observations if present(f.get("age"))}
        if len(names)!=1 or len(ages)>1:
            conflicts.add(pid);continue
        # Senior evidence first; other providers fill only uncontested holes.
        observations.sort(key=lambda pair:not senior_assignment(pair[1].get("squadAssignment")))
        href,f=observations[0]
        row=own.get("players:"+pid,{})
        if present(selected(row,"name")) and not same_name(selected(row,"name"),f.get("name")):continue
        current=selected(row,"clubSourceId")
        if present(current) and current!=clubid:continue
        if not present(current) and present(selected(row,"club")) and not same_name(selected(row,"club"),name):continue
        a,b=selected(row,"age"),f.get("age")
        if present(a) and present(b) and a!=b:continue
        assignment=f.get("squadAssignment")
        if present(assignment) and not senior_assignment(assignment):continue
        # A first-team row is new FM evidence, not an EFEM numeric observation.
        if current==clubid or senior_assignment(assignment):
            for source_url,fields0 in observations:
                assign=fields0.get("squadAssignment")
                if present(assign) and not senior_assignment(assign):continue
                values={k:v for k,v in fields0.items() if not present(v) or
                        len({other[k] for _,other in observations if present(other.get(k))})==1}
                values["clubSourceId"]=clubid
                put(cp,code,"players",pid,source_url,values,"FM")
        pname=f["name"]
        if pid not in roster and (senior_assignment(assignment) or any(v.get("verifiedTeamLink")=="yes" for _,v in observations)):
            extra[pid]=(SITE+"/players/"+pid+"-"+u.quote(pname.replace(" ","-"),safe="-"),pname)
        row=own.get("players:"+pid,{})
        if selected(row,"clubSourceId")!=clubid or not missing(row,factual_player):continue
        if pages.budget<=0:continue
        try:
            d=pages.get(href)
            if page_identity(d,href,"players")!=pid:continue
            if not any(same_name(n.txt(),pname) for n in d.walk("h1")):continue
            p=player_page(d,href)["fields"]
            if present(p.get("club")) and not same_name(p["club"],name):continue
            put(cp,code,"players",pid,href,p,"FM")
        except StorageFailure:raise
        except Exception as e:report("FM player "+pid,"DEFERRED",str(e))
    report("FM facts "+code+" "+name,"FOUND",str(len(found)-len(conflicts))+" scoped rows; "+str(len(extra))+" additional first-team lookup routes")
    return extra


def club_assets(root,out,cp,code,cid,name,values,browser,known_club_keys):
    own=cp.data.get("efemResearch",{}).get(code,{})
    row=own.get("clubs:"+cid,{})
    failed=[]
    crest=selected_observation(row,"crest")
    if crest and not stored_crest(out,selected(row,"crestFile"),selected(row,"crestSha256"),code,row.get("id")):
        try:
            relative,digest=browser.crest_downloader.download(out,code,cid,crest["value"])
            put(cp,code,"clubs",cid,crest["value"],{"crestFile":relative,"crestSha256":digest},crest["source"])
            report("EFEM crest "+code+" "+name,"FOUND",relative)
        except StorageFailure:raise
        except Exception as e:
            failed.append("crestFile");report("EFEM crest "+code+" "+name,"DEFERRED",str(e))
    manager=selected_observation(row,"manager")
    if manager:
        try:
            staff_id=values.get("managerStaffId") if manager["source"]=="EFEM" and same_name(values.get("manager"),manager["value"]) else None
            birth=values.get("managerBirth") if staff_id else None
            ident=save_coach(root,code,cid,name,manager["value"],staff_id,manager["url"],manager["source"],known_club_keys,birth)
            put(cp,code,"clubs",cid,manager["url"],{"managerRecordId":ident},manager["source"])
            if selected(row,"managerRecordId")!=ident:failed.append("managerRecordId")
        except StorageFailure:raise
        except Exception as e:
            failed.append("managerRecordId");report("EFEM manager "+code+" "+name,"DEFERRED",str(e))
    return failed


def historical_selected(row,k):
    """Research fallback view only. Current selected()/membership stay strict."""
    if present(selected(row,k)):return {}
    packets=row.get("historical",{})
    for edition in edition_order(packets):
        packet=packets[edition]
        matcher=verified_club_name if row.get("kind")=="clubs" else same_name
        current_name=selected(row,"name")
        birth=selected(row,"dateOfBirth")
        if present(current_name) and not (matcher(current_name,packet.get("name")) or (row.get("kind")=="players" and same_uid_person_name(current_name,packet.get("name"),birth,packet.get("dateOfBirth")))):continue
        if present(birth) and present(packet.get("dateOfBirth")) and birth!=packet["dateOfBirth"]:continue
        o=packet.get("fields",{}).get(k,{})
        if present(o.get("value")):return dict(o,version=edition,scope=HISTORICAL_SCOPE)
    return {}

def historical_missing(row,keys,version=None):
    gaps=set()
    for k in keys:
        if present(selected(row,k)):continue
        # A newer archive from a different club cannot close a usable gap.
        scoped=row.get("kind")=="players" and k in PLAYER_ESTIMATES and present(current_identity_value(row,"clubSourceId")) and valid_birth(current_identity_value(row,"dateOfBirth"))
        old=usable_historical(row,k) if scoped else historical_selected(row,k)
        if not old or (version and tuple(map(int,old["version"].split('.')))<tuple(map(int,version.split('.')))):
            gaps.add(k)
    return gaps

def put_historical(cp,code,kind,ident,url,values,version,identity_url):
    """Same country Store, separate per-edition packets; never write current fields.
    The caller has verified the club/profile packet, its version, UID and Male scope.
    A player summary may use the corroborated historical club URL as evidence."""
    if not older_edition(version) or not str(ident).isdigit():raise ValueError("Invalid historical identity")
    ident=str(ident)
    if kind not in ("clubs","players"):raise ValueError("Invalid historical kind")
    cid=ident if kind=="clubs" else values.get("clubSourceId")
    own=cp.data.get("efemResearch",{}).get(code,{})
    old=own.get(kind+":"+ident,{})
    direct=kind=="players" and url==identity_url and historical_uid(url,"players",version)==ident
    if direct:
        # Direct old profile is a person lookup for an already-current source
        # identity; the old club may be different or unknown.
        if not present(selected(old,"name")) or not present(selected(old,"clubSourceId")):
            raise Deferred("Direct historical player requires current source identity")
        if cid is not None and (not isinstance(cid,str) or not cid.isdigit()):
            raise ValueError("Invalid historical player club UID")
    elif not isinstance(cid,str) or not cid.isdigit() or historical_uid(identity_url,"clubs",version)!=cid:
        raise ValueError("Historical association URL mismatch")
    if historical_uid(url,kind,version)!=ident and not (kind=="players" and url==identity_url):
        raise ValueError("Historical evidence URL mismatch")
    name=values.get("name")
    if not present(name):raise Deferred("Historical name not corroborated")
    matcher=verified_club_name if kind=="clubs" else same_name
    birth=values.get("dateOfBirth")
    names=[(selected(old,"name"),selected(old,"dateOfBirth"))]+[(p.get("name"),p.get("dateOfBirth")) for p in old.get("historical",{}).values()]
    conflicts=[n for n,dob in names if present(n) and not (matcher(n,name) or (kind=="players" and same_uid_person_name(n,name,dob,birth)))]
    if conflicts:raise Deferred("Historical UID/name conflict: observed "+name+"; stored "+" / ".join(dict.fromkeys(conflicts)))
    births=[selected(old,"dateOfBirth")]+[p.get("dateOfBirth") for p in old.get("historical",{}).values()]
    if present(birth) and any(present(b) and b!=birth for b in births):raise Deferred("Historical UID/DOB conflict: observed "+str(birth)+"; stored "+" / ".join(dict.fromkeys(b for b in births if present(b) and b!=birth)))
    prior=old.get("historical",{}).get(version,{})
    if prior and cid is not None and prior.get("clubSourceId") not in (None,cid):raise Deferred("Historical edition association conflict")
    allowed=set(CLUB_FIELDS if kind=="clubs" else PLAYER_FIELDS)-{"crestFile","crestSha256","managerRecordId"}
    additions={}
    for k,v in values.items():
        if k not in allowed or not present(v) or present(selected(old,k)):continue
        if present(prior.get("fields",{}).get(k,{}).get("value")):continue
        old_value=historical_selected(old,k)
        # Retain a same-current-club candidate even if a newer raw archive
        # belongs to another club; that newer observation is not usable.
        if kind=="players" and k in PLAYER_ESTIMATES and matching_current_identity(old,{"name":name,"clubSourceId":cid,"dateOfBirth":birth or prior.get("dateOfBirth")}):
            old_value=usable_historical(old,k)
        if old_value and tuple(map(int,old_value["version"].split('.')))>=tuple(map(int,version.split('.'))):continue
        additions[k]={"value":clean(v),"url":url}
    # A missing identity qualifier may be corroborated after all numerical
    # fields were saved; retain the old observations and enrich metadata.
    enrich=bool(prior and ((valid_birth(birth) and not present(prior.get("dateOfBirth"))) or
                           (cid is not None and prior.get("clubSourceId") is None)))
    if not additions and not enrich:return 0
    owners=cp.ensure(cp.data,"efemResearch",{})
    own=cp.ensure(owners,code,{})
    row=cp.ensure(own,kind+":"+ident,{"kind":kind,"id":ident,"version":VERSION,
                                     "scope":"SOURCE_ID_CANDIDATE_NOT_JULY1_OR_NATIVE_BINDING","fields":{}})
    if row["version"]!=VERSION:raise ValueError("EFEM version mismatch in stored evidence")
    packet=cp.ensure(cp.ensure(row,"historical",{}),version,{"source":"EFEM_HISTORICAL","scope":HISTORICAL_SCOPE,
                           "name":name,"clubSourceId":cid,"identityUrl":identity_url,"fields":{}})
    if present(birth) and not present(packet.get("dateOfBirth")):cp.update(packet,dateOfBirth=birth)
    if cid is not None and packet.get("clubSourceId") is None:cp.update(packet,clubSourceId=cid)
    cp.update(packet["fields"],**additions)
    # Historical companion labels/units belong to this edition, not the current record.
    context={k:clean(values[k]) for k in ("club","manager","moneyBasis","valueBasis") if present(values.get(k))}
    if context:
        ctx=cp.ensure(packet,"context",{})
        cp.update(ctx,**{k:v for k,v in context.items() if k not in ctx})
    cp.save()
    return len(additions)

def historical_get(browser,url):
    try:return browser.public_get(url)
    except urllib.error.HTTPError as e:
        if e.code in (401,403,429):raise CatalogueUnavailable("EFEM historical access refused: HTTP "+str(e.code)) from e
        if e.code in (404,410):raise Deferred("Historical profile HTTP "+str(e.code)+"; URL "+url) from e
        raise

def direct_historical_player(parser,html,pid,current,version,diagnostics=None):
    """Match the person, not their current team. Old club data stays historical."""
    names=selected(current,"name");birth=selected(current,"dateOfBirth")
    if not present(names) or not present(selected(current,"clubSourceId")):return None
    rows=[r for r in parser.values(parser.payload(html),"player") if isinstance(r,dict) and public_player_id(r)==pid]
    positive=[]
    if diagnostics is not None and not rows:diagnostics.append("no structured player object for UID "+str(pid))
    for row in rows:
        club=row.get("club") if isinstance(row.get("club"),dict) else {}
        observed=row.get("gameVersion");gender=row.get("gender")
        if diagnostics is not None:
            diagnostics.append("version="+str(observed)+" gender="+str(gender)+" names="+"/".join(public_names(row))+" DOB="+str(row.get("dateOfBirth"))+" club="+str(row.get("clubId",club.get("clubId"))))
        if observed not in (None,version) or gender not in (None,"Male"):return None
        if club.get("gameVersion") not in (None,version) or club.get("gender") not in (None,"Male"):return None
        if observed is None:
            observed=player_page_edition(html,pid)
            if diagnostics is not None:diagnostics.append("independent page edition="+str(observed))
        if observed!=version or gender!="Male":continue
        row_names=[row[k] for k in ("name","fullName","playerName") if present(row.get(k))]
        if not row_names or not any(same_uid_person_name(n,names,row.get("dateOfBirth"),birth) for n in row_names):return None
        if present(birth) and present(row.get("dateOfBirth")) and birth!=row["dateOfBirth"]:return None
        positive.append(row)
    row=public_primary(positive)
    if row is None:return None
    # Keep explicit old association only when internally consistent; never
    # invent it from the current club or use it to create current membership.
    oldclub=row.get("club") if isinstance(row.get("club"),dict) else {}
    ids={str(v) for v in (row.get("clubId"),oldclub.get("clubId")) if v is not None}
    labels=[v for v in (row.get("clubName"),oldclub.get("name"),oldclub.get("shortName")) if present(v)]
    old_id=next(iter(ids)) if len(ids)==1 and next(iter(ids)).isdigit() else None
    old_name=labels[0] if labels and all(verified_club_name(labels[0],v) for v in labels) else ""
    if row.get("loanClub") or row.get("loanFrom") or not old_id or not old_name:
        old_id=None;old_name=""
    observed_name=next((row[k] for k in ("name","fullName","playerName") if present(row.get(k)) and same_uid_person_name(row[k],names,row.get("dateOfBirth"),birth)),names)
    return public_player_values(row,observed_name,old_name,old_id)

def historical_direct_players(cp,code,cid,version,browser,refresh):
    if not cid or browser.budget<=0:return
    own=cp.data.get("efemResearch",{}).get(code,{})
    current=membership(own,cid)
    pending=[]
    for pid,row in current.items():
        key="history:"+version+":direct:"+pid
        same_club_key="history:"+version+":player:"+pid+":"+cid
        if not refresh and done(cp,code,same_club_key):continue
        if historical_missing(row,PLAYER_REQUIRED,version) and (refresh or not done(cp,code,key)):
            pending.append((query_record(cp,code,key).get("lastAttempt",0),pid,key))
    for _,pid,key in sorted(pending)[:8]:
        if browser.budget<=0:break
        row=current[pid];name=selected(row,"name")
        href=SITE+"/players/"+version+"/"+pid+"-"+u.quote(name.replace(" ","-"),safe="-")
        try:
            html=historical_get(browser,href)
            diagnostics=[]
            fields=direct_historical_player(browser.parser,html,pid,row,version,diagnostics)
            if fields is None:raise Deferred("Direct historical player expected "+version+"/Male/"+name+"/DOB "+str(selected(row,"dateOfBirth"))+"; observed "+"; ".join(diagnostics)[:300]+"; URL "+href)
            added=put_historical(cp,code,"players",pid,href,fields,version,href)
            status(cp,code,key,"COMPLETED")
            report("EFEM historical direct "+version+" "+pid,"FOUND" if added else "NO NEW DATA",str(added)+" historical fields; current membership unchanged")
        except (StorageFailure,CatalogueUnavailable):raise
        except (Deferred,OSError) as e:
            status(cp,code,key,"DEFERRED",e)
            report("EFEM historical direct "+version+" "+pid,"DEFERRED",str(e))

def historical_fallback(cp,code,name,browser,cid=None,refresh=False):
    """After current EFEM and FM. All historical fields are explicitly dated
    source candidates, not current facts, even if they fill a research gap."""
    own=cp.data.get("efemResearch",{}).get(code,{})
    if cid:
        current=membership(own,cid)
        if (len(roster_gap(own,cid)[0])>=ROSTER_GOAL and
                not missing(own.get("clubs:"+cid,{}),CLUB_REQUIRED-{"crestFile","managerRecordId"}) and
                not any(missing(r,PLAYER_REQUIRED) for r in current.values())):return
    if browser.budget<=0:
        report("EFEM historical "+code+" "+name,"DEFERRED","Page budget; resume next run")
        return
    browser.ensure_catalogue()
    bound=cid
    for version in edition_order(browser.historical_index):
        if browser.budget<=0:return
        key="history:"+version+":club:"+name
        previous=query_record(cp,code,key)
        if not refresh and previous.get("status")=="COMPLETED" and (bound is None or previous.get("clubSourceId")==bound):
            if bound is None:bound=previous.get("clubSourceId")
            historical_direct_players(cp,code,cid,version,browser,refresh)
            continue
        row=own.get("clubs:"+str(bound),{})
        current_players=membership(own,bound) if bound else {}
        hist_players={r["id"] for r in own.values() if r.get("kind")=="players" and
                      any(p.get("clubSourceId")==bound for p in r.get("historical",{}).values())}
        needs_club=historical_missing(row,CLUB_REQUIRED-{"crestFile","managerRecordId"},version)
        needs_players={pid for pid,r in current_players.items() if historical_missing(r,PLAYER_REQUIRED,version)}
        # Existing current quota remains distinct. Older-only names are useful
        # only for a roster gap; they never close the current quota.
        roster_gap_current=len(roster_gap(own,bound)[0])<ROSTER_GOAL if bound else True
        pending_history={pid for pid in hist_players if historical_missing(own.get("players:"+pid,{}),PLAYER_REQUIRED,version)} if roster_gap_current else set()
        if bound and not needs_club and not needs_players and not pending_history and (not roster_gap_current or len(set(current_players)|hist_players)>=ROSTER_GOAL):break
        try:
            routes=(browser.historical_ids[version].get(bound,[]) if bound else
                    sitemap_candidates(browser.historical_index[version],name))
            if not routes:raise Deferred("No historical club route")
            if len(routes)>12 or len(routes)>browser.budget:raise Deferred("Historical route ambiguity or page budget")
            verified={}
            for url in routes:
                ident=historical_uid(url,"clubs",version)
                try:
                    html=historical_get(browser,url)
                    diagnostics=[]
                    club=public_club_identity(browser.parser,html,ident,code,version,diagnostics)
                    if club is None:
                        report("EFEM historical club route "+version+" "+ident,"DEFERRED","; ".join(diagnostics)[:250]+"; URL "+url)
                    elif not public_name_matches(club,name):
                        report("EFEM historical club route "+version+" "+ident,"DEFERRED","expected "+name+"; observed "+" / ".join(public_names(club))+"; URL "+url)
                    if club is not None and public_name_matches(club,name):
                        if ident in verified and verified[ident][1]!=club:raise Deferred("Conflicting historical club packets")
                        verified[ident]=(url,club,html)
                except (StorageFailure,CatalogueUnavailable):raise
                except Deferred as e:
                    # Missing explicit route is not a verified alternative; ambiguity stays closed.
                    if str(e).startswith("Conflicting"):raise
            if len(verified)!=1:raise Deferred("No unique historical club version/gender/nation/name/UID")
            hid,(url,club,html)=next(iter(verified.items()))
            if bound is not None and hid!=bound:raise Deferred("Historical club UID conflict")
            bound=hid
            values=public_club_values(club,html)
            staff=public_manager(browser.parser,html)
            if staff and ("manager" not in values or same_name(values["manager"],staff["manager"])):values.update(staff)
            elif staff:values.pop("manager",None)
            added=put_historical(cp,code,"clubs",hid,url,values,version,url)
            own=cp.data.get("efemResearch",{}).get(code,{})
            roster,records=public_roster(browser.parser,html,hid,club,version)
            clubname=values["name"]
            # The old roster is never added to current membership or to current player routes.
            for pid,record in sorted(records.items()):
                if not roster_gap_current and pid not in current_players:continue
                pname=roster[pid][1]
                try:added+=put_historical(cp,code,"players",pid,url,
                        public_player_values(record,pname,clubname,hid),version,url)
                except Deferred as e:report("EFEM historical player "+pid,"DEFERRED",str(e))
            # Prioritize incomplete already-current players, then historical-only leads.
            # Checkpoint detail progress; do not retry already checked packets each run.
            pending=0;detail_pages=0
            def detail_order(item):
                pid=item[0]
                rec=query_record(cp,code,"history:"+version+":player:"+pid+":"+hid)
                return (pid not in needs_players,rec.get("lastAttempt",0),pid)
            for pid,(href,pname) in sorted(roster.items(),key=detail_order):
                if not roster_gap_current and pid not in current_players:continue
                row=own.get("players:"+pid,{})
                if not historical_missing(row,PLAYER_REQUIRED,version):continue
                detail_key="history:"+version+":player:"+pid+":"+hid
                if not refresh and done(cp,code,detail_key):continue
                if browser.budget<=0 or detail_pages>=8:
                    pending+=1;continue
                detail_pages+=1
                try:
                    detail=historical_get(browser,href)
                    diagnostics=[]
                    player=public_player_identity(browser.parser,detail,pid,hid,version,diagnostics)
                    if player is None:
                        raise Deferred("Historical player identity not corroborated: expected "+version+"/Male/club "+hid+"; "+"; ".join(diagnostics)[:300]+"; URL "+href)
                    roster_birth=records.get(pid,{}).get("dateOfBirth")
                    if not any(same_uid_person_name(player.get(k),pname,player.get("dateOfBirth"),roster_birth) for k in ("name","fullName","playerName")):
                        raise Deferred("Historical player name not corroborated: expected "+pname+"; observed "+" / ".join(public_names(player))+"; URL "+href)
                    added+=put_historical(cp,code,"players",pid,href,public_player_values(player,pname,clubname,hid),version,url)
                    status(cp,code,detail_key,"COMPLETED")
                except (StorageFailure,CatalogueUnavailable):raise
                except Deferred as e:
                    status(cp,code,detail_key,"DEFERRED",e);report("EFEM historical player "+pid,"DEFERRED",str(e))
                    pending+=1
                except OSError as e:
                    status(cp,code,detail_key,"DEFERRED",e);pending+=1
            status(cp,code,key,"DEFERRED" if pending else "COMPLETED",
                   "Historical source checked; not current roster; pending detail routes "+str(pending),hid)
            report("EFEM historical "+version+" "+code+" "+name,
                   "FOUND" if added else ("DEFERRED" if pending else "NO NEW DATA"),
                   str(added)+" new historical fields; "+str(len(records))+" scoped old roster rows; "+str(pending)+" detail routes pending")
        except (StorageFailure,CatalogueUnavailable):raise
        except (Deferred,OSError) as e:
            status(cp,code,key,"DEFERRED",e)
            report("EFEM historical "+version+" "+code+" "+name,"DEFERRED",str(e))
        historical_direct_players(cp,code,cid,version,browser,refresh)

def confirm_historical_members(cp,code,cid,name,browser,refresh,attempted=None):
    """Old rows are leads only; the current profile must establish same
    UID/name/DOB/club and Male edition before writing any CURRENT evidence."""
    own=cp.data.get("efemResearch",{}).get(code,{})
    if attempted is None:attempted=set()
    if not cid or browser.budget<=0 or len(attempted)>=8:return
    pending=[]
    for row in own.values():
        if row.get("kind")!="players":continue
        pid=row["id"]
        if pid in attempted:continue
        current=selected(row,"clubSourceId")
        if present(current) and current!=cid:continue
        if current==cid and valid_birth(selected(row,"dateOfBirth")) and present(selected(row,"name")):continue
        packets=row.get("historical",{})
        for edition in edition_order(packets):
            packet=packets[edition]
            if packet.get("clubSourceId")!=cid or not valid_birth(packet.get("dateOfBirth")) or not present(packet.get("name")):continue
            key="history:verify-current:"+cid+":"+pid
            if refresh or not done(cp,code,key):
                pending.append((query_record(cp,code,key).get("lastAttempt",0),pid,key,packet))
            break
    if not pending:return
    if browser.parser is None:browser.parser=public_parser()
    for _,pid,key,packet in sorted(pending,key=lambda item:(item[0],item[1]))[:8-len(attempted)]:
        if browser.budget<=0:break
        attempted.add(pid)
        pname=packet["name"]
        href=SITE+"/players/"+pid+"-"+u.quote(pname.replace(" ","-"),safe="-")
        try:
            html=browser.public_get(href)
            diagnostics=[]
            player=public_player_identity(browser.parser,html,pid,cid,diagnostics=diagnostics)
            if player is None:raise Deferred("Current membership not corroborated: "+"; ".join(diagnostics)[:250])
            observed_name=next((player[k] for k in ("name","fullName","playerName") if same_uid_person_name(player.get(k),pname,player.get("dateOfBirth"),packet["dateOfBirth"])),None)
            if not observed_name:raise Deferred("Current name differs from historical name "+pname)
            if player.get("dateOfBirth")!=packet["dateOfBirth"]:
                raise Deferred("Current DOB differs or missing; historical DOB "+packet["dateOfBirth"])
            old=own.get("players:"+pid,{})
            if present(selected(old,"name")) and not same_uid_person_name(selected(old,"name"),observed_name,selected(old,"dateOfBirth"),player.get("dateOfBirth")):
                raise Deferred("Existing current UID/name conflict")
            if present(selected(old,"dateOfBirth")) and selected(old,"dateOfBirth")!=packet["dateOfBirth"]:
                raise Deferred("Existing current UID/DOB conflict")
            assignment=player.get("squadAssignment") or player.get("teamAssignment")
            if present(assignment) and not senior_assignment(assignment):raise Deferred("Current profile not senior squad")
            fields=public_player_values(player,observed_name,name,cid)
            additions={k:v for k,v in fields.items() if selected_observation(old,k).get("source")!="EFEM"}
            changed=put(cp,code,"players",pid,href,additions,"EFEM")
            status(cp,code,key,"COMPLETED")
            report("EFEM historical current check "+code+" "+pid,"FOUND" if changed else "NO NEW DATA",
                   "27.0.0 same club "+cid+"; UID/name/DOB confirmed; current fields only")
        except (StorageFailure,CatalogueUnavailable):raise
        except urllib.error.HTTPError as e:
            if e.code in (401,403,429):raise CatalogueUnavailable("EFEM current membership check refused: HTTP "+str(e.code)) from e
            reason="HTTP "+str(e.code)+"; URL "+href
            status(cp,code,key,"DEFERRED",reason)
            report("EFEM historical current check "+code+" "+pid,"DEFERRED",reason)
        except (Deferred,OSError) as e:
            reason=str(e)+"; URL "+href
            status(cp,code,key,"DEFERRED",reason)
            report("EFEM historical current check "+code+" "+pid,"DEFERRED",reason)


def show(cp,code,target,out):
    own=cp.data.get("efemResearch",{}).get(code,{})
    clubs=[r for r in own.values() if r.get("kind")=="clubs" and present(selected(r,"name"))]
    names=sorted({t["name"] for t in target["targets"].values()},key=str.casefold)
    identified=defaultdict(list);unresolved=[];unsearched=[]
    for name in names:
        rec=query_record(cp,code,club_query(name));cid=rec.get("clubSourceId")
        if cid and present(selected(own.get("clubs:"+cid,{}),"name")):identified[cid].append(name)
        elif rec:unresolved.append((name,rec.get("reason","unknown reason")))
        else:unsearched.append(name)
    print("EFEM",code,"catalogue target records",len(target["targets"]),"distinct labels",len(names),
          "identified source IDs",len(identified),"identified labels",sum(map(len,identified.values())),
          "unidentified labels",len(unresolved),"not searched labels",len(unsearched),flush=True)
    for name,reason in unresolved:print("EFEM",code,"UNIDENTIFIED",name,"—",reason,flush=True)
    for name in unsearched:print("EFEM",code,"NOT SEARCHED",name,flush=True)
    for cid,aliases in sorted(identified.items()):
        row=own["clubs:"+cid];unique,gap=roster_gap(own,cid)
        print("EFEM",code,"IDENTIFIED",cid," / ".join(aliases),"players",len(unique),"gap",gap,
              "missing club fields",",".join(sorted(club_missing(row,out,code))),flush=True)
    full=sum(roster_gap(own,r["id"])[1]==0 for r in clubs)
    gaps=sum(roster_gap(own,r["id"])[1] for r in clubs)
    print("EFEM",code,"rosters >=30",str(full)+"/"+str(len(clubs)),"verified source-player gaps",gaps,flush=True)
    for kind,keys in (("clubs",CLUB_FIELDS),("players",PLAYER_FIELDS)):
        rows=[r for r in own.values() if r.get("kind")==kind and r.get("fields")]
        parts=[]
        for k in keys:
            counts=defaultdict(int)
            for r in rows:
                o=selected_observation(r,k)
                if k=="crestFile" and not stored_crest(out,selected(r,"crestFile"),selected(r,"crestSha256"),code,r.get("id")):continue
                if o:counts[o["source"]]+=1
            parts.append(k+"="+str(counts["EFEM"]+counts["FM"])+"/"+str(len(rows))+
                         " [EFEM "+str(counts["EFEM"])+", FM "+str(counts["FM"])+"]")
        print("EFEM",code,kind,len(rows),", ".join(parts),flush=True)
        historical_rows=[r for r in own.values() if r.get("kind")==kind and r.get("historical")]
        versions=defaultdict(int)
        for row in historical_rows:
            for field in keys:
                o=historical_selected(row,field)
                if o:versions[o["version"]]+=1
        print("EFEM HISTORICAL",code,kind,len(historical_rows),"candidate rows; gap fallback fields",
              ", ".join(v+"="+str(versions[v]) for v in edition_order(versions)) or "0",
              "(not current fields or membership)",flush=True)
        if kind=="players":
            usable=defaultdict(int);players=0
            for row in historical_rows:
                estimates=[usable_historical(row,k) for k in keys]
                estimates=[o for o in estimates if o]
                if estimates:players+=1
                for o in estimates:usable[o["version"]]+=1
            print("EFEM HISTORICAL USABLE",code,players,"players with confirmed same current club; estimates",
                  ", ".join(v+"="+str(usable[v]) for v in edition_order(usable)) or "0",
                  "(not certified current values; old contracts/wages/age excluded)",flush=True)


def collect_player(cp,code,cid,name,pid,href,playername,browser,refresh):
    row=cp.data.get("efemResearch",{}).get(code,{}).get("players:"+pid,{})
    pkey=player_query(pid,cid)
    already_scoped=selected(row,"clubSourceId")==cid
    if present(selected(row,"name")) and not same_name(selected(row,"name"),playername):
        status(cp,code,pkey,"DEFERRED","Existing source UID/name conflict");return
    if not refresh and already_scoped and not missing(row,PLAYER_REQUIRED):
        if not done(cp,code,pkey):status(cp,code,pkey,"COMPLETED")
        return
    try:
        if browser.parser is None:browser.parser=public_parser()
        try:
            fields=browser.read_public_player(href,pid,cid,playername,name);source_url=href
        except CatalogueUnavailable:raise
        except urllib.error.HTTPError as e:
            if e.code not in (404,410) or not already_scoped:raise
            fields=browser.player(href,pid,cid,name);source_url=browser.page.url
        except Deferred:
            if not already_scoped:raise
            fields=browser.player(href,pid,cid,name);source_url=browser.page.url
        put(cp,code,"players",pid,source_url,fields,"EFEM")
    except (StorageFailure,CatalogueUnavailable):raise
    except urllib.error.HTTPError as e:
        if e.code in (403,429):raise CatalogueUnavailable("EFEM detail access refused or rate limited: HTTP "+str(e.code)) from e
        status(cp,code,pkey,"DEFERRED",e);return
    except Exception as e:
        status(cp,code,pkey,"DEFERRED",e);return
    row=cp.data.get("efemResearch",{}).get(code,{}).get("players:"+pid,{})
    gaps=missing(row,PLAYER_REQUIRED)
    status(cp,code,pkey,"DEFERRED" if gaps else "COMPLETED",",".join(sorted(gaps)))


def acquire(root,out,national,index,cp,only=None,budget=150,refresh=False,report_only=False):
    countries=plan(root,out,national,index)
    if only and only not in countries:raise ValueError("Unknown country "+only)
    chosen=[c for c in sorted(countries) if not only or c==only]
    if report_only:
        for c in chosen:show(cp,c,countries[c],out)
        return
    leads_by_country=route_leads(root)
    aliases=target_aliases(root)
    browser=Browser(budget)
    browser.route_leads=leads_by_country
    fm=Pages(out/"sources/fm27",budget,refresh)
    native_by_uuid={str(t["uuid"]):t for m in index.values() for t in m.values() if t.get("uuid")}
    coach_path=Path(root)/"data_json/coaches/2627.json"
    try:
        coach_ids={r["id"] for r in json.loads(coach_path.read_text(encoding="utf-8-sig"))["coaches"]}
    except (OSError,ValueError,TypeError,KeyError):coach_ids=set()
    def complete(c,name):
        rec=query_record(cp,c,club_query(name));cid=rec.get("clubSourceId")
        if rec.get("status")!="COMPLETED" or not cid:return False
        own=cp.data.get("efemResearch",{}).get(c,{})
        row=own.get("clubs:"+cid,{})
        if club_missing(row,out,c) or selected(row,"managerRecordId") not in coach_ids:return False
        unique,gap=roster_gap(own,cid)
        return not gap and all(not missing(own["players:"+pid],PLAYER_REQUIRED) for pid in unique)
    try:
        names_by_country={c:ordered_target_names(cp,c,countries[c]) for c in chosen}
        # Incomplete clubs remain pending, but never starve later countries.
        chosen.sort(key=lambda c:(min((attempt_order(cp,c,n) for n in names_by_country[c]
                                      if refresh or not complete(c,n)),default=2**63-1),c))
        for c in chosen:
            target=countries[c]
            prior=old_fm_facts(out,cp,c)
            attempted={}
            first_sweep=initial_current_sweep(cp,c,names_by_country[c])
            if first_sweep:
                report("EFEM current-first "+c,"READY","Unvisited clubs first; historical fallback resumes after initial country coverage")
            for name in names_by_country[c]:
                key=club_query(name)
                if not refresh and complete(c,name):continue
                if browser.budget<=0:
                    show(cp,c,target,out);cp.save(force=True);return
                alias=target_alias_for(aliases,c,name,target)
                lookup_name=alias[0] if alias else name
                alias_key=club_name_key(lookup_name)
                if alias_key and alias_key in attempted:
                    other=attempted[alias_key];rec=query_record(cp,c,club_query(other))
                    cid=rec.get("clubSourceId")
                    existing=cp.data.get("efemResearch",{}).get(c,{}).get("clubs:"+str(cid),{})
                    if (cid and existing and (not alias or cid==alias[2]) and
                            selected_observation(existing,"name").get("source")=="EFEM"):
                        status(cp,c,key,rec["status"],rec.get("reason",""),cid)
                        report("EFEM "+c+" "+name,"ALIAS",other+"; same verified source ID "+cid)
                        continue
                values={};roster={};cid=None;efem_verified=False
                try:
                    hints=set(prior[2].get(norm(lookup_name),set()))
                    # Previously verified historical names/UIDs are current lookup leads only.
                    hints.update(r["id"] for r in cp.data.get("efemResearch",{}).get(c,{}).values()
                                 if r.get("kind")=="clubs" and any(verified_club_name(p.get("name"),lookup_name)
                                 for p in r.get("historical",{}).values()))
                    # Only one old UID is a lookup hint, not a binding.
                    try:
                        if alias:
                            cid,url=alias[2],alias[1]
                            values,roster=browser.club(url,cid,lookup_name,target["name"],c)
                        elif len(hints)==1:
                            cid=next(iter(hints));url=SITE+"/clubs/"+cid
                            try:values,roster=browser.club(url,cid,name,target["name"],c)
                            except (StorageFailure,CatalogueUnavailable):raise
                            except Exception:
                                cid,url=browser.club_search(name,target["name"],c)
                                values,roster=browser.club(url,cid,name,target["name"],c)
                        else:
                            cid,url=browser.club_search(name,target["name"],c)
                            values,roster=browser.club(url,cid,name,target["name"],c)
                        efem_verified=True
                        put(cp,c,"clubs",cid,url,values,"EFEM")
                    except (StorageFailure,CatalogueUnavailable):raise
                    except Exception as e:
                        if alias:hints={alias[2]}  # fixed UID lookup lead, still verify every provider
                        report("EFEM "+c+" "+name,"DEFERRED",str(e))
                        browser.public_players={};browser.public_mode=False
                        if len(hints)!=1:
                            leads=fm_club_leads(fm,target["name"],name)
                            fm_ids={entity(v,"clubs") for v in leads}-{None}
                            if len(fm_ids)!=1:raise Deferred("No unique EFEM or scoped FM club identity") from e
                            cid=next(iter(fm_ids))
                        else:cid=next(iter(hints));leads=()
                        # A source UID is a lead only. Recover EFEM via the
                        # indexed canonical route even when its slug is short.
                        candidates=[u0 for u0 in (browser.sitemap_index or {}) if uid(u0,"clubs")==cid]
                        for route in candidates[:4]+[SITE+"/clubs/"+cid]:
                            try:
                                values,roster=browser.club(route,cid,lookup_name,target["name"],c)
                                put(cp,c,"clubs",cid,route,values,"EFEM")
                                efem_verified=True
                                break
                            except (StorageFailure,CatalogueUnavailable):raise
                            except Exception:continue
                        if not efem_verified:
                            roster.update(fm_fallback(cp,c,cid,lookup_name,target["name"],fm,roster,prior,False,leads))
                    own=cp.data.get("efemResearch",{}).get(c,{})
                    if efem_verified:
                        for (clubid,pid),(source_url,fields) in browser.public_players.items():
                            if clubid!=cid:continue
                            old=own.get("players:"+pid,{})
                            old_id=selected(old,"clubSourceId")
                            old_name=selected(old,"name")
                            if present(old_id) and old_id!=cid:continue
                            if not present(old_id) and present(selected(old,"club")) and not same_name(selected(old,"club"),fields.get("club")):continue
                            if present(old_name) and not same_name(old_name,fields.get("name")):continue
                            # Do not oscillate against existing EFEM detail values; EFEM may replace FM gaps.
                            additions={k:v for k,v in fields.items() if selected_observation(old,k).get("source")!="EFEM"}
                            put(cp,c,"players",pid,source_url,additions,"EFEM")
                        for (oldcid,pid),oldrows in prior[1].items():
                            if oldcid!=cid or pid in roster:continue
                            labels={v.get("name") for _,v in oldrows if present(v.get("name")) and senior_assignment(v.get("squadAssignment"))}
                            if len(labels)==1:
                                oldname=next(iter(labels))
                                roster[pid]=(SITE+"/players/"+pid+"-"+u.quote(oldname.replace(" ","-"),safe="-"),oldname)
                        try:roster.update(fm_fallback(cp,c,cid,lookup_name,target["name"],fm,roster,prior))
                        except StorageFailure:raise
                        except Exception as e:
                            status(cp,c,"FM:"+cid,"DEFERRED",e)
                            report("FM facts "+c+" "+name,"DEFERRED",str(e))
                    own=cp.data.get("efemResearch",{}).get(c,{})
                    for pid,row in membership(own,cid).items():
                        pname=selected(row,"name")
                        roster.setdefault(pid,(SITE+"/players/"+pid+"-"+u.quote(pname.replace(" ","-"),safe="-"),pname))
                    # Save crest/manager before expensive player details; both remain pending on failure.
                    known_keys=set()
                    matches=[native_by_uuid[k[7:]] for k,t in target["targets"].items()
                             if k.startswith("native:") and k[7:] in native_by_uuid and same_name(t["name"],name)]
                    if len(matches)==1 and isinstance(matches[0].get("country"),int) and isinstance(matches[0].get("ordinal"),int):
                        known_keys.add(str(matches[0]["country"])+":"+str(matches[0]["ordinal"]+1))
                    failed_assets=club_assets(root,out,cp,c,cid,lookup_name,values,browser,known_keys)
                    for pid,(href,playername) in sorted(roster.items()):
                        if browser.budget<=0:break
                        collect_player(cp,c,cid,lookup_name,pid,href,playername,browser,refresh)
                    # Already saved historical leads are checked against the current profile.
                    if not first_sweep:
                        checked_history=set()
                        if efem_verified:confirm_historical_members(cp,c,cid,lookup_name,browser,refresh,checked_history)
                        historical_fallback(cp,c,lookup_name,browser,cid,refresh)
                        # Share the eight-page cap, never retry a failed UID here.
                        if efem_verified:confirm_historical_members(cp,c,cid,lookup_name,browser,refresh,checked_history)
                    own=cp.data.get("efemResearch",{}).get(c,{})
                    unique,gap=roster_gap(own,cid)
                    cg=club_missing(own.get("clubs:"+cid,{}),out,c)|set(failed_assets)
                    pending_players=sum(bool(missing(own.get("players:"+pid,{}),PLAYER_REQUIRED)) for pid in unique)
                    usable_pending=sum(any(not current_or_fallback(own.get("players:"+pid,{}),k) for k in PLAYER_REQUIRED) for pid in unique)
                    usable_count=sum(bool(usable_historical(own.get("players:"+pid,{}),k)) for pid in unique for k in PLAYER_FIELDS)
                    for pid in unique:
                        row=own["players:"+pid]
                        pg=missing(row,PLAYER_REQUIRED)
                        pkey=player_query(pid,cid)
                        if not pg and not done(cp,c,pkey):status(cp,c,pkey,"COMPLETED")
                    unresolved=len(set(roster)-set(membership(own,cid)))
                    def same_target(t):
                        other=target_alias_for(aliases,c,t["name"],target)
                        return (other[2]==cid if other else verified_club_name(t["name"],lookup_name))
                    native_names={p for t in target["targets"].values() if same_target(t) for p in t["players"]}
                    observed_names={norm(selected(own["players:"+pid],"name")) for pid in unique}
                    new_names=len(observed_names-native_names)
                    reason=("verified source players "+str(len(unique))+"/30; missing "+str(gap)+
                            "; current detail gaps "+str(pending_players)+"; usable detail gaps "+str(usable_pending)+"; usable historical estimates "+str(usable_count)+"; unresolved leads "+str(unresolved)+
                            "; club fields "+",".join(sorted(cg)))
                    incomplete=bool(gap or cg or pending_players or unresolved or not efem_verified)
                    status(cp,c,key,"DEFERRED" if incomplete else "COMPLETED",reason if incomplete else "",cid)
                    if efem_verified and alias_key:attempted[alias_key]=name
                    report("EFEM roster "+c+" "+name,("PARTIAL" if unique else "DEFERRED") if incomplete else "COMPLETE",
                           str(len(unique))+" verified unique source players; "+str(new_names)+" source names absent from target roster (NOT new research records; see semantic delta); "+
                           reason)
                except StorageFailure:raise
                except CatalogueUnavailable as e:
                    status(cp,c,key,"DEFERRED",e);report("EFEM source","ERROR",str(e))
                    cp.save(force=True)
                    raise RuntimeError("EFEM source unavailable; research stopped, existing data preserved") from e
                except Exception as e:
                    status(cp,c,key,"DEFERRED",e);report("EFEM "+c+" "+name,"DEFERRED",str(e))
                    # An ordinary missing-data outcome can still yield historical evidence.
                    # Never use this path to bypass source denial, storage failure or code errors.
                    if isinstance(e,Deferred) and not efem_verified and not first_sweep:
                        try:historical_fallback(cp,c,lookup_name,browser,None,refresh)
                        except StorageFailure:raise
                        except CatalogueUnavailable as fatal:
                            cp.save(force=True)
                            raise RuntimeError("EFEM historical source unavailable; existing data preserved") from fatal
                if browser.budget<=0:
                    show(cp,c,target,out);cp.save(force=True);return
            show(cp,c,target,out)
        cp.save(force=True)
    finally:browser.close()


def selftest():
    from efem_fallback_policy import selftest as fallback_selftest
    fallback_selftest()
    from tempfile import TemporaryDirectory
    from collect_names import Checkpoint
    from roster_storage import Store, atomic, load_snapshot
    class TestCP(Checkpoint):
        def save(self,force=False):return self.dirty
    cp=TestCP(None,{"targets":[],"existing_club_gaps":{}},None)
    schedule_cp=TestCP(None,{"targets":[],"existing_club_gaps":{}},None)
    schedule={"targets":{"native:a":{"name":"A"},"native:b":{"name":"B"},
                         "research:z":{"name":"Z","researchPriority":0}}}
    assert ordered_target_names(schedule_cp,"POR",schedule)==["Z","A","B"]
    assert initial_current_sweep(schedule_cp,"POR",["A","B","Z"])
    status(schedule_cp,"POR",club_query("Z"),"DEFERRED","Test")
    assert ordered_target_names(schedule_cp,"POR",schedule)==["A","B","Z"]
    status(schedule_cp,"POR",club_query("A"),"DEFERRED","Test")
    status(schedule_cp,"POR",club_query("B"),"COMPLETED",clubid="1")
    assert not initial_current_sweep(schedule_cp,"POR",["A","B","Z"])
    # Research-only catalog is additive; native file/country mismatches fail closed.
    with TemporaryDirectory() as tmp:
        root=Path(tmp);out=root/"out"
        target_path=root/"docs/competition_research/ROSTER_RESEARCH_TARGETS.json"
        target_path.parent.mkdir(parents=True)
        config={"schema":1,"world":"2627","scope":"RESEARCH_ONLY_NO_NATIVE_BINDING",
                "nativeFiles":[{"country":"POR","number":196,"file":"PORTUGAL_POOL.json"}],
                "candidates":[{"country":"POR","name":"Fafe","group":"LIGA3_NORTH"}]}
        atomic(target_path,config)
        national=[{"fifa":"POR","source":{"name":"Portugal","team_file":29},"expanded":{"nationality":29}}]
        pool_entry={"name":"Paredes","file":"PORTUGAL_POOL.json","country":196,"uuid":"pool","players":{"a"}}
        index={"porto":{1:{"name":"Porto","file":"PORTUGAL.json","country":29,"uuid":"native","players":{"b"}}},
               "paredes":{2:pool_entry}}
        targets=plan(root,out,national,index)["POR"]["targets"]
        assert set(targets)=={"native:native","native:pool","research:fafe"}
        assert targets["native:pool"]["players"]==["a"] and targets["native:pool"]["researchPriority"]==0
        assert targets["research:fafe"]["players"]==[] and targets["research:fafe"]["researchPriority"]==0
        candidate_path=out/"import_candidates/clubs/POR.json"
        candidate_path.parent.mkdir(parents=True)
        atomic(candidate_path,{"country":"POR","clubs":[{"source":"test","sourceId":"42","name":"Fafe","players":[{"name":"Existing"}]}]})
        targets=plan(root,out,national,index)["POR"]["targets"]
        # a raw candidate stays evidence: the approved research target is kept beside it
        assert len(targets)==4 and targets["candidate:test:42"]["players"]==["existing"] and "research:fafe" in targets
        pool_entry["file"]="OTHER.json"
        try:plan(root,out,national,index)
        except ValueError:pass
        else:raise AssertionError("Conflicting pool file accepted")
        pool_entry["file"]="PORTUGAL_POOL.json"
        config["candidates"].append(config["candidates"][0])
        atomic(target_path,config)
        try:plan(root,out,national,index)
        except ValueError:pass
        else:raise AssertionError("Duplicate research candidate accepted")
    url=SITE+"/players/2000009194-Tom-Smart"
    assert uid(url,"players")=="2000009194"
    assert uid(SITE+"/players/26.3.0/2000009194-Tom-Smart","players") is None
    assert uid("https://example.com/players/2000009194-Tom-Smart","players") is None
    assert fields_from_lines("Current Ability\n44\nPredicted Potential\n45\nWage per Week\n£0",PLAYER_LABELS)=={"ca":"44","predictedPotential":"45","wage":"£0"}
    assert fields_from_lines("Youth Intakes 33\nTraining Facilities 33\nPlayers 45",CLUB_LABELS)=={"youthIntake":"33","training":"33","playerRating":"45"}
    assert put(cp,"AUS","players","1",url,{"ca":"44","wage":"£0"},"EFEM")
    assert not put(cp,"AUS","players","1",url,{"ca":"44","wage":"Unknown"},"EFEM")
    assert put(cp,"AUS","players","1",url,{"ca":"90","pa":"180","wage":"£15","contract":"2027"},"FM")
    row=cp.data["efemResearch"]["AUS"]["players:1"]
    assert selected(row,"ca")=="44" and selected(row,"pa") is None and selected(row,"wage")=="£0" and selected(row,"contract")=="2027"
    assert put(cp,"AUS","players","1",url,{"ca":"45"},"EFEM")
    assert selected(row,"ca")=="45" and len(row["fields"]["ca"])==2
    assert put(cp,"AUS","clubs","2",SITE+"/clubs/2",{"wageBudget":"£1k","training":"99"},"FM")
    assert selected(cp.data["efemResearch"]["AUS"]["clubs:2"],"training") is None
    with TemporaryDirectory() as tmp:
        path=Path(tmp)/"candidates.json"
        atomic(path,{"targets":[],"existing_club_gaps":{}})
        store=Store(path,Path(tmp)/"research.sqlite3")
        try:
            assert store.save(cp.data)
            store.publish(semantic_only=True)
            assert load_snapshot(path)==cp.data
            assert not store.save(cp.data)
        finally:store.close()
    parser=public_parser()
    import json
    def sample(gender='Male',version=VERSION,code='ALB',ident=42):
        payload=json.dumps({'club':{'clubId':ident,'gameVersion':version,'gender':gender,'nation':{'nationCode':code}}},separators=(',',':'))
        return 'self.__next_f.push([1,'+json.dumps(payload)+'])'
    assert public_club_identity(parser,sample(),'42','ALB') is not None
    reasons=[]
    assert public_club_identity(parser,sample(version="26.2.0"),"42","ALB",diagnostics=reasons) is None
    assert "version=26.2.0" in reasons[0]
    assert historical_player_links('<a href="/players/26.2.0/7-Exact-Slug">Player</a><a href="/players/24.3.0/8-Other">Other</a>',"26.2.0")=={"7":SITE+"/players/26.2.0/7-Exact-Slug"}
    class FilterLocator:
        def __init__(self,n):self.n=n
        def count(self):return self.n
        def filter(self,**kwargs):return self
        def get_by_placeholder(self,*args,**kwargs):return self
    class FilterPage:
        def __init__(self):self.scoped=FilterLocator(1);self.broad=FilterLocator(2)
        def get_by_label(self,*args,**kwargs):return self.scoped
        def get_by_placeholder(self,*args,**kwargs):return self.broad
    fp=FilterPage()
    assert player_club_filter(fp) is fp.scoped
    assert public_club_identity(parser,sample(gender='Female'),'42','ALB') is None
    assert public_club_identity(parser,sample(version='26.2.0'),'42','ALB','26.2.0') is not None
    assert public_club_identity(parser,sample(version='26.2.0'),'42','ALB','26.0.0') is None
    assert public_club_identity(parser,sample(gender='Female',version='26.2.0'),'42','ALB','26.2.0') is None
    assert public_club_identity(parser,sample(version='26.3.0'),'42','ALB') is None
    assert public_club_identity(parser,sample(code='ALG'),'42','ALB') is None
    assert public_club_identity(parser,sample(ident=43),'42','ALB') is None
    assert public_club_identity(parser,'challenge','42','ALB') is None
    assert public_club_identity(parser,sample()+sample(gender='Female'),'42','ALB') is None
    assert sitemap_clubs('<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9"><url><loc>https://efem.club/clubs/42-Test-FC</loc></url><url><loc>https://other.example/clubs/42-Test-FC</loc></url></urlset>')=={SITE+'/clubs/42-Test-FC':'testfc'}
    one='<urlset><url><loc>https://efem.club/clubs/42-Test-FC</loc></url></urlset>'
    def shard(url):
        i=int(url.rsplit('/',1)[1].split('.')[0])
        if i==0:return one
        if i==2:return '<urlset/>'
        if i==3:return '<html>not XML sitemap</html>'
        if i==4:return one.replace('42-Test-FC','43-Other')
        raise urllib.error.HTTPError(url,404,'missing',{},None)
    idx,gaps=load_public_sitemaps(shard,lambda *a:None)
    assert len(idx)==2 and gaps==[1,2,3,5,6,7]
    assert sitemap_clubs(one.replace('/clubs/42-', '/clubs/27.0.0/42-'))=={SITE+'/clubs/27.0.0/42-Test-FC':'testfc'}
    assert not sitemap_clubs(one.replace('/clubs/42-', '/clubs/26.0.0/42-'))
    extra=SITE+'/clubs/sitemap/8.xml'
    root_index=SITE+'/sitemap.xml'
    def indexed(url):
        if url==root_index:return '<sitemapindex><sitemap><loc>'+extra+'</loc></sitemap><sitemap><loc>https://other.example/clubs/sitemap/9.xml</loc></sitemap></sitemapindex>'
        if url==extra:return one.replace('42-Test-FC','99-Indexed')
        return shard(url)
    logs=[]
    idx,gaps=load_public_sitemaps(indexed,lambda *a:logs.append(a),[root_index])
    assert len(idx)==3 and gaps==[1,2,3,5,6,7]
    assert any(a[0]=='EFEM numbered sitemap coverage' and a[1]=='PARTIAL' and a[2].startswith('3/8 valid XML') for a in logs)
    assert not club_sitemap_route('https://other.example/clubs/sitemap/9.xml')
    idx,gaps=load_public_sitemaps(lambda url:one.replace('42-Test-FC',url.rsplit('/',1)[1][0]+'42-Test-FC'),lambda *a:None)
    assert len(idx)==8 and not gaps
    def edition_shard(url):
        slot=int(url.rsplit('/',1)[1].split('.')[0])
        if slot<2:return one.replace('42-Test-FC',str(slot+42)+'-Test-FC')
        edition=('26.2.0','26.0.0','24.3.0')[(slot-2)//2]
        return one.replace('/clubs/42-', '/clubs/'+edition+'/42-')
    logs=[]
    idx,gaps=load_public_sitemaps(edition_shard,lambda *a:logs.append(a))
    assert len(idx)==2 and not gaps
    assert sum(a[1]=='HISTORICAL' for a in logs)==6
    assert any(a[0]=='EFEM numbered sitemap coverage' and a[1]=='READY' and a[2].startswith('8/8 valid XML; 2 current-edition numbered shards; 6 historical-only') for a in logs)
    history={}
    idx,gaps=load_public_sitemaps(edition_shard,lambda *a:None,history=history)
    assert edition_order(history)==["26.2.0","26.0.0","24.3.0"] and len(idx)==2 and not gaps
    assert all(len(v)==1 for v in history.values())
    assert older_edition("26.3.0") and not older_edition("27.0.0") and not older_edition("28.0.0")
    assert sitemap_club_version(SITE+'/clubs/26.2.0/42-Test-FC')=='26.2.0'
    assert uid(SITE+'/clubs/26.2.0/42-Test-FC','clubs') is None
    assert sitemap_club_version('https://other.example/clubs/26.2.0/42-Test-FC') is None
    assert sitemap_clubs(one.replace("42-Test-FC","42"))=={SITE+"/clubs/42":""}
    assert not club_sitemap_route(SITE+"/api/clubs/sitemap/2.xml")
    try:
        load_public_sitemaps(lambda url:'<urlset/>',lambda *a:None)
        assert False
    except CatalogueUnavailable:pass
    def denied(url):raise urllib.error.HTTPError(url,429,'rate limited',{},None)
    try:
        load_public_sitemaps(denied,lambda *a:None)
        assert False
    except urllib.error.HTTPError as e:assert e.code==429
    club={'name':'Akademia e Futbollit Elbasani','shortName':'AF Elbasani','reputation':0,'trainingFacilities':40}
    assert public_name_matches(club,'AF ELBASANI') and not public_name_matches(club,'ELBASANI WOMEN')
    # Explicit alias is bound to an exact target UUID, not a fuzzy name.
    native="12345678-1234-1234-1234-123456789abc"
    mapping={"CAM":{norm("Short Label"):("Long Name",SITE+"/clubs/42-Long-Name","42",native)}}
    target={"targets":{"native:"+native:{"name":"Short Label","players":[]}}}
    assert target_alias_for(mapping,"CAM","Short Label",target)==mapping["CAM"][norm("Short Label")]
    assert target_alias_for(mapping,"CAM","Short",target) is None
    assert target_alias_for(mapping,"AUS","Short Label",target) is None
    assert target_alias_for(mapping,"CAM","Short Label",{"targets":{}}) is None
    assert not public_name_matches({"name":"Other Club"},"Long Name")
    life={"clubId":2000269676,"name":"Life FC Sihanoukville","shortName":"Life FC (CAM)","nation":{"nationCode":"CAM"},"gender":"Male","gameVersion":VERSION}
    assert public_name_matches(life,"LIFE") and public_name_matches(life,"Life FC")
    assert not public_name_matches(dict(life,nation={"nationCode":"AUS"}),"LIFE")
    assert not public_name_matches(dict(life,gender="Female"),"LIFE")
    assert not public_name_matches(dict(life,shortName="Life FC (CAM) Women"),"LIFE")
    assert not public_name_matches(life,"Life United")
    assert verified_club_name("Test United FC","Test Utd")
    assert verified_club_name("Test F.C.","Test FC")
    assert sitemap_candidates({SITE+"/clubs/44-Long-Palm-Beach":"longpalmbeach"},"Palm Beach")==[SITE+"/clubs/44-Long-Palm-Beach"]
    assert not verified_club_name("Test United Women","Test Utd")
    idx={SITE+"/clubs/42-Kirivong":"kirivong",SITE+"/clubs/43-Other":"other"}
    assert sitemap_candidates(idx,"Kirivong Sok Sen Chey FC")==[SITE+"/clubs/42-Kirivong"]
    assert public_name_matches({"name":"Kirivong Sok Sen Chey"},"Kirivong Sok Sen Chey FC")
    assert not public_name_matches({"name":"Kirivong Other"},"Kirivong Sok Sen Chey FC")
    assert public_club_values(club)=={'name':'Akademia e Futbollit Elbasani','reputation':'0','training':'40'}
    good={'playerId':7,'name':'Test Player','dateOfBirth':'2000-01-01','clubId':42,'gender':'Male','gameVersion':VERSION,'currentAbility':55}
    def packet(rows):return 'self.__next_f.push([1,'+json.dumps(json.dumps({'players':rows},separators=(',',':')))+'])'
    roster,rows=public_roster(parser,packet([good,dict(good,playerId=8,gender='Female'),dict(good,playerId=9,clubId=43),dict(good,playerId=10,gameVersion='26.3.0')]),'42')
    assert set(roster)==set(rows)=={'7'}
    assert public_player_values(rows['7'],'Test Player','Test FC')=={'ca':'55','dateOfBirth':'2000-01-01','name':'Test Player','club':'Test FC'}
    assert public_player_values(rows['7'],'Test Player','Test FC','42')['clubSourceId']=='42'
    lead,unverified=public_roster(parser,packet([dict(good,gender=None)]),'42')
    assert set(lead)=={'7'} and not unverified
    lead,unverified=public_roster(parser,packet([dict(good,gender=None,club={'clubId':42,'gender':'Male'})]),'42')
    assert set(lead)=={'7'} and not unverified
    lead,unverified=public_roster(parser,packet([dict(good,gameVersion=None)]),'42')
    assert set(lead)=={'7'} and not unverified
    def detail(row):return 'self.__next_f.push([1,'+json.dumps(json.dumps({'player':row},separators=(',',':')))+'])'
    assert public_player_identity(parser,detail(good),'7','42')==good
    versionless=dict(good,gameVersion=None)
    page26='<title>Player - Football Manager 26</title><link rel="canonical" href="https://efem.club/players/26.0.0/7-Test-Player">'
    assert public_player_identity(parser,detail(versionless),"7","42","26.0.0") is None
    assert public_player_identity(parser,page26+detail(versionless),"7","42","26.0.0")==versionless
    assert public_player_identity(parser,page26+detail(versionless),"7","42","26.2.0") is None
    assert public_player_identity(parser,page26.replace("/7-","/8-")+detail(versionless),"7","42","26.0.0") is None
    assert public_player_identity(parser,page26+detail(dict(versionless,gameVersion="27.0.0")),"7","42","26.0.0") is None
    assert public_player_identity(parser,page26+detail(dict(versionless,clubId=99)),"7","42","26.0.0") is None
    assert public_player_identity(parser,page26+detail(dict(versionless,loanFrom="other")),"7","42","26.0.0") is None
    page27='<title>Player - FM27</title><link rel="canonical" href="https://efem.club/players/7-Test-Player"><select><option value="26.0.0">26</option><option value="27.0.0" selected>27</option></select>'
    assert public_player_identity(parser,page27+detail(versionless),"7","42")==versionless
    assert public_player_identity(parser,page27.replace('27.0.0" selected','27.0.0"')+detail(versionless),"7","42") is None
    assert public_player_identity(parser,detail(dict(good,gender='Female')),'7','42') is None
    assert public_player_identity(parser,detail(dict(good,gameVersion='26.3.0')),'7','42') is None
    assert public_player_identity(parser,detail(dict(good,clubId=43)),'7','42') is None
    assert public_player_identity(parser,detail(good),'8','42') is None
    assert public_player_identity(parser,detail(good)+detail({'playerId':7}),'7','42')==good
    assert public_player_identity(parser,detail(dict(good,club={'clubId':42,'gender':'Female'})),'7','42') is None
    assert public_player_identity(parser,detail(good)+detail(dict(good,currentAbility=99)),'7','42') is None
    partial_club='self.__next_f.push([1,'+json.dumps(json.dumps({'club':{'clubId':42}},separators=(',',':')))+'])'
    assert public_club_identity(parser,sample()+partial_club,'42','ALB') is not None
    # Actual source sample collected previously and checked into the repository.
    fixture=Path(__file__).resolve().parent/"results_2627/fm27/ENG_nonleague.json"
    real=json.loads(fixture.read_text(encoding="utf-8"))
    sample_club=next(x for x in real["clubs"] if x["club"]=="Oxford City")
    data=sample_club["data"];source_id=str(data["clubId"])
    routes,verified=public_roster_rows(sample_club["players"],source_id,data)
    assert "14000182" in verified and "14000182" in routes
    sample_player=public_player_values(verified["14000182"],"Fernando Forestieri","Oxford City",source_id)
    assert sample_player["ca"]=="64" and sample_player["pa"]=="75" and sample_player["value"]=="143424"
    assert sample_player["nationality"]=="Italy" and sample_player["wage"]=="0"
    assert sample_player["position"]=="AM, ST" and "contract" not in sample_player
    assert sample_player["contractRaw"].startswith("1900-")
    assert all(not r.get("loanClub") and not r.get("loanFrom") for r in verified.values())
    cv=public_club_values(data)
    assert cv["transferBudget"]=="1" and cv["squadValue"]=="8000000" and cv["recommendedTactic"]=="4-2-3-1"
    assert "ca" not in cv and "pa" not in cv and "tactic" not in cv and "stadiumCapacity" not in cv
    assert manager_from_rows(sample_club["staff"])["manager"]=="Ross Jenkins"
    assert public_club_values(dict(data,currentAbility=41,potentialAbility=53,stadiumCapacity=1234,
                                   preferredFormation="4-4-2"))["stadiumCapacity"]=="1234"
    assert public_club_values(dict(data,currentAbility=41,potentialAbility=53))["pa"]=="53"
    assert not senior_assignment("U21") and senior_assignment("First team")
    assert roster_gap({},source_id)==(set(),30)
    # FM may add factual first-team evidence, but must not import numerical CA/PA/value.
    fc=TestCP(None,{"targets":[],"existing_club_gaps":{}},None)
    def fm_row(pid,pname,assignment):
        return ('<tr><td>66 88</td><th><a href="/players/9-fm-27/'+pid+'-test">'+pname+
                '<br>Australia · '+assignment+'</a></th><td>DL</td><td>25</td><td>Sept 2027</td><td>0 pw</td><td>1000</td></tr>')
    class FakeFM:
        budget=20
        def get(self,url):
            return DOM('<title>Palm FM27</title><h1>Palm</h1><p>Cambodia</p><table>'
                       '<tr><th>ca / pa</th><th>Player</th><th>Positions</th><th>Age</th><th>Contract</th><th>Wage</th><th>Value</th></tr>'+
                       fm_row("456","Senior Player","First team")+fm_row("457","Youth Player","U21")+"</table>").root
    extra=fm_fallback(fc,"CAM","123","Palm","Cambodia",FakeFM(),{},({}, {}, {}))
    own=fc.data["efemResearch"]["CAM"]
    assert set(extra)=={"456"} and "players:457" not in own
    assert selected(own["players:456"],"clubSourceId")=="123"
    assert selected(own["players:456"],"ca") is None and selected(own["players:456"],"pa") is None and selected(own["players:456"],"value") is None
    assert roster_gap(own,"123")==({"456"},29)
    from efem_assets import selftest as assets_selftest
    assets_selftest()
    from shutil import copyfile
    with TemporaryDirectory() as tmp:
        tmp=Path(tmp);(tmp/"tools/data_compiler").mkdir(parents=True)
        copyfile(Path(__file__).resolve().parents[1]/"tools/data_compiler/coaches.py",tmp/"tools/data_compiler/coaches.py")
        a=save_coach(tmp,"ALB","42","Test FC","Test Manager","123",SITE+"/clubs/42","EFEM")
        b=save_coach(tmp,"ALB","42","Test FC","Test Manager","123",SITE+"/clubs/42","EFEM")
        assert a==b
        coaches=json.loads((tmp/"data_json/coaches/2627.json").read_text(encoding="utf-8"))
        assert len(coaches["coaches"])==1 and coaches["coaches"][0]["current"]["club"] is None
    hc=TestCP(None,{"targets":[],"existing_club_gaps":{}},None)
    current=SITE+"/clubs/42-Test"
    old26=SITE+"/clubs/26.2.0/42-Test"
    old24=SITE+"/clubs/24.3.0/42-Test"
    assert put(hc,"ALB","clubs","42",current,{"name":"Test","ca":"50"},"EFEM")
    assert put_historical(hc,"ALB","clubs","42",old24,{"name":"Test","ca":"10","pa":"20","training":"0"},"24.3.0",old24)==2
    assert put_historical(hc,"ALB","clubs","42",old26,{"name":"Test","pa":"30"},"26.2.0",old26)==1
    hrow=hc.data["efemResearch"]["ALB"]["clubs:42"]
    assert selected(hrow,"ca")=="50" and selected(hrow,"pa") is None
    assert historical_selected(hrow,"pa")["value"]=="30" and historical_selected(hrow,"training")["value"]=="0"
    assert historical_missing(hrow,{"pa","training"},"26.2.0")=={"training"}
    assert not historical_missing(hrow,{"pa","training"},"24.3.0")
    assert not put_historical(hc,"ALB","clubs","42",old24,{"name":"Test","pa":"99"},"24.3.0",old24)
    assert put(hc,"ALB","clubs","42",current,{"pa":"60"},"EFEM")
    assert not historical_selected(hrow,"pa") and hrow["historical"]["26.2.0"]["fields"]["pa"]["value"]=="30"
    assert not historical_selected(dict(hrow,fields={"name":[{"source":"EFEM","value":"Other Club"}]}),"training")
    assert put_historical(hc,"ALB","players","7",old26,{"name":"Old Player","club":"Test","clubSourceId":"42","ca":"30"},"26.2.0",old26)==4
    assert roster_gap(hc.data["efemResearch"]["ALB"],"42")== (set(),30)
    assert public_player_identity(parser,detail(dict(good,gameVersion="26.2.0")),"7","42","26.2.0") is not None
    assert public_player_identity(parser,detail(dict(good,gameVersion="26.2.0")),"7","42") is None
    # Transferred current player: independently match exact old person, never
    # require the old club to equal their current club or overwrite membership.
    current_row={"kind":"players","id":"7","fields":{"name":[{"source":"EFEM","value":"Test Player"}],
        "clubSourceId":[{"source":"EFEM","value":"99"}],"club":[{"source":"EFEM","value":"New Club"}],
        "dateOfBirth":[{"source":"EFEM","value":"2000-01-01"}]}}
    moved=dict(good,gameVersion="26.2.0",clubId=42,clubName="Old Club")
    mv=direct_historical_player(parser,detail(moved),"7",current_row,"26.2.0")
    assert mv["ca"]=="55" and mv["clubSourceId"]=="42" and mv["club"]=="Old Club"
    assert direct_historical_player(parser,detail(dict(moved,dateOfBirth="2001-01-01")),"7",current_row,"26.2.0") is None
    assert direct_historical_player(parser,detail(dict(moved,gender="Female")),"7",current_row,"26.2.0") is None
    assert direct_historical_player(parser,detail(dict(moved,gameVersion="26.0.0")),"7",current_row,"26.2.0") is None
    dc=TestCP(None,{"efemResearch":{"ALB":{"players:7":dict(current_row,version=VERSION)}}},None)
    oldplayer=SITE+"/players/26.2.0/7-Test-Player"
    assert put_historical(dc,"ALB","players","7",oldplayer,mv,"26.2.0",oldplayer)>0
    drow=dc.data["efemResearch"]["ALB"]["players:7"]
    assert historical_selected(drow,"ca")["value"]=="55" and selected(drow,"clubSourceId")=="99"
    assert not historical_selected(drow,"clubSourceId")
    # Newer archive from another team is raw-only; a matching older archive
    # may fill a missing estimate without deleting either packet.
    cc=TestCP(None,{"targets":[],"existing_club_gaps":{}},None)
    currenturl=SITE+"/players/7-Test-Player"
    assert put(cc,"ALB","players","7",currenturl,{"name":"Test Player","club":"New Club","clubSourceId":"99","dateOfBirth":"2000-01-01"},"EFEM")
    assert put_historical(cc,"ALB","players","7",oldplayer,mv,"26.2.0",oldplayer)>0
    cr=cc.data["efemResearch"]["ALB"]["players:7"]
    assert not usable_historical(cr,"ca") and historical_missing(cr,{"ca"},"26.0.0")=={"ca"}
    oldsame=SITE+"/players/26.0.0/7-Test-Player"
    assert put_historical(cc,"ALB","players","7",oldsame,dict(mv,club="New Club",clubSourceId="99",ca="44"),"26.0.0",oldsame)>0
    assert usable_historical(cr,"ca")["value"]=="44" and selected(cr,"ca") is None
    assert historical_selected(cr,"ca")["value"]=="55"
    assert not historical_missing(cr,{"ca"},"26.0.0")
    # Old-only candidates do not enter membership until a current profile
    # confirms same UID, name, DOB and club; use the old CA only as an estimate.
    confirm_cp=TestCP(None,{"targets":[],"existing_club_gaps":{}},None)
    for p in ("7","8","9"):
        assert put_historical(confirm_cp,"ALB","players",p,old26,
            {"name":"Test Player "+p,"dateOfBirth":"2000-01-01","club":"Test","clubSourceId":"42","ca":"35"},"26.2.0",old26)>0
    class FakeCurrent:
        def __init__(self):self.parser=parser;self.budget=10
        def public_get(self,url):
            self.budget-=1
            pid=uid(url,"players")
            row=dict(good,playerId=int(pid),name="Test Player "+pid,clubId=99 if pid=="8" else 42,
                     dateOfBirth="2001-01-01" if pid=="9" else "2000-01-01")
            row.pop("currentAbility",None)
            return detail(row)
    current_browser=FakeCurrent()
    checked=set()
    confirm_historical_members(confirm_cp,"ALB","42","Test",current_browser,False,checked)
    confirmed=confirm_cp.data["efemResearch"]["ALB"]
    assert checked=={"7","8","9"} and set(membership(confirmed,"42"))=={"7"}
    assert selected(confirmed["players:7"],"ca") is None and usable_historical(confirmed["players:7"],"ca")["value"]=="35"
    assert not usable_historical(confirmed["players:8"],"ca") and not usable_historical(confirmed["players:9"],"ca")
    confirm_historical_members(confirm_cp,"ALB","42","Test",current_browser,False,checked)
    assert current_browser.budget==7
    hr,hrrows=public_roster_rows([dict(good,gameVersion="26.2.0")],"42",version="26.2.0")
    assert "7" in hrrows and "/players/26.2.0/7-" in hr["7"][0]
    class FakeHistory:
        def __init__(self):
            self.budget=100;self.calls=[];self.parser=parser
            self.historical_index={v:{SITE+"/clubs/"+v+"/42-Test":"test"} for v in ("24.3.0","26.0.0","26.2.0")}
            self.historical_ids={v:{"42":list(idx)} for v,idx in self.historical_index.items()}
        def ensure_catalogue(self):pass
        def public_get(self,url):
            self.calls.append(url);self.budget-=1
            edition=url.split("/")[4]
            values={"26.2.0":{"potentialAbility":33},"26.0.0":{"potentialAbility":22,"stadiumCapacity":500},
                    "24.3.0":{"potentialAbility":11,"wageBudget":0}}[edition]
            cl=dict({"clubId":42,"gameVersion":edition,"gender":"Male","nation":{"nationCode":"ALB"},"name":"Test"},**values)
            player=dict(good,gameVersion=edition,clubId=42,clubName="Test")
            data={"club":cl,"players":[player]} if "/clubs/" in url else {"player":player}
            return 'self.__next_f.push([1,'+json.dumps(json.dumps(data,separators=(',',':')))+'])'
    fake=FakeHistory()
    history_cp=TestCP(None,{"targets":[],"existing_club_gaps":{}},None)
    assert put(history_cp,"ALB","clubs","42",current,{"name":"Test","ca":"50"},"EFEM")
    historical_fallback(history_cp,"ALB","Test",fake,"42")
    own_history=history_cp.data["efemResearch"]["ALB"]
    assert historical_selected(own_history["clubs:42"],"pa")["value"]=="33"
    assert historical_selected(own_history["clubs:42"],"stadiumCapacity")["value"]=="500"
    assert historical_selected(own_history["clubs:42"],"wageBudget")["value"]=="0"
    assert [u.split("/")[4] for u in fake.calls if "/clubs/" in u]==["26.2.0","26.0.0","24.3.0"]
    assert not membership(own_history,"42") and selected(own_history["players:7"],"ca") is None
    before=json.dumps(history_cp.data,sort_keys=True);calls=len(fake.calls)
    historical_fallback(history_cp,"ALB","Test",fake,"42")
    assert len(fake.calls)==calls and json.dumps(history_cp.data,sort_keys=True)==before
    with TemporaryDirectory() as tmp:
        path=Path(tmp)/"candidates.json"
        atomic(path,{"targets":[],"existing_club_gaps":{}})
        store=Store(path,Path(tmp)/"research.sqlite3")
        try:
            assert store.save(history_cp.data)
            assert store.publish(semantic_only=True)
            assert load_snapshot(path)==history_cp.data
            assert not store.save(history_cp.data)
        finally:store.close()
    print("EFEM policy, delta, public identity, historical fallback, real FM27 schema, crest, coach and country storage self-test PASS")
