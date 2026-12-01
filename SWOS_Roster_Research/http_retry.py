"""Bounded HTTP retries, visible progress and optional caller time budget."""
import datetime
import email.utils
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
from contextlib import contextmanager

NEXT={}
BLOCKED={}
INFLIGHT={}
RETRYABLE={408,429,500,502,503,504}
_LOCAL=threading.local()
_HOST_LOCKS={}
_HOST_LOCKS_GUARD=threading.Lock()

def deadline_value():return getattr(_LOCAL,'deadline',None)

class DeadlineExceeded(TimeoutError):pass
class HostCooldown(RuntimeError):pass

# v00.13.387: hosts that fail for a reason that does not change within a week (name not
# resolved, certificate invalid, HTTP 401/403/410) are remembered across sessions, so the
# research BATs stop re-asking the same dead federation sites every run. A file in the
# ignored research cache; entries expire after DEAD_DAYS; SWOS_DEAD_HOSTS_OFF=1 ignores it.
import json,os,socket,ssl
from pathlib import Path
DEAD_FILE=Path(os.environ.get("SWOS_DEAD_HOSTS") or Path(__file__).resolve().parents[1]/"tools/competition_research/cache/dead_hosts.json")
DEAD_DAYS=7

def _dead_load():
    try:return json.loads(DEAD_FILE.read_text(encoding="utf-8"))
    except (OSError,ValueError):return {}

def dead_reason(host):
    if os.environ.get("SWOS_DEAD_HOSTS_OFF"):return None
    entry=_dead_load().get(host)
    return entry["reason"] if entry and entry.get("until",0)>time.time() else None

def mark_dead(host,reason):
    data=_dead_load()
    now=time.time()
    data={h:e for h,e in data.items() if e.get("until",0)>now}
    data[host]={"reason":reason,"until":now+DEAD_DAYS*86400}
    try:
        DEAD_FILE.parent.mkdir(parents=True,exist_ok=True)
        tmp=DEAD_FILE.with_suffix(".tmp");tmp.write_text(json.dumps(data,indent=1),encoding="utf-8");tmp.replace(DEAD_FILE)
    except OSError:pass

def dead_cause(exc):
    """A reason string if the failure is a lasting one, else None."""
    if isinstance(exc,urllib.error.HTTPError):
        return "HTTP %d"%exc.code if exc.code in (401,403,410) else None
    if isinstance(exc,urllib.error.URLError):
        r=exc.reason
        if isinstance(r,socket.gaierror):return "name not resolved"
        if isinstance(r,ssl.SSLCertVerificationError):return "certificate invalid"
    return None

@contextmanager
def time_budget(seconds):
    previous=deadline_value()
    now=time.monotonic()+seconds
    _LOCAL.deadline=now if previous is None else min(previous,now)
    try:yield
    finally:_LOCAL.deadline=previous

def check_budget():
    deadline=deadline_value()
    if deadline is not None and time.monotonic()>=deadline:
        raise DeadlineExceeded("Research time budget exhausted")

def wait_after(header, now=None):
    if not header:return 0
    try:return max(0,int(header))
    except ValueError:
        try:
            return max(0,(email.utils.parsedate_to_datetime(header)-(now or datetime.datetime.now(datetime.timezone.utc))).total_seconds())
        except (ValueError,TypeError,OverflowError):return 0

def fetch(req,timeout=60,attempts=4,interval=2,limit=64*1024*1024,opener=None,sleep=None,clock=None,total=180):
    host=urllib.parse.urlsplit(req.full_url).netloc
    why=dead_reason(host)
    if why:
        print(f"HTTP {host} — SKIPPED: known lasting failure ({why}); retried after {DEAD_DAYS} days",flush=True)
        raise HostCooldown("known dead host: "+host+" ("+why+")")
    with _HOST_LOCKS_GUARD:lock=_HOST_LOCKS.setdefault(host,threading.Lock())
    if not lock.acquire(blocking=False):
        raise HostCooldown("HTTP host busy: "+host)
    try:return _fetch(req,timeout,attempts,interval,limit,opener,sleep,clock,total)
    finally:lock.release()

