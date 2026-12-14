"""Original crest images and independent coach evidence, no native binding."""
import hashlib
import importlib.util
import os
import re
import struct
import tempfile
import urllib.parse as u
import urllib.request as request
import urllib.error
import urllib.robotparser
import zlib
from pathlib import Path

UA="SWOS-Expanded-Roster-Research"
MAX_IMAGE=4*1024*1024


def image_url(url,base="https://efem.club"):
    if not isinstance(url,str) or not url.strip():return None
    try:
        x=u.urlsplit(u.urljoin(base,url))
        # Next's public image wrapper may explicitly name an original URL.
        if x.hostname in ("efem.club","www.efem.club") and x.path=="/_next/image":
            values=u.parse_qs(x.query).get("url",[])
            if len(values)!=1 or values[0]==url:return None
            x=u.urlsplit(u.urljoin(base,values[0]))
        host=x.hostname or ""
        if x.scheme!="https" or x.username or x.password or x.port not in (None,443):return None
        if host not in ("efem.club","www.efem.club","fminside.net","www.fminside.net","img.fminside.net",
                        "footballmanagerblog.org","www.footballmanagerblog.org",
                        "sortitoutsi.net","www.sortitoutsi.net","sortitoutsi.b-cdn.net") and not host.endswith(".efem.club"):return None
        if re.search(r"(?:^|/)api(?:/|$)",u.unquote(x.path),re.I) or x.path=="/_next/image":return None
        if re.search(r"(?:^|[/_.-])(?:placeholder|default|no[-_]?logo|generic)(?:[/_.-]|$)",u.unquote(x.path),re.I):return None
        return u.urlunsplit((x.scheme,x.netloc,x.path,x.query,""))
    except ValueError:return None


def image_format(raw,mime):
    """Bounded raster integrity check; do not render SVG or HTML as a crest."""
    if len(raw)<24 or len(raw)>MAX_IMAGE:return None
    mime=mime.split(";",1)[0].strip().lower()
    if raw.startswith(b"\x89PNG\r\n\x1a\n") and mime in ("image/png","application/octet-stream"):
        p=8;first=True;data=False
        while p+12<=len(raw):
            n=int.from_bytes(raw[p:p+4],"big");tag=raw[p+4:p+8];end=p+12+n
            if end>len(raw):return None
            chunk=raw[p+8:p+8+n]
            if zlib.crc32(tag+chunk)&0xffffffff!=int.from_bytes(raw[end-4:end],"big"):return None
            if first:
                if tag!=b"IHDR" or n!=13:return None
                w,h=struct.unpack(">II",chunk[:8])
                if not (0<w<=8192 and 0<h<=8192):return None
                first=False
            if tag==b"IDAT":data=True
            if tag==b"IEND":return "png" if n==0 and data and end==len(raw) else None
            p=end
    if mime in ("image/jpeg","image/jpg","application/octet-stream") and raw.startswith(b"\xff\xd8\xff") and raw.endswith(b"\xff\xd9"):
        return "jpg"
    if mime in ("image/webp","application/octet-stream") and raw[:4]==b"RIFF" and raw[8:12]==b"WEBP":
        if int.from_bytes(raw[4:8],"little")+8==len(raw) and raw[12:16] in (b"VP8 ",b"VP8L",b"VP8X"):return "webp"
    return None


def stored_crest(out,relative,digest,code=None,cid=None,*,_folder='crests'):
    if not isinstance(relative,str) or not isinstance(digest,str) or not re.fullmatch(r"[a-f0-9]{64}",digest):return False
    if not re.fullmatch(re.escape(_folder)+r"/[A-Z0-9]{3}/[0-9]+/[a-f0-9]{64}\.(png|jpg|webp)",relative):return False
    if Path(relative).stem!=digest:return False
    parts=Path(relative).parts
    if code is not None and parts[1]!=code:return False
    if cid is not None and parts[2]!=str(cid):return False
    try:
        p=(Path(out)/relative).resolve()
        if not p.is_relative_to(Path(out).resolve()) or p.stat().st_size>MAX_IMAGE:return False
        raw=p.read_bytes()
        return hashlib.sha256(raw).hexdigest()==digest and image_format(raw,"application/octet-stream")==p.suffix[1:]
    except OSError:return False


