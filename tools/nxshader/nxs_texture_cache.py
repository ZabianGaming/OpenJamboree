#!/usr/bin/env python3
# OpenJamboree - see LICENSE.txt and NOTICE.txt.
"""Prepare the runtime's Windows Vulkan texture pack from selected local RomFS archives."""

import argparse
import mmap
import os
from pathlib import Path
import struct
import subprocess
import sys
from compression import zstd

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from nxs_archive import archive_assets, archive_paths, fits

ASTC_BLOCKS = ((4, 4), (5, 4), (5, 5), (6, 5), (6, 6), (8, 5), (8, 6),
               (8, 8), (10, 5), (10, 6), (10, 8), (10, 10), (12, 10), (12, 12))
TEXTURE_TAGS = {b'_TEXDATA'}


def texture_levels(data):
    """Yield metadata and block-linear bytes from single-layer Tegra 2D ASTC textures."""
    if len(data) < 0x40 or data[:8] != b'BNTX\0\0\0\0':
        raise ValueError('expected a BNTX texture asset')
    if data[8:12] != b'\x00\x01\x04\x00' or data[12:14] != b'\xff\xfe' or data[0x20:0x24] != b'NX  ':
        raise ValueError('expected a Switch 1 little-endian BNTX 4.1 asset')
    size, = struct.unpack_from('<I', data, 0x1c)
    count, table, storage = struct.unpack_from('<IQQ', data, 0x24)
    if (not 0x40 <= size <= len(data) or not fits(size, table, count * 8)
            or not fits(size, storage, 16) or data[storage:storage + 4] != b'BRTD'):
        raise ValueError('invalid BNTX texture tables')
    view = memoryview(data)
    for (entry,) in struct.iter_unpack('<Q', view[table:table + count * 8]):
        if not fits(size, entry, 0x78) or data[entry:entry + 4] != b'BRTI':
            raise ValueError('invalid BNTX texture entry')
        flags, dim, tile, swizzle, mips, samples, fmt, _, width, height, depth, layers, layout = (
            struct.unpack_from('<BBHHHH2x6IH', data, entry + 0x10))
        kind, color = divmod(fmt, 256)
        if (not 0x2d <= kind <= 0x3a or color not in (1, 6) or not flags & 1 or flags & 6
                or dim != 2 or tile or swizzle or samples != 1 or depth != 1 or layers != 1
                or layout > 5 or data[entry + 0x5c] != 1):
            continue
        if not (0 < width <= 4096 and 0 < height <= 4096 and 0 < mips <= max(width, height).bit_length()):
            raise ValueError('invalid BNTX texture dimensions or mip count')
        image_size, = struct.unpack_from('<I', data, entry + 0x50)
        pointers, = struct.unpack_from('<Q', data, entry + 0x70)
        if not fits(size, pointers, mips * 8):
            raise ValueError('invalid BNTX mip table')
        offsets = struct.unpack_from('<' + 'Q' * mips, data, pointers)
        if offsets[0] < storage + 16 or not fits(size, offsets[0], image_size):
            raise ValueError('invalid BNTX texture storage')
        bw, bh = ASTC_BLOCKS[kind - 0x2d]
        for level, offset in enumerate(offsets):
            w, h = max(1, width >> level), max(1, height >> level)
            cols, rows = (w + bw - 1) // bw, (h + bh - 1) // bh
            block_height = min(layout, max(0, (rows - 1).bit_length() - 3))
            gob_rows = (rows + (8 << block_height) - 1) // (8 << block_height)
            length = ((cols + 3) // 4) * gob_rows * (512 << block_height)
            end = offsets[level + 1] if level + 1 < mips else offsets[0] + image_size
            if offset < offsets[0] or end > offsets[0] + image_size or not fits(end, offset, length):
                raise ValueError('BNTX mip data exceeds its texture storage')
            yield (w, h, bw, bh, int(color == 6), block_height, length), view[offset:offset + length]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--romfs', type=Path, required=True)
    parser.add_argument('--cache', type=Path, required=True)
    parser.add_argument('--archive', action='append', required=True, help='file name inside RomFS/Archive')
    args = parser.parse_args()
    paths = archive_paths(parser, args.romfs, args.archive)
    root = HERE.parents[1]
    helper = root / 'deps' / 'vulkan' / 'vk_texture_prep.exe'
    try:
        if sys.platform != 'win32':
            raise RuntimeError('Vulkan texture preparation requires Windows')
        if not helper.is_file():
            subprocess.run([sys.executable, str(root / 'tools' / 'build_nvn.py'), '--texture-prep'], check=True)
            helper = root / 'build' / 'nvn' / 'vk_texture_prep.exe'
        cache = args.cache.resolve()
        cache.mkdir(parents=True, exist_ok=True)
        env = dict(os.environ, NXRT_VK_ASTC_PACK='1', NXRT_VK_ASTC_PACK_DIR='.')
        with subprocess.Popen([str(helper)], stdin=subprocess.PIPE, cwd=cache, env=env,
                              creationflags=subprocess.BELOW_NORMAL_PRIORITY_CLASS) as worker:
            with worker.stdin as feed:
                for i, path in enumerate(paths):
                    print(f'progress {i / len(paths):.3f} Preparing Vulkan textures from {path.name}', flush=True)
                    levels = skipped = 0
                    with path.open('rb') as stream, mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as data:
                        for asset in archive_assets(data, TEXTURE_TAGS):
                            try:   # whole textures only: an unreadable one is left to the game's own conversion
                                found = list(texture_levels(asset))
                            except ValueError:
                                skipped += 1
                                continue
                            for level, blocks in found:
                                feed.write(struct.pack('<7I', *level))
                                feed.write(blocks)
                                levels += 1
                    note = f', {skipped} unreadable texture assets skipped' if skipped else ''
                    print(f'{path.name}: {levels} supported texture levels{note}', flush=True)
            if worker.wait():
                raise RuntimeError('texture cache helper failed')
    except (OSError, ValueError, RuntimeError, subprocess.CalledProcessError, zstd.ZstdError) as error:
        print(f'Vulkan texture preparation failed: {error}', flush=True)
        return 1
    print('progress 1.000 Vulkan texture cache prepared', flush=True)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
