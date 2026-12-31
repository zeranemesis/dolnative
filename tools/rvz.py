"""RVZ and WIA (compressed GameCube images) to ISO, without Dolphin.

  python rvz.py <disc.rvz> <out.iso>

Everything is big-endian. A header (0x48 bytes) and a disc record (0xDC, its first 0x80 bytes of the disc in clear), each
with its SHA-1, lead to two compressed tables: the regions of the disc and the groups, one per chunk of a region. A group
is a compressed chunk, a plain one, or nothing (zeros). In RVZ a chunk may also be packed: pieces of data between pieces
of Nintendo's padding, each of these told by the 17 words its generator started from (nkit.py has the same generator).
Checked: the SHA-1 of both records, the size of each piece, and, when the image was made from an NKit one, the CRC-32,
MD5 and SHA-1 of the whole disc it then keeps. The file comes from anywhere: every size it tells is held to what a disc can
have before any memory is taken for it, and whatever is wrong in it is a ValueError that leaves no image behind.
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
DISC = 1 << 32  # the places on a GameCube disc are 32-bit numbers (its own discs: 1 459 978 240 bytes)
CHUNK = 128 << 20  # wit's largest are 100 MiB, Dolphin's 2 MiB
TABLE = 64 << 20  # the largest disc in the smallest chunks: 1.5 MiB


def zstd():
    """The function that gives the first bytes of a Zstandard frame, or None."""
    try:
        from compression.zstd import ZstdDecompressor
        return lambda data, most: ZstdDecompressor().decompress(data, most)
    except ImportError:
        pass
    try:
        import zstandard
        return lambda data, most: zstandard.ZstdDecompressor().stream_reader(data).read(most)
    except ImportError:
        return None


def _header(f, path):
    head = f.read(0x48)
    if len(head) < 0x48 or head[:4] not in (b"RVZ\1", b"WIA\1"):
        raise ValueError(f"{path}: not an RVZ or WIA image")
    size, digest = struct.unpack_from(">I20s", head, 0xC)
    disc = f.read(min(size, 0x1000))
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


def _purged(data, most):
    """WIA's own compression: (place, size, bytes) pieces between zeros, and the SHA-1 of all that at the end."""
    if hashlib.sha1(data[:-20]).digest() != data[-20:]:
        raise ValueError("damaged image")
    out, at = bytearray(), 0
    while at < len(data) - 20:
        place, size = struct.unpack_from(">2I", data, at)
        if not len(out) <= place <= place + size <= most:
            raise ValueError("damaged image")
        out += bytes(place - len(out)) + data[at + 8:at + 8 + size]
        at += 8 + size
    return bytes(out)


