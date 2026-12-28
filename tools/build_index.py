#!/usr/bin/env python3
"""Build qroute.idx (quest targets, walkable areas, door links) from the installed game.

Read-only with regard to the game. Usage: build_index.py GAME_DIR OUTPUT
The proxy / Lua token-swap resolution follows GDCompanion's QuestNavigationIndex.
"""
# SPDX-License-Identifier: GPL-3.0-only
import collections, concurrent.futures, itertools, json, math, mmap, os, re, struct, subprocess, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gdformats as gd, questfile as qf

ROOTS = [("", "database/database.arz"), ("gdx1/", "gdx1/database/GDX1.arz"),
         ("gdx2/", "gdx2/database/GDX2.arz"), ("gdx3/", "gdx3/database/GDX3.arz")]
MAX_HUNT = 300     # a "kill N of these" record found in more levels than this is just "anywhere"
MAX_SOURCES = 60   # levels with containers/monsters that can drop a quest item
CROWD = 30         # past this many places, one per level is enough


# Steps that take several actions the quest files do not mention, such as making an item that melts a wall: tools/chains.json.
# Each entry replaces the places of one objective by stages. A stage is over once its "until" holds, or that of a later stage.
# "until": a token, or "item:<record>*<count>" for something held; a list means any of them. Places: "records", "item"
# (wherever that item comes from), and "own": what the objective had already. Neighbours marked "together" go in any order.
# "riftgates": gates by name, as good places to hunt; those marks stay after a visit. "part": stages shared by several chains. "after": objectives whose items are needed first. "blocks": objectives of the same
# step that are out of reach until the last stage is over. "if" and "unless": a token that decides whether the chain applies, for
# quests with two ways through; an objective may have a chain for each.
BOUNTY_TABLE = re.compile(r"quests/bounties(?!gdx3/bq_av)")  # the "av" ones come from Elder Noktukari in person
CHAINS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "chains.json")
# Achievement mode: each entry is a made-up quest with one step, whose stages work like those of a chain. "id" is Steam's name for it.
# "count": tokens to show progress from. "on": "ultimate" or "lower", when it only makes sense there. "follow": a quest and the token it ends with.
# "each": every chest or note of a kind, gone once this character has it: a token for chests, "lore:<record>" for notes.
# "group": "ascendant" for the second list (Alt+F9). "anywhere": there it counts without Ascendant mode being on as well.
ACHIEVEMENTS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "achievements.json")


def chain_groups(stages):
    """Yield (stage, conditions to have, conditions not to have) for every moment each stage is the one to do."""
    groups = []
    for s in stages:
        if s.get("together") and groups and groups[-1][0].get("together"):
            groups[-1].append(s)
        else:
            groups.append([s])
    until = lambda s: aslist(s.get("until") or [])
    for i, group in enumerate(groups):
        later = {u for g in groups[i + 1:] for s in g for u in until(s)}
        for s in group:
            for had in itertools.product(*(until(p) for p in (groups[i - 1] if i else []))):
                yield s, set(had), later | set(until(s))


def norm(s):
    return s.replace("\\", "/").strip().lstrip("/").lower()


def aslist(v):
    return v if isinstance(v, list) else [v]


KEEP = re.compile(r"^(questfile|taskuid|pool|name|loot|chance|class$|templatename$|description$|areadescription$|on[a-z]+$|conversation$|tables$|teleportnametag$|windowlocation[xy]$|[xy]position$|texture$|records?$|item|perpartymember|countsasoneshot$|pooltospawn|object\d|fixeditem|accessory\d|parts$|market(filename|staticitems|\w+table)$)", re.I)


def load_db(path):
    return {r: {k: v for k, v in f.items() if KEEP.match(k)} for r, f in gd.read_arz(path)}


