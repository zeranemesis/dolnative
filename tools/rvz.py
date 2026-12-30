"""RVZ and WIA (compressed GameCube images) to ISO, without Dolphin.

  python rvz.py <disc.rvz> <out.iso>

Everything is big-endian. A header (0x48 bytes) and a disc record (0xDC, its first 0x80 bytes of the disc in clear), each
with its SHA-1, lead to two compressed tables: the regions of the disc and the groups, one per chunk of a region. A group
is a compressed chunk, a plain one, or nothing (zeros). In RVZ a chunk may also be packed: pieces of data between pieces
of Nintendo's padding, each of these told by the 17 words its generator started from (nkit.py has the same generator).
Checked: the SHA-1 of both records, the size of each piece, and, when the image was made from an NKit one, the CRC-32,
MD5 and SHA-1 of the whole disc it then keeps.
Zstandard, the usual compression of RVZ, came to Python's own library in 3.14: before it, the zstandard module.
"""
import bz2
import concurrent.futures
import hashlib
import lzma
import os
import struct
import sys
import zlib

import nkit

SECTOR = 0x8000  # the padding's generator starts again there
GAMECUBE = 1
NONE, PURGE, BZIP2, LZMA, LZMA2, ZSTD = range(6)


def zstd():
    """The function that decompresses a whole Zstandard frame, or None."""
    try:
        from compression.zstd import decompress
        return decompress
    except ImportError:
        pass
    try:
        import zstandard
        return lambda data: zstandard.ZstdDecompressor().decompressobj().decompress(data)
    except ImportError:
        return None


def _header(f, path):
    head = f.read(0x48)
    if len(head) < 0x48 or head[:4] not in (b"RVZ\1", b"WIA\1"):
        raise ValueError(f"{path}: not an RVZ or WIA image")
    size, digest = struct.unpack_from(">I20s", head, 0xC)
    disc = f.read(size)
    if hashlib.sha1(head[:0x34]).digest() != head[0x34:] or len(disc) < 0xDC or hashlib.sha1(disc).digest() != digest:
        raise ValueError(f"{path}: damaged")
    return head, disc


def readable(path):
    """Whether this Python can convert the image by itself."""
    with open(path, "rb") as f:
        _, disc = _header(f, path)
    kind, method = struct.unpack_from(">2I", disc)
    return kind == GAMECUBE and (method in (NONE, PURGE, BZIP2, LZMA, LZMA2) or method == ZSTD and zstd() is not None)


def _original(f, at, end):
    """(CRC-32, MD5, SHA-1) of the whole disc, that an image made from an NKit one keeps after the records, or None."""
    f.seek(at)
    data = f.read(48) if end - at >= 48 else b""
    return (int.from_bytes(data[8:12], "big"), data[12:28], data[28:48]) if data[:8] == b"NKIT  v1" else None


def _purged(data):
    """WIA's own compression: (place, size, bytes) pieces between zeros, and the SHA-1 of all that at the end."""
    if hashlib.sha1(data[:-20]).digest() != data[-20:]:
        raise ValueError("damaged image")
    out, at = bytearray(), 0
    while at < len(data) - 20:
        place, size = struct.unpack_from(">2I", data, at)
        out += bytes(place - len(out)) + data[at + 8:at + 8 + size]
        at += 8 + size
    return bytes(out)


