#!/usr/bin/env python3
import argparse
import glob
import os
import struct
import subprocess

KEX_HDR_SIZE = 64

PROG_AREA_START = 0xC0300000
PROG_SLOT_SIZE = 0x00020000
PROG_STAGING_BASE = 0xC03E0000

MAX_PROGRAMS = (PROG_STAGING_BASE - PROG_AREA_START) // PROG_SLOT_SIZE


def run(cmd):
    print("  " + " ".join(cmd))
    subprocess.check_call(cmd)


def elf_entry(path):
    with open(path, "rb") as f:
        data = f.read(64)

    if len(data) < 52 or data[:4] != b"\x7FELF":
        raise SystemExit(f"{path}: not an ELF file")

    if data[4] != 1:
        raise SystemExit(f"{path}: not ELF32")

    return struct.unpack("<I", data[24:28])[0]


def main():
    parser = argparse.ArgumentParser(description="Build KerOS user programs")
    parser.add_argument("--cc", required=True)
    parser.add_argument("--ld", required=True)
    parser.add_argument("--objcopy", required=True)
    parser.add_argument("--cflags", default="")
    parser.add_argument("--build", required=True)
    parser.add_argument("--user", default="user")
    parser.add_argument("--template", default="user/prog.ld.in")
    parser.add_argument("--out", required=True)

    args = parser.parse_args()

    cflags = args.cflags.split()

    os.makedirs(args.out, exist_ok=True)

    with open(args.template, "r") as f:
        template = f.read()

    dirs = sorted(
        d for d in glob.glob(os.path.join(args.user, "*"))
        if os.path.isdir(d)
    )

    index = 0

    for srcdir in dirs:
        name = os.path.basename(srcdir)
        srcs = sorted(glob.glob(os.path.join(srcdir, "*.c")))

        if not srcs:
            continue

        if index >= MAX_PROGRAMS:
            raise SystemExit(f"too many programs, max {MAX_PROGRAMS}")

        base = PROG_AREA_START + index * PROG_SLOT_SIZE
        link_base = base + KEX_HDR_SIZE
        index += 1

        outdir = os.path.join(args.build, "user", name)
        os.makedirs(outdir, exist_ok=True)

        ld_path = os.path.join(outdir, "prog.ld")
        with open(ld_path, "w") as f:
            f.write(template.replace("@BASE@", f"0x{link_base:08X}"))

        objs = []

        for src in srcs:
            obj = os.path.join(
                outdir,
                os.path.splitext(os.path.basename(src))[0] + ".o"
            )

            run([args.cc] + cflags + ["-c", src, "-o", obj])
            objs.append(obj)

        elf = os.path.join(outdir, name + ".elf")

        run([
            args.ld,
            "-m", "elf_i386",
            "-nostdlib",
            "-static",
            "--build-id=none",
            "-T", ld_path,
            "-o", elf
        ] + objs)

        payload = os.path.join(outdir, name + ".payload")

        run([
            args.objcopy,
            "-O", "binary",
            elf,
            payload
        ])

        entry = elf_entry(elf)
        entry_offset = entry - base

        if entry_offset < KEX_HDR_SIZE:
            raise SystemExit(
                f"{name}: bad entry 0x{entry:08x}, base 0x{base:08x}"
            )

        with open(payload, "rb") as f:
            code = f.read()

        if KEX_HDR_SIZE + len(code) > PROG_SLOT_SIZE:
            raise SystemExit(f"{name}: program too large")

        name_bytes = name.encode("utf-8")[:15]

        header = struct.pack(
            "<4s6I16s5I",
            b"KEX1",
            1,
            base,
            entry_offset,
            len(code),
            0,
            0,
            name_bytes.ljust(16, b"\0"),
            0,
            0,
            0,
            0,
            0
        )

        outbin = os.path.join(args.out, name + ".bin")

        with open(outbin, "wb") as f:
            f.write(header)
            f.write(code)

        print(
            f"program {name}: base=0x{base:08X} "
            f"entry=+0x{entry_offset:X} "
            f"size={KEX_HDR_SIZE + len(code)}"
        )


if __name__ == "__main__":
    main()