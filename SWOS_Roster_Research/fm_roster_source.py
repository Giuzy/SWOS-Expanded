"""FM club/player research only. Never binds identities or writes runtime data.
Follow public same-edition catalogue, club and squad player links; preserve raw values.
"""
import hashlib
import json
import re
import urllib.parse as u
import urllib.request as request
import urllib.error
import urllib.robotparser
from html.parser import HTMLParser
from pathlib import Path
from collections import defaultdict
from roster_storage import atomic, digest, StorageFailure
from http_retry import fetch, HostCooldown
from research_status import report

CLUB = ("manager","crest","kitColors","kitPattern","tactic","chairman","ca","pa",
        "reputation","training","youth","coaching","recruit","squadValue","transferBudget","wageBudget","stadiumCapacity")
PLAYER = ("name","club","nationality","position","age","ca","pa","value","wage","contract")
# 17 club items including stadium capacity; colors and pattern are independent.
ALIASES = {
    "manager":"manager","head coach":"manager","first team manager":"manager",
    "chairman":"chairman","chairperson":"chairman","club colors":"kitColors","club colours":"kitColors",
    "kit colors":"kitColors","kit colours":"kitColors","kit pattern":"kitPattern",
    "preferred formation":"tactic","preferred tactic":"tactic",
    "current ability":"ca","ca":"ca","abi":"ca","ability":"ca",
    "potential ability":"pa","pa":"pa","pot":"pa","potential":"pa",
    "reputation":"reputation","rep":"reputation",
    "training":"training","training facilities":"training",
    "youth":"youth","youth facilities":"youth",
    "coaching":"coaching","junior coaching":"coaching","youth coaching":"coaching",
    "recruit":"recruit","youth recruitment":"recruit","recruitment":"recruit",
    "squad value":"squadValue","transfer budget":"transferBudget","wage budget":"wageBudget",
    "stadium capacity":"stadiumCapacity","ground capacity":"stadiumCapacity","stadium seats":"stadiumCapacity",
    "name":"name","player":"name","club":"club","current club":"club","nationality":"nationality",
    "nation":"nationality","nat":"nationality","position":"position","positions":"position","pos":"position",
    "age":"age","value":"value","value i":"value","wage":"wage","salary":"wage","contract":"contract",
    "contract expiry":"contract","contract expires":"contract","contract end":"contract","contract until":"contract","potential rating":"pa","current rating":"ca"
}
SORT="https://sortitoutsi.net"
SORT_PREFIX="/football-manager-2027/"
HOSTS={"www.footballmanagerblog.org","footballmanagerblog.org","fminside.net","www.fminside.net","sortitoutsi.net","www.sortitoutsi.net"}
INDEXES=("https://www.footballmanagerblog.org/database/fm27/nations","https://fminside.net/nations",SORT+"/football-manager-2027-guide")
UA="SWOS-Expanded-Roster-Research/1.1"
VOID={"img","input","br","hr","meta","link","source","area","base","embed","param","wbr","col"}
UNKNOWN={"","unknown","n/a","na","-","–","—","?","not available","unavailable","not listed"}

def norm(s):
    import unicodedata
    return "".join(c for c in unicodedata.normalize("NFKD",str(s)).casefold() if c.isalnum())
def clean(s):return " ".join(str(s).split())
def known(v):return isinstance(v,str) and v.strip().casefold() not in UNKNOWN
def fields(keys):return {k:None for k in keys}
def missing(row,keys):return [k for k in keys if not known(row.get(k))]

class Node:
    def __init__(self,tag="",attrs=()):
        self.tag=tag;self.attrs=dict(attrs);self.children=[]
    def walk(self,tag=None):
        for c in self.children:
            if isinstance(c,Node):
                if tag is None or c.tag==tag:yield c
                yield from c.walk(tag)
    def txt(self,sep=" "):
        return sep.join(x for x in (c.txt(sep) if isinstance(c,Node) else c.strip() for c in self.children) if x)
    def value(self):
        parts=[self.txt()]
        for k in ("aria-label","title"):
            if known(self.attrs.get(k)):parts.append(self.attrs[k])
        for n in self.walk():
            if n.tag=="img":
                for k in ("alt","title","aria-label"):
                    if known(n.attrs.get(k)):parts.append(n.attrs[k]);break
            elif n.tag in ("span","dd") and known(n.attrs.get("aria-label")):
                parts.append(n.attrs["aria-label"])
        return clean(" ".join(parts))

class DOM(HTMLParser):
    def __init__(self,html):
        super().__init__(convert_charrefs=True);self.root=Node();self.stack=[self.root];self.feed(html);self.close()
    def handle_starttag(self,tag,attrs):
        n=Node(tag,attrs);self.stack[-1].children.append(n)
        if tag not in VOID:self.stack.append(n)
    def handle_startendtag(self,tag,attrs):
        self.handle_starttag(tag,attrs)
        if tag not in VOID:self.handle_endtag(tag)
    def handle_endtag(self,tag):
        for i in range(len(self.stack)-1,0,-1):
            if self.stack[i].tag==tag:del self.stack[i:];break
    def handle_data(self,data):
        if not any(n.tag in ("script","style") for n in self.stack):self.stack[-1].children.append(data)

def safe(base,href):
    if not isinstance(href,str) or not href.strip():return None
    try:
        x=u.urlsplit(u.urljoin(base,href))
        if x.scheme!="https" or x.hostname not in HOSTS or x.username or x.password or x.port not in (None,443):return None
        return u.urlunsplit((x.scheme,x.netloc,x.path,x.query,""))
    except ValueError:return None
