#!/usr/bin/env python3
import argparse, glob, os, re, struct, subprocess

HDR = 64

def run(cmd):
    print("  " + " ".join(cmd), flush=True)
    subprocess.check_call(cmd)

def layout(path):
    txt = open(path).read()
    def num(n):
        m = re.search(r"#define\s+" + n + r"\s+(0x[0-9A-Fa-f]+|\d+)[uU]?", txt)
        if not m:
            raise SystemExit("missing " + n)
        return int(m.group(1), 0)
    return num("DRV_AREA_START"), num("DRV_SLOT_SIZE"), num("DRV_MAX")

def elf_entry(p):
    d = open(p, "rb").read(64)
    if d[:4] != b"\x7FELF":
        raise SystemExit("not ELF32: " + p)
    return struct.unpack("<I", d[24:28])[0]

ap = argparse.ArgumentParser()
ap.add_argument("--cc", required=True)
ap.add_argument("--ld", required=True)
ap.add_argument("--objcopy", required=True)
ap.add_argument("--fasm", default="fasm")
ap.add_argument("--cflags", default="")
ap.add_argument("--build", required=True)
ap.add_argument("--src", default="drivers")
ap.add_argument("--template", default="drivers/drv.ld.in")
ap.add_argument("--header", default="kernel/include/kernel/drv.h")
ap.add_argument("--out", required=True)
a = ap.parse_args()

start, slot, maxn = layout(a.header)
print("drv layout: start=%08X slot=%X max=%d" % (start, slot, maxn))

cflags = a.cflags.split()
tmpl = open(a.template).read()
os.makedirs(a.out, exist_ok=True)

idx = 0
for d in sorted(glob.glob(os.path.join(a.src, "*"))):
    if not os.path.isdir(d):
        continue
    if os.path.exists(os.path.join(d, ".skip")):
        continue

    name = os.path.basename(d)
    cs = sorted(glob.glob(os.path.join(d, "*.c")))
    asms = sorted(glob.glob(os.path.join(d, "*.asm")))
    if not cs and not asms:
        continue
    if idx >= maxn:
        raise SystemExit("too many drivers")

    base = start + idx * slot
    link = base + HDR
    idx += 1

    od = os.path.join(a.build, "drv", name)
    os.makedirs(od, exist_ok=True)
    payload = os.path.join(od, name + ".payload")

    if cs:
        ld = os.path.join(od, "drv.ld")
        open(ld, "w").write(tmpl.replace("@BASE@", "0x%08X" % link))
        objs = []
        for s in cs:
            o = os.path.join(od, os.path.splitext(os.path.basename(s))[0] + ".o")
            run([a.cc] + cflags + ["-c", s, "-o", o])
            objs.append(o)
        elf = os.path.join(od, name + ".elf")
        run([a.ld, "-m", "elf_i386", "-nostdlib", "-static",
             "--build-id=none", "-T", ld, "-o", elf] + objs)
        run([a.objcopy, "-O", "binary", elf, payload])
        entry = elf_entry(elf) - base
    else:
        main = None
        for c in (name + ".asm", "main.asm"):
            p = os.path.join(d, c)
            if os.path.isfile(p):
                main = p
                break
        if main is None:
            main = asms[0]
        run([a.fasm, "-d", "BASE=0x%08X" % link, main, payload])
        entry = HDR

    data = open(payload, "rb").read()
    if HDR + len(data) > slot:
        raise SystemExit(name + ": too large")

    hdr = struct.pack("<4s8I20s2I",
                      b"KDRV", 1, 1, 1,
                      base, entry, len(data), 0, 0,
                      name.encode()[:19].ljust(20, b"\0"),
                      0, 0)

    out = os.path.join(a.out, name + ".drv")
    open(out, "wb").write(hdr + data)
    print("%-12s base=%08X entry=+%X size=%d" % (name, base, entry, HDR + len(data)))