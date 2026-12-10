"""Meshes of HAL's sysdolphin archives (Melee's .dat files), for j3d_meshes.py's meshes.bin: the primitive lists of
their PObjs. An archive: 32-byte header (file size, data size, relocation count...), data, then the offsets in the data
of every pointer. A PObj is found from its pointers: +0x08 its vertex descriptor, +0x10 its list, +0x0E the list's size
in 32-byte blocks; a descriptor and a list that both read correctly leave no doubt.
"""
import struct

DIRECT_COLOR = {0: 2, 1: 3, 2: 4, 3: 2, 4: 3, 5: 4}  # GXCompType of a colour -> bytes


def vertex_size(data, p):
    """Bytes of one vertex from the HSD_VtxDescList at p; None if it is not one."""
    size, last = 0, -1
    for _ in range(24):
        if p + 24 > len(data):
            return None
        attr, kind, cnt, comp = struct.unpack_from(">4I", data, p)
        if attr == 0xFF:
            return size or None
        order = 10 if attr == 25 else attr  # GX_VA_NBT is where the normal is
        if attr > 25 or kind > 3 or order <= last:
            return None
        last = order
        p += 24
        if kind == 0:
            continue
        if kind == 1:
            n = 1 if attr <= 8 else DIRECT_COLOR.get(comp) if attr in (11, 12) else None
            if n is None:
                return None
            size += n
        else:
            size += (kind - 1) * (3 if attr == 25 and cnt == 2 else 1)  # GX_NRM_NBT3: three indices
    return None


def refract_offset(data, p):
    """Where lbRefract_PObjLoad (fighters) copies a vertex's matrix index: its last texture matrix index; None if not."""
    n = 0
    last = None
    first = struct.unpack_from(">I", data, p)[0]
    while (attr := struct.unpack_from(">I", data, p)[0]) <= 8:
        last = n if attr >= 1 else last
        n, p = n + 1, p + 24
    return last if first == 0 and last is not None and last >= 2 else None


def refract(dl, vsize, offs):
    out, pos = bytearray(dl), 0
    while pos + 3 <= len(out) and out[pos] & 0xF8:
        count = struct.unpack_from(">H", out, pos + 1)[0]
        pos += 3
        for _ in range(count):
            if pos + vsize > len(out):
                return bytes(out)
            out[pos + offs] = out[pos]
            pos += vsize
    return bytes(out)


def lists(data):
    """(list bytes, vertex size) for every PObj of an archive."""
    if len(data) < 0x40:
        return
    total, dsize, nreloc = struct.unpack_from(">3I", data, 0)
    if total > len(data) or dsize + 0x20 + 4 * nreloc > len(data) or not nreloc:
        return
    body = data[0x20:0x20 + dsize]
    pointers = set(struct.unpack_from(f">{nreloc}I", data, 0x20 + dsize))
    for o in pointers:
        if o < 0x10 or o - 8 not in pointers or o + 4 > dsize:
            continue
        verts, flags, blocks, dl = struct.unpack_from(">IHHI", body, o - 8)
        if not blocks or dl + blocks * 32 > dsize:
            continue
        vsize = vertex_size(body, verts)
        if vsize and 0x80 <= body[dl] < 0xC0:
            dlist = body[dl:dl + blocks * 32]
            yield dlist, vsize
            offs = refract_offset(body, verts) if flags & 0x2000 else None
            if offs is not None:
                yield refract(dlist, vsize, offs), vsize
