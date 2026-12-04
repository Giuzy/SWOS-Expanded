"""EFEM 27.0.0 first; FM facts only. Research evidence, not native roster binding."""
import hashlib
import importlib.util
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
                              club_page, player_page, entity, page_identity)
from roster_storage import query_status_record, StorageFailure
from research_status import report

VERSION="27.0.0"
SITE="https://efem.club"
CLUB_FIELDS=CLUB+("name","playerRating","staffRating","totalFacilities","youthIntake","averagePlayerValue")
PLAYER_FIELDS=PLAYER+("maxPotential","predictedPotential","efemScore","estimatedBuyPrice","recommendedBuyPrice")
FM_CLUB={"manager","crest","kitColors","kitPattern","tactic","chairman","wageBudget"}
FM_PLAYER={"name","club","nationality","position","age","wage","contract"}
CLUB_LABELS={"manager":"manager","head coach":"manager","chairman":"chairman","president":"chairman",
 "club colours":"kitColors","club colors":"kitColors","kit pattern":"kitPattern","preferred tactic":"tactic",
 "current ability":"ca","potential ability":"pa","reputation":"reputation","training facilities":"training",
 "youth facilities":"youth","junior coaching":"coaching","youth recruitment":"recruit",
 "total player value":"squadValue","squad value":"squadValue","transfer budget":"transferBudget",
 "wage budget":"wageBudget","players":"playerRating","staff":"staffRating","total facilities":"totalFacilities",
 "youth intakes":"youthIntake","average player value":"averagePlayerValue"}