def lua_swaps(source):
    """{function: [(record, required tokens, excluded tokens)]} for the ordered token swap idiom."""
    text = re.sub(r"--\[\[[\s\S]*?\]\]|--[^\r\n]*", "", source)
    tables = {}
    for m in re.finditer(r"local\s+(\w+)\s*=\s*orderedTable\s*\(\s*\)", text):
        name = re.escape(m[1])
        rows = re.findall(r"\b" + name + r'\s*\[\s*"([^"]*)"\s*\]\s*=\s*\{([^{}]*)\}', text)
        ok = bool(rows) and len(re.findall(r"\b" + name + r"\s*\[[^\]]*\]\s*=", text)) == len(rows)
        seen, links = [], []
        for token, body in rows:
            d = re.search(r'\bdbr\s*=\s*(?:"([^"]+\.dbr)"|nil)\s*(?:,|$)', body)
            if not d or not re.fullmatch(r"\w*", token):
                ok = False
                break
            if d[1]:
                links.append((norm(d[1]), (token,) if token else (), tuple(seen)))
            if not token:
                break
            seen.append(token)
        if ok:
            tables[m[1]] = links
    swaps, loose = {}, {}
    defs = list(re.finditer(r"\bfunction\s+([\w.]+)\s*\(([^)]*)\)", text))
    for i, d in enumerate(defs):
        body = text[d.end():defs[i + 1].start() if i + 1 < len(defs) else len(text)]
        end = re.search(r"^end\b", body, re.M)  # what follows belongs to the next function, not this one
        body = body[:end.start()] if end else body
        calls = list(re.finditer(r"TokenStateBasedObjectSwap\s*\(\s*(\w+)\s*,\s*\w+\s*,\s*(\w+)\s*\)", body))
        before = body[:calls[0].start()] if len(calls) == 1 else body
        first = d[2].split(",")[0].strip()
        if (len(calls) == 1 and calls[0][1] == first and calls[0][2] in tables and "SetCoords" not in body
                and all(c.strip() == "Server" for c in re.findall(r"\b(?:if|elseif)\s+(.*?)\s+then", before, re.S))
                and not re.search(r"\b(?:for|while|repeat|return)\b", before)):
            swaps[d[1]] = tables[calls[0][2]]
        else:  # weaker evidence: any record literal this callback (or a table it uses) names
            recs = {norm(x) for x in re.findall(r'"(records/[^"]+\.dbr)"', body)}
            for t in tables:
                if re.search(r"\b" + re.escape(t) + r"\b", body):
                    recs |= {l[0] for l in tables[t]}
            if recs:
                loose[d[1]] = [(r, (), ()) for r in sorted(recs)]
    # Wave fights: the placed script entity registers a key, and the table with that key lists what spawns there.
    waves = {m[1]: [norm(x) for x in re.findall(r'"(records/[^"]+\.dbr)"', m[2])]
             for m in re.finditer(r"\b(\w+)\.waves\s*=\s*\{([^{}]*)\}", text)}
    by_key = {m[2]: waves[m[1]] for m in re.finditer(r"\b(\w+)\.key\s*=\s*(\w+)", text) if m[1] in waves}
    for i, d in enumerate(defs):
        body = text[d.end():defs[i + 1].start() if i + 1 < len(defs) else len(text)]
        m = re.search(r"\bWaveEvent_OnAddToWorld\s*\(\s*\w+\s*,\s*(\w+)\s*\)", body)
        if m and m[1] in by_key:
            loose.setdefault(d[1], []).extend((r, (), ()) for r in by_key[m[1]])
    return swaps, loose


