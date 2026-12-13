#!/usr/bin/env python3
"""Puts edited scene files back into a .xip archive.

    tools/xip_pack.py Data/Xips/default.xip xips-source/default-desktop/harddrive.xap ...
    tools/xip_pack.py --check Data/Xips/default.xip xips-source/default-desktop/*.xap

Each file replaces the entry of the same name; everything else in the archive
stays as it is. Only plain files (.xap and the like) can be replaced: textures
and meshes are stored in their Xbox form. --check writes nothing and lists the
files that differ from what's packed.

Layout (theseus/render/xip_archive.h): a 16 byte header, the entries, the
sorted names, the name text, then the data the entries point into.
"""
import os
import struct
import sys

MAGIC = 0x30504958
GENERIC, MESH_REF = 0, 4    # a mesh ref's "offset" isn't one


def read(path):
    with open(path, 'rb') as f:
        d = f.read()
    magic, start, files, names, _ = struct.unpack_from('<IIHHI', d)
    if magic != MAGIC:
        sys.exit('%s is not a .xip archive' % path)
    entries = [list(struct.unpack_from('<IIII', d, 16 + 16 * i)) for i in range(files)]
    at = 16 + 16 * files
    pool = at + 4 * names
    index = {}
    for i in range(names):
        entry, off = struct.unpack_from('<HH', d, at + 4 * i)
        end = d.index(b'\0', pool + off)
        index[d[pool + off:end].decode('latin-1').lower()] = entry
    return d[:start], entries, index, d[start:]


def main(argv):
    check = '--check' in argv
    argv = [a for a in argv if a != '--check']
    if len(argv) < 2:
        sys.exit(__doc__)
    xip, changed = argv[0], 0
    head, entries, index, data = read(xip)
    for path in argv[1:]:
        name = os.path.basename(path)
        if name.lower() not in index:
            sys.exit('%s has no %s in it' % (xip, name))
        e = entries[index[name.lower()]]
        if e[2] != GENERIC:
            sys.exit('%s is a texture or mesh, which this cannot pack' % name)
        with open(path, 'rb') as f:
            new = f.read()
        offset, size = e[0], e[1]
        if data[offset:offset + size] == new:
            continue
        changed += 1
        print(('differs: ' if check else 'packed: ') + name)
        if check:
            continue
        # Everything after it moves. No padding: the loader reads the entries
        # one after another without seeking.
        after = min([x[0] for x in entries if x[2] != MESH_REF and x[0] >= offset + size] + [len(data)])
        data = data[:offset] + new + data[after:]
        for x in entries:
            if x[2] != MESH_REF and x[0] >= after and x is not e:
                x[0] += offset + len(new) - after
        e[1] = len(new)
    if check:
        return 1 if changed else 0
    if changed:
        out = bytearray(head)
        struct.pack_into('<I', out, 12, len(data))
        for i, x in enumerate(entries):
            struct.pack_into('<IIII', out, 16 + 16 * i, *x)
        with open(xip + '.tmp', 'wb') as f:
            f.write(out + data)
        os.replace(xip + '.tmp', xip)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
