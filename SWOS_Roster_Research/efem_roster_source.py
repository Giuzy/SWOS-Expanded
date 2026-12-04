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
    result={}
    for node in ET.fromstring(xml).iter():
        if node.tag.rsplit('}',1)[-1]!='loc' or not node.text:continue
        href=node.text.strip();ident=uid(href,"clubs")
        if not ident:continue
        slug=u.unquote(u.urlsplit(href).path.rstrip('/').rsplit('/',1)[-1])
        if slug.startswith(ident+'-'):result[href]=norm(slug[len(ident)+1:])
    return result


def public_club_identity(parser,html,ident,code):
    rows=[o for o in parser.values(parser.payload(html),'club')
          if isinstance(o,dict) and str(o.get('clubId'))==ident]
    if not rows:return None
    if any(not isinstance(o.get('nation'),dict) for o in rows):return None
    signatures={(o.get('gameVersion'),o.get('gender'),o['nation'].get('nationCode')) for o in rows}
    return rows[0] if signatures=={(VERSION,'Male',code)} else None

class Browser:
    def __init__(self,budget):
        self.budget=budget
        self.catalogue_disabled=False
        self.sitemap_index=None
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
            return res.read().decode('utf-8','replace')

    def public_club_search(self,name,code):
        if self.sitemap_index is None:
            index={}
            try:
                for i in range(8):
                    entries=sitemap_clubs(self.public_get(SITE+'/clubs/sitemap/'+str(i)+'.xml'))
                    if not entries:raise CatalogueUnavailable('Empty or invalid club sitemap '+str(i))
                    index.update(entries)
                self.parser=public_parser()
            except Exception as e:raise CatalogueUnavailable('Public club catalogue unavailable: '+str(e)[:250]) from e
            self.sitemap_index=index
            report('EFEM public club catalogue','READY',str(len(index))+' public routes')
        wanted={norm(name),norm(re.sub(r'(?i)\s+FC$','',name).strip())}
        matches=[url for url,slug in self.sitemap_index.items() if slug in wanted]
        if not matches:raise Deferred('No exact public club route; not proof of absence')
        if len(matches)>12:raise Deferred('Ambiguous public club routes')
        verified={}
        for url in matches:
            ident=uid(url,'clubs')
            try:html=self.public_get(url)
            except (urllib.error.URLError,TimeoutError) as e:raise CatalogueUnavailable('Public club page unavailable: '+str(e)[:250]) from e
            if public_club_identity(self.parser,html,ident,code) is not None:verified[ident]=url
        if len(verified)!=1:raise Deferred('Public club version/gender/nation/UID not uniquely verified')
        return next(iter(verified.items()))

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
                    for pid,(href,_) in sorted(roster.items()):
                        pkey="player:"+pid+":"+cid
                        if not refresh and done(cp,c,pkey):continue
                        try:
                            fields=browser.player(href,pid,cid,name)
                            put(cp,c,"players",pid,browser.page.url,fields,"EFEM")
                            status(cp,c,pkey,"COMPLETED")
                        except StorageFailure:raise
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
    print("EFEM policy, delta, public identity and country storage self-test PASS")
