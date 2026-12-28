"""Reader for Grim Dawn quest files (.qst, version 9): tasks, their objectives, conditions and actions."""
# SPDX-License-Identifier: GPL-3.0-only
import re, struct

# Payloads: s string, u 32-bit value, y byte, L list of strings.
CONDITIONS = {0: "sy", 1: "suy", 2: "u", 3: "u", 4: "u", 5: "y", 6: "su", 7: "sy", 8: "u", 9: "suy", 10: "Lu", 11: "suuy",
              13: "", 14: "suy", 15: "su", 16: "su", 17: "", 18: "sy", 19: "sy", 20: "sy", 21: "su", 22: "u", 23: "u",
              24: "u", 25: "uy", 26: "u", 27: "sy", 28: "uuu", 29: "uuu"}
ACTIONS = {1: "su", 2: "s", 3: "su", 4: "u", 5: "su", 6: "su", 7: "u", 8: "u", 9: "s", 10: "s", 12: "s", 13: "s", 14: "u",
           15: "u", 17: "s", 18: "u", 19: "s", 20: "su", 22: "s", 23: "su", 24: "su", 25: "u", 26: "u", 27: "u", 28: "sy"}
TASK_DONE, ITEM, KILL, TALK, TOKENS = 1, 9, 10, 17, (7, 18, 20)   # condition types
BEGIN_TASK, COMPLETE_TASK, GIVE_TOKEN = 1, 3, 9                    # action types


class _Reader:
    def __init__(self, blob, pos):
        self.b, self.p = blob, pos

    def u(self):
        v = struct.unpack_from("<I", self.b, self.p)[0]; self.p += 4
        return v

    def y(self):
        self.p += 1
        return self.b[self.p - 1]

    def s(self):
        n = self.u()
        if n > 4096:
            raise ValueError(f"bad string at {self.p - 4}")
        self.p += n
        return self.b[self.p - n:self.p].decode("latin1")

    def L(self):
        return [self.s() for _ in range(self.u())]

    def values(self, formats, kind, lua):
        if kind == lua:
            return [self.s(), [(self.u(), self.y(), self.u(), self.s()) for _ in range(self.u())]]
        return [getattr(self, c)() for c in formats[kind]]

    def conditions(self):
        out, n = [], self.u()
        if n:
            self.u()  # all / any
        for _ in range(n):
            kind, _, _ = self.u(), self.y(), self.u()
            out.append((kind, self.values(CONDITIONS, kind, 12)))
        return out

    def actions(self):
        out = []
        for _ in range(self.u()):
            kind, _ = self.u(), self.y()
            out.append((kind, self.values(ACTIONS, kind, 11)))
        return out

    def events(self):
        return [x for _ in range(self.u()) for x in (self.u(), self.conditions(), self.actions())[2]]


def parse(blob):
    """{task id: (objectives, actions)}; objectives: [[(type, values)]]. Raises unless every byte is understood."""
    if blob[:4] != b"QST2":
        raise ValueError("not a quest file")
    r = _Reader(blob, 4)
    version, end, _, _ = r.u(), r.u(), r.u(), r.u()
    tasks = {}
    for _ in range(r.u()):
        uid, _, actions, objectives = r.u(), r.u(), r.events(), []
        for _ in range(r.u()):
            r.u(); r.u()
            objectives.append(r.conditions()); actions += r.actions()
        actions += r.events()
        r.p += (version >= 8) + (version >= 9)
        tasks[uid] = (objectives, actions)
    if r.p != end:
        raise ValueError(f"quest data ended at {r.p}, expected {end}")
    return tasks


def conversation_actions(blob):
    """(tokens given, {(action, quest, task)}, items given) found in a .cnv conversation."""
    tokens, quests, items = set(), set(), set()
    for m in re.finditer(rb"\x09\0\0\0[\0-\x04](.)\0\0\0(\w+)", blob, re.S):
        if m[1][0] <= len(m[2]):
            tokens.add(m[2][:m[1][0]].decode())
    for m in re.finditer(rb"([\x01\x03])\0\0\0[\0-\x04](.)\0\0\0(quests/)", blob, re.S):
        p = m.start(3) + m[2][0]
        quests.add((m[1][0], blob[m.start(3):p].decode("latin1"), struct.unpack_from("<I", blob, p)[0]))
    for m in re.finditer(rb"\x06\0\0\0[\0-\x04](.)\0\0\0(records/items/)", blob, re.S):
        p = m.start(2) + m[1][0]
        if 0 < struct.unpack_from("<i", blob, p)[0]:  # a negative count takes the item away
            items.add(blob[m.start(2):p].decode("latin1"))
    return tokens, quests, items