def entity(url,kind):
    if not url:return None
    x=u.urlsplit(url);path=x.path
    if x.hostname in ("sortitoutsi.net","www.sortitoutsi.net"):
        route={"clubs":"team","players":"person","nations":"nation","competitions":"competition"}.get(kind)
        if route is None:return None
        m=re.fullmatch(SORT_PREFIX+route+r"/(\d+)(?:/[^/]+)?/?",path)
        return m.group(1) if m else None
    m=re.match(r"^/database/fm27/"+kind+r"/(\d+)(?:[-/].*)?$",path)
    if not m:m=re.match(r"^/"+kind+r"/9-fm-27/(\d+)(?:[-/].*)?$",path)
    return m.group(1) if m else None
def provider(url):
    if u.urlsplit(url).hostname in ("sortitoutsi.net","www.sortitoutsi.net"):return "Sortitoutsi"
    return "FMInside" if "fminside.net" in u.urlsplit(url).hostname else "FMBlog"
def links(root,url,kind):
    for a in root.walk("a"):
        href=safe(url,a.attrs.get("href",""))
        ident=entity(href,kind)
        if ident:yield href,ident,clean(a.txt()),a
def headkey(s):
    return ALIASES.get(clean(s).casefold().rstrip(":"))
def tables(root):
    for table in root.walk("table"):
        rows=list(table.walk("tr"))
        if not rows:continue
        header=[clean(c.txt()).casefold() for c in rows[0].children if isinstance(c,Node) and c.tag in ("td","th")]
        if not header:continue
        for tr in rows[1:]:
            cells=[c for c in tr.children if isinstance(c,Node) and c.tag in ("td","th")]
            if len(cells)==len(header):yield header,cells

def labels(root,keys):
    out=fields(keys)
    def put(k,v):
        if k in out and known(v) and not known(out[k]):out[k]=v
    for dl in root.walk("dl"):
        label=None
        for n in dl.walk():
            if n.tag=="dt":label=headkey(n.txt())
            elif n.tag=="dd" and label:
                put(label,n.value());label=None
    for h,c in tables(root):
        if len(h)==2:put(headkey(c[0].txt()),c[1].value())
    return out

def catalog(root,url,kind):
    result={}
    for h,c in tables(root):
        for cell in c:
            refs=list(links(cell,url,kind))
            if len(refs)!=1:continue
            href,ident,name,_=refs[0]
            if not name:continue
            row={k:v.value() for k,v in zip(map(headkey,h),c) if k in CLUB and known(v.value())}
            result[href]={"id":ident,"name":name,"fields":row,"catalogUrl":url}
    # Nation pages can expose club links outside tables. Retain them only as leads.
    for href,ident,name,_ in links(root,url,kind):
        if name:result.setdefault(href,{"id":ident,"name":name,"fields":{},"catalogUrl":url})
    if provider(url)=="Sortitoutsi" and kind=="nations":
        for row in result.values():
            row["name"]=re.sub(r"\s+FM27 Guide\s*$","",row["name"],flags=re.I).strip()
    return result

def page_next(root,url):
    x=u.urlsplit(url)
    for a in root.walk("a"):
        href=safe(url,a.attrs.get("href",""))
        if not href:continue
        y=u.urlsplit(href)
        if x.netloc!=y.netloc or x.path.rstrip("/")!=y.path.rstrip("/"):continue
        if href==url:continue
        q=u.parse_qs(y.query);old=u.parse_qs(x.query)
        if any(q.get(k)!=old.get(k) for k in set(q)|set(old) if k not in ("page","p","offset")):continue
        if ("next" in a.attrs.get("rel","").split() or clean(a.txt()).casefold() in ("next","next page","›","»") or
            any(k in q and q[k]!=old.get(k) for k in ("page","p","offset"))):
            yield href

def country_subpages(root,url):
    uid=entity(url,"nations")
    if not uid:return
    if provider(url)=="Sortitoutsi":
        for h,c in tables(root):
            refs={v[0] for cell in c for v in links(cell,url,"competitions")}
            text=" ".join(cell.value() for cell in c)
            if len(refs)==1 and re.search(r"\b(?:mens|men's|male)\b",text,re.I) and not re.search(r"\b(?:womens|women's|female)\b",text,re.I):
                yield next(iter(refs))
        return
    for a in root.walk("a"):
        href=safe(url,a.attrs.get("href",""))
        if not href or provider(href)!=provider(url):continue
        v=u.urlsplit(href)
        q=u.parse_qs(v.query)
        if v.path.rstrip("/")=="/database/fm27/clubs" and q.get("nationUid")==[uid]:
            yield href

def club_subpages(root,url):
    # Same provider, edition and UID. Never follow "next club" or arbitrary links.
    for href,ident,_,a in links(root,url,"clubs"):
        if ident!=entity(url,"clubs") or provider(href)!=provider(url) or href==url:continue
        path=u.urlsplit(href).path.rstrip("/")
        current=u.urlsplit(url).path.rstrip("/")
        if path!=current and not path.startswith(current+"/"):continue
        if path!=current and path.rsplit("/",1)[-1].casefold() not in ("squad","players","staff","overview","details","facilities","finances","finance","kits"):continue
        if set(u.parse_qs(u.urlsplit(href).query))-{"tab","section","page","p","offset","team","squad"}:continue
        yield href

def page_identity(root,url,kind):
    expected=entity(url,kind)
    for n in root.walk("link"):
        if "canonical" in n.attrs.get("rel","").split():
            canonical=safe(url,n.attrs.get("href",""))
            actual=entity(canonical,kind)
            if provider(url)=="Sortitoutsi" and (not canonical or provider(canonical)!="Sortitoutsi" or actual!=expected):
                raise ValueError("Sortitoutsi canonical edition/UID mismatch")
            if actual and actual!=expected:raise ValueError("FM canonical UID mismatch")
    return expected

