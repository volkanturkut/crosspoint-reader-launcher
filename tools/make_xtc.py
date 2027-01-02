#!/usr/bin/env python3
"""Builds a small uncompressed XTC (v1.0, 1-bit XTG) test book.

XTC is CrossPoint's native pre-rendered bitmap format; used to test the
Android port's XtcReaderActivity (upstream lib/Xtc). Pages are 480x800, 1 bit
per pixel, MSB first, 1 = white.

    python tools/make_xtc.py out.xtc "Title" "Author" [pages]
"""
import struct
import sys

W, H = 480, 800
FONT = {  # 5x7, '#' = ink
    "0": [".###.", "#...#", "#..##", "#.#.#", "##..#", "#...#", ".###."],
    "1": ["..#..", ".##..", "..#..", "..#..", "..#..", "..#..", ".###."],
    "2": [".###.", "#...#", "....#", "...#.", "..#..", ".#...", "#####"],
    "3": [".###.", "#...#", "....#", "..##.", "....#", "#...#", ".###."],
    "4": ["...#.", "..##.", ".#.#.", "#..#.", "#####", "...#.", "...#."],
    "5": ["#####", "#....", "####.", "....#", "....#", "#...#", ".###."],
    "6": [".###.", "#....", "####.", "#...#", "#...#", "#...#", ".###."],
    "7": ["#####", "....#", "...#.", "..#..", ".#...", ".#...", ".#..."],
    "8": [".###.", "#...#", "#...#", ".###.", "#...#", "#...#", ".###."],
    "9": [".###.", "#...#", "#...#", ".####", "....#", "....#", ".###."],
    "A": [".###.", "#...#", "#...#", "#####", "#...#", "#...#", "#...#"],
    "C": [".###.", "#...#", "#....", "#....", "#....", "#...#", ".###."],
    "P": ["####.", "#...#", "#...#", "####.", "#....", "#....", "#...."],
    "X": ["#...#", "#...#", ".#.#.", "..#..", ".#.#.", "#...#", "#...#"],
    "T": ["#####", "..#..", "..#..", "..#..", "..#..", "..#..", "..#.."],
    "/": ["....#", "...#.", "...#.", "..#..", ".#...", ".#...", "#...."],
    " ": [".....", ".....", ".....", ".....", ".....", ".....", "....."],
    "o": [".....", ".....", ".###.", "#...#", "#...#", "#...#", ".###."],
    "n": [".....", ".....", "#.##.", "##..#", "#...#", "#...#", "#...#"],
    "d": ["....#", "....#", ".####", "#...#", "#...#", "#...#", ".####"],
    "r": [".....", ".....", "#.##.", "##..#", "#....", "#....", "#...."],
    "i": ["..#..", ".....", ".##..", "..#..", "..#..", "..#..", ".###."],
}


def text(bitmap, x, y, s, scale=1):
    for ch in s:
        glyph = FONT.get(ch, FONT[" "])
        for gy, row in enumerate(glyph):
            for gx, c in enumerate(row):
                if c != "#":
                    continue
                for dy in range(scale):
                    for dx in range(scale):
                        px, py = x + gx * scale + dx, y + gy * scale + dy
                        if 0 <= px < W and 0 <= py < H:
                            bitmap[py * (W // 8) + px // 8] &= ~(0x80 >> (px & 7))


def rect(bitmap, x0, y0, x1, y1):
    for y in range(max(0, y0), min(H, y1)):
        for x in range(max(0, x0), min(W, x1)):
            bitmap[y * (W // 8) + x // 8] &= ~(0x80 >> (x & 7))


def make_page(n, total):
    page = bytearray([0xFF]) * (W // 8 * H)
    rect(page, 8, 8, W - 8, 14)
    rect(page, 8, H - 14, W - 8, H - 8)
    rect(page, 8, 8, 14, H - 8)
    rect(page, W - 14, 8, W - 8, H - 8)
    # alternating gray bands so page turns are visible
    for i in range(8):
        y = 120 + i * 70 + n * 20
        if y + 24 < H - 120:
            rect(page, 40, y, W - 40, y + 24)
    t = f"XTC PAGE {n + 1}/{total}"
    text(page, 40, 360, t, scale=4)
    text(page, 40, 480, "CrossPoint", scale=3)
    return page


def main():
    if len(sys.argv) < 4:
        print(__doc__)
        return 1
    out, title, author = sys.argv[1], sys.argv[2], sys.argv[3]
    pages = int(sys.argv[4]) if len(sys.argv) > 4 else 3
    header_size = 0x38
    metadata_size = 0x100  # 0x38..0x137 (title at 0x38, author at 0xB8)
    page_table_offset = header_size + metadata_size
    data_offset = page_table_offset + pages * 16
    blobs = []
    for n in range(pages):
        bitmap = make_page(n, pages)
        xtg = struct.pack("<IHHBB I Q", 0x00475458, W, H, 0, 0, len(bitmap), 0)
        blobs.append(xtg + bytes(bitmap))
    entries = []
    off = data_offset
    for blob in blobs:
        entries.append(struct.pack("<QIHH", off, len(blob), W, H))
        off += len(blob)
    header = struct.pack(
        "<IBBHBBBB I Q Q Q Q I I".replace(" ", ""),
        0x00435458, 1, 0, pages,
        0, 1, 0, 0,           # readDirection, hasMetadata, hasThumbnails, hasChapters
        0,                    # currentPage
        0,                    # metadataOffset
        page_table_offset, data_offset, 0,
        0, 0,                 # chapterOffset, padding
    )
    assert len(header) == header_size, len(header)
    meta = bytearray(metadata_size)
    meta[0:len(title.encode())] = title.encode()[:127]
    meta[0xB8 - header_size:0xB8 - header_size + len(author.encode())] = author.encode()[:63]
    with open(out, "wb") as f:
        f.write(header)
        f.write(meta)
        f.write(b"".join(entries))
        f.write(b"".join(blobs))
    print(f"wrote {out}: {pages} pages, {pages * (22 + W // 8 * H)} bytes of bitmaps")
    return 0


if __name__ == "__main__":
    sys.exit(main())
