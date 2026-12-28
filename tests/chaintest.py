#!/usr/bin/env python3
"""Play through every chain in tools/chains.json against an index. Usage: chaintest.py qroute.idx

At each moment something has to be marked, only places of the stage at hand, and finishing that stage has to lead on.
Items used up on the way are taken away again, as the altar does.
"""
# SPDX-License-Identifier: GPL-3.0-only
import collections, json, os, sys

aslist = lambda v: v if isinstance(v, list) else [v]
data = json.load(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "../tools/chains.json"), encoding="utf-8"))
rows = collections.defaultdict(list)
for line in open(sys.argv[1], encoding="utf-8"):
    f = line.rstrip("\n").split("\t")
    if f[0] == "T":
        rows[f[1], int(f[2]), int(f[3])].append((f[9], set(filter(None, f[10].split(","))), set(filter(None, f[11].split(",")))))
chains = data["chains"]
extra = json.load(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "../tools/achievements.json"), encoding="utf-8"))
chains += [{**a, "quest": "achievements/" + a["id"].lower(), "task": 1, "objective": 0} for a in extra if a["stages"]]
bad = steps = 0
for c in chains:
    stages = [s for x in c["stages"] for s in (data["parts"][x["part"]] if "part" in x else [x])]
    untils = {u for s in stages for u in aslist(s.get("until") or [])}
    here = rows[c["quest"], c["task"], c["objective"]]
    # Story tokens the game sets along the way are not part of the chain; assume whatever each place asks for.
    path = {c["if"]} if "if" in c else set()
    def live(held):
        return [(n, need, no) for n, need, no in here if not (need & untils) - held and not no & held
                and not ("if" in c and c["if"] not in need) and not ("unless" in c and c["unless"] in need)]
    def play(order):
        """Finish stages in this order of preference; True when the last one was reached."""
        global steps
        held, todo = set(path), list(stages)
        while todo:
            steps += 1
            group = [todo[0]]
            while todo[0].get("together") and len(group) < len(todo) and todo[len(group)].get("together"):
                group.append(todo[len(group)])
            marks = {n for n, _, _ in live(held)}
            want = {s["label"] for s in group if "label" in s}
            if not marks or (len(want) == len(group) and marks != want):
                return f"with {sorted(held)}: marked {sorted(marks)}, expected {sorted(want)}"
            done = group[order % len(group)]
            todo.remove(done)
            if not done.get("until"):
                break
            if not done.get("together"):  # the ingredients went into this step
                held = {h for h in held if not h.startswith("item:")}
            # A signal shared with another stage means that one is over as well; use the one that is this stage's own.
            others = {u for s in stages if s is not done for u in aslist(s.get("until") or [])}
            own = [u for u in aslist(done["until"]) if u not in others] or aslist(done["until"])
            held.add(own[order % len(own)])
        return ""
    for order in range(4):
        if why := play(order):
            bad += 1
            print("FAIL", c["quest"], c["task"], c["objective"], why)
            break
print(f"{'FAIL' if bad else 'PASS'} {len(chains)} chains, {steps} moments, {bad} wrong")
sys.exit(bool(bad))
