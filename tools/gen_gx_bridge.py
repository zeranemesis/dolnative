"""Generate runtime/gx_bridge_gen.c: PPC_NATIVE bridges from the game's GX calls to Aurora's GX.

Only functions whose arguments are all scalars (integers, enums, floats) or small colour structs are
generated; the rest (pointers to guest memory) are written by hand in runtime/gx_bridge.c and listed
by this script so none is forgotten.

Usage: python gen_gx_bridge.py <aurora> runtime/gx_bridge_gen.c
Functions Aurora declares but does not define (GXPoke*, ...) are left out: the game keeps its own code.
"""
import os
import re
import sys

INT_TYPES = {"u8", "u16", "u32", "s8", "s16", "s32", "BOOL", "bool", "GXBool", "int", "unsigned"}
FLOAT_TYPES = {"f32", "f64", "float", "double"}
# written by hand in gx_bridge.c even though their arguments are scalars (they also raise callbacks)
HAND_WRITTEN = {"GXDrawDone", "GXSetDrawDone", "GXEndDisplayList"}  # GXEndDisplayList: resumes a recorded FIFO
COLOR_TYPES = {"GXColor": "GXColor", "GXColorS10": "GXColorS10"}  # by value: a pointer in PPC EABI

PROTO = re.compile(r"^\s*(?:extern\s+)?([A-Za-z_][\w\s\*]*?)\s*\b(GX\w+)\s*\(([^;{)]*)\)\s*;", re.M)


def enums(text):
    names = set(re.findall(r"typedef\s+enum\s*\w*\s*{[^}]*}\s*(GX\w+)\s*;", text))
    names |= set(re.findall(r"typedef\s+(?:u8|u16|u32|s32|int)\s+(GX\w+)\s*;", text))
    return names


def classify(t, enum_names):
    t = t.replace("const ", "").strip()
    if "*" in t or "[" in t:
        return "ptr"
    if t in INT_TYPES or t in enum_names:
        return "int"
    if t in FLOAT_TYPES:
        return "float"
    if t in COLOR_TYPES:
        return "color"
    return "unknown"


def split_param(p):
    p = p.strip()
    m = re.match(r"(.*?)(\w+)\s*(\[[^\]]*\])?$", p)
    if not m:
        return p, ""
    t, name, arr = m.group(1).strip(), m.group(2), m.group(3) or ""
    if not t:  # unnamed parameter: the whole thing is the type
        return p, ""
    return t + arr, name


def implemented(lib_dir):
    names = set()
    for root, _, files in os.walk(lib_dir):
        for f in files:
            if f.endswith((".cpp", ".c")):
                src = open(os.path.join(root, f), encoding="utf-8", errors="replace").read()
                names |= set(re.findall(r"^[\w\s*]*?\b(GX\w+)\s*\([^;{]*?\)\s*(?:noexcept\s*)?\{", src, re.M))
    return names


def main(aurora, out_path):
    inc = os.path.join(aurora, "include", "dolphin", "gx")
    impl = implemented(os.path.join(aurora, "lib"))
    text = ""
    for name in sorted(os.listdir(inc)):
        if name.endswith(".h"):
            text += open(os.path.join(inc, name), encoding="utf-8").read() + "\n"
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    text = re.sub(r"//[^\n]*", "", text)
    enum_names = enums(text)
    seen, gen, manual = set(), [], []
    for ret, name, params in PROTO.findall(text):
        if name in seen or name not in impl or name in HAND_WRITTEN:
            continue
        seen.add(name)
        ret = ret.replace("static", "").replace("inline", "").strip()
        plist = [] if params.strip() in ("", "void") else [split_param(p) for p in params.split(",")]
        kinds = [classify(t, enum_names) for t, _ in plist]
        rkind = "void" if ret == "void" else classify(ret, enum_names)
        if any(k in ("ptr", "unknown") for k in kinds) or rkind in ("ptr", "unknown", "color"):
            manual.append(f"{ret} {name}({params.strip()})")
            continue
        gi, fi, stack, args, pre = 3, 1, 0, [], []

        def int_arg():
            # PPC EABI: r3-r10, then the caller's parameter area at 8(r1)
            nonlocal gi, stack
            if gi <= 10:
                gi += 1
                return f"c->r[{gi - 1}]"
            stack += 1
            return f"ld32(c->r[1] + {8 + 4 * (stack - 1)})"

        for (t, _), k in zip(plist, kinds):
            if k == "int":
                args.append(f"({t.replace('const ', '')}){int_arg()}")
            elif k == "float":
                if fi > 8:
                    break  # float arguments on the stack: none in GX so far
                args.append(f"({t})c->f[{fi}].d")
                fi += 1
            else:  # colour passed by reference to a copy
                v, p = f"col{len(pre)}", int_arg()
                if t.endswith("S10"):
                    pre.append(f"GXColorS10 {v} = {{(s16)ld16({p}), (s16)ld16({p} + 2), "
                               f"(s16)ld16({p} + 4), (s16)ld16({p} + 6)}};")
                else:
                    pre.append(f"GXColor {v}; memcpy(&{v}, ppc_host({p}), 4);")
                args.append(v)
        else:
            call = f"{name}({', '.join(args)})"
            if rkind == "int":
                call = f"c->r[3] = (uint32_t){call}"
            elif rkind == "float":
                call = f"c->f[1].d = {call}"
            gen.append(f"PPC_NATIVE({name}) {{ {' '.join(pre)} {call}; }}")
            continue
        manual.append(f"{ret} {name}({params.strip()})  /* float arguments on the stack */")

    with open(out_path, "w", encoding="utf-8", newline="\n") as f:
        f.write("/* Generated by tools/gen_gx_bridge.py from Aurora's GX headers: do not edit. */\n")
        f.write('#include "gx_bridge.h"\n\n')
        f.write("\n".join(gen) + "\n")
    print(f"{len(gen)} generated, {len(manual)} need a hand-written bridge:")
    for m in manual:
        print("  " + m)


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
