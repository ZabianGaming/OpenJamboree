#!/usr/bin/env python3
# OpenJamboree - see LICENSE.txt and NOTICE.txt.
"""Move the translated shaders of a cache into one file, vk/shaders.pack, which the game reads in place of thousands of small ones.

mkw-recomp measured the same change (its shaders.pack, docs/MKW_RECOMP_STUDY.md). Run it with the game closed."""

import argparse
import os
from pathlib import Path
import shutil
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
from nxs_cache import Cache


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--cache', type=Path, required=True, help='the shader cache folder, which holds vk')
    args = parser.parse_args()
    started = time.monotonic()
    try:
        entries, moved = Cache(str(args.cache)).pack()
        shutil.rmtree(args.cache / 'final', ignore_errors=True)   # an older release kept every module there too
        size = os.path.getsize(args.cache / 'vk' / 'shaders.pack')
    except (OSError, ValueError, RuntimeError) as error:
        print(f'Packing the Vulkan shaders failed: {error}', flush=True)
        return 1
    print(f'Vulkan shader pack: {entries} shaders, {moved} added, {size / 1e6:.0f} MB in {time.monotonic() - started:.1f} s', flush=True)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
