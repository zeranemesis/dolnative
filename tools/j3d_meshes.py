"""Static translation of the meshes of J3D models (zero emulation for geometry): at recompilation, every
model of the disc (.bmd/.bdl, also inside RARC/Yaz0 archives) has the primitive lists of its shapes
(SHP1 packets) turned into primitives (type, vertex count, vertex index bytes). The runtime finds a list
the game draws by a hash of its bytes and draws the primitives: no GPU command is read while the game runs.

python j3d_meshes.py game.iso out_meshes.bin

meshes.bin: "DNMS", u32 count, then per list: u64 hash (fnv1a below, of the list's bytes), u32 list size,
u32 primitive count, and per primitive: u8 opcode (type | vertex format), u16 vertex count, u32 byte
count, the bytes. Little-endian.
"""
import contextlib
import multiprocessing
import struct
import sys

import disc
import hsd_meshes
import pc
import rarc

FNV_OFFSET, FNV_PRIME = 0xCBF29CE484222325, 0x100000001B3


def fnv1a(data):
    """FNV-1a over little-endian 64-bit words (tail zero-padded), then xor the size; the runtime's mesh::hash."""
    h = FNV_OFFSET
    padded = data + bytes(-len(data) % 8)
    for (w,) in struct.iter_unpack("<Q", padded):
        h = ((h ^ w) * FNV_PRIME) & 0xFFFFFFFFFFFFFFFF
    return h ^ len(data)


def vertex_size(desc):
    """Bytes of one vertex: matrix indices direct (1 byte), everything else indexed (J3D uses no direct data)."""
    size = 0
    for attr, typ in desc:
        if attr <= 8:  # GX_VA_PNMTXIDX, GX_VA_TEXnMTXIDX: a direct byte
            size += 1
        elif typ == 2:  # GX_INDEX8
            size += 1
        elif typ == 3:  # GX_INDEX16
            size += 2
        elif typ != 0:
            return None  # direct vertex data: not a J3D layout this tool knows
    return size


def split(dl, vsize):
    """The primitives of a list of draw commands; None if the list holds anything else."""
    prims, pos = [], 0
    while pos < len(dl):
        op = dl[pos]
        if op == 0:  # padding
            pos += 1
            continue
        if not 0x80 <= op <= 0xBF:
            return None
        count = struct.unpack_from(">H", dl, pos + 1)[0]
        n = count * vsize
        if pos + 3 + n > len(dl):
            return None
        prims.append((op, count, dl[pos + 3:pos + 3 + n]))
        pos += 3 + n
    return prims


def add_tex_mtx_index(dl, stride, offs):
    """J3DShapeDraw::addTexMtxIndexInDL with valueBase 0: after the first offs bytes of each vertex, a copy of its
    matrix index; stops at the first command that is not a fan or strip; the new size rounded up to 32."""
    out, pos = bytearray(), 0
    while pos < len(dl):
        cmd = dl[pos]
        out.append(cmd)
        pos += 1
        if cmd not in (0xA0, 0x98):
            break
        n = struct.unpack_from(">H", dl, pos)[0]
        out += dl[pos:pos + 2]
        pos += 2
        for i in range(n):
            v = dl[pos + stride * i:pos + stride * (i + 1)]
            out += v[:offs] + bytes([v[0]]) + v[offs:]
        pos += stride * n
    return bytes(out + bytes(-len(out) % 32))


def shape_lists(j3d):
    """(list bytes, vertex size) for every packet of every shape of a J3D model."""
    if j3d[:4] != b"J3D2":
        return
    count = struct.unpack_from(">I", j3d, 0x0C)[0]
    off = 0x20
    for _ in range(count):
        if off + 8 > len(j3d):  # a model shorter than its header says (SMS, TWW): what is there
            break
        tag, size = struct.unpack_from(">4sI", j3d, off)
        if tag == b"SHP1":
            s = off
            nshapes = struct.unpack_from(">H", j3d, s + 0x08)[0]
            shape_off, _, _, desc_off, _, dl_off, _, packet_off = struct.unpack_from(">8I", j3d, s + 0x0C)
            for i in range(nshapes):
                e = s + shape_off + i * 0x28
                _, npackets, desc_rel, _, first_packet = struct.unpack_from(">BxHHHH", j3d, e)
                desc, d = [], s + desc_off + desc_rel
                while True:
                    attr, typ = struct.unpack_from(">II", j3d, d)
                    if attr == 0xFF:
                        break
                    desc.append((attr, typ))
                    d += 8
                vsize = vertex_size(desc)
                for p in range(first_packet, first_packet + npackets):
                    psize, poff = struct.unpack_from(">II", j3d, s + packet_off + p * 8)
                    dl = j3d[s + dl_off + poff:s + dl_off + poff + psize]
                    yield dl, vsize
                    if vsize and any(a == 0 for a, _ in desc):
                        # TP's addWarpMaterial copies the lists of every shape with a matrix index, a texture matrix
                        # index added (GX_VA_TEX0MTXIDX + the material's texgen count, 0-3): those copies too
                        for attr in range(1, 5):
                            offs = next((sum(vertex_size([e]) for e in desc[:k]) for k, (a, _) in enumerate(desc)
                                         if a > attr), None)
                            if offs is not None:
                                yield add_tex_mtx_index(dl, vsize, offs), vsize + 1
        if size == 0:
            break
        off += size


