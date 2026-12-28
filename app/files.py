"""Farm routes and the files shared with the mod (see src/link.h). No window code here."""
import math, os, re, tempfile, time, unicodedata
from dataclasses import dataclass, field, replace
from pathlib import Path

HERE = Path(__file__).resolve().parent.parent


@dataclass(frozen=True)
class Point:
    x: float; y: float; z: float; start: bool; time: int; level: str


@dataclass
class Route:
    name: str
    points: list = field(default_factory=list)
    note: str = ""
    path: Path | None = None


def find_game():
    """The Grim Dawn folder, found through Steam's library list like common.sh does."""
    home = Path.home()
    for steam in (home / ".local/share/Steam", home / ".steam/steam", home / ".var/app/com.valvesoftware.Steam/.local/share/Steam"):
        try: text = (steam / "steamapps/libraryfolders.vdf").read_text(errors="replace")
        except OSError: continue
        for lib in re.findall(r'"path"\s*"([^"]*)"', text):
            game = Path(lib) / "steamapps/common/Grim Dawn"
            if (game / "x64/Game.dll").is_file(): return game
    return None


def read_points(text):
    points = []
    for line in text.splitlines():
        f = line.split("\t")
        if f[0] != "P" or len(f) < 7: continue
        try: p = Point(float(f[1]), float(f[2]), float(f[3]), f[4] == "1" or not points, int(f[5]), f[6])
        except ValueError: continue
        if all(map(math.isfinite, (p.x, p.y, p.z))): points.append(p)
    return points


def write_points(points):
    return "".join(f"P\t{p.x:.1f}\t{p.y:.1f}\t{p.z:.1f}\t{int(p.start)}\t{p.time}\t{p.level}\n" for p in points)


def parts(points):
    """The separate lines of a walk: a new one starts behind every riftgate, door or loading screen."""
    out = []
    for p in points:
        if p.start or not out: out.append([])
        out[-1].append(p)
    return out


def tidy(points):
    """Drops lines of a single point and makes sure the first point starts a line."""
    return [replace(p, start=i == 0) for part in parts(points) if len(part) > 1 for i, p in enumerate(part)]


def length(points):
    return sum(math.hypot(b.x - a.x, b.z - a.z) for part in parts(points) for a, b in zip(part, part[1:]))


def trim(points, begin, end):
    """The walk between two distances, in metres from its beginning."""
    def between(a, b, t): return Point(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, False, b.time, b.level)
    out, walked = [], 0.0
    for part in parts(points):
        kept = []
        for a, b in zip(part, part[1:]):
            n = math.hypot(b.x - a.x, b.z - a.z); low, high = max(begin, walked), min(end, walked + n)
            if n > 0 and high > low:
                if not kept: kept.append(between(a, b, (low - walked) / n))
                kept.append(between(a, b, (high - walked) / n))
            walked += n
        out += [replace(p, start=i == 0) for i, p in enumerate(kept)]
    return tidy(out)


def recorded(points, since, until):
    """What was walked between two moments. The corner before the first one comes along, so the beginning is not cut off."""
    out = []
    for i, p in enumerate(points):
        if not since <= p.time <= until: continue
        if not out and i and not p.start: out.append(replace(points[i - 1], start=True))
        out.append(p)
    return tidy(out)


def save(path, text):
    """Readers never see half a file."""
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, fresh = tempfile.mkstemp(dir=path.parent, prefix=".new-")
    try:
        with os.fdopen(fd, "w", encoding="utf-8", newline="\n") as f: f.write(text)
        os.chmod(fresh, 0o644); os.replace(fresh, path)
    except BaseException:
        Path(fresh).unlink(missing_ok=True); raise


def clean(text): return " ".join(text.split())


class Library:
    """The routes in this repo are the real ones; the game folder gets a copy."""
    def __init__(self, folder=HERE / "routes", game=None):
        self.folder, self.game = Path(folder), Path(game) if game else None

    @property
    def x64(self): return self.game / "x64" if self.game else None

    def routes(self):
        out = []
        for path in sorted(self.folder.glob("*.route")):
            try: text = path.read_text(encoding="utf-8")
            except (OSError, UnicodeDecodeError): continue
            lines = [l.split("\t") for l in text.splitlines()]
            if not lines or lines[0][:2] != ["QAROUTE", "1"]: continue
            first = lambda key: next((l[1] for l in lines if l[0] == key and len(l) > 1), "")
            points = read_points(text)
            if first("N") and len(points) > 1: out.append(Route(first("N"), points, first("T"), path))
        return sorted(out, key=lambda r: r.name.lower())

    def free_path(self, name):
        plain = unicodedata.normalize("NFKD", name).encode("ascii", "ignore").decode().lower()
        stem = re.sub(r"[^a-z0-9]+", "-", plain).strip("-")[:60] or "route"; path = self.folder / f"{stem}.route"; n = 2
        while path.exists(): path = self.folder / f"{stem}-{n}.route"; n += 1
        return path

    def problem(self, name, route=None):
        name = clean(name)
        if not name: return "Give it a name."
        if len(name) > 60: return "That name is too long for the game."
        if any(r.name.lower() == name.lower() and (route is None or r.path != route.path) for r in self.routes()): return "There is already a route with that name."
        return ""

    def store(self, route):
        route.name, route.note = clean(route.name), clean(route.note)
        if why := self.problem(route.name, route): raise ValueError(why)
        route.points = tidy(route.points)
        if length(route.points) < 5: raise ValueError("That walk is too short to be a route.")
        route.path = route.path or self.free_path(route.name)
        save(route.path, f"QAROUTE\t1\nN\t{route.name}\nT\t{route.note}\n" + write_points(route.points)); self.sync()

    def delete(self, route): route.path.unlink(missing_ok=True); self.sync()

    def sync(self):
        """Makes the game's copy the same as ours. Only touches route files."""
        if not self.x64 or not self.x64.is_dir(): return
        target = self.x64 / "qroute-routes"; target.mkdir(exist_ok=True)
        ours = {p.name: p for p in self.folder.glob("*.route")}
        for p in target.glob("*.route"):
            if p.name not in ours: p.unlink()
        for name, p in ours.items():
            text = p.read_text(encoding="utf-8"); copy = target / name
            if not copy.exists() or copy.read_text(encoding="utf-8", errors="replace") != text: save(copy, text)

    # ---- the run: routes to do one after another ----
    def run(self): return [n for n in self._read("qroute-run.txt").splitlines() if n]
    def set_run(self, names):
        if self.x64 and self.x64.is_dir() and names != self.run(): save(self.x64 / "qroute-run.txt", "".join(f"{n}\n" for n in names))

    # ---- the mod ----
    def _read(self, name):
        try: return (self.x64 / name).read_text(encoding="utf-8", errors="replace") if self.x64 else ""
        except OSError: return ""

    def walk(self, before=False): return read_points(self._read("qroute-trail.1.txt" if before else "qroute-trail.txt"))

    def status(self, now=None):
        """What the mod says it is doing, or None when the game is not running."""
        d = dict(l.split("\t", 1) for l in self._read("qroute-status.txt").splitlines() if "\t" in l)
        try: fresh = abs((now or time.time()) - int(d.get("time", 0))) < 8
        except ValueError: fresh = False
        return d if fresh else None

    def ask(self, what, value):
        if self.x64: save(self.x64 / "qroute-cmd.txt", f"{time.time_ns()}\t{what}\t{value}\n")