def roster(root,url,club):
    result={}
    for h,c in tables(root):
        keys=list(map(headkey,h))
        # Never mistake best-XI/advice tables for the roster.
        if not {"position","age","contract","wage","value"}.issubset(keys):continue
        for i,cell in enumerate(c):
            refs=list(links(cell,url,"players"))
            if len(refs)!=1:continue
            href,ident,name,a=refs[0]
            p=fields(PLAYER)
            # FMInside roster link displays name and "Nation · First team".
            lines=[clean(v) for v in a.txt("\n").splitlines() if clean(v)]
            p["name"]=lines[0] if lines else name
            p["club"]=club
            for key,other in zip(keys,c):
                if key in p and key not in ("name","club"):p[key]=other.value() or None
            if len(lines)>1 and " · " in lines[-1]:
                p["nationality"],p["squadAssignment"]=map(clean,lines[-1].split(" · ",1))
            for label,other in zip(h,c):
                if clean(label)=="ca / pa":
                    vals=re.findall(r"(?<!\d)\d{1,3}(?!\d)",other.txt())
                    if vals:p["ca"]=vals[0]
                    if len(vals)==2:p["pa"]=vals[1]
            result[href]={"id":ident,"url":href,"fields":p}
            break
    return result

def sort_club(root,url,lead):
    """Visible FM27 guide facts. No assumption of exact patch or senior squad."""
    cid=page_identity(root,url,"clubs")
    details=defaultdict(set)
    wanted={"name","short name","nation","capacity","colours","colors","kit pattern",
            "wage budget","chairman","preferred formation","preferred tactic","manager"}
    for dl in root.walk("dl"):
        label=None
        for n in dl.walk():
            if n.tag=="dt":label=clean(n.txt()).casefold().rstrip(":")
            elif n.tag=="dd" and label:
                val=n.value()
                if label in wanted and known(val):details[label].add(val)
                label=None
    for h,c in tables(root):
        if len(h)==2:
            label=clean(c[0].txt()).casefold().rstrip(":")
            value=c[1].value()
            if label in wanted and known(value):details[label].add(value)
    def val(k):
        v=details[k]
        return next(iter(v)) if len(v)==1 else None
    names={n for n in (val("name"),val("short name")) if n}
    f=fields(CLUB)
    for dst,keys in (("stadiumCapacity",("capacity",)),("kitColors",("colours","colors")),
                    ("kitPattern",("kit pattern",)),("wageBudget",("wage budget",)),
                    ("chairman",("chairman",)),("tactic",("preferred formation","preferred tactic")),
                    ("manager",("manager",))):
        values={v for key in keys for v in details[key]}
        if len(values)==1:
            v=next(iter(values))
            if dst!="stadiumCapacity" or re.fullmatch(r"[0-9][0-9, .]*",v):f[dst]=v
    rows={};staff=set();conflicts=set()
    for h,c in tables(root):
        headers=[clean(k).casefold() for k in h]
        if len(set(headers))!=len(headers) or not {"name","nation","team","age"}.issubset(headers):continue
        cells=dict(zip(headers,c))
        people={}
        for href,pid,pname,a in links(cells["name"],url,"players"):
            if known(pname):people[(pid,pname)]=(href,pid,pname,a)
        teams={ident for _,ident,_,_ in links(cells["team"],url,"clubs")}
        if len(people)!=1 or teams!={cid}:continue
        href,pid,pname,a=next(iter(people.values()))
        if not known(pname):continue
        if "job" in cells:
            if clean(cells["job"].txt()).casefold() in ("manager (first team)","head coach (first team)"):staff.add(pname)
            continue
        if not {"position","expires","loan expires"}.issubset(cells):continue
        if known(cells["loan expires"].value()) or re.search(r"\bloan\b",cells["team"].value(),re.I):continue
        p=fields(PLAYER);p.update(name=pname,club=lead["name"])
        for src,dst in (("nation","nationality"),("age","age"),("position","position"),("wage","wage"),("expires","contract")):
            if src not in cells:continue
            v=clean(cells[src].txt())
            if known(v):p[dst]=v
        assignment=cells.get("squad") or cells.get("assignment")
        if assignment and known(assignment.txt()):p["squadAssignment"]=clean(assignment.txt())
        p["verifiedTeamLink"]="yes"
        if pid in rows and rows[pid]["fields"]!=p:conflicts.add(pid)
        rows[pid]={"id":pid,"url":href,"fields":p}
    if len(staff)==1 and (not f["manager"] or f["manager"] in staff):f["manager"]=next(iter(staff))
    elif staff:f["manager"]=None
    images=set()
    for n in root.walk("img"):
        alt=norm(n.attrs.get("alt",""))
        if alt not in {norm(name)+suffix for name in names for suffix in ("","logo","logoicon","crest")}:continue
        for k in ("src","data-src"):
            raw=n.attrs.get(k,"")
            if not raw:continue
            href=u.urljoin(url,raw)
            if cid and re.search(r"(?<!\d)"+re.escape(cid)+r"(?!\d)",u.urlsplit(href).path):images.add(href)
    if len(images)==1:f["crest"]=next(iter(images))
    return {"id":cid,"name":lead["name"],"fields":f,
            "players":{r["url"]:r for pid,r in rows.items() if pid not in conflicts},
            "sourceNation":val("nation"),"sourceNames":sorted(names),
            "rosterScope":"VISIBLE_TEAM_LINKS_NOT_CERTIFIED_FIRST_TEAM"}