class Resolver:
    """Placed record -> records it can put into the world, with token conditions."""

    def __init__(self, db, swaps, loose):
        self.db, self.swaps, self.loose, self.memo = db, swaps, loose, {}

    def links(self, r):
        f = self.db.get(r, {})
        cls, tpl = str(f.get("Class", "")), norm(str(f.get("templateName", "")))
        pat = None
        if cls.lower().startswith("proxy") and not cls.lower().startswith("proxypool"):
            pat = r"pool(epic|legendary)?\d+$"
        if cls.lower() == "proxypool" or (not cls and tpl.endswith("/proxypool.tpl")):
            pat = r"name(champion)?\d+$"
        if tpl.endswith("/spawnondeathpool.tpl"):  # a boss's next form
            pat = r"name\d+$"
        if cls.lower().startswith("setpiece"):
            pat = r"(pool|object)\d+$|(parts|names)$"
        if cls.lower() == "proxyaccessorypool":
            pat = r"fixeditemname\d+$"
        if cls == "Proxy":
            pat = r"(pool(epic|legendary)?|accessory)\d+$"
        if cls == "Monster":
            pat = r"pooltospawnondeath$"
        if pat:
            for k, v in f.items():
                if re.match(pat, k, re.I):
                    for x in aslist(v):
                        if isinstance(x, str) and x.lower().endswith(".dbr"):
                            yield norm(x), (), (), 0
        cb = f.get("onAddToWorld")
        if isinstance(cb, str) and cb:
            for r2, req, exc in self.swaps.get(cb, ()):
                yield r2, req, exc, 0
            for r2, req, exc in self.loose.get(cb, ()):
                yield r2, req, exc, 1

    def expand(self, r):
        if r not in self.memo:
            out, stack = {}, [(r, frozenset(), frozenset(), 0, 0, frozenset([r]))]
            while stack:
                cur, req, exc, loose, depth, seen = stack.pop()
                key = (cur, req, exc)
                out[key] = min(loose, out.get(key, 9))
                if depth < 12:
                    for r2, q, e, l in self.links(cur):
                        nq, ne = req | set(q), exc | set(e)
                        if r2 not in seen and not nq & ne:
                            stack.append((r2, nq, ne, max(loose, l), depth + 1, seen | {r2}))
            self.memo[r] = [(k[0], k[1], k[2], l) for k, l in out.items()]
        return self.memo[r]


def token_scripts(sources):
    """{token: functions that give it to the player}, following calls between script functions."""
    bodies = {}
    for source in sources:
        text = re.sub(r"--\[\[[\s\S]*?\]\]|--[^\r\n]*", "", source)
        defs = list(re.finditer(r"\bfunction\s+([\w.]+)\s*\(", text))
        for a, b in zip(defs, defs[1:] + [None]):
            bodies[a[1]] = text[a.end():b.start() if b else len(text)]
    callers = collections.defaultdict(set)
    for name, body in bodies.items():
        for called in set(re.findall(r"[A-Za-z_][\w.]*(?=\s*\()", body)):
            if called in bodies and called != name:
                callers[called].add(name)
    out = collections.defaultdict(set)
    for name, body in bodies.items():
        for token in re.findall(r'\bGiveToken\w*\s*\([^()"]*"(\w+)"', body):
            todo = [(name, 0)]
            while todo:
                f, depth = todo.pop()
                if f not in out[token]:
                    out[token].add(f)
                    if depth < 3:
                        todo += [(c, depth + 1) for c in callers[f]]
    return out


def chest_tokens(sources):
    """{function: the token it gives}, for the short functions that run when a chest is opened."""
    out = {}
    for source in sources:
        text = re.sub(r"--\[\[[\s\S]*?\]\]|--[^\r\n]*", "", source)
        for name, body in re.findall(r"^function\s+([\w.]+)\s*\([^)]*\)(.*?)^end\b", text, re.M | re.S):
            if m := re.search(r'\bGiveToken\w*\s*\([^"\n]*"(\w+)"', body):
                out[name] = m[1]
    return out


def door_groups(blob):
    """Doors that lead to each other, as (from, to) lists. A cave or rift that opens at one of several spots, picked at random by the
    game, has a group of its own for each side, and the groups name each other. Everything else is one group."""
    groups = {}
    for kind in (b"Dungeon Entrances", b"Any Entity"):
        marker = struct.pack("<I", len(kind)) + kind
        p = -1
        while (p := blob.find(marker, p + 1)) >= 0:
            q = p + len(marker)
            n = struct.unpack_from("<I", blob, q)[0]; q += 4
            members = []
            for _ in range(n):
                uid = blob[q:q + 16]; q += 16
                ln = struct.unpack_from("<I", blob, q)[0]
                rec = norm(blob[q + 4:q + 4 + ln].decode("latin1")); q += 4 + ln
                members.append((uid, rec, blob[q:q + 16], struct.unpack_from("<3f", blob, q + 16))); q += 28
            count = struct.unpack_from("<I", blob, q + 16)[0]
            groups[blob[q:q + 16]] = members, [blob[q + 20 + 16 * i:q + 36 + 16 * i] for i in range(min(count, 16))]
    for members, partners in groups.values():
        known = [groups[p][0] for p in partners if p in groups]
        for other in known:
            yield members, other[:1]  # inside it is one place, so any of its spots will do to arrive at
        if not known:
            yield members, members


