#!/usr/bin/env python3
import argparse
import glob
import os
import re
import struct
import subprocess

KEX_HDR_SIZE = 64


def run(cmd):
    print("  " + " ".join(cmd))
    subprocess.check_call(cmd)


def read_layout(path):
    txt = open(path, "r").read()

    def num(name):
        m = re.search(r"#define\s+" + name + r"\s+(0x[0-9A-Fa-f]+|\d+)[uU]?", txt)
        if not m:
            raise SystemExit("cannot find %s in %s" % (name, path))
        return int(m.group(1), 0)

    start = num("PROG_AREA_START")
    end = num("PROG_AREA_END")
    slot = num("PROG_SLOT_SIZE")
    staging = end - slot
    maxp = (staging - start) // slot

    if maxp < 1:
        raise SystemExit("bad program layout")

    return start, slot, staging, maxp


def elf_entry(path):
    with open(path, "rb") as f:
        data = f.read(64)

    if len(data) < 52 or data[:4] != b"\x7FELF" or data[4] != 1:
        raise SystemExit("%s: not ELF32" % path)

    return struct.unpack("<I", data[24:28])[0]


def write_kex(out_path, name, base, entry_offset, payload, slot, version):
    if version == 1 and KEX_HDR_SIZE + len(payload) > slot:
        raise SystemExit("%s: too large (%d bytes, slot %d)"
                         % (name, KEX_HDR_SIZE + len(payload), slot))
    hdr = struct.pack("<4s6I16s5I",
                      b"KEX1", version, base, entry_offset,
                      len(payload), 0, 0,
                      name.encode("utf-8")[:15].ljust(16, b"\0"),
                      0, 0, 0, 0, 0)
    with open(out_path, "wb") as f:
        f.write(hdr)
        f.write(payload)


def main():
    ap = argparse.ArgumentParser(description="Build KerOS user programs")
    ap.add_argument("--cc", required=True)
    ap.add_argument("--ld", required=True)
    ap.add_argument("--objcopy", required=True)
    ap.add_argument("--fasm", default=os.environ.get("FASM", "fasm"))
    ap.add_argument("--cflags", default="")
    ap.add_argument("--build", required=True)
    ap.add_argument("--user", default="user")
    ap.add_argument("--template", default="user/prog.ld.in")
    ap.add_argument("--prog-header", default="kernel/include/kernel/prog.h")
    ap.add_argument("--out", required=True)
    a = ap.parse_args()

    start, slot, staging, maxp = read_layout(a.prog_header)
    print("layout: start=%08X slot=%X staging=%08X max=%d"
          % (start, slot, staging, maxp))

    cflags = a.cflags.split()
    os.makedirs(a.out, exist_ok=True)
    template = open(a.template, "r").read()

    dirs = sorted(d for d in glob.glob(os.path.join(a.user, "*"))
                  if os.path.isdir(d))

    idx = 0

    for srcdir in dirs:
        name = os.path.basename(srcdir)
        c_srcs = sorted(glob.glob(os.path.join(srcdir, "*.c")))
        asm_srcs = sorted(glob.glob(os.path.join(srcdir, "*.asm")))

        if not c_srcs and not asm_srcs:
            continue

        if idx >= maxp:
            raise SystemExit("too many programs (max %d)" % maxp)

        base = start + idx * slot
        link_base = base + KEX_HDR_SIZE
        idx += 1

        outdir = os.path.join(a.build, "user", name)
        os.makedirs(outdir, exist_ok=True)
        payload_path = os.path.join(outdir, name + ".payload")

        if c_srcs:
            ld_path = os.path.join(outdir, "prog.ld")
            with open(ld_path, "w") as f:
                f.write(template.replace("@BASE@", "0x%08X" % link_base))

            objs = []
            for src in c_srcs:
                obj = os.path.join(outdir,
                        os.path.splitext(os.path.basename(src))[0] + ".o")
                run([a.cc] + cflags + ["-fPIE", "-c", src, "-o", obj])
                objs.append(obj)

            elf = os.path.join(outdir, name + ".elf")
            run([a.ld, "-m", "elf_i386", "-nostdlib", "-static", "-pie",
                "--build-id=none", "-e", "prog_main", "-o", elf] + objs)
            run([a.objcopy, "-O", "binary", elf, payload_path])  # НЕ нужно
            # payload = сам ELF: загрузчик разберёт его сам
            with open(elf, "rb") as f:
                payload = f.read()
            write_kex(os.path.join(a.out, name + ".kex"),
                    name, 0, 0, payload, slot, 2)
            print("%-10s PIE base=0 entry=e_entry size=%d"
                % (name, KEX_HDR_SIZE + len(payload)))
            continue
        else:
            main_asm = None
            for cand in (name + ".asm", "main.asm", "prog.asm"):
                p = os.path.join(srcdir, cand)
                if os.path.isfile(p):
                    main_asm = p
                    break
            if main_asm is None:
                main_asm = asm_srcs[0]

            run([a.fasm, "-d", "BASE=0x%08X" % link_base,
                 main_asm, payload_path])

            entry_offset = KEX_HDR_SIZE
            kind = "ASM"

        with open(payload_path, "rb") as f:
            payload = f.read()

        write_kex(os.path.join(a.out, name + ".kex"),
                  name, base, entry_offset, payload, slot,2)

        print("%-10s %-3s base=%08X entry=+%X size=%d"
              % (name, kind, base, entry_offset, KEX_HDR_SIZE + len(payload)))


if __name__ == "__main__":
    main()