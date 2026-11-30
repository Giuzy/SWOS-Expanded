"""Additive biographical observations; no inference of sporting nationality."""
import re
from datetime import date, datetime
from urllib.parse import quote

def merge_profiles(*lists):
    out=[]
    for rows in lists:
        for row in rows or []:
            if isinstance(row,dict) and row not in out:out.append(row)
    return out

def dob(raw):
    if not isinstance(raw,str):return None
    raw=raw.strip()
    if re.fullmatch(r"\d{4}-\d{2}-\d{2}(?:T00:00:00Z)?",raw):
        try:d=date.fromisoformat(raw[:10])
        except ValueError:return None
    else:
        raw=re.sub(r"\s*\(\d{1,2}\)\s*$","",raw)
        d=None
        for fmt in ("%b %d, %Y","%B %d, %Y","%d/%m/%Y","%d.%m.%Y","%d %b %Y"):
            try:d=datetime.strptime(raw,fmt).date();break
            except ValueError:pass
        if d is None:return None
    return d.isoformat() if 1850<=d.year<=date.today().year and d<=date.today() else None

def age_at(birth, cutoff):
    b=date.fromisoformat(birth);c=date.fromisoformat(cutoff)
    return c.year-b.year-((c.month,c.day)<(b.month,b.day)) if b<=c else None

def evidence(kind,value,source,url,**fields):
    if not isinstance(value,str) or not value.strip():return []
    return [dict(kind=kind,value=value.strip(),source=source,evidence=url,**fields)]

def tm_profile(cells,headers):
    out=[]
    for cell,header in zip(cells,headers):
        if header in ("age","dateofbirth","dateofbirthage"):
            raw=cell.text();birth=dob(raw)
            if birth:out+=evidence("birthDate",birth,"Transfermarkt",None,raw=raw)
            else:
                m=re.fullmatch(r"\s*(\d{1,2})\s*",raw)
                if m and 10<=int(m[1])<=80:out+=evidence("reportedAge",m[1],"Transfermarkt",None,raw=raw,scope="PAGE_AGE_DATE_UNVERIFIED")
        elif header in ("nationality","nat"):
            flags=[x.attrs.get("title","").strip() for x in cell.all("img") if x.attrs.get("title","").strip()]
            for nation in dict.fromkeys(flags or ([cell.text()] if cell.text().strip() not in ("","-","—") else [])):
                out+=evidence("nationality",nation,"Transfermarkt",None,scope="SOURCE_NATIONALITY")
    return merge_profiles(out)

def wd_profile(row):
    out=[];url=row.get("player")
    try:precision=int(row.get("birthPrecision",0))
    except (ValueError,TypeError):precision=0
    birth=dob(row.get("birth"))
    if birth and precision>=11:out+=evidence("birthDate",birth,"Wikidata",url,precision=precision)
    elif birth and precision in (9,10):out+=evidence("birthYear" if precision==9 else "birthMonth",birth[:4 if precision==9 else 7],"Wikidata",url,precision=precision)
    if row.get("citizenship") and row.get("citizenshipLabel"):
        out+=evidence("citizenship",row["citizenshipLabel"],"Wikidata",url,countryId=row["citizenship"],scope="CITIZENSHIP_NOT_SPORTING_NATIONALITY")
    return out

def missing(row):
    kinds={x.get("kind") for x in row.get("profileObservations",[]) if x.get("value")}
    return "birthDate" not in kinds or not kinds.intersection(("nationality","citizenship"))

def projection(rows,cutoff):
    births=sorted({x["value"] for x in rows if x.get("kind")=="birthDate" and dob(x.get("value"))==x["value"]})
    national=sorted({x["value"] for x in rows if x.get("kind")=="nationality" and x.get("value")})
    citizens=sorted({x["value"] for x in rows if x.get("kind")=="citizenship" and x.get("value")})
    birth=births[0] if len(births)==1 else None
    return dict(birthDate=birth,ageAtCutoff=age_at(birth,cutoff) if birth else None,ageCutoff=cutoff,
                birthStatus="CONFLICT_REVIEW" if len(births)>1 else "CANDIDATE" if birth else "UNKNOWN",
                nationalityCandidates=national,citizenshipCandidates=citizens)

def wiki_id(title):
    if not isinstance(title,str) or not title.strip() or ":" in title or "#" in title:return None
    return "https://en.wikipedia.org/wiki/"+quote(title.strip().replace(" ","_"),safe="/()_-'")

def selftest():
    assert dob("Feb 29, 2004 (22)")=="2004-02-29"
    assert dob("2003-02-29") is None
    assert age_at("2004-07-02","2026-07-01")==21
    assert age_at("2004-07-01","2026-07-01")==22
    assert wd_profile(dict(player="Q1",birth="2004-01-01T00:00:00Z",birthPrecision="9"))[0]["kind"]=="birthYear"
    assert not wd_profile(dict(player="Q1",birth="2004-01-01T00:00:00Z"))
    a=evidence("birthDate","2004-07-02","TM","url")
    b=evidence("birthDate","2004-07-03","WD","url")
    assert projection(a+b,"2026-07-01")["birthDate"] is None
    assert projection(a,"2026-07-01")["ageAtCutoff"]==21
    assert merge_profiles(a,a)==a
    assert wiki_id("John Smith (footballer)")=="https://en.wikipedia.org/wiki/John_Smith_(footballer)"
