"""Whole-disc patches (.xdelta, .xdelta3, .vcdiff): VCDIFF (RFC 3284) with what xdelta3 adds to it (an application
header, an Adler-32 per window, LZMA sections).

  python xdelta.py info patch.xdelta
  python xdelta.py apply patch.xdelta source.iso out.iso

A patch comes from anywhere: every size and address it gives is checked, and nothing it says names a file to write.
"""
import ctypes
import lzma
import mmap
import msvcrt
import os
import shutil
import sys
import zlib

from texts import T

MAGIC = b"\xd6\xc3\xc4\x00"
EXTS = (".xdelta", ".xdelta3", ".vcdiff")
MAX_WINDOW = 1 << 28  # xdelta3 writes 8 MiB windows, 64 at most
SECONDARY = {1: "DJW", 2: "LZMA", 16: "FGK"}
NOOP, ADD, RUN, COPY = range(4)


class PatchError(ValueError):
    pass


def _code_table():
    """RFC 3284, section 5.6: 256 pairs of (instruction, size, mode)."""
    none = (NOOP, 0, 0)
    t = [((RUN, 0, 0), none)] + [((ADD, n, 0), none) for n in range(18)]
    t += [((COPY, n, m), none) for m in range(9) for n in [0, *range(4, 19)]]
    t += [((ADD, a, 0), (COPY, n, m)) for m in range(6) for a in range(1, 5) for n in range(4, 7)]
    t += [((ADD, a, 0), (COPY, 4, m)) for m in range(6, 9) for a in range(1, 5)]
    t += [((COPY, 4, m), (ADD, 1, 0)) for m in range(9)]
    assert len(t) == 256
    return t


TABLE = _code_table()


class Patch:
    """header: the names xdelta3 noted (application header), as text. windows(): headers only, the sections skipped."""

    def __init__(self, path):
        self.f, self.size = open(path, "rb"), os.path.getsize(path)
        if self.f.read(4) != MAGIC:
            raise PatchError(T("ce n'est pas un patch xdelta"))
        flags = self.byte()
        if flags & ~7:
            raise PatchError(T("version du format xdelta inconnue"))
        self.secondary = self.byte() if flags & 1 else 0
        if self.secondary not in (0, 2):
            raise PatchError(T("compression {0} non prise en charge", SECONDARY.get(self.secondary, self.secondary)))
        if flags & 2:
            raise PatchError(T("table de codes particulière non prise en charge"))
        self.header = self.read(self.number(), 1 << 20).decode("utf-8", "replace") if flags & 4 else ""
        self.start = self.f.tell()

    def close(self):
        self.f.close()

    def byte(self):
        b = self.f.read(1)
        if not b:
            raise PatchError(T("patch incomplet"))
        return b[0]

    def number(self):
        n = 0
        for _ in range(9):
            b = self.byte()
            n = n << 7 | b & 127
            if b < 128:
                return n
        raise PatchError(T("patch abîmé (nombre trop grand)"))

    def read(self, n, most=MAX_WINDOW):
        if n > most or n > self.size - self.f.tell():
            raise PatchError(T("patch incomplet ou abîmé"))
        return self.f.read(n)

    def window(self):
        """The next window's (flags, source size, source position, target size, compressed sections, section sizes,
        checksum or None), the file at its sections; None at the end."""
        if self.f.tell() == self.size:
            return None
        flags = self.byte()
        if flags & ~7 or flags & 3 == 3:
            raise PatchError(T("patch abîmé (fenêtre inconnue)"))
        size, at = (self.number(), self.number()) if flags & 3 else (0, 0)
        delta = self.number()
        end = self.f.tell() + delta
        target, packed = self.number(), self.byte()
        sizes = [self.number() for _ in range(3)]
        check = int.from_bytes(self.read(4), "big") if flags & 4 else None
        if target > MAX_WINDOW or size > 1 << 40 or packed & ~7 or packed and not self.secondary \
                or self.f.tell() + sum(sizes) != end or end > self.size:
            raise PatchError(T("patch incomplet ou abîmé"))
        return flags, size, at, target, packed, sizes, check

    def windows(self):
        self.f.seek(self.start)
        while w := self.window():
            self.f.seek(sum(w[5]), 1)
            yield w

    def summary(self):
        """(windows, size of the result, least size of the source, windows with a checksum)"""
        count = target = source = checked = 0
        for flags, size, at, length, _, _, check in self.windows():
            count, target, checked = count + 1, target + length, checked + (check is not None)
            if flags & 1:
                source = max(source, at + size)
        return count, target, source, checked


