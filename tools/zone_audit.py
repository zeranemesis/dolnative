"""Read native scene names from a local game. A disc entry alone is not proof of play."""
import re
import struct
from pathlib import Path
import disc


def party_overlays(dol, game):
    """Resolve the actual overlay table, including regional gaps and reused minigames."""
    first, number = {"GMPE01": (9, 401), "GP5P01": (15, 501),
                     "GP6P01": (6, 601), "GP7P01": (7, 701)}[game]
    offsets, addresses, sizes = (struct.unpack_from(">18I", dol, pos) for pos in (0, 72, 144))
    names = {}
    for match in re.finditer(rb"dll/([\w.-]+)\.rel\x00", dol, re.I):
        for off, addr, size in zip(offsets, addresses, sizes):
            if off <= match.start() < off + size:
                names[addr + match.start() - off] = match[1].decode().lower()
                break
    anchor = f"m{number}dll"
    tables = []
    for ptr, name in names.items():
        if name != anchor:
            continue
        for match in re.finditer(re.escape(struct.pack(">I", ptr)), dol):
            base = match.start() - first * 8
            if base < 0:
                continue
            table = {}
            for i in range(160):
                if base + i * 8 + 4 > len(dol):
                    break
                key, = struct.unpack_from(">I", dol, base + i * 8)
                if key in names:
                    table[i] = names[key]
            if table.get(first + 1) == f"m{number+1}dll" and "selmenudll" in table.values():
                tables.append(table)
    if len(tables) != 1:
        raise ValueError(f"{game}: ambiguous or missing overlay table")
    return tables[0]


def melee_stages(dol):
    """GALE01 revision 2 external StKind -> base archive name, including aliases."""
    offsets, addresses, sizes = (struct.unpack_from(">18I", dol, pos) for pos in (0, 72, 144))

    def read(address, length):
        for off, addr, size in zip(offsets, addresses, sizes):
            start = off + address - addr
            if addr <= address and address + length <= addr + size and start + length <= len(dol):
                return dol[start:start + length]
        raise ValueError(f"unmapped Melee stage pointer {address:#x}")

    def word(address):
        return int.from_bytes(read(address, 4), "big")

    # The debug menu uses external indices, not the indices in the descriptor table.
    table = 0x803E9960
    if [word(table + i * 12) for i in range(6)] != [0, 1, 12, 16, 2, 4]:
        raise ValueError("unexpected Melee stage table (requires GALE01 revision 2)")
    stages = {}
    for i in range(1, 286):
        internal = word(table + i * 12)
        # External 21 has no descriptor. External 26 aliases Icicle Mountain,
        # but GrIm.dat has no StageParam for it and the game stops in ground.c.
        if i == 26 or internal in (0, 26):
            continue
        if internal > 70:
            raise ValueError(f"invalid internal stage {internal}")
        descriptor = word(0x803DFEDC + internal * 4)
        if not descriptor or word(descriptor) != internal:
            raise ValueError(f"invalid descriptor for stage {i}")
        path = read(word(descriptor + 8), 12).split(b"\0", 1)[0]
        match = re.fullmatch(rb"/(Gr\w+)(?:\.dat)?", path)
        if not match:
            raise ValueError(f"invalid stage archive for {i}")
        stages[i] = match[1].decode("ascii")
    return stages



def active_rel(header):
    """The disc can retain empty REL placeholders with no prolog section."""
    if len(header) < 0x40:
        return False
    section_count, = struct.unpack_from(">I", header, 12)
    return 0 < header[0x30] < section_count


def resource_group(game, path):
    """Group known resource paths. Groups need not correspond 1:1 to playable maps."""
    path = path.lower().removeprefix("files/")
    pattern = {
        "GZ2": r"res/stage/([^/]+/r\d+_\d+)\.arc",
        "GZL": r"res/stage/([^/]+/room\d+)\.arc",
        "GM4": r"course/([^/]+?)l?\.arc",
        "GMS": r"data/scene/([^/]+)\.szs",
        "G8M": r"m/([^/]+)/[cdst]",
        "G8S": r"fpack/stg/([^/]+)\.fpk",
        "GZ3": r"cdrom/\w+/bs/bg/([^/]+)/.+",
        "GD7": r"cdrom/\w+/bs/bg/([^/]+)/.+",
        "GAL": r"(gr\w+)\.(?:dat|usd|lat|frd|gmd|itd|spd)",
        "GLM": r"iwamoto/(map\d+/room\w+)\.(?:arc|bin|szp)",
        "G2M": r"(metroid\d+)\.pak",
        "GM8": r"(metroid\d+)\.pak",
        "GXS": r"((?:stg|chaostg|b_)\w+)\.rel",
        "GVJ": r"data/(core\d+)_\w+\.dat",
    }.get(game[:3])
    if pattern:
        m = re.fullmatch(pattern, path)
        if m:
            return m[1]
    return None


