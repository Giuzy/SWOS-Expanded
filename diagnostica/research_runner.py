"""Run data launchers with one complete replace-on-start UTF-8 log each."""
import datetime
import json
from collections import deque
import os
import re
from pathlib import Path
import signal
import subprocess
import sys
import threading
import time
import traceback
sys.path.insert(0, str(Path(__file__).resolve().parent))
import research_delta  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
MODES = {
    "COMPETIZIONI": "tools/competition_research/strict_online.py",
    "INSERIMENTO": "tools/data_compiler/inserter.py",   # 02/12: unified C/R/S data compiler
    "GIOCATORI": "SWOS_Roster_Research/collect_names.py",
    "STATS_EA": "SWOS_Roster_Research/collect_ea.py",
}


def country_choices(records):
    """Use exactly the canonical association domain used by the EFEM planner."""
    seen=set();choices=[]
    for row in records:
        code=row["fifa"];name=row["source"]["name"]
        if not isinstance(code,str) or not re.fullmatch(r"[A-Z]{3}",code) or code in seen:
            raise ValueError("Codice FIFA non valido o duplicato")
        if not isinstance(name,str) or not name.strip() or any(ord(c)<32 for c in name):
            raise ValueError("Nome Stato non valido")
        seen.add(code);choices.append((code,name))
    if not choices:raise ValueError("Catalogo Stati vuoto")
    return sorted(choices,key=lambda item:(item[1].casefold(),item[0]))


def country_pick(choices,answer):
    answer=answer.strip().upper()
    if answer=="0":return None
    if re.fullmatch(r"[0-9]{1,3}",answer):
        n=int(answer)
        if 1<=n<=len(choices):return choices[n-1][0]
    elif any(code==answer for code,_ in choices):return answer
    raise ValueError("Selezione non valida")


def select_country(root,read=input,write=print):
    records=json.loads((root/"docs/NATIONAL_ROSTER_SOURCE_MAP_2627.json").read_text(encoding="utf-8-sig"))["records"]
    choices=country_choices(records)
    write("\nSTATI / ASSOCIAZIONI DEL CATALOGO 2026/27")
    write("Ordine alfabetico (nomi del catalogo del gioco).")
    labels=[f"{i:3d} - {name} [{code}]" for i,(code,name) in enumerate(choices,1)]
    width=max(len(label) for label in labels)+3
    for i in range(0,len(labels),2):
        write(labels[i].ljust(width)+(labels[i+1] if i+1<len(labels) else ""))
    write("0 - Annulla")
    while True:
        try:
            code=country_pick(choices,read("Numero oppure codice FIFA: "))
        except (EOFError,KeyboardInterrupt):return None
        except ValueError:
            write("Selezione non valida. Riprova.");continue
        if code is not None:
            write("Stato selezionato: "+next(name for key,name in choices if key==code)+" ["+code+"]")
        return code


def resolve_country_menu(mode,args,choose):
    if "--country-menu" not in args:return list(args)
    if mode!="GIOCATORI" or args not in (["--efem-first","--country-menu"],["--efem-report","--country-menu"]):
        raise ValueError("Menu Stati disponibile solo per ricerca/report EFEM 2026/27")
    code=choose()
    return None if code is None else [args[0],"--country",code]


def country_menu_selftest():
    rows=[{"fifa":"ZIM","source":{"name":"Zimbabwe"}},{"fifa":"ALB","source":{"name":"Albania"}}]
    options=country_choices(rows)
    assert options==[("ALB","Albania"),("ZIM","Zimbabwe")]
    assert country_pick(options,"1")=="ALB" and country_pick(options," zim ")=="ZIM"
    assert country_pick(options,"0") is None
    for invalid in ("","3","-1","1 & echo","ZZZ"):
        try:country_pick(options,invalid)
        except ValueError:pass
        else:raise AssertionError("Invalid country choice accepted")
    assert resolve_country_menu("GIOCATORI",["--efem-first","--country-menu"],lambda:"ALB")==["--efem-first","--country","ALB"]
    assert resolve_country_menu("GIOCATORI",["--efem-report","--country-menu"],lambda:"ZIM")==["--efem-report","--country","ZIM"]
    assert resolve_country_menu("GIOCATORI",["--efem-report","--country-menu"],lambda:None) is None
    assert resolve_country_menu("GIOCATORI",["--efem-first"],lambda:None)==["--efem-first"]


