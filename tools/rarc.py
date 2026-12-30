"""Nintendo RARC archives (optionally Yaz0-compressed): files by path, e.g. "rels/mmem/d_a_andsw.rel"."""
import re
import struct


def sacomp(data):
    """Decompress Sonic Adventure DX's SaCompGC data (returns it unchanged if it is not): LZ over 32-bit words read
    from the low bits; a bit, then a byte, or a distance and a length."""
    if data[0x20:0x28] == b"SaCompGC":  # after the module's id and size
        data = data[0x20:]
    if data[:8] != b"SaCompGC":
        return data
    left = struct.unpack_from(">I", data, 8)[0] & 0x0FFFFFFF
    dist_bits, len_bits = data[12], data[13]
    words = iter(struct.unpack_from(f">{(len(data) - 16) // 4}I", data, 16))
    cur = have = 0

    def bits(n):
        nonlocal cur, have
        if have >= n:
            v = cur & (1 << n) - 1
            cur >>= n
            have -= n
            return v
        need = n - have
        w = next(words)
        v = cur << need | w & (1 << need) - 1
        cur, have = w >> need, 32 - need
        return v
    out = bytearray()
    while left > 0:
        if bits(1):
            out.append(bits(8))
            left -= 1
        else:
            dist, n = bits(dist_bits) + 1, bits(len_bits) + 2
            for _ in range(n):
                out.append(out[-dist])
            left -= n
    return bytes(out)


# What the 8 bits of a byte of Yaz0 announce: how many bytes to take as they are, 0 for each copy
RUNS = [tuple(len(run) if run[0] == "1" else 0 for run in re.findall("1+|0", f"{code:08b}")) for code in range(256)]