def sweep_errors(lines, expected, min_samples=2):
    """Check one continuous DOLN_PERF sweep. Keep teardown errors with the outgoing game."""
    index = 0
    current = None
    samples = 0
    leaving = False
    linked = False
    for line in lines:
        start = re.search(r"MP4 warp overlay \d+ -> (\d+)", line)
        if start:
            if current is not None and not leaving:
                yield f"{current}: missing return"
            current = int(start[1])
            if index >= len(expected) or expected[index][0] != current:
                yield f"{current}: unexpected overlay at position {index+1}"
            index += 1
            samples = 0
            linked = leaving = False
        elif current is None:
            continue
        elif not leaving and ("MP4 sweep return" in line or (linked and "objman>Ovl Return" in line)):
            if not linked or samples < min_samples:
                yield f"{current}: insufficient samples before return ({samples})"
            leaving = True
        elif "HuMem>memory" in line and "error" in line:
            phase = "exit" if leaving else "run"
            yield f"{current} {phase}: {line.strip()}"
        elif not leaving and index <= len(expected):
            if f"rel {expected[index-1][1].lower()} linked at" in line.lower():
                linked = True
            elif linked and line.startswith("perf:"):
                samples += 1
    if index != len(expected):
        yield f"expected {len(expected)} overlays, saw {index}"
    if current is not None and not leaving and (not linked or samples < min_samples):
        yield f"{current}: insufficient samples at end ({samples})"


def zone_reads(files, lines):
    """Match the actual media reads after a test request, ignoring preload path lookups."""
    by_offset = {offset: (path, size) for path, (offset, size) in files.items() if size}
    request = None
    seen = set()
    for line in lines:
        if "MP4 sweep return" in line:
            request = None
        if any(event in line for event in ("MP4 warp overlay", "MKDD course warp", "melee warp:",
                                           "sms: stage ", "zelda warp:")):
            request = line.strip()
            seen.clear()
        if not request:
            continue
        read = re.match(r"dvd: read disc ([0-9a-f]+) \+ ([0-9a-f]+), ([0-9a-f]+) bytes", line, re.I)
        if not read:
            continue
        base, delta, length = (int(value, 16) for value in read.groups())
        if base not in by_offset:
            continue
        path, size = by_offset[base]
        if not length or delta >= size or path in seen:
            continue
        seen.add(path)
        yield request, path


def audit(iso):
    """Read each file completely, recording checksums for later comparisons."""
    import hashlib
    with open(iso, "rb") as f:
        game = f.read(6).decode("ascii")
        files = disc.list_files(iso)
        overlays = {}
        if game in {"GMPE01", "GP5P01", "GP6P01", "GP7P01"}:
            overlays = {f"files/dll/{name}.rel": i for i, name in party_overlays(disc.dol_bytes(iso), game).items()}
        size = f.seek(0, 2)
        for path, (offset, length) in sorted(files.items(), key=lambda item: item[1][0]):
            if offset + length > size:
                raise ValueError(f"{game} {path}: outside disc image")
            f.seek(offset)
            remaining = length
            digest = hashlib.sha256()
            header = b""
            while remaining:
                data = f.read(min(remaining, 1024 * 1024))
                if not data:
                    raise EOFError(f"{game} {path}: incomplete read")
                if not header:
                    header = data[:64]
                digest.update(data)
                remaining -= len(data)
            group = resource_group(game, path)
            status = "read" if length else "empty"
            if path.lower() in overlays:
                if active_rel(header):
                    group = f"{overlays[path.lower()]}-{Path(path).stem.lower()}"
                else:
                    status = "no_prolog"
            yield game, path, length, digest.hexdigest(), group, status


if __name__ == "__main__":
    import argparse
    import csv
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("images", type=Path, nargs="+")
    parser.add_argument("--trace", type=Path, help="DOLN_TRACE_DVD log for one image")
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--melee-stages", action="store_true", help="list GALE01 rev 2 stage IDs and archive names")
    parser.add_argument("--sweep", help="check ordered Mario Party overlay IDs in a DOLN_PERF trace")
    args = parser.parse_args()
    if args.melee_stages:
        if len(args.images) != 1 or args.trace or args.sweep is not None:
            parser.error("--melee-stages requires a single disc and no trace or sweep")
        image = args.images[0]
        with image.open("rb") as f:
            if f.read(8) != b"GALE01\x00\x02":
                parser.error("--melee-stages requires GALE01 revision 2")
        stages = melee_stages(disc.dol_bytes(image))
        with args.out.open("x", encoding="utf-8", newline="") as out:
            writer = csv.writer(out)
            writer.writerow(("stage", "archive_stem"))
            writer.writerows(stages.items())
        raise SystemExit(0)
    if args.sweep is not None:
        if not args.trace or len(args.images) != 1:
            parser.error("--sweep requires --trace and one image")
        image = args.images[0]
        with image.open("rb") as f:
            game = f.read(6).decode("ascii")
        try:
            table = party_overlays(disc.dol_bytes(image), game)
            expected = [(int(i), table[int(i)]) for i in args.sweep.split(",")]
        except (ValueError, KeyError) as error:
            parser.error(f"invalid game or overlay in sweep ({error})")
        with args.trace.open(encoding="utf-8", errors="replace") as log:
            errors = list(sweep_errors(log, expected))
        if errors:
            parser.exit(1, "\n".join(errors) + "\n")
    if args.trace and len(args.images) != 1:
        parser.error("--trace requires exactly one image")
    with args.out.open("x", encoding="utf-8", newline="") as out:
        writer = csv.writer(out)
        if args.trace:
            writer.writerow(("request", "read_path"))
            with args.trace.open(encoding="utf-8", errors="replace") as log:
                writer.writerows(zone_reads(disc.list_files(args.images[0]), log))
            raise SystemExit(0)
        writer.writerow(("game", "path", "bytes", "sha256", "resource_group", "status"))
        for image in args.images:
            writer.writerows(audit(image))
            out.flush()
