#!/usr/bin/env python3
import argparse
import os
import struct
import sys

BLOCK = 512
MAGIC = b"KerFS0\x00\x00"

TYPE_FREE = 0
TYPE_FILE = 1
TYPE_DIR = 2

FAT_FREE = 0
FAT_EOF = 0xFFFFFFFF
FAT_META = 0xFFFFFFFE

INODE_SIZE = 32
DIRENT_SIZE = 64
NAME_MAX = 57
ROOT_INO = 1


def ceil_div(a, b):
    return (a + b - 1) // b


class KerFSBuilder:
    def __init__(self, total_blocks):
        self.total = total_blocks

        # Достаточно консервативный лимит инодов.
        self.inode_count = max(64, min(4096, total_blocks // 16))
        self.inode_table_start = 1
        self.inode_blocks = ceil_div(self.inode_count * INODE_SIZE, BLOCK)
        self.fat_start = self.inode_table_start + self.inode_blocks
        self.fat_blocks = ceil_div(total_blocks * 4, BLOCK)
        self.data_start = self.fat_start + self.fat_blocks

        if self.data_start >= total_blocks:
            raise SystemExit("filesystem too small")

        self.image = bytearray(total_blocks * BLOCK)
        self.fat = [FAT_FREE] * total_blocks

        for b in range(self.data_start):
            self.fat[b] = FAT_META

        self.inodes = {
            0: {
                "type": TYPE_FREE,
                "flags": 0,
                "size": 0,
                "first": 0,
                "count": 0,
                "parent": 0,
            }
        }

        self.dir_entries = {}
        self.next_inode = 1
        self.free_scan = self.data_start

    def new_inode(self, typ, parent):
        if self.next_inode >= self.inode_count:
            raise SystemExit("out of inodes")

        ino = self.next_inode
        self.next_inode += 1

        self.inodes[ino] = {
            "type": typ,
            "flags": 0,
            "size": 0,
            "first": 0,
            "count": 0,
            "parent": parent,
        }

        return ino

    def update_inode(self, ino, **kwargs):
        self.inodes[ino].update(kwargs)

    def alloc_block(self):
        ranges = (
            range(self.free_scan, self.total),
            range(self.data_start, self.free_scan),
        )

        for r in ranges:
            for b in r:
                if self.fat[b] == FAT_FREE:
                    self.fat[b] = FAT_EOF
                    self.free_scan = b + 1
                    return b

        raise SystemExit("filesystem full")

    def write_stream(self, data):
        if not data:
            return 0, 0

        first = 0
        prev = 0
        count = 0

        for off in range(0, len(data), BLOCK):
            b = self.alloc_block()

            if count == 0:
                first = b

            if prev:
                self.fat[prev] = b

            self.fat[b] = FAT_EOF

            chunk = data[off:off + BLOCK]
            self.image[b * BLOCK:b * BLOCK + len(chunk)] = chunk

            prev = b
            count += 1

        return first, count

    def add_file(self, path, parent):
        ino = self.new_inode(TYPE_FILE, parent)

        with open(path, "rb") as f:
            data = f.read()

        first, count = self.write_stream(data)
        self.update_inode(ino, size=len(data), first=first, count=count)

        return ino

    def add_dir(self, path, parent):
        ino = self.new_inode(TYPE_DIR, parent)

        entries = [
            (".", ino),
            ("..", parent),
        ]

        for entry in sorted(os.scandir(path), key=lambda e: e.name):
            name_bytes = entry.name.encode("utf-8")

            if len(name_bytes) > NAME_MAX:
                raise SystemExit(f"name too long: {entry.name}")

            if entry.is_dir(follow_symlinks=False):
                child = self.add_dir(entry.path, ino)
            elif entry.is_file(follow_symlinks=False):
                child = self.add_file(entry.path, ino)
            else:
                continue

            entries.append((entry.name, child))

        self.dir_entries[ino] = entries
        return ino

    def finalize_dirs(self):
        for ino, entries in self.dir_entries.items():
            data = b""

            for name, child in entries:
                name_bytes = name.encode("utf-8")
                data += struct.pack("<IH58s", child, len(name_bytes), name_bytes)

            first, count = self.write_stream(data)
            self.update_inode(ino, size=len(data), first=first, count=count)

    def serialize_inodes(self):
        base = self.inode_table_start * BLOCK

        for ino in range(self.inode_count):
            info = self.inodes.get(
                ino,
                {
                    "type": TYPE_FREE,
                    "flags": 0,
                    "size": 0,
                    "first": 0,
                    "count": 0,
                    "parent": 0,
                },
            )

            rec = struct.pack(
                "<HHIIII3I",
                info["type"],
                info["flags"],
                info["size"],
                info["first"],
                info["count"],
                info["parent"],
                0,
                0,
                0,
            )

            pos = base + ino * INODE_SIZE
            self.image[pos:pos + INODE_SIZE] = rec

    def serialize_fat(self):
        base = self.fat_start * BLOCK

        for i, v in enumerate(self.fat):
            pos = base + i * 4
            self.image[pos:pos + 4] = struct.pack("<I", v)

    def serialize_super(self):
        free_blocks = sum(1 for v in self.fat if v == FAT_FREE)

        rec = struct.pack(
            "<8s9I",
            MAGIC,
            BLOCK,
            self.total,
            self.inode_table_start,
            self.inode_count,
            self.fat_start,
            self.fat_blocks,
            self.data_start,
            ROOT_INO,
            free_blocks,
        )

        self.image[:len(rec)] = rec

    def build(self, source_dir, output_path):
        if not os.path.isdir(source_dir):
            raise SystemExit(f"source directory not found: {source_dir}")

        root = self.add_dir(source_dir, ROOT_INO)
        if root != ROOT_INO:
            raise SystemExit("internal error: root inode is not 1")

        self.finalize_dirs()
        self.serialize_inodes()
        self.serialize_fat()
        self.serialize_super()

        with open(output_path, "wb") as f:
            f.write(self.image)

        print(
            f"KerFS: {self.total} blocks, "
            f"inodes={self.inode_count}, "
            f"data_start={self.data_start}, "
            f"used_inodes={self.next_inode}"
        )


def main():
    parser = argparse.ArgumentParser(description="Build KerFS image")
    parser.add_argument("source", help="source directory")
    parser.add_argument("output", help="output fs image")
    parser.add_argument("--sectors", type=int, default=32768,
                        help="filesystem size in 512-byte sectors")

    args = parser.parse_args()

    if args.sectors < 1024:
        raise SystemExit("--sectors is too small")

    builder = KerFSBuilder(args.sectors)
    builder.build(args.source, args.output)


if __name__ == "__main__":
    main()