def yaz0(data):
    """Decompress Yaz0 data (returns it unchanged if it is not Yaz0)."""
    if data[:4] != b"Yaz0":
        return data
    size = struct.unpack_from(">I", data, 4)[0]
    out = bytearray()
    src = 16
    while len(out) <= size - 8 * 0x111:  # whole groups, by pieces; the last ones byte by byte, below
        runs = RUNS[data[src]]
        src += 1
        for run in runs:
            if run:
                out += data[src:src + run]
                src += run
                continue
            b1 = data[src]
            dist = ((b1 & 0x0F) << 8 | data[src + 1]) + 1
            src += 2
            n = b1 >> 4
            if n:
                n += 2
            else:
                n = data[src] + 0x12
                src += 1
            start = len(out) - dist
            if start < 0:  # before the beginning: zeros
                for at in range(start, start + n):
                    out.append(out[at] if at >= 0 else 0)
            elif dist >= n:
                out += out[start:start + n]
            else:  # the copy overlaps its own output: what it starts with, again and again
                out += (out[start:] * (n // dist + 1))[:n]
    if src > len(data):
        raise IndexError("Yaz0 data cut short")
    dst = len(out)
    out += bytes(size - dst)
    while dst < size:
        code = data[src]
        src += 1
        for bit in range(7, -1, -1):
            if dst >= size:
                break
            if code & (1 << bit):
                out[dst] = data[src]
                src += 1
                dst += 1
                continue
            b1, b2 = data[src], data[src + 1]
            src += 2
            dist = ((b1 & 0x0F) << 8 | b2) + 1
            n = b1 >> 4
            if n == 0:
                n = data[src] + 0x12
                src += 1
            else:
                n += 2
            start = dst - dist
            for k in range(n):  # copies may overlap their own output
                out[dst + k] = out[start + k] if start + k >= 0 else 0
            dst += n
    return bytes(out)


def files(data):
    """{path: bytes} for every file of a RARC archive."""
    data = yaz0(data)
    if data[:4] != b"RARC":
        raise ValueError("not a RARC archive")
    data_off = struct.unpack_from(">I", data, 0x0C)[0] + 0x20
    info = 0x20
    num_nodes, node_off, _, entry_off, _, str_off = struct.unpack_from(">IIIIII", data, info)
    node_off += info
    entry_off += info
    str_off += info

    def name(off):
        end = data.index(b"\0", str_off + off)
        return data[str_off + off:end].decode("ascii", "replace")

    nodes = [struct.unpack_from(">4sIHHI", data, node_off + i * 16) for i in range(num_nodes)]
    out = {}

    def walk(n, prefix):
        _, name_off, _, count, first = nodes[n]
        for e in range(first, first + count):
            _, _, attr, name_o, a, b = struct.unpack_from(">HHHHII", data, entry_off + e * 20)
            nm = name(name_o)
            if nm in (".", ".."):
                continue
            if attr >> 8 & 0x02:  # directory: a is the node index
                walk(a, f"{prefix}{nm}/")
            else:
                out[prefix + nm] = data[data_off + a:data_off + a + b]

    root = nodes[0]
    walk(0, f"{name(root[1])}/")
    return out


def replace(data, contents):
    """(the archive, uncompressed, with files replaced; the names not found in it). contents: {path: bytes}, a path
    with or without its first folders."""
    data = yaz0(data)
    names = list(files(data))
    todo, unknown = {}, []
    for path, new in contents.items():
        low = "/" + path.lower()
        found = [n for n in names if ("/" + n.lower()).endswith(low) or low.endswith("/" + n.lower())]
        if not found and low.count("/") > 1:  # its first folder called otherwise (another release of the game)
            found = [n for n in names if ("/" + n.lower()).endswith(low[low.index("/", 1):])]
        if len(found) == 1:
            todo[found[0]] = new
        else:
            unknown.append(path)
    data_off = struct.unpack_from(">I", data, 0x0C)[0] + 0x20
    out, body = bytearray(data[:data_off]), bytearray()
    entry_off = 0x20 + struct.unpack_from(">I", data, 0x2C)[0]
    sizes, moved = [0, 0, 0], {}  # in main memory, in ARAM, on the disc
    entries = sorted(entries_of(data), key=lambda e: (e[2], e[0]))  # by place: the three kinds each stay together
    for e, path, off, size, attr in entries:
        new = todo.get(path)
        if new is None and (off, size) in moved:  # the same data for two names
            place, n = moved[off, size]
        else:
            raw = data[data_off + off:data_off + off + size] if new is None else new
            place, n = len(body), len(raw)
            body += raw + bytes(-len(raw) % 32)
            sizes[0 if attr & 0x10 else 1 if attr & 0x20 else 2] += len(body) - place
            if new is None:
                moved[off, size] = place, n
            else:
                attr = attr & ~0x84 | (0x84 if new[:4] == b"Yaz0" else 0)
        at = entry_off + e * 20
        out[at + 4] = attr
        struct.pack_into(">II", out, at + 8, place, n)
    struct.pack_into(">I", out, 0x04, len(out) + len(body))
    struct.pack_into(">4I", out, 0x10, len(body), *sizes)
    return bytes(out + body), unknown


def entries_of(data):
    """(entry number, path, offset, size, attributes) of every file of an uncompressed archive."""
    num_nodes, node_off, _, entry_off, _, str_off = struct.unpack_from(">6I", data, 0x20)
    name = lambda o: data[0x20 + str_off + o:data.index(b"\0", 0x20 + str_off + o)].decode("ascii", "replace")  # noqa: E731
    nodes = [struct.unpack_from(">4sIHHI", data, 0x20 + node_off + i * 16) for i in range(num_nodes)]

    def walk(n, prefix):
        _, _, _, count, first = nodes[n]
        for e in range(first, first + count):
            _, _, attr, name_o, a, b = struct.unpack_from(">HHHHII", data, 0x20 + entry_off + e * 20)
            if name(name_o) in (".", ".."):
                continue
            if attr >> 8 & 0x02:
                yield from walk(a, f"{prefix}{name(name_o)}/")
            else:
                yield e, prefix + name(name_o), a, b, attr >> 8

    return walk(0, name(nodes[0][1]) + "/")


def prs(data, limit=1 << 30):
    """SEGA's PRS compression, its first `limit` bytes; raises ValueError or IndexError on what is not PRS."""
    out, p, bits = bytearray(), 0, 1

    def bit():
        nonlocal p, bits
        if bits == 1:
            bits = data[p] | 0x100
            p += 1
        b = bits & 1
        bits >>= 1
        return b

    while len(out) < limit:
        if bit():
            out.append(data[p])
            p += 1
            continue
        if bit():
            w = data[p] | data[p + 1] << 8
            p += 2
            if not w:
                break
            back, n = 0x2000 - (w >> 3), (w & 7) + 2
            if n == 2:
                n = data[p] + 1
                p += 1
        else:
            n = bit() << 1
            n += bit() + 2
            back = 0x100 - data[p]
            p += 1
        if back > len(out):
            raise ValueError("not PRS")
        for _ in range(n):  # copies may overlap their own output
            out.append(out[-back])
    return bytes(out)


def _selftest():
    # "ab", four bytes from two back, the end
    assert prs(b"\x93ab\xfe\x00\x00") == b"ababab"
    assert yaz0(b"Yaz0" + struct.pack(">I", 6) + bytes(8) + b"\xff" + b"abcdef") == b"abcdef"
    # "ab" then a back-reference of 4 bytes at distance 2: "ababab"
    assert yaz0(b"Yaz0" + struct.pack(">I", 6) + bytes(8) + b"\xc0ab\x20\x01") == b"ababab"
    # the same through the whole groups: literals, copies far, near, over themselves, long, and from before the beginning
    text = bytes(range(250)) * 20
    packed = b"".join(b"\xff" + text[i:i + 8] for i in range(0, 4000, 8)) + b"\x10\x01\xf3\x00\x00\x00\xee\x20\x04a\x5f\x9f\x00\x63\x01\x10\x00\x30\x01"
    whole = bytearray(text[:4000])
    for dist, n in ((0x1F4, 0x12), (1, 0x100), (5, 4)):
        for _ in range(n):
            whole.append(whole[-dist])
    whole += b"a"
    for dist, n in ((0xFA0, 7), (0x64, 0x13), (1, 3), (2, 5)):
        for _ in range(n):
            whole.append(whole[-dist])
    long = b"Yaz0" + struct.pack(">I", len(whole) + 4000) + bytes(8) + packed + b"".join(b"\xff" + text[i:i + 8] for i in range(0, 4000, 8))
    assert yaz0(long) == bytes(whole) + text[:4000]
    for cut in (17, 3000, len(long) - 1):
        try:
            yaz0(long[:cut])
        except IndexError:
            continue
        raise AssertionError(cut)


_selftest()