def components(levels):
    """Union levels that share an edge on the world grid: those are walkable neighbours."""
    par = list(range(len(levels)))

    def find(x):
        while par[x] != x:
            par[x] = par[par[x]]
            x = par[x]
        return x
    def family(name):
        m = re.match(r"levels/region0([a-z])", name.lower())
        return m[1] if m else "water" if "waterregions" in name.lower() else "other"

    def walkable(a, b):  # water tiles and the desert/Asterkarn border touch, but cannot be crossed
        return a == b or not ({a, b} & {"w", "water"} or {a, b} == {"g", "k"})
    fam = [family(l[0]) for l in levels]
    rect = [(o[0] + b[0] - b[3], o[2] + b[2] - b[5], o[0] + b[0] + b[3], o[2] + b[2] + b[5])
            for _, o, b, *_ in levels]
    for i, a in enumerate(rect):
        for j in range(i):
            c = rect[j]
            dx, dz = min(a[2], c[2]) - max(a[0], c[0]), min(a[3], c[3]) - max(a[1], c[1])
            if dx >= 0 and dz >= 0 and max(dx, dz) > 8 and walkable(fam[i], fam[j]):
                par[find(i)] = find(j)
    ids = {}
    return [ids.setdefault(find(i), len(ids)) for i in range(len(levels))]


def walking_map(world, map_file, output):
    """Real walking distances, when build/walkmap was compiled; otherwise the mod uses straight lines."""
    if os.path.exists(output):
        os.remove(output)  # never leave one from an older game version
    tool = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../build/walkmap")
    if not os.path.exists(tool):
        print("no build/walkmap: distances will be straight lines")
        return
    spots = "".join(f"{p} {n}\n" for l in world.levels if "endlessdungeon" not in l[0].lower()
                    for typ, p, n in world.level_chunks(l) if typ == 28)
    fd = map_file.fileno()
    if subprocess.run([tool, f"/proc/self/fd/{fd}", output], input=spots, text=True, pass_fds=[fd]).returncode:
        print("walking map failed: distances will be straight lines")
        if os.path.exists(output):
            os.remove(output)