def club_page(root,url,lead):
    if provider(url)=="Sortitoutsi":return sort_club(root,url,lead)
    f=labels(root,CLUB)
    for k,v in lead.get("fields",{}).items():
        if k in f and not known(f[k]) and known(v):f[k]=v
    uid=page_identity(root,url,"clubs")
    for n in root.walk("img"):
        s=n.attrs.get("src","")
        if re.search(r"(?:^|/)"+re.escape(uid)+r"_club\.(?:png|webp|svg)(?:\?|$)",s):
            f["crest"]=u.urljoin(url,s);break
    text=root.txt()
    m=re.search(r"Who is .{1,100}? manager\?\s+(.{1,100}?) is listed as the first-team manager",text,re.I)
    if m and not known(f["manager"]):f["manager"]=m.group(1)
    # Suggested formation is NOT a preferred tactic.
    source=labels(root,("nationality",))
    rows=roster(root,url,lead["name"])
    return {"id":uid,"name":lead["name"],"fields":f,"players":rows,
            "catalogUrl":lead.get("catalogUrl"),"catalogFields":lead.get("fields",{}),
            "sourceNation":source.get("nationality"),"rosterScope":"VISIBLE_ROWS_NOT_CERTIFIED_COMPLETE"}

def player_page(root,url):
    p=labels(root,PLAYER)
    return {"id":page_identity(root,url,"players"),"fields":p}

class Deferred(RuntimeError):pass
class Pages:
    def __init__(self,cache,budget,refresh=False):
        self.cache=Path(cache);self.budget=budget;self.refresh=refresh;self.robot={};self.seen={};self.unavailable={}
    def get(self,url):
        if url in self.seen:return self.seen[url]
        if not safe(url,url):raise ValueError("Unapproved FM URL")
        dest=self.cache/(hashlib.sha256(url.encode()).hexdigest()+".json")
        if dest.exists() and not self.refresh:
            raw=json.loads(dest.read_text(encoding="utf-8"))
            if raw.get("url")!=url:raise ValueError("FM cache URL mismatch")
            dom=DOM(raw["html"]).root;self.seen[url]=dom;return dom
        if self.budget<=0:raise Deferred("FM page budget; resume next run")
        host=u.urlsplit(url).netloc
        if host in self.unavailable:raise Deferred(self.unavailable[host])
        if host not in self.robot:
            rp=urllib.robotparser.RobotFileParser()
            try:
                raw=fetch(request.Request("https://"+host+"/robots.txt",headers={"User-Agent":UA}),timeout=10,attempts=1,total=15)
                rp.parse(raw.decode("utf-8","replace").splitlines())
            except HostCooldown as e:
                if "known dead host:" in str(e):self.unavailable[host]=str(e)
                raise
            except urllib.error.HTTPError as e:
                if e.code!=404:
                    if e.code in (401,403,429):self.unavailable[host]=str(e)
                    raise
                rp.parse([])
            self.robot[host]=rp
        if not self.robot[host].can_fetch(UA,url):raise Deferred("robots.txt disallows automated access")
        self.budget-=1
        try:
            raw=fetch(request.Request(url,headers={"User-Agent":UA,"Accept":"text/html"}),timeout=15,attempts=1,interval=3,total=25).decode("utf-8","replace")
        except HostCooldown as e:
            if "known dead host:" in str(e):self.unavailable[host]=str(e)
            raise
        except urllib.error.HTTPError as e:
            if e.code in (401,403,429):self.unavailable[host]=str(e)
            raise
        dom=DOM(raw).root
        title=" ".join(n.txt() for n in dom.walk("title")).casefold()
        if any(x in title for x in ("just a moment","access denied","verify you are human","attention required")):
            self.unavailable[host]="Access challenge; not bypassed"
            raise Deferred(self.unavailable[host])
        if provider(url)=="Sortitoutsi" and not re.search(r"\b(?:FM\s*27|FM2027|Football Manager\s*(?:20)?27)\b",title,re.I):
            raise ValueError("Sortitoutsi FM27 edition not evidenced")
        if not title or not any(x in title for x in ("fm27","fm 27","football manager","fminside","fm blog")):
            raise ValueError("Unexpected FM page identity")
        atomic(dest,{"url":url,"html":raw});self.seen[url]=dom;return dom

def observe(cp,owners,code,url,record):
    own=cp.ensure(owners,code,{})
    snapshots=cp.ensure(own,url,{})
    cp.ensure(snapshots,digest(record),record)
    cp.save()

def checked_page(pages,cp,code,url,phase):
    from roster_storage import query_status_record
    status=cp.ensure(cp.data,"fmQueryStatus",{})
    key=hashlib.sha256((code+"|"+url+"|"+phase).encode()).hexdigest()
    try:
        dom=pages.get(url)
    except (OSError,ValueError,RuntimeError) as e:
        row={"phase":"FM "+code+" "+phase,"url":url,"status":"DEFERRED" if isinstance(e,(Deferred,HostCooldown,TimeoutError)) else "ERROR","reason":str(e)}
        cp.update(status,**{key:query_status_record(row,status.get(key))});cp.save()
        raise
    row={"phase":"FM "+code+" "+phase,"url":url,"status":"COMPLETED"}
    cp.update(status,**{key:query_status_record(row,status.get(key))});cp.save()
    return dom

