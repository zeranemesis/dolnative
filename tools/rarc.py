"""Nintendo RARC archives (optionally Yaz0-compressed): files by path, e.g. "rels/mmem/d_a_andsw.rel"."""
import struct


def yaz0(data):
    """Decompress Yaz0 data (returns it unchanged if it is not Yaz0)."""
    if data[:4] != b"Yaz0":
        return data
    size = struct.unpack_from(">I", data, 4)[0]
    out = bytearray(size)
    src, dst = 16, 0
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
                out[dst + k] = out[start + k]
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


def _selftest():
    assert yaz0(b"Yaz0" + struct.pack(">I", 6) + bytes(8) + b"\xff" + b"abcdef") == b"abcdef"
    # "ab" then a back-reference of 4 bytes at distance 2: "ababab"
    assert yaz0(b"Yaz0" + struct.pack(">I", 6) + bytes(8) + b"\xc0ab\x20\x01") == b"ababab"


_selftest()