def stored_competition_crest(out,relative,digest,code=None,cid=None):
    """Separate source-identity namespace for competition raster files."""
    return stored_crest(out,relative,digest,code,cid,_folder='competition_crests')


class CrestDownloader:
    def __init__(self):
        self.robots={}

    def permitted(self,url):
        url=image_url(url)
        if not url:return False
        parts=u.urlsplit(url);host=parts.netloc
        if host not in self.robots:
            rp=urllib.robotparser.RobotFileParser()
            try:
                # A robots redirect is not followed to an unapproved host.
                class NoRedirect(request.HTTPRedirectHandler):
                    def redirect_request(self,*args,**kwargs):return None
                opener=request.build_opener(NoRedirect)
                with opener.open(request.Request("https://"+host+"/robots.txt",headers={"User-Agent":UA}),timeout=10) as res:
                    rp.parse(res.read(512*1024).decode("utf-8","replace").splitlines())
            except urllib.error.HTTPError as e:
                if e.code!=404:raise
                rp.parse([])
            self.robots[host]=rp
        return self.robots[host].can_fetch(UA,url)

    def download(self,out,code,cid,url):
        if not re.fullmatch(r"[A-Z0-9]{3}",code) or not str(cid).isdigit():raise ValueError("Invalid crest owner")
        url=image_url(url)
        if not url or not self.permitted(url):raise ValueError("Crest URL absent or disallowed")
        self_outer=self
        class Redirect(request.HTTPRedirectHandler):
            def redirect_request(self,req,fp,code,msg,headers,newurl):
                safe=image_url(newurl,req.full_url)
                if not safe or not self_outer.permitted(safe):raise ValueError("Crest redirect disallowed")
                return super().redirect_request(req,fp,code,msg,headers,safe)
        with request.build_opener(Redirect).open(request.Request(url,headers={"User-Agent":UA,"Accept":"image/png,image/jpeg,image/webp"}),timeout=15) as res:
            raw=res.read(MAX_IMAGE+1)
            ext=image_format(raw,res.headers.get("Content-Type",""))
        if ext is None:raise ValueError("Crest is not a supported intact raster image")
        digest=hashlib.sha256(raw).hexdigest()
        relative="crests/"+code+"/"+str(cid)+"/"+digest+"."+ext
        target=Path(out)/relative
        if target.exists():
            if not stored_crest(out,relative,digest,code,cid):raise ValueError("Existing crest differs; preserve it")
        else:
            target.parent.mkdir(parents=True,exist_ok=True)
            with tempfile.NamedTemporaryFile(dir=target.parent,prefix=".crest-",delete=False) as f:
                tmp=Path(f.name);f.write(raw);f.flush();os.fsync(f.fileno())
            try:
                # Link-free replace only a new content-addressed path; retain any valid existing bytes.
                if target.exists():
                    if not stored_crest(out,relative,digest,code,cid):raise ValueError("Existing crest differs; preserve it")
                else:os.replace(tmp,target)
            finally:
                if tmp.exists():tmp.unlink()
        return relative,digest


def coach_module(root):
    path=Path(root)/"tools/data_compiler/coaches.py"
    spec=importlib.util.spec_from_file_location("swos_research_coaches",path)
    mod=importlib.util.module_from_spec(spec);spec.loader.exec_module(mod)
    return mod