def dossier_research_targets(root,refs,only=None):
    """Project explicit research-only references to existing dossier labels."""
    result=[]; dossiers={}
    for ref in refs:
        country=ref['country']
        if not isinstance(country,str) or not re.fullmatch(r'[A-Z]{3}',country):
            raise ValueError('Invalid dossier research country')
        if only is not None and country!=only:continue
        if country not in dossiers:
            path=root/'SWOS_Roster_Research/results_2627/competition_candidates'/(country+'.json')
            dossier=json.loads(path.read_text(encoding='utf-8-sig'))
            if dossier.get('country')!=country or dossier.get('world')!='2627':
                raise ValueError('Dossier research scope mismatch: '+country)
            dossiers[country]=dossier
        rows=dossiers[country]
        for key in ref['keys']:
            if not isinstance(key,str) or not isinstance(rows,dict):
                raise ValueError('Invalid dossier research section: '+country)
            rows=rows[key]
        shape=ref['shape']
        if shape=='label-object':
            if (not isinstance(rows,dict) or not all(isinstance(rows.get(k),str) and rows[k].strip() for k in ('name','city'))
                    or not isinstance(rows.get('sources'),list) or not rows['sources']):
                raise ValueError('Invalid documented research identity: '+country)
            rows=[rows['name']+' ('+rows['city']+')']
            shape='labels'
        if shape=='grouped-labels':
            if not isinstance(rows,dict) or not all(isinstance(v,list) for v in rows.values()):
                raise ValueError('Invalid grouped research labels: '+country)
            rows=[name for group in rows.values() for name in group]
        if not isinstance(rows,list):raise ValueError('Invalid dossier research list: '+country)
        names=[]
        for row in rows:
            if shape in ('labels','grouped-labels'):
                name=row
            elif shape=='first-column' and isinstance(row,list) and row:
                name=row[0]
            elif shape=='label-region' and isinstance(row,list) and len(row)==2 and all(isinstance(v,str) and v.strip() for v in row):
                name=row[0]+' ('+row[1]+')'
            else:raise ValueError('Invalid dossier research row: '+country)
            if not isinstance(name,str) or not name.strip():
                raise ValueError('Invalid dossier research label: '+country)
            names.append(name)
        if len(names)!=ref['count'] or len({norm(name) for name in names})!=len(names):
            raise ValueError('Dossier research count/identity mismatch: '+country+' '+ref['group'])
        # A nominal target is itself a collected fact. Retain the exact source
        # pointer; a provider UID or native identity is a separate binding.
        result.extend({'country':country,'name':name,'group':ref['group'],
                       'researchRef':{'file':'SWOS_Roster_Research/results_2627/competition_candidates/'+country+'.json',
                                      'path':list(ref['keys']),'shape':ref['shape'],'name':name,
                                      'scope':'NOMINAL_RESEARCH_TARGET'}} for name in names)
    return result


def approved_research_targets(root,only=None):
    path=root/"docs/competition_research/ROSTER_RESEARCH_TARGETS.json"
    if not path.exists():return {},[]
    doc=json.loads(path.read_text(encoding="utf-8-sig"))
    if doc.get("schema")!=1 or doc.get("world")!="2627" or doc.get("scope")!="RESEARCH_ONLY_NO_NATIVE_BINDING":
        raise ValueError("Invalid research-only target catalogue")
    files={}
    for row in doc["nativeFiles"]:
        number=row["number"]
        if not isinstance(number,int) or not re.fullmatch(r"[A-Z]{3}",row["country"]) or not re.fullmatch(r"[A-Z0-9_]+[.]json",row["file"]) or number in files:
            raise ValueError("Invalid research native file mapping")
        files[number]=row
    candidates=doc["candidates"]+dossier_research_targets(root,doc.get("candidateSources",[]),only)
    keys=set()
    for row in candidates:
        key=(row["country"],norm(row["name"]))
        if not re.fullmatch(r"[A-Z]{3}",key[0]) or not key[1] or key in keys or not known(row.get("group")):
            raise ValueError("Invalid or duplicate research candidate")
        keys.add(key)
    return files,candidates

def apply_bookmark_aliases(root,countries,only=None):
    """Reviewed source names for existing targets; no native identity assignment."""
    path=root/'docs/competition_research/ROSTER_RESEARCH_TARGETS.json'
    if not path.is_file():return
    rows=json.loads(path.read_text(encoding='utf-8-sig')).get('bookmarkAliases',[])
    labels=set();uids=set()
    for row in rows:
        code=row['country'];label=row['targetName'];cid=row['sourceId'];names=row['sourceNames']
        if only is not None and code!=only:continue
        if (code not in countries or not isinstance(label,str) or not label.strip() or
            not isinstance(cid,str) or not cid.isdigit() or not isinstance(names,list) or not names or
            not all(isinstance(n,str) and n.strip() for n in names) or not known(row.get('evidence'))):
            raise ValueError('Invalid bookmark alias')
        key=(code,norm(label));uk=(code,cid)
        if key in labels or uk in uids:raise ValueError('Duplicate bookmark alias')
        labels.add(key);uids.add(uk)
        matches=[t for t in countries[code]['targets'].values() if norm(t['name'])==key[1]]
        if len(matches)>1:raise ValueError('Ambiguous bookmark target '+label)
        if matches:matches[0]['bookmarkAlias']={'sourceId':cid,'sourceNames':names}


