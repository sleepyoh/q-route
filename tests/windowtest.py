"""Uses the app's window without showing it. Usage: windowtest.py [folder for pictures]"""
import os, sys, tempfile, time
from pathlib import Path
os.environ["QT_QPA_PLATFORM"] = "offscreen"
sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "app"))
from PySide6.QtWidgets import QApplication, QMessageBox
import math, window as w
from files import Library, Point, length, write_points
failures = 0
def check(ok, what):
    global failures; print("PASS" if ok else "FAIL", what); failures += not ok
app = QApplication([]); app.setStyleSheet(w.STYLE); told = []
QMessageBox.information = lambda *a: told.append(a[2]); QMessageBox.question = lambda *a: QMessageBox.Yes
with tempfile.TemporaryDirectory() as d:
    d = Path(d); x = d / "game/x64"; x.mkdir(parents=True); lib = Library(d / "routes", d / "game"); win = w.Window(lib); shots = Path(sys.argv[1]) if len(sys.argv) > 1 else None
    def shot(widget, name):
        app.processEvents(); picture = widget.grab()
        if shots: picture.save(str(shots / f"{name}.png"))
    check(not win.record.isEnabled() and not win.mode.isEnabled(), "without the game there is nothing to record"); shot(win, "empty")
    win.last.click(); check(len(told) == 1, "saving nothing is explained")
    now = int(time.time()); walk = [Point(80 * math.cos(i / 9) + i, 0, 60 * math.sin(i / 7), i == 0, now - 100 + i, "a") for i in range(60)] + [Point(900 + i * 5, 0, 20 * math.sin(i / 4), i == 0, now - 40 + i, "b") for i in range(30)]
    (x / "qroute-trail.txt").write_text(write_points(walk)); (x / "qroute-status.txt").write_text(f"time\t{now}\nmode\tquest\nroute\t\nplaying\t1\n"); win.tick()
    check(win.record.isEnabled() and win.state.text() == "Quest mode", "the running game is noticed")
    win.last.click(); dialog = win.dialog; dialog.accept(); check(dialog.why.text() == "Give it a name.", "a route needs a name")
    dialog.begin.setValue(200); dialog.end.setValue(800); dialog.name.setText("Ugdenbog"); shot(dialog, "save"); full = length(walk); dialog.accept()
    check(len(win.routes) == 1 and abs(length(win.routes[0].points) - .6 * full) < 2, "saved with both ends cut off"); shot(win, "one")
    check((x / "qroute-routes/ugdenbog.route").exists(), "the game has it")
    win.go.click(); check((x / "qroute-cmd.txt").read_text().endswith("route\tUgdenbog\n"), "use in game asks the mod")
    win.mode.click(); check((x / "qroute-cmd.txt").read_text().endswith("mode\tfarm\n"), "farm mode asks the mod")
    win.record.click(); check("Recording" in win.state.text(), "recording shows"); win.record.click(); win.finish(now - 95, now - 20)
    win.dialog.name.setText("Prison cellar aethers"); win.dialog.accept(); check(len(win.routes) == 2 and win.chosen().name.startswith("Prison"), "a recording is saved and selected")
    win.change(); win.dialog.name.setText("ugdenbog"); win.dialog.accept(); check("already" in win.dialog.why.text() and win.chosen().name.startswith("Prison"), "a taken name is refused and nothing changes")
    win.dialog.note.setText("two chests at the end"); win.dialog.name.setText("Prison cellar"); win.dialog.accept(); check(win.chosen().name == "Prison cellar" and "chests" in win.about.text(), "renamed with a note"); shot(win, "two")
    from PySide6.QtCore import Qt
    file = x / "qroute-run.txt"; win.list.item(1).setCheckState(Qt.Checked); win.list.item(0).setCheckState(Qt.Checked)
    check(file.read_text() == "Ugdenbog\nPrison cellar\n" and win.list.item(0).text().startswith("2."), "ticked routes become a run in that order")
    (x / "qroute-status.txt").write_text(f"time\t{now}\nmode\tfarm\nroute\tPrison cellar\nplaying\t1\ndone\tUgdenbog\n"); win.tick(); check("done" in win.list.item(1).text() and "done" not in win.list.item(0).text(), "done ones are marked"); shot(win, "run")
    win.change(); win.dialog.name.setText("Prison"); win.dialog.accept(); check(file.read_text() == "Ugdenbog\nPrison\n", "renaming keeps it in the run")
    check(w.Window(lib).run == ["Ugdenbog", "Prison"], "the run is still there next time"); win.list.item(1).setCheckState(Qt.Unchecked); check(file.read_text() == "Prison\n", "unticking takes it out")
    win.drop(); check(file.read_text() == "", "deleting takes it out too"); check([r.name for r in win.routes] == ["Ugdenbog"], "deleted"); win.close()
sys.exit(failures != 0)
