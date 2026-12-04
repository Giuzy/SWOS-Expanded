"""Offline regression for complete launcher logs, with no network or data writes."""
import contextlib
import io
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

import research_runner as runner


class CompleteLogTests(unittest.TestCase):
    def test_all_modes(self):
        lines = [
            "HTTP abc — ATTEMPT 1/1", "HTTP abc — DONE: 4 bytes",
            "PROGRESS alpha 1/2 done", "TOTAL beta 2/2 done",
            "@@SWOS_UI@@ menu", "test — ERROR (é)", "RESULT all",
        ]
        child = "import sys\n" + "".join("print("+repr(line)+")\n" for line in lines)
        child += "print('stderr ü', file=sys.stderr)\nsys.exit(7)\n"
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            script = root/"child.py"
            script.write_text(child, encoding="utf-8")
            # Exercise the actual main/Run.python path but avoid live acquisition.
            def fake_run(run, mode, args):
                return run.python(sys.executable, script)
            with patch.object(runner,"ROOT",root), patch.object(runner.Run,"run",fake_run), \
                 patch.object(runner.research_delta,"snapshot",return_value={}), \
                 patch.object(runner.research_delta,"report",return_value=["TEST SUMMARY"]):
                for mode in runner.MODES:
                    with self.subTest(mode=mode), contextlib.redirect_stdout(io.StringIO()) as screen:
                        self.assertEqual(runner.main([mode]),7)
                        path = root/"diagnostica"/"LOG"
                        path = (path/"INSERIMENTO_COMPETIZIONI.log" if mode=="INSERIMENTO"
                                else path/"local"/("RICERCA_"+mode+".log"))
                        saved = path.read_text(encoding="utf-8")
                        visible = screen.getvalue()
                        for line in lines+["stderr ü"]:
                            # Display context can repeat a phase name; check the actual line ending.
                            self.assertEqual(sum(l.endswith(line) for l in saved.splitlines()),1,line)
                        self.assertIn("[LOG COMPLETO] "+str(path.resolve()),saved)
                        self.assertIn("LOG COMPLETO: "+str(path.resolve()),visible)
                        self.assertIn("EXIT=7",saved)
                        if mode!="INSERIMENTO":
                            self.assertIn("TEST SUMMARY",saved)
                        if mode in ("COMPETIZIONI","GIOCATORI"):
                            self.assertNotIn(lines[0],visible)
                            self.assertIn(lines[3],visible)
                        if mode=="INSERIMENTO":
                            self.assertIn("menu",visible)
                            self.assertIn("ULTIME RIGHE DEL DIAGNOSTICO",visible)
                        # Rerun replaces only this mode's own file; no history is created.
                        self.assertEqual(runner.main([mode]),7)
                        self.assertEqual(path.read_text(encoding="utf-8").count("[START]"),1)
                self.assertEqual(len(list((root/"diagnostica"/"LOG").rglob("*.log"))),4)

    def test_summary_exception(self):
        with tempfile.TemporaryDirectory() as td:
            root=Path(td)
            with patch.object(runner,"ROOT",root), patch.object(runner.Run,"run",return_value=0), \
                 patch.object(runner.research_delta,"snapshot",return_value={}), \
                 patch.object(runner.research_delta,"report",side_effect=RuntimeError("test report error")), \
                 contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(runner.main(["STATS_EA"]),1)
            saved=(root/"diagnostica/LOG/local/RICERCA_STATS_EA.log").read_text(encoding="utf-8")
            self.assertIn("test report error",saved)
            self.assertIn("EXIT=1",saved)


if __name__=="__main__":
    unittest.main()