def save_coach(root,code,cid,club,manager,staff_id,url,source,known_club_keys=(),birth=None):
    """Use the existing separate coach writer; source-only evidence is not a native assignment."""
    if not isinstance(manager,str) or not manager.strip() or not str(cid).isdigit():raise ValueError("Missing manager identity")
    mod=coach_module(root)
    path=Path(root)/"data_json/coaches/2627.json"
    previous=path.read_bytes() if path.exists() else None
    db=mod.load("2627",path)
    if source=="EFEM" and str(staff_id).isdigit():
        ref="EFEM:27.0.0:staff:"+str(staff_id)
    else:
        ref=source+":27:club:"+str(cid)+":manager:"+mod.norm(manager)
    club_ref="2627:"+code+":EFEM:"+str(cid)
    src={"url":url,"ref":ref,"clubRef":club_ref,"note":"provider manager observation; no native assignment"}
    named=[r for r in db["coaches"] if any(x.get("ref")==ref for x in r["name"].get("sources",[]) if isinstance(x,dict))]
    if len(named)>1 or (named and mod.norm(named[0]["name"]["full"])!=mod.norm(manager)):
        raise ValueError("Ambiguous existing manager source identity")
    rec=named[0] if named else None
    if not rec:
        # A known existing native/draft association is corroboration only; never bind a new coach to it.
        same=[r for r in db["coaches"] if mod.norm(r["name"]["full"])==mod.norm(manager)
              and (any(x.get("clubRef")==club_ref for x in r["name"].get("sources",[]) if isinstance(x,dict))
                   or r["current"].get("club") in known_club_keys)]
        if len(same)>1:raise ValueError("Ambiguous manager at this club")
        if same:rec=same[0]
    if birth and not re.fullmatch(r"(?:19|20)\d{2}-\d{2}-\d{2}",birth):birth=None
    if rec and birth and rec["birth"].get("date") not in (None,birth):raise ValueError("Manager birth conflict")
    if not rec:
        rec,created=mod.ensure(db,manager,birth)
        if created:rec["name"]["state"]="P"
    if src not in rec["name"]["sources"]:rec["name"]["sources"].append(src)
    if birth and rec["birth"].get("date")==birth and not rec["birth"].get("sources"):
        rec["birth"].update(state="P",sources=[src])
    matches=[p for p in rec["career"] if p.get("role")=="head coach"
             and any(isinstance(x,dict) and x.get("clubRef")==club_ref for x in p.get("sources",[]))]
    if len(matches)>1:raise ValueError("Ambiguous manager career observation")
    if matches:
        if src not in matches[0]["sources"]:matches[0]["sources"].append(src)
    else:
        rec["career"].append({"club":club,"clubKey":None,"from":None,"to":None,"role":"head coach","sources":[src]})
    mod.validate(db,"2627")
    if (path.read_bytes() if path.exists() else None)!=previous:
        raise ValueError("Coach database changed during research; retry without overwriting")
    mod.save(db,path)
    return rec["id"]


def selftest():
    from tempfile import TemporaryDirectory
    # Valid 1x1 synthetic PNG, not a club crest.
    def chunk(tag,data):
        return struct.pack(">I",len(data))+tag+data+struct.pack(">I",zlib.crc32(tag+data)&0xffffffff)
    png=b"\x89PNG\r\n\x1a\n"+chunk(b"IHDR",struct.pack(">IIBBBBB",1,1,8,2,0,0,0))+chunk(b"IDAT",zlib.compress(b"\0\0\0\0"))+chunk(b"IEND",b"")
    assert image_format(png,"image/png")=="png"
    assert image_format(png[:-1],"image/png") is None
    assert image_format(png,"text/html") is None
    assert image_url("https://img.fminside.net/logos/2027.00/Clubs/Normal/42_club.png")
    assert image_url("https://evil.example/42.png") is None
    assert image_url("https://efem.club/api/42.png") is None
    assert image_url("https://efem.club/images/default-club.png") is None
    with TemporaryDirectory() as td:
        digest=hashlib.sha256(png).hexdigest();rel="crests/ALB/42/"+digest+".png"
        p=Path(td)/rel;p.parent.mkdir(parents=True);p.write_bytes(png)
        assert stored_crest(td,rel,digest)
        assert stored_crest(td,rel,digest,"ALB","42")
        assert not stored_crest(td,rel,digest,"ITA","42")
        assert not stored_crest(td,rel,digest,"ALB","43")
        garbage=b"not a raster image"*3
        badhash=hashlib.sha256(garbage).hexdigest();badrel="crests/ALB/42/"+badhash+".png"
        (Path(td)/badrel).write_bytes(garbage)
        assert not stored_crest(td,badrel,badhash,"ALB","42")
        p.write_bytes(b"corrupt")
        assert not stored_crest(td,rel,digest)
        assert not stored_crest(td,"../"+rel,digest)