def _lzma(method, props):
    if len(props) < (5 if method == LZMA else 1):
        raise ValueError("damaged image")
    if method == LZMA:
        first, size = props[0], int.from_bytes(props[1:5], "little")
        chain = {"id": lzma.FILTER_LZMA1, "lc": first % 9, "lp": first // 9 % 5, "pb": first // 45}
    else:
        size = 0xFFFFFFFF if props[0] >= 40 else (2 | props[0] & 1) << props[0] // 2 + 11
        chain = {"id": lzma.FILTER_LZMA2}
    # (nothing is repeated from further back than the first byte)
    return lambda data, most: lzma.LZMADecompressor(lzma.FORMAT_RAW, filters=[chain | {"dict_size": max(4096, min(size, most))}]).decompress(data, most)


def _held(plain):
    """The same, for no more bytes than expected, and one kind of error (each library has its own)"""
    def decompress(data, most):
        try:
            data = plain(data, most + 1)
        except MemoryError:
            raise
        except Exception as e:
            raise ValueError("damaged image") from e
        if len(data) > most:
            raise ValueError("damaged image")
        return data
    return decompress


def _unpacked(data, at, most):
    """A packed chunk, its padding made again. at: its place on the disc."""
    out, i = [], 0
    while i < len(data):
        size = int.from_bytes(data[i:i + 4], "big")
        i += 4
        packed, size = size >> 31, size & 0x7FFFFFFF
        most -= size
        if most < 0 or packed and len(data) - i < 68:
            raise ValueError("damaged image")
        if packed:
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
    done = False
    try:
        kept = _convert(src, dst)
        done = True
        return kept
    except (ValueError, struct.error) as e:
        raise ValueError(f"{src}: {e if isinstance(e, ValueError) else 'damaged'}") from e
    finally:
        if not done and os.path.exists(dst):
            os.remove(dst)


def _convert(src, dst):
    with open(src, "rb") as f:
        head, disc = _header(f, "header")
        rvz, total = head[:3] == b"RVZ", int.from_bytes(head[0x24:0x2C], "big")
        kind, method, _, chunk = struct.unpack_from(">4I", disc)
        if kind != GAMECUBE:
            raise ValueError("not a GameCube disc")
        n_raw, raw_at, raw_size, n_groups, groups_at, groups_size, n_props = struct.unpack_from(">IQIIQIB", disc, 0xB4)
        props = disc[0xD5:0xD5 + n_props]
        if method > ZSTD or not 0 < chunk <= CHUNK or chunk % SECTOR or not 0x90 <= total <= DISC:
            raise ValueError("damaged")
        plain = {NONE: lambda data, most: data, PURGE: _purged, ZSTD: zstd(),
                 BZIP2: lambda data, most: bz2.BZ2Decompressor().decompress(data, most)}.get(method)
        if method in (LZMA, LZMA2):
            plain = _lzma(method, props)
        if plain is None:
            raise ValueError("Zstandard needs Python 3.14 or the zstandard module")
        plain = _held(plain)

        def table(at, size, count, entry):
            if max(size, count * entry) > TABLE:
                raise ValueError("damaged")
            f.seek(min(at, DISC * 2))
            data = plain(f.read(size), count * entry)
            if len(data) != count * entry:
                raise ValueError("damaged")
            return data
        regions = [(start - start % SECTOR, size + start % SECTOR, first, count)  # the first one leaves out the 0x80 bytes that the disc record has
                   for start, size, first, count in struct.iter_unpack(">2Q2I", table(raw_at, raw_size, n_raw, 24))]
        groups = list(struct.iter_unpack(">3I" if rvz else ">2I", table(groups_at, groups_size, n_groups, 12 if rvz else 8)))
        end = 0
        for start, size, first, count in regions:  # one after the other, each with all its groups, on the disc
            if start < end or start + size > total or count != -(-size // chunk) or first + count > n_groups:
                raise ValueError("damaged")
            end = start + size

        def chunk_of(job):
            data, group, at, want = job
            if data is None:
                return bytes(want)
            if rvz and group[2] > 2 * chunk:
                raise ValueError("damaged")
            if not rvz or group[1] >> 31:
                data = plain(data, group[2] if rvz and group[2] else chunk)
            if rvz and group[2]:
                if len(data) != group[2]:
                    raise ValueError("damaged")
                data = _unpacked(data, at, chunk)
            if len(data) < want:
                if method != PURGE:  # it leaves out the zeros at the end
                    raise ValueError("damaged")
                data += bytes(want - len(data))
            return data[:want]

        def jobs():
            for start, size, first, count in regions:
                for k in range(count):
                    place, stored = groups[first + k][:2]
                    stored &= 0x7FFFFFFF if rvz else 0xFFFFFFFF
                    if stored > 2 * chunk + 0x1000:
                        raise ValueError("damaged")
                    f.seek(place << 2)
                    data = f.read(stored) if stored else None
                    if stored and len(data) != stored:
                        raise ValueError("incomplete")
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

            def reach(at):
                while (left := at - out.tell()) > 0:
                    put(bytes(min(left, 1 << 20)))
            waiting = []
            for job in jobs():  # decompressed on several cores, a few chunks ahead of the writing: 64 MiB of them at most
                waiting.append((job[2], pool.submit(chunk_of, job)))
                if len(waiting) > max(1, min(32, (64 << 20) // chunk)):
                    at, done = waiting.pop(0)
                    reach(at)
                    put(done.result())
            for at, done in waiting:
                reach(at)
                put(done.result())
            reach(total)
        if kept and kept != (crc, md5.digest(), sha1.digest()):
            raise ValueError("damaged")
        return bool(kept)


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    try:
        checked = to_iso(sys.argv[1], sys.argv[2])
    except ValueError as e:
        sys.exit(str(e))
    if checked:
        print("CRC-32, MD5, SHA-1: OK")


if __name__ == "__main__":
    main()
