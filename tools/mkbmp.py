#!/usr/bin/env python3
import struct
import sys

W = H = 128
row_bytes = W * 3
stride = (row_bytes + 3) & ~3
pixels = bytearray()

for y in range(H):
    row = bytearray()
    for x in range(W):
        r = x * 255 // (W - 1)
        g = y * 255 // (H - 1)
        b = 255 - r
        if (x // 16 + y // 16) % 2 == 0:
            r, g, b = b, r, g
        row += bytes((b, g, r))
    row += b"\x00" * (stride - row_bytes)
    pixels += row

data_offset = 14 + 40
file_size = data_offset + len(pixels)

fh = struct.pack("<2sIHHI", b"BM", file_size, 0, 0, data_offset)
ih = struct.pack("<IiiHHIIiiII", 40, W, H, 1, 24, 0,
                 len(pixels), 2835, 2835, 0, 0)

out = sys.argv[1] if len(sys.argv) > 1 else "fsroot/logo.bmp"
with open(out, "wb") as f:
    f.write(fh + ih + pixels)

print(f"{out}: {W}x{H} 24bpp, {file_size} bytes")