def _lzma(method, props):
    if method == LZMA:
        first, size = props[0], int.from_bytes(props[1:5], "little")
        chain = {"id": lzma.FILTER_LZMA1, "dict_size": size, "lc": first % 9, "lp": first // 9 % 5, "pb": first // 45}
    else:
        size = 0xFFFFFFFF if props[0] >= 40 else (2 | props[0] & 1) << props[0] // 2 + 11
        chain = {"id": lzma.FILTER_LZMA2, "dict_size": size}
    return lambda data: lzma.LZMADecompressor(lzma.FORMAT_RAW, filters=[chain]).decompress(data)


def _unpacked(data, at):
    """A packed chunk, its padding made again. at: its place on the disc."""
    out, i = [], 0
    while i < len(data):
        size = int.from_bytes(data[i:i + 4], "big")
        i += 4
        if size >> 31:
            size &= 0x7FFFFFFF
            inside = at % SECTOR
            piece = nkit.padding(struct.unpack_from(">17I", data, i), inside + size)[inside:]
            i += 68
        else:
            piece = data[i:i + size]
            i += size
        if len(piece) != size:
            raise ValueError("damaged image")
        out.append(piece)
        at += size
    return b"".join(out)


def to_iso(src, dst):
    with open(src, "rb") as f:
        head, disc = _header(f, src)
        rvz, total = head[:3] == b"RVZ", int.from_bytes(head[0x24:0x2C], "big")
        kind, method, _, chunk = struct.unpack_from(">4I", disc)
        if kind != GAMECUBE:
            raise ValueError(f"{src}: not a GameCube disc")
        n_raw, raw_at, raw_size, n_groups, groups_at, groups_size, n_props = struct.unpack_from(">IQIIQIB", disc, 0xB4)
        props = disc[0xD5:0xD5 + n_props]
        plain = {NONE: bytes, PURGE: _purged, BZIP2: bz2.decompress, LZMA: None, LZMA2: None, ZSTD: zstd()}[method]
        if method in (LZMA, LZMA2):
            plain = _lzma(method, props)
        if plain is None:
            raise ValueError(f"{src}: Zstandard needs Python 3.14 or the zstandard module")

        def table(at, size, count, entry):
            f.seek(at)
            data = plain(f.read(size))
            if len(data) != count * entry:
                raise ValueError(f"{src}: damaged")
            return data
        regions = list(struct.iter_unpack(">2Q2I", table(raw_at, raw_size, n_raw, 24)))
        groups = list(struct.iter_unpack(">3I" if rvz else ">2I", table(groups_at, groups_size, n_groups, 12 if rvz else 8)))

        def chunk_of(job):
            data, group, at, want = job
            if data is None:
                return bytes(want)
            if not rvz or group[1] >> 31:
                data = plain(data)
            if rvz and group[2]:
                if len(data) != group[2]:
                    raise ValueError(f"{src}: damaged")
                data = _unpacked(data, at)
            if len(data) < want:
                if method != PURGE:  # it leaves out the zeros at the end
                    raise ValueError(f"{src}: damaged")
                data += bytes(want - len(data))
            return data[:want]

        def jobs():
            for start, size, first, count in regions:
                size += start % SECTOR  # the first region leaves out the 0x80 bytes that the disc record has
                start -= start % SECTOR
                for k in range(count):
                    place, stored = groups[first + k][:2]
                    stored &= 0x7FFFFFFF if rvz else 0xFFFFFFFF
                    f.seek(place << 2)
                    data = f.read(stored) if stored else None
                    if stored and len(data) != stored:
                        raise ValueError(f"{src}: incomplete")
                    yield data, groups[first + k], start + k * chunk, min(chunk, size - k * chunk)

        kept = _original(f, len(head) + len(disc), min(raw_at, groups_at))
        crc, md5, sha1 = 0, hashlib.md5(), hashlib.sha1()
        with open(dst, "wb") as out, concurrent.futures.ThreadPoolExecutor(min(4, os.cpu_count() or 1)) as pool:
            def put(data):
                nonlocal crc
                if out.tell() == 0:
                    data = disc[0x10:0x90] + data[0x80:]
                out.write(data)
                if kept:
                    crc = zlib.crc32(data, crc)
                    md5.update(data)
                    sha1.update(data)
            waiting = []
            for job in jobs():  # decompressed on several cores, a few chunks ahead of the writing
                waiting.append((job[2], pool.submit(chunk_of, job)))
                if len(waiting) > 32:
                    at, done = waiting.pop(0)
                    if out.tell() < at:
                        put(bytes(at - out.tell()))
                    put(done.result())
            for at, done in waiting:
                if out.tell() < at:
                    put(bytes(at - out.tell()))
                put(done.result())
            if out.tell() < total:
                put(bytes(total - out.tell()))
            size = out.tell()
        if size != total or kept and kept != (crc, md5.digest(), sha1.digest()):
            os.remove(dst)
            raise ValueError(f"{src}: damaged")
        return bool(kept)


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    if to_iso(sys.argv[1], sys.argv[2]):
        print("CRC-32, MD5, SHA-1: OK")


if __name__ == "__main__":
    main()