def _fetch(req,timeout=60,attempts=4,interval=2,limit=64*1024*1024,opener=None,sleep=None,clock=None,total=180):
    opener=opener or urllib.request.urlopen;sleep=sleep or time.sleep;clock=clock or time.monotonic
    url=urllib.parse.urlsplit(req.full_url);host=url.netloc;label=host+url.path
    print("",flush=True)
    start=clock();deadline=start+total
    caller_deadline=deadline_value()
    if caller_deadline is not None:deadline=min(deadline,caller_deadline)
    def log(message):print(f"HTTP {label} — {message} ({clock()-start:.0f}s elapsed)",flush=True)
    def remaining():
        left=deadline-clock()
        if left<=0:raise DeadlineExceeded("HTTP deadline: "+label)
        return left
    previous=INFLIGHT.get(host)
    if previous is not None:
        if previous.is_alive():
            log("SKIPPED: previous timed-out request still closing")
            raise HostCooldown("Previous timed-out request still closing: "+host)
        del INFLIGHT[host]
    for n in range(attempts):
        left=remaining()
        wait=max(0,NEXT.get(host,0)-clock(),BLOCKED.get(host,0)-clock())
        if wait>=left or wait>15:
            log(f"SKIPPED: host cooldown {wait:.0f}s")
            raise HostCooldown("HTTP host cooldown: "+host)
        if wait>=1:log(f"PACING: {wait:.0f}s")
        if wait:sleep(wait)
        left=remaining();NEXT[host]=clock()+interval
        result=[];socket_timeout=min(timeout,left)
        def request_once():
            try:
                with opener(req,timeout=socket_timeout) as response:
                    data=response.read(limit+1)
                if len(data)>limit:raise ValueError("HTTP response exceeds limit")
                result.append((True,data))
            except Exception as exc:result.append((False,exc))
        log(f"ATTEMPT {n+1}/{attempts}; budget {left:.0f}s")
        worker=threading.Thread(target=request_once,daemon=True)
        worker.start()
        while worker.is_alive():
            left=deadline-clock()
            if left<=0:
                INFLIGHT[host]=worker
                log("TIMEOUT: total deadline; response discarded")
                raise DeadlineExceeded("HTTP deadline: "+label)
            worker.join(min(10,left))
            if worker.is_alive() and deadline-clock()>0:log("WAITING: response/download")
        remaining()
        if not result:raise RuntimeError("HTTP worker returned no result")
        ok,value=result[0]
        if ok:
            log(f"DONE: {len(value)} bytes")
            return value
        e=value
        cause=dead_cause(e)
        if cause and opener is urllib.request.urlopen:mark_dead(host,cause)   # not for injected test openers
        if not isinstance(e,(urllib.error.HTTPError,urllib.error.URLError,TimeoutError)) or (isinstance(e,urllib.error.HTTPError) and e.code not in RETRYABLE):
            log(f"ERROR: {type(e).__name__}: {e}");raise e
        delay=max(4*2**n,wait_after(e.headers.get("Retry-After")) if isinstance(e,urllib.error.HTTPError) and e.headers else 0)
        NEXT[host]=max(NEXT[host],clock()+delay)
        if isinstance(e,urllib.error.HTTPError) and e.code==429:
            BLOCKED[host]=max(BLOCKED.get(host,0),clock()+delay)
        if delay>15 or delay>=deadline-clock() or n==attempts-1:
            if isinstance(e,urllib.error.HTTPError) and e.code==429:
                BLOCKED[host]=max(BLOCKED.get(host,0),clock()+60)
            log(f"ERROR: {e}; cooldown {delay:.0f}s")
            raise e
        log(f"RETRY: {e}; backoff {delay:.0f}s")
    raise RuntimeError("Unreachable")


def selftest():
    import io
    from email.message import Message
    from contextlib import redirect_stdout
    saved=(dict(NEXT),dict(BLOCKED),dict(INFLIGHT))
    NEXT.clear();BLOCKED.clear();INFLIGHT.clear()
    now=[0.0];calls=[];logs=io.StringIO();release=threading.Event()
    def clock():return now[0]
    def sleep(seconds):now[0]+=seconds
    def req(host):return urllib.request.Request("https://"+host+"/test")
    def retry(request,timeout):
        calls.append(timeout)
        if len(calls)==1:raise urllib.error.URLError("temporary")
        return io.BytesIO(b"ok")
    def limited(request,timeout):
        headers=Message();headers["Retry-After"]="300"
        raise urllib.error.HTTPError(request.full_url,429,"limit",headers,None)
    def stalled(request,timeout):
        release.wait(2);return io.BytesIO(b"late")
    try:
        with redirect_stdout(logs):
            assert fetch(req("retry.invalid"),opener=retry,clock=clock,sleep=sleep,total=30)==b"ok"
            assert len(calls)==2 and now[0]==4
            try:fetch(req("limit.invalid"),opener=limited,clock=clock,sleep=sleep,total=30)
            except urllib.error.HTTPError:pass
            else:raise AssertionError("429 accepted")
            try:fetch(req("limit.invalid"),opener=lambda *a,**k:(_ for _ in ()).throw(AssertionError("cooldown bypass")),clock=clock,sleep=sleep,total=30)
            except HostCooldown:pass
            else:raise AssertionError("cooldown ignored")
            try:fetch(req("slow.invalid"),opener=stalled,total=.05)
            except DeadlineExceeded:pass
            else:raise AssertionError("hard deadline ignored")
            try:fetch(req("slow.invalid"),opener=stalled,total=.05)
            except HostCooldown:pass
            else:raise AssertionError("overlapping timed-out request")
            assert fetch(req("next.invalid"),opener=lambda *a,**k:io.BytesIO(b"next"),total=1)==b"next"
            try:
                with time_budget(0):check_budget()
            except DeadlineExceeded:pass
            else:raise AssertionError("country budget ignored")
            check_budget()
            with time_budget(0):
                from concurrent.futures import ThreadPoolExecutor
                with ThreadPoolExecutor(max_workers=1) as pool:
                    assert pool.submit(check_budget).result() is None
            try:fetch(req("size.invalid"),opener=lambda *a,**k:io.BytesIO(b"abc"),limit=2,total=1)
            except ValueError:pass
            else:raise AssertionError("oversize accepted")
        for token in ("ATTEMPT","RETRY","DONE","TIMEOUT","SKIPPED","ERROR"):assert token in logs.getvalue()
    finally:
        release.set()
        for worker in INFLIGHT.values():worker.join(2)
        for target,original in zip((NEXT,BLOCKED,INFLIGHT),saved):target.clear();target.update(original)
