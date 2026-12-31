#!/usr/bin/env python3
# OpenJamboree - see LICENSE.txt and NOTICE.txt.
"""List the game's water textures for runtime/water_tex.inc, which keeps texture filtering (anisotropic_filtering) off them.

    deps/python/python.exe tools/dev/water_textures.py <RomFS>/Archive

Textures are picked by name, and the runtime knows them again by size and by a hash of the first 16 KB of their pixels.
Only the hashes and names are written, no picture data. Run it again when a game update changes the archives.
"""

import mmap
from pathlib import Path
import re
import struct
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools' / 'nxshader'))
from nxs_archive import archive_assets

HASHED = 16384
WATER = re.compile(r'(^|_)(white)?(water|ocean|sea|lake|river|wave)(fall|water)?\d*(_|$)', re.I)
# Solid things named after water, and pictures that do not repeat over a surface (light maps, reflections, color ramps)
SOLID = re.compile(r'flag_|menu_|pic_|_ship_|island|stone|drop|cress|bike|floor|_side|_under|_(rad|ao|gi|sdw|lmp|grd)$', re.I)
# Other names for the same pictures that are fine to leave unfiltered too
LIQUID = re.compile(r'water|ocean|sea|wave|river|lava|caustics', re.I)


def water_hash(data):
    """water_hash in runtime/water_tex.inc."""
    h = 0xcbf29ce484222325
    for (word,) in struct.iter_unpack('<Q', data):
        h = ((h ^ word) * 0x9E3779B97F4A7C15) & 0xFFFFFFFFFFFFFFFF
        h ^= h >> 32
    return h


def textures(archive):
    """Yield name, width, height, mip count and the first bytes of each 2D texture that has enough of them."""
    with archive.open('rb') as stream, mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as data:
        for asset in archive_assets(data, {b'_TEXDATA'}):
            if asset[:4] != b'BNTX':
                continue
            count, table = struct.unpack_from('<IQ', asset, 0x24)
            for i in range(count):
                entry, = struct.unpack_from('<Q', asset, table + 8 * i)
                dim, = struct.unpack_from('<B', asset, entry + 0x11)
                mips, = struct.unpack_from('<H', asset, entry + 0x16)
                width, height, _, layers = struct.unpack_from('<4I', asset, entry + 0x24)
                size, = struct.unpack_from('<I', asset, entry + 0x50)
                name, = struct.unpack_from('<Q', asset, entry + 0x60)
                pointers, = struct.unpack_from('<Q', asset, entry + 0x70)
                if dim != 2 or layers != 1 or mips < 2 or size < HASHED:
                    continue
                length, = struct.unpack_from('<H', asset, name)
                first, = struct.unpack_from('<Q', asset, pointers)
                yield bytes(asset[name + 2:name + 2 + length]).decode(), width, height, bytes(asset[first:first + HASHED])


def main():
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    found, others = {}, {}
    for archive in sorted(Path(sys.argv[1]).glob('*.bea')):
        for name, width, height, head in textures(archive):
            water = WATER.search(name) and not SOLID.search(name)
            (found if water else others).setdefault((width, height, head), set()).add(name)
    table = {}
    for (width, height, head), names in found.items():
        shared = {n for n in others.get((width, height, head), ()) if not LIQUID.search(n)}
        if shared or len(set(head)) < 16:   # on something solid too, or too plain to tell apart
            print(f'left out: {", ".join(sorted(names))} {width}x{height}: '
                  + (f'the same pixels as {", ".join(sorted(shared)[:3])}' if shared else 'starts with a plain area'))
            continue
        table[water_hash(head), width, height] = ', '.join(sorted(names))
    lines = [f'    {{0x{h:016x}ull, {w}, {ht}}},   // {names}' for (h, w, ht), names in sorted(table.items(), key=lambda t: (t[1], t[0]))]
    path = ROOT / 'runtime' / 'water_tex.inc'
    text = path.read_text(encoding='utf-8')
    begin, end = text.index('// begin\n') + 9, text.index('// end\n')
    path.write_text(text[:begin] + '\n'.join(lines) + '\n' + text[end:], encoding='utf-8', newline='\n')
    print(f'{len(lines)} water textures written to {path.name}')


if __name__ == '__main__':
    main()