PLAYER_LABELS={"name":"name","club":"club","nationality":"nationality","nationalities":"nationality",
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

def status(cp,code,key,state,reason=""):
    statuses=cp.ensure(cp.data,"efemQueryStatus",{})
    digest=hashlib.sha256((VERSION+"|"+code+"|"+key).encode()).hexdigest()
    value={"phase":"EFEM "+code+" "+key,"status":state}
    if reason:value["reason"]=str(reason)[:400]
    cp.update(statuses,**{digest:query_status_record(value,statuses.get(digest))})
    cp.save()

def done(cp,code,key):
    digest=hashlib.sha256((VERSION+"|"+code+"|"+key).encode()).hexdigest()
    return cp.data.get("efemQueryStatus",{}).get(digest,{}).get("status")=="COMPLETED"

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


def sitemap_clubs(xml):
    root=ET.fromstring(xml)
    if root.tag.rsplit('}',1)[-1]!='urlset':raise ValueError('Not a club urlset')
    result={}
    for node in root.iter():
        if node.tag.rsplit('}',1)[-1]!='loc' or not node.text:continue
        href=node.text.strip();ident=uid(href,"clubs")
        if not ident:continue
        slug=u.unquote(u.urlsplit(href).path.rstrip('/').rsplit('/',1)[-1])
        if slug.startswith(ident+'-'):result[href]=norm(slug[len(ident)+1:])
    return result


def public_primary(rows):
    # Identical/subset summaries are not conflicting primary records.
    for candidate in rows:
        if all(all(k in candidate and candidate[k]==v for k,v in row.items()) for row in rows):
            return candidate
    return None


def public_club_identity(parser,html,ident,code):
    rows=[o for o in parser.values(parser.payload(html),'club')
          if isinstance(o,dict) and str(o.get('clubId'))==ident]
    positive=[]
    for o in rows:
        nation=o.get('nation') if isinstance(o.get('nation'),dict) else {}
        version,gender,country=o.get('gameVersion'),o.get('gender'),nation.get('nationCode')
        if version not in (None,VERSION) or gender not in (None,'Male') or country not in (None,code):return None
        if (version,gender,country)==(VERSION,'Male',code):positive.append(o)
    return public_primary(positive)

def load_public_sitemaps(get,emit):
    # Empty/unavailable shards are not evidence of absence and must not erase
    # already parsed routes. HTTP denial/throttling and other network errors
    # still propagate: this is not an access-control bypass.
    index={}
    missing=[]
    for i in range(8):
        url=SITE+'/clubs/sitemap/'+str(i)+'.xml'
        try:
            entries=sitemap_clubs(get(url))
        except urllib.error.HTTPError as e:
            if e.code not in (404,410):raise
            entries={}
            emit('EFEM sitemap '+str(i),'DEFERRED','HTTP '+str(e.code))
        except (ET.ParseError,ValueError) as e:
            entries={}
            emit('EFEM sitemap '+str(i),'DEFERRED',str(e)[:160])
        if entries:
            index.update(entries)
            emit('EFEM sitemap '+str(i),'READY',str(len(entries))+' routes')
        else:
            missing.append(i)
            emit('EFEM sitemap '+str(i),'DEFERRED','No usable club URLs in shard')
    if not index:raise CatalogueUnavailable('No usable public club sitemap')
    return index,missing


def public_names(row):
    return [clean(row[k]) for k in ('name','shortName','fullName','clubName','longName') if present(row.get(k))]


def public_name_matches(row,name):
    wanted=norm(name)
    return bool(wanted) and any(norm(n)==wanted for n in public_names(row))


def public_scalar(value):
    # Keep provider numbers unscaled; never coerce booleans or structures.
    if isinstance(value,(int,float)) and not isinstance(value,bool):return str(value)
    return clean(value) if present(value) else None


def public_fields(row,mapping):
    return {dst:v for src,dst in mapping.items() if (v:=public_scalar(row.get(src))) is not None}


def public_club_values(row):
    fields=public_fields(row,{'reputation':'reputation','trainingFacilities':'training',
        'youthFacilities':'youth','youthCoaching':'coaching','youthRecruitment':'recruit',
        'youthIntakeRating':'youthIntake','totalFacilities':'totalFacilities'})
    names=public_names(row)
    if names:fields['name']=names[0]
    # Monetary values without explicit currency/units are not substituted.
    for src,dst in (('transferBudget','transferBudget'),('totalPlayerRecommendedBuyPrice','squadValue')):
        val=row.get(src)
        if isinstance(val,str) and re.search(r'[£€$]',val) and present(val):fields[dst]=clean(val)
    return fields


def public_roster(parser,html,cid):
    data=parser.payload(html)
    lists=[v for v in parser.values(data,'players') if isinstance(v,list)
           and v and all(isinstance(r,dict) and 'dateOfBirth' in r and 'playerId' in r for r in v)]
    if not lists or any(v!=lists[0] for v in lists[1:]):return {},{}
    roster={};records={}
    for row in lists[0]:
        pid=str(row.get('playerId',''))
        club=row.get('club') if isinstance(row.get('club'),dict) else {}
        clubids={str(v) for v in (row.get('clubId'),club.get('clubId')) if v is not None}
        genders={v for v in (row.get('gender'),club.get('gender')) if v is not None}
        versions={v for v in (row.get('gameVersion'),club.get('gameVersion')) if v is not None}
        names=[clean(row[k]) for k in ('name','fullName','playerName') if present(row.get(k))]
        # No conflicting row is accepted. Missing gender/club on a scoped
        # roster is only a detail-page lookup lead, not direct evidence.
        if not pid.isdigit() or not names or (clubids and clubids!={cid}) or (genders and genders!={'Male'}) or (versions and versions!={VERSION}):continue
        if pid in roster:return {},{}
        roster[pid]=(SITE+'/players/'+pid+'-'+u.quote(names[0].replace(' ','-'),safe='-'),names[0])
        if clubids=={cid} and row.get('gender')=='Male' and row.get('gameVersion')==VERSION:records[pid]=row
    return roster,records


def public_player_identity(parser,html,pid,cid):
    rows=[r for r in parser.values(parser.payload(html),'player')
          if isinstance(r,dict) and str(r.get('playerId'))==pid]
    positive=[]
    for row in rows:
        club=row.get('club') if isinstance(row.get('club'),dict) else {}
        ids={str(v) for v in (row.get('clubId'),club.get('clubId')) if v is not None}
        versions={v for v in (row.get('gameVersion'),club.get('gameVersion')) if v is not None}
        genders={v for v in (row.get('gender'),club.get('gender')) if v is not None}
        if (ids and ids!={cid}) or (versions and versions!={VERSION}) or (genders and genders!={'Male'}):return None
        if row.get('gameVersion')==VERSION and row.get('gender')=='Male' and ids=={cid}:positive.append(row)
    return public_primary(positive)


def public_player_values(row,name,clubname):
    fields=public_fields(row,{'currentAbility':'ca','maxPotentialAbility':'maxPotential',
        'predictedPotentialAbility':'predictedPotential','efemScore':'efemScore',
        'contractExpiryDate':'contract','age':'age'})
    for src,dst in (('wagePerWeek','wage'),('askingPrice','estimatedBuyPrice'),('recommendedBuyPrice','recommendedBuyPrice')):
        val=row.get(src)
        if isinstance(val,str) and re.search(r'[£€$]',val) and present(val):fields[dst]=clean(val)
    for k in ('position','nationality'):
        if present(row.get(k)):fields[k]=clean(row[k])
    fields['name']=name;fields['club']=clubname
    return fields


class Browser:
    def __init__(self,budget):
        self.budget=budget
        self.catalogue_disabled=False
        self.sitemap_index=None
        self.sitemap_missing=[]
        self.public_packets={}
        self.public_players={}
        self.public_mode=False
        self.parser=None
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
        male=p.get_by_role('button',name=re.compile(r'^Male$',re.I)).or_(p.get_by_role('radio',name=re.compile(r'^Male$',re.I))).or_(p.get_by_role('tab',name=re.compile(r'^Male$',re.I))).filter(visible=True)
        try:
            male.wait_for(state='visible',timeout=12000)
            if male.count()!=1:raise CatalogueUnavailable('Male filter ambiguous')
            male.click(timeout=12000)
        except Exception as e:raise CatalogueUnavailable('Male filter unavailable after hydration: '+str(e)[:250]) from e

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

    def public_club_search(self,name,code):
        if self.sitemap_index is None:
            try:
                self.sitemap_index,self.sitemap_missing=load_public_sitemaps(self.public_get,report)
                self.parser=public_parser()
            except Exception as e:raise CatalogueUnavailable('Public club catalogue unavailable: '+str(e)[:250]) from e
            report('EFEM public club catalogue','PARTIAL' if self.sitemap_missing else 'READY',
                   str(len(self.sitemap_index))+' public routes; missing shards '+str(self.sitemap_missing))
        self.public_packets.clear()
        wanted={norm(name)}
        matches=[url for url,slug in self.sitemap_index.items() if slug in wanted]
        # Surname-like final token is a discovery hint only: the structured
        # provider short/full name must still match exactly before use.
        tail=norm(name.split()[-1]) if name.split() else ''
        if not matches and len(name.split())>1 and len(tail)>=5:
            matches=[url for url,slug in self.sitemap_index.items() if slug.endswith(tail)]
        if not matches:raise Deferred('No public club route in available shards; not proof of absence')
        if len(matches)>12:raise Deferred('Ambiguous public club routes')
        verified={}
        for url in matches:
            ident=uid(url,'clubs')
            try:html=self.public_get(url)
            except urllib.error.HTTPError as e:
                if e.code in (404,410):continue
                raise CatalogueUnavailable('Public club page unavailable: '+str(e)[:250]) from e
            except (urllib.error.URLError,TimeoutError) as e:raise CatalogueUnavailable('Public club page unavailable: '+str(e)[:250]) from e
            row=public_club_identity(self.parser,html,ident,code)
            if row is not None and public_name_matches(row,name):
                verified[ident]=url
                self.public_packets[url]=(row,html)
        if len(verified)!=1:raise Deferred('Public club version/gender/nation/UID/name not uniquely verified in available routes')
        return next(iter(verified.items()))

    def read_public_player(self,href,pid,cid,name,clubname):
        html=self.public_get(href)
        row=public_player_identity(self.parser,html,pid,cid)
        if row is None:raise Deferred('Public player ID/version/gender/club not corroborated')
        names=[row[k] for k in ('name','fullName','playerName') if present(row.get(k))]
        if not any(norm(n)==norm(name) for n in names):raise Deferred('Public player name not corroborated')
        return public_player_values(row,name,clubname)

    def read_public_club(self,href,ident,name,code):
        _,html=self.public_packets.pop(href)
        row=public_club_identity(self.parser,html,ident,code)
        if row is None or not public_name_matches(row,name):raise Deferred('Public club version/gender/nation/name/UID mismatch')
        self.public_mode=True
        values=public_club_values(row)
        roster,records=public_roster(self.parser,html,ident)
        self.public_players={(ident,pid):(href,public_player_values(r,roster[pid][1],name))
                             for pid,r in records.items()}
        report('EFEM public club '+code+' '+name,'FOUND',
               str(len(values))+' club fields; '+str(len(records))+' validated player rows; '+str(len(roster))+' detail routes')
        return values,roster

    def club_search(self,name,country,code):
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
        return self.public_club_search(name,code)

    def club_table_search(self,name,country):
        self.go(SITE+"/clubs")
        p=self.page
        self.male_filter()
        table=None;idx=None
        for t in p.locator("table").all():
            headers=t.locator("tr").first.locator("th,td").all_inner_texts()
            keys=[re.sub(r"[^a-z ]","",x.casefold()).strip() for x in headers]
            for k in ("name","club"):
                if k in keys and ("reputation" in keys or "country" in keys or "nation" in keys):
                    table=t;idx=keys.index(k);break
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
        self.male_filter()
        inp=p.get_by_placeholder("Club",exact=True)
        inp.wait_for(state='visible',timeout=12000)
        if inp.count()!=1:raise Deferred("Players Club filter unavailable")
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
        self.go(href)
        p=self.page
        if uid(p.url,"clubs")!=ident:raise Deferred("Club UID mismatch")
        if self.parser is None:self.parser=public_parser()
        if public_club_identity(self.parser,p.content(),ident,code) is None:
            raise Deferred('Club structured version/gender/nation not corroborated')
        h=p.locator("h1")
        if h.count()!=1:raise Deferred("Club profile heading missing")
        body=p.locator("body").inner_text()
        # Stable link, selected catalogue name and exact association token required.
        if norm(country) not in norm(body[:2500]):raise Deferred("Club association not corroborated")
        heading=clean(h.inner_text())
        if norm(name)!=norm(heading) and not any(norm(line)==norm(name) for line in body[:2500].splitlines()):
            # Club names may have an FC suffix in the full heading, but do not
            # accept arbitrary aliases or a different division on name alone.
            a=re.sub(r"(?i)\s+FC$","",name).strip()
            b=re.sub(r"(?i)\s+FC$","",heading).strip()
            if norm(a)!=norm(b):raise Deferred("Club heading not corroborated")
        values=fields_from_lines(body,CLUB_LABELS)
        values["name"]=heading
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
        values["name"]=full;values["club"]=name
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
                    if pid.isdigit():players[cid,pid].append((url,{"name":r.get("player_name"),"club":r.get("current_club"),"nationality":r.get("nationality"),"position":r.get("position"),"age":r.get("age"),"wage":r.get("fm_wage"),"contract":r.get("fm_contract")}))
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
        if not row:continue
        rows=[]
        for url,v in players.get((cid,pid),[]):
            if not same_name(v.get("name"),selected(row,"name")) or not same_name(v.get("club"),name):continue
            a,b=selected(row,"age"),v.get("age")
            if present(a) and present(b) and a!=b:continue
            rows.append((url,v))
        for k,(url,value) in unique(rows,FM_PLAYER).items():put(cp,code,"players",pid,url,{k:value},"FM")

def fm_fallback(cp,code,clubid,name,country,pages,roster,prior):
    reuse_facts(cp,code,clubid,name,roster,prior)
    own=cp.data.get("efemResearch",{}).get(code,{})
    clubrow=own.get("clubs:"+clubid,{})
    if not missing(clubrow,FM_CLUB) and not any(missing(own.get("players:"+pid,{}),FM_PLAYER) for pid in roster):return
    urls=[url for oldname,url,_ in prior[0].get(clubid,[]) if same_name(oldname,name)]
    urls.extend(("https://fminside.net/clubs/9-fm-27/"+clubid+"-"+fm_slug(name),
                 "https://www.footballmanagerblog.org/database/fm27/clubs/"+clubid))
    record=None;reason="FM club not reachable"
    for url in dict.fromkeys(urls):
        try:
            root=pages.get(url)
            headings=[clean(n.txt()) for n in root.walk("h1")]
            if not any(same_name(x,name) for x in headings) or norm(country) not in norm(root.txt()[:4000]):
                raise Deferred("FM club name/association not corroborated")
            if page_identity(root,url,"clubs")!=clubid:raise Deferred("FM club UID mismatch")
            record=club_page(root,url,{"name":name,"fields":{}})
            put(cp,code,"clubs",clubid,url,record["fields"],"FM")
            if record["players"] or not missing(own.get("clubs:"+clubid,{}),FM_CLUB):break
        except StorageFailure:raise
        except Exception as e:reason=str(e)
    if record is None:raise Deferred(reason)
    for href,r in record["players"].items():
        pid=r["id"]
        if pid not in roster:continue
        row=own.get("players:"+pid,{})
        if not row or norm(selected(row,"name"))!=norm(r["fields"].get("name")):continue
        a,b=selected(row,"age"),r["fields"].get("age")
        if present(a) and present(b) and a!=b:continue
        put(cp,code,"players",pid,href,r["fields"],"FM")
        if missing(row,FM_PLAYER):
            d=pages.get(href)
            if page_identity(d,href,"players")!=pid:continue
            if not any(norm(n.txt())==norm(selected(row,"name")) for n in d.walk("h1")):continue
            p=player_page(d,href)
            put(cp,code,"players",pid,href,p["fields"],"FM")

def show(cp,code,target):
    own=cp.data.get("efemResearch",{}).get(code,{})
    print("EFEM",code,"catalogue targets",len(target["targets"]),"source records",len(own),flush=True)
    for kind,keys in (("clubs",CLUB_FIELDS),("players",PLAYER_FIELDS)):
        rows=[r for r in own.values() if r.get("kind")==kind]
        print(kind,len(rows),", ".join(k+"="+str(sum(present(selected(r,k)) for r in rows))+"/"+str(len(rows)) for k in keys),flush=True)

def acquire(root,out,national,index,cp,only=None,budget=150,refresh=False,report_only=False):
    countries=plan(root,out,national,index)
    if only and only not in countries:raise ValueError("Unknown country "+only)
    chosen=[c for c in sorted(countries) if not only or c==only]
    if report_only:
        for c in chosen:show(cp,c,countries[c])
        return
    browser=Browser(budget)
    fm=Pages(out/"sources/fm27",budget,refresh)
    try:
        for c in chosen:
            target=countries[c]
            prior=old_fm_facts(out,cp,c)
            names=sorted({t["name"] for t in target["targets"].values()},key=lambda n:(done(cp,c,"club:"+n),str.casefold(n)))
            for name in names:
                key="club:"+name
                if not refresh and done(cp,c,key):continue
                try:
                    hints=prior[2].get(norm(name),set())
                    if len(hints)==1:
                        cid=next(iter(hints));url=SITE+"/clubs/"+cid
                        try:values,roster=browser.club(url,cid,name,target["name"],c)
                        except StorageFailure:raise
                        except Exception:
                            cid,url=browser.club_search(name,target["name"],c)
                            values,roster=browser.club(url,cid,name,target["name"],c)
                    else:
                        cid,url=browser.club_search(name,target["name"],c)
                        values,roster=browser.club(url,cid,name,target["name"],c)
                    put(cp,c,"clubs",cid,url,values,"EFEM")
                    visible_roster=bool(roster)
                    # Existing source UIDs are lookup leads, never native bindings.
                    for (oldcid,pid),oldrows in prior[1].items():
                        if oldcid!=cid or pid in roster:continue
                        labels={v.get("name") for _,v in oldrows if present(v.get("name"))}
                        if len(labels)==1:
                            oldname=next(iter(labels))
                            roster[pid]=(SITE+"/players/"+pid+"-"+u.quote(oldname.replace(" ","-"),safe="-"),oldname)
                    incomplete=not visible_roster
                    # Publish every positively scoped row before spending the
                    # remaining page budget on individual detail requests.
                    for (clubid,pid),(source_url,fields) in browser.public_players.items():
                        if clubid!=cid:continue
                        existing=cp.data.get("efemResearch",{}).get(c,{}).get("players:"+pid,{})
                        # Roster summaries must not oscillate against detail observations.
                        fields={k:v for k,v in fields.items() if not present(selected(existing,k))}
                        put(cp,c,"players",pid,source_url,fields,"EFEM")
                    for pid,(href,playername) in sorted(roster.items()):
                        pkey="player:"+pid+":"+cid
                        if not refresh and done(cp,c,pkey):continue
                        try:
                            if browser.public_mode:
                                fields=browser.read_public_player(href,pid,cid,playername,name)
                                put(cp,c,"players",pid,href,fields,"EFEM")
                                status(cp,c,pkey,"COMPLETED")
                            else:
                                fields=browser.player(href,pid,cid,name)
                                put(cp,c,"players",pid,browser.page.url,fields,"EFEM")
                                status(cp,c,pkey,"COMPLETED")
                        except (StorageFailure,CatalogueUnavailable):raise
                        except urllib.error.HTTPError as e:
                            if e.code in (403,429):raise CatalogueUnavailable('EFEM detail access refused or rate limited: HTTP '+str(e.code)) from e
                            status(cp,c,pkey,"DEFERRED",e);incomplete=True
                            if browser.budget<=0:break
                        except Exception as e:
                            status(cp,c,pkey,"DEFERRED",e);incomplete=True
                            if browser.budget<=0:break
                    try:fm_fallback(cp,c,cid,name,target["name"],fm,roster,prior)
                    except StorageFailure:raise
                    except Exception as e:
                        status(cp,c,"FM:"+cid,"DEFERRED",e)
                        report("FM facts "+c+" "+name,"DEFERRED",str(e))
                        incomplete=True
                    status(cp,c,key,"DEFERRED" if incomplete else "COMPLETED",
                           "Visible roster/profile or FM fact gap" if incomplete else "")
                except StorageFailure:raise
                except CatalogueUnavailable as e:
                    status(cp,c,key,'DEFERRED',e)
                    report('EFEM source','ERROR',str(e))
                    cp.save(force=True)
                    raise RuntimeError('EFEM source unavailable; research stopped, existing data preserved') from e
                except Exception as e:
                    status(cp,c,key,"DEFERRED",e)
                    report("EFEM "+c+" "+name,"DEFERRED",str(e))
                if browser.budget<=0:
                    show(cp,c,target);cp.save(force=True);return
            show(cp,c,target)
        cp.save(force=True)
    finally:browser.close()

def selftest():
    from tempfile import TemporaryDirectory
    from collect_names import Checkpoint
    from roster_storage import Store, atomic, load_snapshot
    class TestCP(Checkpoint):
        def save(self,force=False):return self.dirty
    cp=TestCP(None,{"targets":[],"existing_club_gaps":{}},None)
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
    assert public_club_identity(parser,sample(gender='Female'),'42','ALB') is None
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
    assert public_club_values(club)=={'name':'Akademia e Futbollit Elbasani','reputation':'0','training':'40'}
    good={'playerId':7,'name':'Test Player','dateOfBirth':'2000-01-01','clubId':42,'gender':'Male','gameVersion':VERSION,'currentAbility':55}
    def packet(rows):return 'self.__next_f.push([1,'+json.dumps(json.dumps({'players':rows},separators=(',',':')))+'])'
    roster,rows=public_roster(parser,packet([good,dict(good,playerId=8,gender='Female'),dict(good,playerId=9,clubId=43),dict(good,playerId=10,gameVersion='26.3.0')]),'42')
    assert set(roster)==set(rows)=={'7'}
    assert public_player_values(rows['7'],'Test Player','Test FC')=={'ca':'55','name':'Test Player','club':'Test FC'}
    lead,unverified=public_roster(parser,packet([dict(good,gender=None)]),'42')
    assert set(lead)=={'7'} and not unverified
    lead,unverified=public_roster(parser,packet([dict(good,gender=None,club={'clubId':42,'gender':'Male'})]),'42')
    assert set(lead)=={'7'} and not unverified
    lead,unverified=public_roster(parser,packet([dict(good,gameVersion=None)]),'42')
    assert set(lead)=={'7'} and not unverified
    def detail(row):return 'self.__next_f.push([1,'+json.dumps(json.dumps({'player':row},separators=(',',':')))+'])'
    assert public_player_identity(parser,detail(good),'7','42')==good
    assert public_player_identity(parser,detail(dict(good,gender='Female')),'7','42') is None
    assert public_player_identity(parser,detail(dict(good,gameVersion='26.3.0')),'7','42') is None
    assert public_player_identity(parser,detail(dict(good,clubId=43)),'7','42') is None
    assert public_player_identity(parser,detail(good),'8','42') is None
    assert public_player_identity(parser,detail(good)+detail({'playerId':7}),'7','42')==good
    assert public_player_identity(parser,detail(dict(good,club={'clubId':42,'gender':'Female'})),'7','42') is None
    assert public_player_identity(parser,detail(good)+detail(dict(good,currentAbility=99)),'7','42') is None
    partial_club='self.__next_f.push([1,'+json.dumps(json.dumps({'club':{'clubId':42}},separators=(',',':')))+'])'
    assert public_club_identity(parser,sample()+partial_club,'42','ALB') is not None
    print("EFEM policy, delta, partial sitemap, public identity and country storage self-test PASS")