def lock_log(log):
    # Lock the existing log BEFORE truncating, without creating lock/history files.
    log.seek(0)
    if os.name == "nt":
        import msvcrt
        msvcrt.locking(log.fileno(), msvcrt.LK_NBLCK, 1)
    else:
        import fcntl
        fcntl.flock(log.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)


def elapsed_text(seconds):
    seconds=max(0,int(seconds));hours,rem=divmod(seconds,3600);minutes,secs=divmod(rem,60)
    return f"{hours:02d}:{minutes:02d}:{secs:02d}"


class Run:
    def __init__(self, log, mode):
        self.counters = {}
        self.log = log
        self.mode = mode
        self.total = ""
        self.detail = ""
        self.title = ""
        self.started = time.monotonic()
        self.timer_stop = threading.Event()
        self.timer_lock = threading.Lock()
        self.timer_thread = None
        self.coverage = ""
        self.cancelled = False
        self.env = dict(os.environ, PYTHONUNBUFFERED="1", PYTHONIOENCODING="utf-8", PYTHONUTF8="1")

    def elapsed(self):
        return elapsed_text(time.monotonic()-self.started)

    def _render_title(self):
        if os.name=="nt":
            with self.timer_lock:
                try:
                    import ctypes
                    ctypes.windll.kernel32.SetConsoleTitleW("SWOS "+self.title+" | TOTAL TIME "+self.elapsed())
                except (OSError,AttributeError):
                    pass

    def set_title(self,value):
        with self.timer_lock:self.title=value
        self._render_title()

    def start_timer(self):
        self.set_title(self.mode)
        if os.name=="nt":
            def tick():
                while not self.timer_stop.wait(1):self._render_title()
            self.timer_thread=threading.Thread(target=tick,daemon=True)
            self.timer_thread.start()

    def stop_timer(self):
        self.timer_stop.set()
        if self.timer_thread:self.timer_thread.join()

    def display_line(self,line):
        clean=line.rstrip("\r\n")
        if clean.startswith(("WORKLOAD EA SWOS |","RESULT EA SWOS |")):
            m=re.search(r"named_club_slots=(\d+).*without_unambiguous_candidate=(\d+)",clean)
            if m:self.coverage=f"SWOS without exact unique EA candidate {m[2]}/{m[1]}"
        if clean.startswith("TOTAL "):
            self.total=clean[6:];self.detail=""
        elif clean.startswith("PHASE ") or (clean.startswith("PROGRESS ") and " phases:" in clean.lower()):
            self.total=clean.removeprefix("PROGRESS ");self.detail=""
        elif re.match(r"^.+ — ACTION \d+/\d+ ",clean):
            self.detail=clean.split(" (",1)[0].replace(" — ACTION "," ")
        elif clean.startswith("RESULT "):
            self.detail=""
        context=" | ".join(x for x in (self.coverage,self.total,self.detail) if x)
        self.set_title(self.mode+(" | "+context if context else ""))
        if clean:
            return "["+"TOTAL TIME "+self.elapsed()+(" | "+context if context and not clean.startswith(("TOTAL ","RESULT ")) else "")+"] "+line
        return line

    def interrupt(self, signum, frame):
        # The child shares the console and receives Ctrl+C too. Drain its final
        # output instead of killing it while it is saving a checkpoint.
        self.cancelled = True

    def write(self, text, display=True):
        for line in text.splitlines():
            research_delta.count_line(self.counters, line)
        self.log.write(text)
        self.log.flush()
        if display:
            sys.stdout.write(text)
            sys.stdout.flush()

    def python(self, executable, *args):
        if self.cancelled:
            return 130
        self.total="";self.detail="";self.coverage=""
        self.set_title(self.mode)
        compact = self.mode == 'INSERIMENTO' and '--self-test' not in args and '--review' not in args
        error_tail = deque(maxlen=14)
        with subprocess.Popen([str(executable), "-u", *map(str, args)], cwd=ROOT,
                              env=self.env, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, text=True,
                              encoding="utf-8", errors="replace") as child:
            # Suppress only routine repeated progress/HTTP success chatter;
            # all failures, results, waits and meaningful evidence remain.
            omitted=0
            for line in child.stdout:
                clean=line.rstrip()
                if compact:
                    self.write(line, display=False)  # every technical line survives in the fixed log
                    marker = "@@SWOS_UI@@ "
                    if line.startswith(marker):
                        sys.stdout.write(line[len(marker):])
                        sys.stdout.flush()
                    else:
                        if clean:
                            error_tail.append(clean)
                        if clean.startswith(("ERROR INSERIMENTO:", "RESULT competition matrix |")):
                            sys.stdout.write(line[:300] + ("\n" if not line[:300].endswith("\n") else ""))
                            sys.stdout.flush()
                    continue
                routine=(not clean or clean.startswith("HTTP ") and (" — ATTEMPT " in clean or " — DONE:" in clean or " — PACING:" in clean))
                progress_line=clean.startswith(("PROGRESS ","TOTAL ")) or bool(re.match(r"^.+ — ACTION \d+/\d+ ",clean))
                if self.mode in ("COMPETIZIONI","GIOCATORI") and "--self-test" not in args and (routine or progress_line):
                    omitted+=1
                    complete=bool(re.search(r"\b(\d+)/\1 (?:done|handled)\b",clean))
                    if not progress_line or (omitted%20 and not complete):
                        # Sample only console output. Every technical line is
                        # written once, flushed and counted in the fixed log.
                        self.write(self.display_line(line), display=False)
                        continue
                self.write(self.display_line(line))
            if omitted:self.write(f"[LOG] {omitted} routine/progress lines considered for console sampling; full output saved to log.\n")
            rc = child.wait()
        if self.mode == "INSERIMENTO" and rc and not self.cancelled:
            if compact and error_tail:
                # The full child output is already in the log; do not duplicate it there.
                sys.stdout.write("\nULTIME RIGHE DEL DIAGNOSTICO:\n" + "\n".join(error_tail) + "\n")
                sys.stdout.flush()
            self.write("ERRORE: ESITO %d. CONSULTARE IL LOG TECNICO.\n" % rc)
        return 130 if self.cancelled else rc

    def run(self, mode, args):
        executable = sys.executable
        script = ROOT / MODES[mode]
        if mode == "INSERIMENTO":
            self.env["SWOS_INSERT_UI"] = "1"
            self.write("INSERITORE UNIVERSALE | SOLO DATI VERIFICATI | LOG TECNICO SU DISCO\n")
            return self.python(executable, script, *(args or ["--menu"]))
        if mode == "COMPETIZIONI":
            preview = ROOT / "tools/competition_research/definition_preview.py"
            if args and args[0] == "--definition-preview":
                return self.python(executable, preview, *args[1:])
            self.write("Verifica automatica e ripresa ricerca competizioni...\n")
            rc = self.python(executable, script, *args)
            if rc:
                return rc
            if args == ["--self-test"]:
                return self.python(executable, preview, "--self-test")
            return rc
        if mode == "GIOCATORI":
            roster = ROOT / "SWOS_Roster_Research"
            first = args[0].lower() if args else ""
            defaults = []
            if not args or any(a in args for a in ("--fm-only","--efem-first")) or (len(args) == 1 and first in ("--export-only", "--recover-snapshot")):
                defaults.append("--restart-from-json")
            if not args and not (roster / "results_2627/research.sqlite3.restart").exists():
                defaults.append("--refresh-wiki")
            if first not in ("--self-test", "--export-only", "--recover-snapshot", "--prepare-import", "--fm-report", "--efem-report"):
                venv = roster / ".venv"
                vpython = venv / "Scripts/python.exe" if os.name == "nt" else venv / "bin/python"
                if not vpython.exists():
                    self.write("Preparazione ambiente Python giocatori...\n")
                    self.python(executable, "-m", "venv", venv)
                if self.cancelled:
                    return 130
                if vpython.exists():
                    check = subprocess.run([str(vpython), "-c", "import duckdb"], cwd=ROOT,
                                           env=self.env, stdout=subprocess.DEVNULL,
                                           stderr=subprocess.DEVNULL)
                    if check.returncode and not self.cancelled:
                        self.write("Installazione dipendenza duckdb...\n")
                        self.python(vpython, "-m", "pip", "install", "duckdb>=1.1,<2")
                    if not self.cancelled and ("--year" not in args or args[args.index("--year")+1]=="2026"):
                        check = subprocess.run([str(vpython), "-c", "import playwright"], cwd=ROOT, env=self.env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                        if check.returncode:
                            self.write("Installazione dipendenza Playwright (usa Edge/Chrome gia installato)...\n")
                            rc = self.python(vpython, "-m", "pip", "install", "playwright>=1.51,<2")
                            if rc:return rc
                    executable = vpython
        else:
            defaults = []
        if not args or (mode == "GIOCATORI" and any(a in args for a in ("--fm-only","--efem-first"))):
            self.write("Verifica automatica ricerca " + ("giocatori" if mode == "GIOCATORI" else "statistiche EA") + "...\n")
            if mode=="GIOCATORI":
                research_delta.efem_delta_selftest()
                country_menu_selftest()
                self.write("PASS riepilogo EFEM: database attivo e delta per paese; menu Stati\n")
            rc = self.python(executable, script, "--self-test")
            # Synthetic roster source failures are not online acquisition outcomes.
            if mode=="GIOCATORI":
                self.counters.clear()
                if rc:self.counters["preflight_failed"]=1
            if rc:
                self.write("Verifica non superata. Dati esistenti preservati. Controllare il log.\n")
                return rc
        rc = self.python(executable, script, *defaults, *args)
        return rc


def stamp():
    return datetime.datetime.now().astimezone().isoformat(timespec="seconds")


def main(argv):
    if not argv or argv[0] not in MODES:
        print("Invalid research launcher", file=sys.stderr)
        return 2
    mode, *args = argv
    try:
        args=resolve_country_menu(mode,args,lambda:select_country(ROOT))
    except (OSError,ValueError,TypeError,KeyError) as exc:
        print("Menu Stati: "+str(exc),file=sys.stderr)
        return 2
    if args is None:return 0
    log_dir = ROOT / "diagnostica" / "LOG"
    path = (log_dir / "INSERIMENTO_COMPETIZIONI.log" if mode == "INSERIMENTO"
            else log_dir / "local" / ("RICERCA_" + mode + ".log"))
    try:
        path.parent.mkdir(parents=True, exist_ok=True)
        log = path.open("a+", encoding="utf-8", newline="\n")
    except OSError as exc:
        print(f"Impossibile aprire il log {path}: {exc}", file=sys.stderr)
        return 2
    with log:
        try:
            lock_log(log)
        except OSError as exc:
            print(f"Log occupato o non bloccabile; nessuna sovrascrittura: {path}: {exc}", file=sys.stderr)
            return 2
        log.seek(0)
        old = log.read()
        interrupted_note = None
        if old.strip() and "[END]" not in old[-400:]:
            last = [l for l in old.splitlines() if l.strip()][-1][:160]
            interrupted_note = "RIPRESA: l'esecuzione precedente era stata interrotta (nessun [END]); ultima riga: " + last
        log.truncate(0)
        log.seek(0)
        if hasattr(sys.stdout, "reconfigure"):
            sys.stdout.reconfigure(errors="backslashreplace")
        run = Run(log, mode)
        assert elapsed_text(0)=="00:00:00" and elapsed_text(3661)=="01:01:01" and elapsed_text(360001)=="100:00:01"
        run.start_timer()
        previous = signal.signal(signal.SIGINT, run.interrupt)
        rc = 1
        try:
            run.write(f"[START] {stamp()} | {mode}\n[LOG] {path.relative_to(ROOT).as_posix()}\n")
            run.write("[LOG COMPLETO] " + str(path.resolve()) + chr(10))
            run.write("[ARGOMENTI] " + json.dumps(args, ensure_ascii=False) + chr(10))
            if interrupted_note:
                run.write(interrupted_note + chr(10))
            before = research_delta.snapshot(mode,args) if mode != "INSERIMENTO" and "--self-test" not in args else None
            rc = run.run(mode, args)
            if before is not None:
                for line in research_delta.report(before, research_delta.snapshot(mode,args), run.counters, mode):
                    run.write(line + chr(10))
        except Exception:
            rc = 1
            run.write(traceback.format_exc())
        finally:
            signal.signal(signal.SIGINT, previous)
            run.stop_timer()
            run.write("\nLOG COMPLETO: " + str(path.resolve()) + chr(10))
            run.write(f"\n[END] {stamp()} | EXIT={rc} | TOTAL TIME={run.elapsed()}\n")
            run.set_title(mode+f" | EXIT={rc}")
        return rc


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
