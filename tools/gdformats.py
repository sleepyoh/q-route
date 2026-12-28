"""Read-only readers for Grim Dawn's ARC (v3), ARZ (v3) and compiled MAP files."""
# SPDX-License-Identifier: GPL-3.0-only
# ARC and MAP layouts follow GDCompanion (C) 2026 BunniBranch and contributors.
import ctypes, ctypes.util, struct

_lz4 = ctypes.CDLL(ctypes.util.find_library("lz4") or "liblz4.so.1")
_lz4.LZ4_decompress_safe.argtypes = [ctypes.c_char_p, ctypes.c_char_p, ctypes.c_int, ctypes.c_int]


def lz4_block(data, size):
    out = ctypes.create_string_buffer(size)
    n = _lz4.LZ4_decompress_safe(data, out, len(data), size)
    if n != size:
        raise ValueError(f"LZ4 block gave {n} bytes, expected {size}")
    return out.raw


class Arc:
    def __init__(self, path):
        self.f = open(path, "rb")
        magic, ver, files, recs, _, strsize, recoff = struct.unpack("<4s6I", self.f.read(28))
        if magic != b"ARC\0" or ver != 3:
            raise ValueError(f"unsupported ARC: {path}")
        self.f.seek(recoff)
        self.parts = list(struct.iter_unpack("<3I", self.f.read(12 * recs)))
        strings = self.f.read(strsize)
        self.entries = {}
        for t in struct.iter_unpack("<11I", self.f.read(44 * files)):
            size, nparts, first, nlen, noff = t[3], t[7], t[8], t[9], t[10]
            name = strings[noff:noff + nlen].split(b"\0")[0].decode("utf-8", "replace")
            if name:
                self.entries[name.replace("\\", "/")] = (size, nparts, first)

    def chunks(self, name):
        size, nparts, first = self.entries[name]
        for off, comp, plain in self.parts[first:first + nparts]:
            self.f.seek(off)
            raw = self.f.read(comp)
            yield raw if comp == plain else lz4_block(raw, plain)

    def read(self, name):
        return b"".join(self.chunks(name))


def read_arz(path):
    """Yield (record_path, {field: value or [values]})."""
    b = open(path, "rb").read()
    _, ver, rstart, _, rcount, sstart, ssize = struct.unpack_from("<HHIIIII", b, 0)
    if ver != 3:
        raise ValueError(f"unsupported ARZ version {ver}: {path}")
    strings, p, end = [], sstart, sstart + ssize
    while p < end:
        n = struct.unpack_from("<I", b, p)[0]; p += 4
        for _ in range(n):
            ln = struct.unpack_from("<I", b, p)[0]
            strings.append(b[p + 4:p + 4 + ln].decode("utf-8", "replace")); p += 4 + ln
    p = rstart
    for _ in range(rcount):
        nid, tlen = struct.unpack_from("<II", b, p); p += 8 + tlen
        off, comp, plain = struct.unpack_from("<III", b, p); p += 12 + 8
        d = lz4_block(b[off + 24:off + 24 + comp], plain)
        q, fields = 0, {}
        while q < len(d):
            typ, cnt, key = struct.unpack_from("<HHI", d, q); q += 8
            vals = struct.unpack_from("<%d%s" % (cnt, "f" if typ == 1 else "i"), d, q); q += 4 * cnt
            if typ == 2:
                vals = [strings[v] for v in vals]
            fields[strings[key]] = vals[0] if cnt == 1 else list(vals)
        yield strings[nid].replace("\\", "/").lower(), fields


class World:
    """Compiled world001.map: level table plus object placements."""

    def __init__(self, blob):
        if blob[:4] != b"MAP\t":
            raise ValueError("unsupported MAP header")
        self.b, self.levels, self.chunks = blob, [], {}
        end, p = 8 + struct.unpack_from("<I", blob, 4)[0], 8
        while p <= end - 8:
            typ, size = struct.unpack_from("<II", blob, p); p += 8
            self.chunks.setdefault(typ, []).append((p, size))
            if typ == 1:
                q = p + 4
                for _ in range(struct.unpack_from("<I", blob, p)[0]):
                    bounds = struct.unpack_from("<6i", blob, q)
                    origin = struct.unpack_from("<3i", blob, q + 24)
                    uid = blob[q + 36:q + 52]; q += 52
                    names = []
                    for _ in range(4):
                        n = struct.unpack_from("<I", blob, q)[0]
                        names.append(blob[q + 4:q + 4 + n].decode("utf-8", "replace")); q += 4 + n
                    off, ln = struct.unpack_from("<II", blob, q); q += 8
                    self.levels.append((names[3].replace("\\", "/"), origin, bounds, off, ln, names[:3], uid))
            p += size

    def level_chunks(self, level):
        off, ln = level[3], level[4]
        b = self.b
        if ln < 28 or b[off:off + 4] != b"LVL\x0f":
            return
        p, end = off + 28, off + ln
        while p <= end - 8:
            typ, size = struct.unpack_from("<II", b, p); p += 8
            yield typ, p, size
            p += size

    def placements(self, level):
        """Yield (record, 16-byte id or None, 56-byte record offset, (x, y, z) world)."""
        b, (ox, oy, oz) = self.b, level[1]
        for typ, p, size in self.level_chunks(level):
            if typ != 5:
                continue
            end = p + size
            n = struct.unpack_from("<I", b, p)[0]; p += 4
            names = []
            for _ in range(n):
                ln = struct.unpack_from("<I", b, p)[0]
                names.append(b[p + 4:p + 4 + ln].decode("utf-8", "replace").replace("\\", "/").lower()); p += 4 + ln
            count = struct.unpack_from("<I", b, p)[0]; p += 4
            for _ in range(count):
                if p + 56 > end:
                    break
                idx = struct.unpack_from("<I", b, p)[0]
                x, y, z = struct.unpack_from("<3f", b, p + 40)
                has_id = struct.unpack_from("<I", b, p + 52)[0]
                if idx >= n or has_id > 1:
                    raise ValueError(f"misaligned placements in {level[0]}")
                uid = b[p + 56:p + 72] if has_id else None
                yield names[idx], uid, p, (x + ox, y + oy, z + oz)
                p += 72 if has_id else 56
            if p != end:
                self.trailing = getattr(self, "trailing", 0) + 1