def plan(root,out,national,index,only=None):
    from native_roster_scope import national_scope
    manifest=root/"data_json/worlds/2627/competitions/team_files.json"
    _,associations=national_scope(national,json.loads(manifest.read_text(encoding="utf-8-sig")) if manifest.is_file() else {})
    byfile=defaultdict(set,associations)
    research_files,research_candidates=approved_research_targets(root,only)
    countries={n["fifa"]:{"name":n["source"]["name"],"targets":{}} for n in national}
    for matches in index.values():
        for v in matches.values():
            if not v.get("uuid") or v["file"].startswith("GUESTS_"):continue
            codes=byfile[v["country"]]
            research_file=research_files.get(v["country"])
            if research_file:
                if v["file"]!=research_file["file"] or (codes and codes!={research_file["country"]}):
                    raise ValueError("Conflicting research native file identity")
                codes={research_file["country"]}
            if len(codes)!=1:continue
            code=next(iter(codes))
            if code in countries:
                target={"name":v["name"],"players":sorted(v["players"]),"testSlots":v.get("test_slots",0)}
                if "occupied_slots" in v:
                    target.update(occupiedSlots=v["occupied_slots"],realSlots=v["real_slots"],
                                  exactTestSlots=v["exact_test_slots"],freeSlots=max(0,30-v["occupied_slots"]),
                                  missingRealSlots=max(0,30-v["real_slots"]))
                countries[code]["targets"]["native:"+v["uuid"]]=target
                if research_file:countries[code]["targets"]["native:"+v["uuid"]]["researchPriority"]=0
    pool=root/"data_json/worlds/2627/competitions/bottom_pools.json"
    if pool.exists():
        for r in json.loads(pool.read_text(encoding="utf-8-sig")).get("clubs",[]):
            if r.get("administrative_test") or not r.get("key") or not r.get("name"):continue
            codes=byfile[r.get("country")]
            if len(codes)==1:
                code=next(iter(codes))
                if code in countries:countries[code]["targets"]["pool:"+str(r["key"])]={"name":r["name"],"players":[],"testSlots":r.get("roster",{}).get("base_slots",0)}
    for path in sorted((out/"import_candidates/clubs").glob("*.json")):
        d=json.loads(path.read_text(encoding="utf-8-sig"));code=d.get("country")
        if code not in countries:continue
        for c in d.get("clubs",[]):
            if not c.get("name") or not c.get("sourceId"):continue
            key="candidate:"+str(c.get("source",""))+":"+str(c["sourceId"])
            countries[code]["targets"][key]={"name":c["name"],"players":sorted(norm(p["name"]) for p in c.get("players",[]) if p.get("name")),"testSlots":0}
    for row in research_candidates:
        code=row["country"]
        if code not in countries:raise ValueError("Unknown approved research country "+code)
        targets=countries[code]["targets"]
        key=norm(row["name"])
        # A raw candidate is evidence, not the approved expansion target.
        matches=[t for k,t in targets.items() if not k.startswith('candidate:') and norm(t["name"])==key]
        if matches:
            for t in matches:
                t["researchPriority"]=0
                if row.get('researchRef'):
                    t.setdefault('researchRefs',[]).append(row['researchRef'])
            continue
        targets["research:"+key]={"name":row["name"],"players":[],"testSlots":0,
                                 "researchPriority":0,"researchGroup":row["group"],
                                 "researchRefs":[row['researchRef']] if row.get('researchRef') else []}
    apply_bookmark_aliases(root,countries,only)
    return countries

def matrix(code,target,observed):
    # Source pages and target records are separate denominators; never silently merge.
    byclub=defaultdict(list);byplayer=defaultdict(list)
    for url,snaps in observed.items():
        rows=list(snaps.values())
        if entity(url,"clubs"):
            for r in rows:byclub[(provider(url),entity(url,"clubs"))].append(r)
        elif entity(url,"players"):
            for r in rows:byplayer[(provider(url),entity(url,"players"))].append(r)
    def counts(groups,keys):
        result={}
        for k in keys:
            good=review=0
            for group in groups:
                vals={r["fields"].get(k) for r in group if known(r.get("fields",{}).get(k))}
                good+=len(vals)==1;review+=len(vals)>1
            result[k]={"present":good,"missing":len(groups)-good-review,"review":review}
        return result
    playergroups=defaultdict(list);byname=defaultdict(set);names_byclub=defaultdict(lambda:defaultdict(set))
    for clubkey,group in byclub.items():
        for r in group:
            byname[norm(r.get("name",""))].add(clubkey)
            for url,row in r.get("players",{}).items():
                pk=(provider(url),entity(url,"players"))
                playergroups[(clubkey,pk)].append(row)
                names_byclub[clubkey][norm(row["fields"].get("name",""))].add(pk)
    for (clubkey,pk),group in playergroups.items():group.extend(byplayer.get(pk,[]))
    matches=target_players=player_matches=0;target_club_groups=[];target_player_groups=[]
    for t in target["targets"].values():
        candidates=byname[norm(t["name"])]
        target_players+=len(t["players"])
        if len(candidates)==1:
            matches+=1;clubkey=next(iter(candidates))
            target_club_groups.append(byclub[clubkey])
            for p in t["players"]:
                match=names_byclub[clubkey][p]
                if len(match)==1:
                    player_matches+=1
                    target_player_groups.append(playergroups[(clubkey,next(iter(match)))])
                else:target_player_groups.append([])
        else:
            target_club_groups.append([])
            target_player_groups.extend([] for _ in t["players"])
    return {"country":code,"targetRecords":len(target["targets"]),"uniqueNameLeads":matches,
            "targetWithoutUniqueNameLead":len(target["targets"])-matches,
            "targetPlayerNameGroups":target_players,"targetPlayerNameLeads":player_matches,
            "targetTestSlots":sum(t.get("testSlots",0) for t in target["targets"].values()),
            "sourceClubs":len(byclub),"sourcePlayers":len(playergroups),
            "clubFields":counts(list(byclub.values()),CLUB),"playerFields":counts(list(playergroups.values()),PLAYER),
            "targetClubFields":counts(target_club_groups,CLUB),"targetPlayerFields":counts(target_player_groups,PLAYER)}
def show(m):
    report("FM "+m["country"],"COVERAGE",f"target records {m['targetRecords']}; unique name leads {m['uniqueNameLeads']}; source club pages {m['sourceClubs']}; source player rows {m['sourcePlayers']}")
    print(f"FM {m['country']} target player name groups {m['targetPlayerNameGroups']}; unique name leads {m['targetPlayerNameLeads']}; TEST slots {m['targetTestSlots']}",flush=True)
    for kind in ("clubFields","playerFields","targetClubFields","targetPlayerFields"):
        print(kind+" "+", ".join(f"{k}={v['present']} known/{v['missing']} missing/{v['review']} review" for k,v in m[kind].items()),flush=True)