def main(game, output):
    roots = [(d, a) for d, a in ROOTS if os.path.exists(os.path.join(game, a))]
    print("reading databases:", ", ".join(os.path.basename(a) for _, a in roots))
    with concurrent.futures.ProcessPoolExecutor(4) as pool:
        db = {}
        for part in pool.map(load_db, [os.path.join(game, a) for _, a in roots]):
            db.update(part)
    tags, quests, scripts, talks = {}, {}, {}, {}
    for d, _ in roots:
        arc = gd.Arc(os.path.join(game, d, "resources/Text_EN.arc"))
        for e in arc.entries:
            if e.lower().endswith(".txt"):
                for line in arc.read(e).decode("utf-8-sig", "replace").splitlines():
                    k, eq, v = line.partition("=")
                    if eq and v.strip():
                        tags[k.strip()] = re.sub(r"\{\^.\}|\[\w+\]|\^\w", "", v).strip()
        arc = gd.Arc(os.path.join(game, d, "resources/Quests.arc"))
        quests.update({"quests/" + norm(e): arc.read(e) for e in arc.entries if e.lower().endswith(".qst")})
        arc = gd.Arc(os.path.join(game, d, "resources/Conversations.arc"))
        talks.update({norm(e): qf.conversation_actions(arc.read(e)) for e in arc.entries if e.lower().endswith(".cnv")})
        arc = gd.Arc(os.path.join(game, d, "resources/Scripts.arc"))
        scripts.update({norm(e): arc.read(e).decode("utf-8", "replace") for e in arc.entries if e.lower().endswith(".lua")})
    swaps, loose = {}, {}
    for s in scripts.values():
        a, b = lua_swaps(s)
        swaps.update(a); loose.update(b)

    # The newest installed expansion ships the complete world.
    print("reading world map")
    with tempfile.TemporaryFile(dir=os.path.dirname(os.path.abspath(output))) as tmp:
        arc = gd.Arc(os.path.join(game, roots[-1][0], "resources/Levels.arc"))
        for chunk in arc.chunks("world001.map"):
            tmp.write(chunk)
        tmp.flush()
        world = gd.World(mmap.mmap(tmp.fileno(), 0, access=mmap.ACCESS_READ))
        levels, placed, gates = world.levels, collections.defaultdict(list), []
        for i, l in enumerate(levels):
            if "endlessdungeon" in l[0].lower():
                continue
            for rec, uid, _, pos in world.placements(l):
                placed[rec].append((i, pos))
                if uid and db.get(rec, {}).get("Class") == "StaticTeleporter":
                    gates.append((uid.hex(), i, pos, db[rec].get("description")))
        p, n = world.chunks[17][0]
        doors = list(door_groups(world.b[p:p + n]))
        walking_map(world, tmp, os.path.splitext(output)[0] + ".nav")
    comp = components(levels)

    # Which placed things yield which records.
    res = Resolver(db, swaps, loose)
    where = collections.defaultdict(list)   # record -> [(level, pos, req, exc, looseness)]
    for rec, spots in placed.items():
        for r2, req, exc, l in res.expand(rec):
            where[r2] += [(i, pos, req, exc, l) for i, pos in spots]

    bind = collections.defaultdict(set)     # (quest, uid) -> records
    for r, f in db.items():
        for k, v in f.items():
            if k.lower().startswith("questfile") and isinstance(v, str) and v:
                u = f.get("taskUID" + k[9:], 0)
                if isinstance(u, int) and u:
                    bind[(norm(v), u & 0xFFFFFFFF)].add(r)
    # Reverse loot references, to find what drops an unplaced quest item.
    parents = collections.defaultdict(set)
    for r, f in db.items():
        for k, v in f.items():
            if re.match(r"loot|item|tables|records?$|name\d|perpartymember|market", k, re.I):
                for x in aslist(v):
                    if isinstance(x, str) and x.lower().endswith(".dbr"):
                        parents[norm(x)].add(r)

    def sources(item):
        seen, todo, found = {item}, [(item, 0)], []
        while todo:
            r, depth = todo.pop()
            if where.get(r):
                found.append(r)
            elif depth < 5:
                for q in parents.get(r, ()):
                    if q not in seen:
                        seen.add(q); todo.append((q, depth + 1))
        return found

    def label(r):
        f = db.get(r, {})
        t = f.get("description") or f.get("AreaDescription") or ""
        return tags.get(t if isinstance(t, str) else "", "") or \
            re.sub(r"^npc_|_?\d+[a-z]?$", "", os.path.basename(r)[:-4]).replace("_", " ").title()

    # Who gives story tokens and starts or finishes quests.
    speakers, handlers = collections.defaultdict(set), collections.defaultdict(set)
    for r, f in db.items():
        if isinstance(f.get("conversation"), str) and f["conversation"]:
            speakers[re.sub(r"^conversations/", "", norm(f["conversation"]))].add(r)
        for k, v in f.items():
            if k.startswith("on") and k not in ("onAddToWorld", "onRemoveFromWorld", "onInitialUpdate") and isinstance(v, str) and v:
                handlers[v].add(r)
    givers, starters, finishers = (collections.defaultdict(set) for _ in range(3))
    for c, (tokens, acts, gifts) in talks.items():
        for item in gifts:
            parents[norm(item)] |= speakers[c]
        for t in tokens:
            givers[t] |= speakers[c]
        for act, q, u in acts:
            (starters if act == qf.BEGIN_TASK else finishers)[(norm(q), u)] |= speakers[c]
    for t, functions in token_scripts(scripts.values()).items():
        for f in functions:
            givers[t] |= handlers[f]
    parsed = {q: qf.parse(b) for q, b in quests.items()}
    token_quests = collections.defaultdict(set)
    for q, tasks in parsed.items():
        for _, actions in tasks.values():
            for kind, v in actions:
                if kind == qf.GIVE_TOKEN:
                    token_quests[v[0]].add(q)

    def is_npc(r):
        return str(db[r].get("Class", "")).startswith("Npc")

    def spots(records, kind, token=""):
        """Placements of these records; a token already held means the place is done with."""
        got = [(r, w) for r in records for w in where.get(r, ())]
        if any(w[4] == 0 for _, w in got):
            got = [g for g in got if g[1][4] == 0]
        if len(got) > CROWD:
            got = {(r, w[0]): (r, w) for r, w in got}.values()
        return [(r, i, pos, req, exc | {token} if token else exc, kind) for r, (i, pos, req, exc, _) in got if token not in req or not token]

    # Per objective: "T" places, "G" other quests that have to be done for it, "K" marks the final talk with an NPC,
    # "W" a place where an item from an earlier objective is used.
    targets, follow, talk, waits, stats, missing = set(), set(), set(), set(), collections.Counter(), []

    def emit(q, u, o, got):
        for r, i, pos, req, exc, kind in got:
            targets.add((q, u, o, i, tuple(round(c, 2) for c in pos), kind, label(r), ",".join(sorted(req)), ",".join(sorted(exc))))

    for q, tasks in sorted(parsed.items()):
        for u, (objectives, _) in tasks.items():
            bound = {r for r in bind.get((q, u), ()) if where.get(r)}
            npcs = {r for r in bound if is_npc(r)}
            things = {r for r in bound - npcs if db[r].get("Class") != "AreaOfInterest"}
            has_talk = any(c[0] == qf.TALK for cs in objectives for c in cs)
            for o, conditions in enumerate(objectives):  # by position: the game drops their ids on higher difficulties
                if any(c[0] == qf.TALK for c in conditions):
                    talk.add((q, u, o))
                    known = finishers[(q, u)] & npcs or npcs or {r for r in finishers[(q, u)] if where.get(r)}
                    got = spots(known, "talk") or spots(things, "quest")
                    emit(q, u, o, got)
                    stats["talk located"] += bool(got)
                    if not got:
                        missing.append((q, u, o, "talk"))
                    continue
                if any(c[0] in qf.TOKENS for c in conditions) and not any(c[0] == qf.ITEM for c in conditions):
                    waits |= {(q, u, o, e) for e in range(o) if any(c[0] == qf.ITEM for c in objectives[e])}
                got, linked = [], False
                for kind, v in conditions:
                    if kind == qf.ITEM:
                        r = norm(v[0])
                        place = spots([r], "item") or spots(sources(r), "item")
                        got += place if len(place) <= MAX_SOURCES else []
                    elif kind == qf.KILL:
                        hunt = spots({norm(r) for r in v[0]}, "hunt")
                        got += hunt if len(hunt) <= MAX_HUNT else []
                    elif kind in qf.TOKENS or kind == qf.TASK_DONE:
                        others = {norm(v[0])} if kind == qf.TASK_DONE else token_quests[v[0]]
                        for other in others - {q}:
                            follow.add((q, u, o, other, "" if kind == qf.TASK_DONE else v[0])); linked = True
                        if kind in qf.TOKENS:
                            place = spots(givers[v[0]], "place", v[0])
                            got += place if len(place) <= MAX_SOURCES else []
                # Then whatever the game marks for this step; people only when no separate talk step exists.
                got = got or spots(things, "quest") or spots(bound - npcs, "quest") or ([] if has_talk else spots(npcs, "talk"))
                emit(q, u, o, got)
                stats["work located" if got else "work linked"] += bool(got or linked)
                if not got and not linked:
                    missing.append((q, u, o, conditions))
    rifts = []
    for uid, i, pos, tag in gates:
        z = db.get(norm(levels[i][5][0]), {})
        z = z if z.get("TeleportNameTag") == tag else zones.get(tag)
        if z:
            rifts.append((uid, i, *(round(c, 2) for c in pos), z.get("WindowLocationX", 0), z.get("WindowLocationY", 0), tags.get(tag, "Riftgate")))
    with open(CHAINS, encoding="utf-8") as f:
        chains = json.load(f)
    with open(ACHIEVEMENTS, encoding="utf-8") as f:
        achievements = json.load(f)
    for a in achievements:
        a.update(quest="achievements/" + a["id"].lower(), task=1, objective=0)
        parsed[a["quest"]] = {1: ([[]], [])}
        if "follow" in a:
            follow.add((a["quest"], 1, 0, *a["follow"]))
    blocks, before = [], {}
    for c in chains["chains"] + [a for a in achievements if a["stages"]]:
        q, u, o = c["quest"], c["task"], c["objective"]
        own = before.setdefault((q, u, o), {t for t in targets if t[:3] == (q, u, o)})
        only, never = ({c[k]} if k in c else set() for k in ("if", "unless"))
        stages = [s for x in c["stages"] for s in (chains["parts"][x["part"]] if "part" in x else [x])]
        rows, lost = set(), u not in parsed.get(q, ())
        for s, need, forbid in chain_groups(stages):
            found = [(t[3], t[4], t[5], t[6], set(filter(None, t[7].split(","))), set(filter(None, t[8].split(",")))) for t in own if s.get("own")]
            names = s.get("records") or ("item" in s and sources(s["item"])) or []
            found += [(i, tuple(round(x, 2) for x in pos), "talk" if is_npc(r) else "quest", label(r), req, exc)
                      for n in ([names] if "group" not in c else [[n] for n in names])  # Ascendant: each boss by itself, a fixed spot of one says nothing of the others
                      for r, i, pos, req, exc, _ in spots(n, "")]
            gates = s.get("riftgates", ())
            found += [(r[1], tuple(r[2:5]), "area", r[7], set(), set()) for r in rifts if r[7] in gates]
            lost |= not found or not {r[7] for r in rifts}.issuperset(gates)
            for i, pos, kind, name, req, exc in found:
                have, lack = need | req | only, forbid | exc | never
                if not have & lack:
                    rows.add((q, u, o, i, pos, kind, s.get("label") or name, ",".join(sorted(have)), ",".join(sorted(lack))))
        if lost:  # a game update moved something: better the plain places than half a chain
            print("chain no longer fits the game:", q, u, o)
            continue
        targets -= own
        targets |= rows
        follow -= {f for f in follow if f[:3] == (q, u, o)}
        waits |= {(q, u, o, e) for e in c.get("after", ())}
        blocks += [(q, u, b, aslist(stages[-1]["until"])) for b in c.get("blocks", ())]
        stats["chains"] += 1
    for q, u, o, tokens in blocks:
        behind = {t for t in targets if t[:3] == (q, u, o)}
        targets -= behind
        targets |= {t[:7] + (",".join(sorted({*filter(None, t[7].split(",")), token})), t[8]) for t in behind for token in tokens}
    kinds = {"oneshot": lambda r, f: f.get("countsAsOneShot"), "secret": lambda r, f: "/secretchests/" in r and "ChestFound" in str(f.get("onOpen")),
             "lore": lambda r, f: f.get("Class") == "ItemNote"}
    opened = chest_tokens(scripts.values())
    for a in achievements:
        if "each" not in a:
            continue
        names = [r for r in list(where) if where[r] and kinds[a["each"]](r, db.get(r, {}))]
        for r in names:
            mark = "lore:" + r if a["each"] == "lore" else opened.get(db[r].get("onOpen")) or opened.get(f"{db[r].get('onOpen')}GlobalMP", "")
            if not mark:
                print("no token for", r)
            emit(a["quest"], 1, 0, spots([r], "quest", mark))
        print(f"{a['name']}: {len(names)} of them")
    # What is still without a place. Quests from a bounty table are left out: they get marks when that is easy, never by hand.
    found = {t[:3] for t in targets}
    missing = [m for m in missing if m[:3] not in found and not BOUNTY_TABLE.match(m[0])]
    stats["without a place"] = len(missing)
    # Task 0 of a followed quest: who starts it.
    for other in {f[3] for f in follow}:
        for (q, u), who in starters.items():
            if q == other:
                emit(q, 0, 0, spots(who, "talk"))
    by_uid = {l[6]: i for i, l in enumerate(levels)}
    links = set()

    def door_spot(i, arrival, rec):
        """The door itself; the link only stores where you appear in front of it."""
        near = [(math.dist(arrival, pos), pos) for j, pos in placed.get(rec, ()) if j == i]
        gap, pos = min(near, default=(99, arrival))
        return tuple(round(c, 2) for c in pos) if gap < 15 else arrival
    def ends(group):
        return [(by_uid[lu], tuple(round(a + b, 2) for a, b in zip(pos, levels[by_uid[lu]][1])), rec) for _, rec, lu, pos in group if lu in by_uid]
    for near, far in doors:
        spots_of = ends(near)
        several = f" (one of {len(spots_of)} spots)" if near is not far and len(spots_of) > 1 else ""
        for a in spots_of:
            for b in ends(far):
                # One-way exits are not entrances, and the beaver grotto stays shut without its secret items.
                if a[:2] != b[:2] and "exitpoint" not in a[2] and "beaverug_caveent" not in a[2]:
                    name = label(b[2] if "/setpiece_" in a[2] else a[2])  # the rock around a cave has no name of its own
                    links.add((a[0], door_spot(*a), b[0], b[1], name + several))

    # Riftgates: where they stand, and where their icon sits on the riftgate map.
    zones = {f["TeleportNameTag"]: f for f in db.values() if f.get("TeleportNameTag") and "WindowLocationX" in f}
    sections = [(os.path.basename(norm(f["texture"])), f.get("xPosition", 0), f.get("yPosition", 0)) for f in db.values()
                if norm(str(f.get("templateName", ""))).endswith("/worldmapsection.tpl") and f.get("texture")]

    tmp_out = output + ".tmp"
    with open(tmp_out, "w", encoding="utf-8", newline="\n") as f:
        print("QROUTE", 6, sep="\t", file=f)
        for i, l in enumerate(levels):
            print("L", i, *l[1], comp[i], norm(l[0]), sep="\t", file=f)
        for a, pa, b, pb, name in sorted(links):
            print("D", a, *pa, b, *pb, name, sep="\t", file=f)
        for q, u, o, i, pos, kind, name, req, exc in sorted(targets):
            print("T", q, u, o, i, *pos, kind, name, req, exc, sep="\t", file=f)
        for g in sorted(follow):
            print("G", *g, sep="\t", file=f)
        for k in sorted(talk):
            print("K", *k, sep="\t", file=f)
        for w in sorted(waits):
            print("W", *w, sep="\t", file=f)
        for r in sorted(rifts):
            print("R", *r, sep="\t", file=f)
        for a in achievements:
            print("A", a["quest"], a["id"], a["name"], a["hint"], a.get("on", ""), ",".join(a.get("count", ())),
                  a.get("group", ""), int(a.get("anywhere", False)), sep="\t", file=f)
        for s in sorted(set(sections)):
            print("M", *s, sep="\t", file=f)
        print("END", file=f)
    os.replace(tmp_out, output)
    print(f"{len(levels)} levels in {max(comp) + 1} areas, {len(links)} door links, {len(targets)} targets, {len(rifts)} riftgates")
    print("objectives:", dict(stats))
    if os.environ.get("QA_DEBUG"):
        for m in missing:
            print("unlocated", *m)


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[2])
