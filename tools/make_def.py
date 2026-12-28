#!/usr/bin/env python3
"""Write a .def that forwards every export of DLL to libogg_real.dll. Usage: make_def.py DLL OUT"""
import struct, sys
b = open(sys.argv[1], "rb").read()
o = struct.unpack_from("<I", b, 60)[0]
n, so = struct.unpack_from("<H", b, o + 6)[0], struct.unpack_from("<H", b, o + 20)[0]
secs = [struct.unpack_from("<8sIIII", b, o + 24 + so + 40 * i) for i in range(n)]
off = lambda r: next(r - va + ro for _, vs, va, rs, ro in secs if va <= r < va + max(vs, rs))
e = off(struct.unpack_from("<I", b, o + 24 + 112)[0])
base, count, names, _, ptrs, ords = struct.unpack_from("<6I", b, e + 16)
with open(sys.argv[2], "w") as f:
    print("LIBRARY libogg.dll\nEXPORTS", file=f)
    for i in range(names):
        p = off(struct.unpack_from("<I", b, off(ptrs) + 4 * i)[0])
        name = b[p:b.index(b"\0", p)].decode()
        print(f"  {name} = libogg_real.{name} @{base + struct.unpack_from('<H', b, off(ords) + 2 * i)[0]}", file=f)