def acquire(root,out,national,index,cp,only=None,budget=150,refresh=False,report_only=False,seeds=None):
    countries=plan(root,out,national,index)
    if only and only not in countries:raise ValueError("Unknown FIFA country "+only)
    owners=cp.data.get("fmResearch",{})
    if not report_only:owners=cp.ensure(cp.data,"fmResearch",{})
    chosen=[c for c in sorted(countries) if not only or c==only]
    pages=Pages(out/"sources/fm27",budget,refresh)
    roots=defaultdict(list)
    if not report_only:
        indexes=list(INDEXES);index_seen=set()
        while indexes:
            url=indexes.pop(0)
            if url in index_seen:continue
            index_seen.add(url)
            try:
                d=checked_page(pages,cp,"ALL",url,"nation index");rows=catalog(d,url,"nations")
                indexes.extend(v for v in page_next(d,url) if v not in index_seen)
                for href,row in rows.items():
                    for c in chosen:
                        if norm(row["name"])==norm(countries[c]["name"]):roots[c].append(href)
            except StorageFailure:raise
            except (OSError,ValueError,RuntimeError) as e:report("FM index","DEFERRED",str(e))
        if seeds:
            raw=json.loads(Path(seeds).read_text(encoding="utf-8-sig"))
            for code,urls in raw.items():
                if code in chosen:
                    for url in urls:
                        if not safe(url,url) or not entity(url,"nations"):raise ValueError("FM seed must be explicit FM27 nation page")
                        roots[code].append(url)
    for c in chosen:
        target=countries[c]
        if not report_only:
            names={norm(t["name"]) for t in target["targets"].values()}
            queue=list(dict.fromkeys(roots[c]));seen=set();leads={}
            if not queue:report("FM "+c,"NOT SEARCHED","No scoped FM27 nation link resolved")
            while queue:
                url=queue.pop(0)
                if url in seen:continue
                seen.add(url)
                try:
                    d=checked_page(pages,cp,c,url,"catalogue")
                    for href,row in catalog(d,url,"clubs").items():
                        if norm(row["name"]) in names:leads[href]=row
                    queue.extend(v for v in country_subpages(d,url) if v not in seen)
                    queue.extend(v for v in page_next(d,url) if v not in seen)
                except StorageFailure:raise
                except (OSError,ValueError,RuntimeError) as e:report("FM "+c+" catalogue","DEFERRED",str(e))
            for url,lead in sorted(leads.items()):
                queue=[url];visited=set();player_links={}
                while queue:
                    page=queue.pop(0)
                    if page in visited:continue
                    visited.add(page)
                    try:
                        d=checked_page(pages,cp,c,page,"club detail")
                        record=club_page(d,page,lead)
                    except StorageFailure:raise
                    except (OSError,ValueError,RuntimeError) as e:
                        report("FM "+c+" "+lead["name"],"DEFERRED",str(e));continue
                    record.update(url=page,provider=provider(page),edition="FM27",scope="FM_SOURCE_CANDIDATE_NOT_JULY1")
                    observe(cp,owners,c,page,record)
                    report("FM "+c+" "+lead["name"],"FOUND",f"{len(record['players'])} visible roster rows; missing {','.join(missing(record['fields'],CLUB))}")
                    queue.extend(v for v in club_subpages(d,page) if v not in visited)
                    for href,row in record["players"].items():
                        if missing(row["fields"],PLAYER):player_links[href]=row
                for href,row in player_links.items():
                    try:p=player_page(checked_page(pages,cp,c,href,"player detail"),href)
                    except StorageFailure:raise
                    except (OSError,ValueError,RuntimeError) as e:
                        report("FM player "+row["id"],"DEFERRED",str(e));continue
                    p.update(url=href,provider=provider(href),edition="FM27",scope="FM_SOURCE_CANDIDATE_NOT_JULY1")
                    observe(cp,owners,c,href,p)
        show(matrix(c,target,owners.get(c,{})))
    if not report_only:cp.save(force=True)