def _varint(b, i):
    n = 0
    while True:
        c = b[i]
        i += 1
        n = n << 7 | c & 127
        if c < 128:
            return n, i


def _decode(seg, base, seg_size, target, data, inst, addr):
    """One window's bytes. seg[base:base + seg_size]: its source segment."""
    out = bytearray(target)
    at = di = ii = ai = 0
    near, slot, same = [0] * 4, 0, [0] * 768
    n_inst, table = len(inst), TABLE
    while ii < n_inst:
        op = inst[ii]
        ii += 1
        for kind, size, mode in table[op]:
            if not kind:
                continue
            if not size:
                size, ii = _varint(inst, ii)
            end = at + size
            if end > target:
                raise PatchError(T("patch abîmé (fenêtre trop pleine)"))
            if kind == ADD:
                piece = data[di:di + size]
                if len(piece) != size:
                    raise PatchError(T("patch abîmé (données manquantes)"))
                out[at:end] = piece
                di += size
            elif kind == COPY:
                here = seg_size + at
                if mode < 6:
                    a, ai = _varint(addr, ai)
                    if mode == 1:
                        a = here - a
                    elif mode:
                        a += near[mode - 2]
                else:
                    a = same[(mode - 6) * 256 + addr[ai]]
                    ai += 1
                if not 0 <= a < here:
                    raise PatchError(T("patch abîmé (adresse hors du fichier)"))
                near[slot] = a
                slot = slot + 1 & 3
                same[a % 768] = a
                if a + size <= seg_size:
                    out[at:end] = seg[base + a:base + a + size]
                else:
                    p = at
                    if a < seg_size:  # begins in the source, goes on in what this window has made
                        p += seg_size - a
                        out[at:p] = seg[base + a:base + seg_size]
                        a = seg_size
                    a -= seg_size
                    period = p - a
                    if period >= end - p:
                        out[p:end] = out[a:a + end - p]
                    else:  # overlaps what it writes: a pattern repeated
                        out[p:end] = (bytes(out[a:p]) * ((end - p) // period + 1))[:end - p]
            else:
                out[at:end] = data[di:di + 1] * size
                if di >= len(data):
                    raise PatchError(T("patch abîmé (données manquantes)"))
                di += 1
            at = end
    if at != target:
        raise PatchError(T("patch abîmé (fenêtre incomplète)"))
    return out


class _Lzma:
    """A section of every window: one LZMA stream from the first to the last."""

    def __init__(self):
        self.stream = lzma.LZMADecompressor(lzma.FORMAT_XZ, memlimit=1 << 28)

    def __call__(self, packed):
        size, i = _varint(packed, 0)
        if size > MAX_WINDOW:
            raise PatchError(T("patch abîmé (section trop grande)"))
        out = [self.stream.decompress(packed[i:], size)]
        left = size - len(out[0])
        while left:  # what the stream keeps when it stops at the size asked
            more = self.stream.decompress(b"", left)
            if not more:
                raise PatchError(T("patch abîmé (section incomplète)"))
            out.append(more)
            left -= len(more)
        return b"".join(out)


def decode(patch, source, out=None):
    """Yields each window's bytes, checked against its Adler-32. source: bytes or a map of the file; out: the result so
    far, for the windows that copy from it (none given: refused)."""
    patch.f.seek(patch.start)
    unpack = [_Lzma() for _ in range(3)]
    done = 0
    try:
        while w := patch.window():
            flags, size, at, target, packed, sizes, check = w
            sections = [patch.read(n) for n in sizes]
            sections = [unpack[i](s) if packed & 1 << i else s for i, s in enumerate(sections)]
            if flags & 1:
                if at + size > len(source):
                    raise PatchError(T("le jeu est plus petit que celui attendu par le patch"))
                seg, base = source, at
            elif flags & 2:
                if at + size > done or out is None:
                    raise PatchError(T("patch abîmé (adresse hors du fichier)"))
                here = out.tell()
                out.seek(at)
                seg, base = out.read(size), 0
                out.seek(here)
            else:
                seg, base = b"", 0
            made = _decode(seg, base, size, target, *sections)
            if check is not None and zlib.adler32(made) != check:
                raise PatchError(T("ce jeu n'est pas celui pour lequel le patch a été fait"))
            done += target
            yield made
    except IndexError:
        raise PatchError(T("patch abîmé (section trop courte)")) from None
    except lzma.LZMAError as e:
        raise PatchError(T("patch abîmé ({0})", e)) from None


def fits(patch, source, tries=3):
    """Whether source is this patch's: its first windows that read it give the right Adler-32. None: no checksum to tell."""
    told = None
    with open(source, "rb") as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as m:
        reads = [w[0] & 1 and w[6] is not None for w in patch.windows()]
        try:
            for made, tells in zip(decode(patch, m), reads):
                if tells:
                    told, tries = True, tries - 1
                    if not tries:
                        break
        except PatchError:
            return False
    return told


def write_sparse(out, data):
    """Writes at the end of out (made sparse), its blocks of zeros left as holes: same content, no room on the disk."""
    at, i = out.tell(), 0
    while i < len(data):
        n = min(len(data) - i, 0x10000 - (at + i) % 0x10000)
        if data.count(0, i, i + n) == n:
            out.seek(n, 1)
        else:
            out.write(data[i:i + n])
        i += n


def apply(patch, source, dest, progress=lambda percent: None):
    """Writes dest, whole or not at all. The source is only read."""
    _, total, least, _ = patch.summary()
    if os.path.getsize(source) < least:
        raise PatchError(T("le jeu est plus petit que celui attendu par le patch"))
    free = shutil.disk_usage(os.path.dirname(os.path.abspath(dest))).free
    if free < total + (1 << 28):
        raise PatchError(T("pas assez de place : il faut {0} Go, il reste {1} Go", f"{(total + (1 << 28)) / 1e9:.1f}", f"{free / 1e9:.1f}"))
    part, done, shown = dest + ".part", 0, -1
    try:
        with open(source, "rb") as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as m, open(part, "w+b") as out:
            # FSCTL_SET_SPARSE; refused by a disk that is not NTFS: the holes are then plain zeros
            ctypes.windll.kernel32.DeviceIoControl(ctypes.c_void_p(msvcrt.get_osfhandle(out.fileno())), 0x900C4, None, 0,
                                                   None, 0, ctypes.byref(ctypes.c_ulong()), None)
            for made in decode(patch, m, out):
                write_sparse(out, made)
                done += len(made)
                if total and done * 100 // total > shown:
                    shown = done * 100 // total
                    progress(shown)
            if out.seek(0, 2) < total:  # ends with a hole: set by a last byte, as truncate() would take all its room
                out.seek(total - 1)
                out.write(b"\0")
        os.replace(part, dest)
    finally:
        if os.path.exists(part):
            os.remove(part)


def main():
    if len(sys.argv) not in (3, 5) or sys.argv[1] != {3: "info", 5: "apply"}[len(sys.argv)]:
        sys.exit(__doc__)
    try:
        patch = Patch(sys.argv[2])
        if sys.argv[1] == "info":
            count, target, source, checked = patch.summary()
            print(f"en-tête : {patch.header!r}\ncompression : {SECONDARY.get(patch.secondary, 'aucune')}\n"
                  f"{count} fenêtres, {checked} vérifiées ; résultat {target} octets, jeu d'au moins {source} octets")
        else:
            apply(patch, sys.argv[3], sys.argv[4], lambda p: print(f"{p} %", end="\r", flush=True))
    except PatchError as e:
        sys.exit(f"erreur : {e}")


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    main()