def walk(name, data, out, stats):
    if data[:4] == b"Yaz0":
        try:
            data = rarc.yaz0(data)
        except Exception:
            return
    if data[:4] == b"RARC":
        try:
            inner = rarc.files(data)
        except Exception:
            return
        for n, d in inner.items():
            walk(f"{name}:{n}", d, out, stats)
        return
    hsd = name.endswith((".dat", ".usd"))
    if data[:4] != b"J3D2" and not hsd:
        return
    stats["models"] += 1
    try:
        lists = list(hsd_meshes.lists(data) if hsd else shape_lists(data))
    except struct.error:  # a model this reading does not understand: its lists stay drawn as they are
        stats["unconverted"] += 1
        return
    for dl, vsize in lists:
        h = fnv1a(dl)
        if h in out:
            continue
        prims = split(dl, vsize) if vsize else None
        if prims is None:
            stats["unconverted"] += 1
            continue
        out[h] = (len(dl), prims)


def of_file(asked):
    """what one file of the disc holds"""
    iso, path, off, size = asked
    out, stats = {}, {"models": 0, "unconverted": 0}
    with open(iso, "rb") as f:
        f.seek(off)
        walk(path, f.read(size), out, stats)
    return out, stats


def convert(iso):
    with open(iso, "rb") as f:
        hsd = f.read(3) == b"GAL"  # Melee: sysdolphin archives
    asked = []
    for path, (off, size) in sorted(disc.list_files(iso).items()):
        low = path.lower()
        if low.endswith((".arc", ".bmd", ".bdl", ".szs", ".rarc")) or "/res/" in low or hsd and low.endswith((".dat", ".usd")):
            asked.append((iso, path, off, size))
    # unpacking them takes nearly all the time: on several processors, but for a few small files
    n = min(pc.processors(), 6, pc.memory()[1] >> 29, sum(size for *_, size in asked) >> 22)
    out, stats = {}, {"models": 0, "unconverted": 0}
    with multiprocessing.get_context("spawn").Pool(n) if n > 1 else contextlib.nullcontext() as pool:
        for found, counts in (pool.imap(of_file, asked, 4) if pool else map(of_file, asked)):  # in the order of the files
            for h, of_list in found.items():
                out.setdefault(h, of_list)
            for k in stats:
                stats[k] += counts[k]
    return out, stats


def write(out, path):
    with open(path, "wb") as f:
        f.write(b"DNMS" + struct.pack("<I", len(out)))
        for h, (size, prims) in out.items():
            f.write(struct.pack("<QII", h, size, len(prims)))
            for op, count, data in prims:
                f.write(struct.pack("<BHI", op, count, len(data)) + data)


def _selftest():
    assert fnv1a(b"") == FNV_OFFSET and fnv1a(b"a") == ((FNV_OFFSET ^ 0x61) * FNV_PRIME & (1 << 64) - 1) ^ 1
    dl = bytes([0x98, 0, 2, 1, 2, 3, 4, 0, 0])  # triangle strip, 2 vertices of 2 bytes, padding
    assert split(dl, 2) == [(0x98, 2, bytes([1, 2, 3, 4]))]
    assert split(bytes([0x61, 0, 0, 0, 0]), 2) is None  # a register write: not geometry
    assert hsd_meshes.refract(bytes([0x98, 0, 1, 7, 0x1E, 0, 9, 0]), 4, 2) == bytes([0x98, 0, 1, 7, 0x1E, 7, 9, 0])
    assert add_tex_mtx_index(bytes([0x98, 0, 1, 7, 9, 0]), 2, 1) == bytes([0x98, 0, 1, 7, 7, 9, 0]) + bytes(25)


if __name__ == "__main__":
    _selftest()
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    out, stats = convert(sys.argv[1])
    write(out, sys.argv[2])
    print(f"{stats['models']} models, {len(out)} lists converted, {stats['unconverted']} not")