def selftest():
    from tempfile import TemporaryDirectory
    with TemporaryDirectory() as td:
        root=Path(td)
        folder=root/'SWOS_Roster_Research/results_2627/competition_candidates'
        folder.mkdir(parents=True)
        dossier={'country':'PAR','world':'2627','table':[['One',1],['Two',2]],
                 'groups':{'A':['Three']},'pairs':[['Four','North'],['Four','South']]}
        (folder/'PAR.json').write_text(json.dumps(dossier),encoding='utf-8')
        refs=[{'country':'PAR','keys':[key],'shape':shape,'count':count,'group':'G'}
              for key,shape,count in (('table','first-column',2),('groups','grouped-labels',1),('pairs','label-region',2))]
        assert [x['name'] for x in dossier_research_targets(root,refs,'PAR')]==['One','Two','Three','Four (North)','Four (South)']
        assert dossier_research_targets(root,refs,'ITA')==[]
        try:dossier_research_targets(root,[dict(refs[0],count=3)])
        except ValueError:pass
        else:raise AssertionError('Changed dossier cardinality accepted')
        registry=root/'docs/competition_research/ROSTER_RESEARCH_TARGETS.json'
        registry.parent.mkdir(parents=True)
        alias={'country':'PAR','targetName':'One','sourceId':'42','sourceNames':['Short One'],'evidence':'fixture'}
        registry.write_text(json.dumps({'bookmarkAliases':[alias]}),encoding='utf-8')
        countries={'PAR':{'targets':{'a':{'name':'One'},'b':{'name':'Two'}}}}
        apply_bookmark_aliases(root,countries,'PAR')
        assert countries['PAR']['targets']['a']['bookmarkAlias']=={'sourceId':'42','sourceNames':['Short One']}
        assert 'bookmarkAlias' not in countries['PAR']['targets']['b']
        registry.write_text(json.dumps({'bookmarkAliases':[alias,dict(alias,targetName='Two')]}),encoding='utf-8')
        try:apply_bookmark_aliases(root,countries,'PAR')
        except ValueError:pass
        else:raise AssertionError('Duplicate source UID alias accepted')
        (folder/'PAR.json').write_text(json.dumps(dict(dossier,world='9697')),encoding='utf-8')
        try:dossier_research_targets(root,refs)
        except ValueError:pass
        else:raise AssertionError('Foreign world dossier accepted')
    url="https://fminside.net/clubs/9-fm-27/123-palm"
    html='<title>Palm FM27</title><img src="/123_club.png"><dl><dt>Training facilities</dt><dd>Basic · 25</dd><dt>Transfer budget</dt><dd>0</dd></dl><p>Recommended formation: 4-2-3-1</p><table><tr><th>CA / PA</th><th>Player</th><th>Positions</th><th>Age</th><th>Contract</th><th>Wage</th><th>Value</th><th>Status</th></tr><tr><td>29 <img src="atom.svg"></td><th><a href="/players/9-fm-27/456-low">Brendan Low<br>Australia · First team</a></th><td>DL</td><td>25</td><td>Sept 2026</td><td>0 pw</td><td>Unknown</td><td>Available</td></tr></table>'
    d=DOM(html).root;r=club_page(d,url,{"name":"Palm","fields":{}})
    assert r["fields"]["training"]=="Basic · 25" and r["fields"]["transferBudget"]=="0"
    assert r["fields"]["tactic"] is None and r["fields"]["crest"].endswith("123_club.png")
    p=next(iter(r["players"].values()))["fields"]
    assert p["ca"]=="29" and p["pa"] is None and p["nationality"]=="Australia"
    assert known(p["wage"]) and not known(p["value"])
    assert entity("https://fminside.net/clubs/7-fm-26/123-palm","clubs") is None
    assert safe(url,"https://other.invalid/clubs/123") is None
    assert len(CLUB)==17 and len(PLAYER)==10
    assert p["squadAssignment"]=="First team"
    assert labels(DOM("<dl><dt>Stadium capacity</dt><dd>12,500</dd></dl>").root,CLUB)["stadiumCapacity"]=="12,500"
    more=DOM('<a href="?tab=squad">Squad</a><a href="/clubs/9-fm-27/999-other">Other club</a>').root
    assert list(club_subpages(more,url))==[url+"?tab=squad"]
    cat=DOM('<a href="?page=2">2</a><a href="?page=2&amp;nationUid=12">Other</a>').root
    assert list(page_next(cat,"https://www.footballmanagerblog.org/database/fm27/nations/106"))==["https://www.footballmanagerblog.org/database/fm27/nations/106?page=2"]
    su=SORT+SORT_PREFIX+"team/123/palm"
    assert entity(su,"clubs")=="123" and provider(su)=="Sortitoutsi"
    assert entity(su.replace("2027","2026"),"clubs") is None
    team='<a href="'+su+'">Palm</a>'
    person=lambda pid:'<a href="'+SORT_PREFIX+'person/'+str(pid)+'/person">Player '+str(pid)+'</a>'
    html='<dl><dt>Name</dt><dd>Palm</dd><dt>Nation</dt><dd>Cambodia</dd><dt>Capacity</dt><dd>5,000</dd><dt>Wage budget</dt><dd>£0</dd></dl>'
    html+='<table><tr><th>Name</th><th>Nation</th><th>Team</th><th>Age</th><th>Position</th><th>Expires</th><th>Loan Expires</th><th>CA</th></tr>'
    for pid,club,loan in ((456,team,""),(457,team,"2027"),(458,team.replace("/123/","/999/"),"")):
        html+='<tr><td>'+person(pid)+'</td><td>Cambodia</td><td>'+club+'</td><td>25</td><td>ST</td><td>2027</td><td>'+loan+'</td><td>99</td></tr>'
    html+='</table>'
    sr=sort_club(DOM(html).root,su,{"name":"Palm"})
    assert sr["fields"]["stadiumCapacity"]=="5,000" and sr["fields"]["wageBudget"]=="£0"
    assert sr["sourceNation"]=="Cambodia" and {p["id"] for p in sr["players"].values()}=={"456"}
    sp=next(iter(sr["players"].values()))["fields"]
    assert sp["ca"] is None and sp["verifiedTeamLink"]=="yes" and not sp.get("squadAssignment")
    record=dict(r,url=url,provider="FMInside")
    m=matrix("CAM",{"targets":{"x":{"name":"Palm","players":["brendanlow"],"testSlots":0}}},{url:{"hash":record}})
    assert m["sourceClubs"]==1 and m["sourcePlayers"]==1 and m["targetPlayerNameLeads"]==1
    assert m["clubFields"]["training"]["present"]==1 and m["playerFields"]["pa"]["missing"]==1
    assert m["targetClubFields"]["training"]["present"]==1 and m["targetPlayerFields"]["pa"]["missing"]==1
    from roster_storage import Store,load_snapshot
    with TemporaryDirectory() as tmp:
        path=Path(tmp)/"candidates.json";db=Path(tmp)/"work.sqlite"
        seed={"targets":[],"existing_club_gaps":{}}
        atomic(path,seed)
        store=Store(path,db)
        data=dict(seed,fmResearch={"CAM":{url:{"hash":record}}})
        try:
            assert store.save(data)
            assert store.publish()
            assert load_snapshot(path)==data and store.load()==data
            assert not store.save(data)
            assert not store.publish(semantic_only=True)
        finally:store.close()
        store=Store(path,db)
        try:assert store.load()==data
        finally:store.close()

