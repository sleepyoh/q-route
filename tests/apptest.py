"""Checks of the app's files, in a temporary folder. The window is tested by tests/windowtest.py."""
import sys, tempfile, time
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "app"))
from files import Library, Point, Route, length, parts, read_points, recorded, tidy, trim, write_points
failures = 0
def check(ok, what):
    global failures; print("PASS" if ok else "FAIL", what); failures += not ok
def P(x, z, start=0, t=0, level="Levels/Region0A001.lvl"): return Point(float(x), 0.0, float(z), bool(start), t, level)

walk = [P(0, 0, 1, 10), P(100, 0, 0, 20), P(100, 50, 0, 30), P(900, 0, 1, 40), P(1000, 0, 0, 50)]
check(read_points(write_points(walk)) == walk, "points survive writing and reading")
check(read_points("P\tnan\t0\t0\t1\t0\tL\nP\tx\nrubbish\n") == [], "broken lines are skipped")
check(length(walk) == 250 and len(parts(walk)) == 2, "the way through a riftgate does not count")
cut = trim(walk, 50, 200)
check(length(cut) == 150 and cut[0].x == 50 and cut[-1].x == 950 and [p.start for p in cut] == [True, False, False, True, False], "trimming both ends")
check(trim(walk, 160, 250)[0].x == 910 and len(parts(trim(walk, 160, 250))) == 1, "trimming away a whole part")
check(trim(walk, 0, 250) == walk or length(trim(walk, 0, 250)) == 250, "trimming nothing")
check([p.x for p in recorded(walk, 30, 50)] == [100, 100, 900, 1000], "a recording takes the corner before it along")
check(recorded(walk, 60, 90) == [] and tidy([P(1, 1, 1)]) == [], "nothing walked gives nothing")
with tempfile.TemporaryDirectory() as d:
    d = Path(d); (d / "game/x64").mkdir(parents=True); lib = Library(d / "routes", d / "game"); there = d / "game/x64/qroute-routes"
    lib.store(Route("Ugdenbog åäö", walk, " my\tnote ")); lib.store(Route("ugdenbog aao", walk))
    check([p.name for p in sorted((d / "routes").iterdir())] == ["ugdenbog-aao-2.route", "ugdenbog-aao.route"], "names become safe file names, never overwriting")
    r = next(r for r in lib.routes() if "å" in r.name); check(r.note == "my note" and r.points == walk, "a route comes back as it was saved")
    check(sorted(p.name for p in there.iterdir()) == sorted(p.name for p in lib.folder.iterdir()), "the game gets a copy")
    for name, why in (("UGDENBOG ÅÄÖ", "same name"), ("  ", "no name"), ("x" * 61, "long name")):
        try: lib.store(Route(name, walk)); ok = False
        except ValueError: ok = True
        check(ok, f"refused: {why}")
    try: lib.store(Route("short", [P(0, 0, 1), P(1, 0)])); ok = False
    except ValueError: ok = True
    check(ok, "refused: too short")
    r.name = "Bog"; path = r.path; lib.store(r); check(r.path == path and len(lib.routes()) == 2, "renaming keeps the file")
    (there / "mine.txt").write_text("x"); lib.delete(r); check(not (there / path.name).exists() and (there / "mine.txt").exists(), "deleting only removes that route")
    check(lib.status() is None, "no game, no status")
    (d / "game/x64/qroute-status.txt").write_text(f"time\t{int(time.time())}\nmode\tfarm\nroute\tBog\nplaying\t1\n"); check(lib.status()["mode"] == "farm", "status of a running game")
    check(lib.status(time.time() + 60) is None, "an old status means the game is closed")
    lib.ask("route", "Bog"); a = (d / "game/x64/qroute-cmd.txt").read_text(); lib.ask("route", "Bog"); b = (d / "game/x64/qroute-cmd.txt").read_text()
    check(a != b and b.endswith("\troute\tBog\n"), "asking twice is two requests")
sys.exit(failures != 0)
