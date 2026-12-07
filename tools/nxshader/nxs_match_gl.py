#!/usr/bin/env python3
# SwitchRecomp - Copyright 2026 MZ Labs
# Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
# Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen.

"""Match archived Switch 1 Vulkan shaders with captured OpenGL shader inputs."""

import argparse
from dataclasses import dataclass
from pathlib import Path
import re
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import nxs_archive as archive


GL_INPUT_HEADER = struct.Struct('<12I')
GL_INPUT_MAGIC = 0x31495753
GL_STAGE = {'vs': 0, 'hs': 1, 'ds': 2, 'gs': 3, 'ps': 4}
ARCHIVE_PREFIX = 0x38 + 0x30
ARCHIVE_CONTROL_SIZE = 0x880
SHADER_ENTRY = 0x58


@dataclass(frozen=True)
class ShaderInput:
    stage: int
    code: bytes


def gl_inputs(stream):
    """Read the records emitted by runtime/gpu_gl.c's inputs_add."""
    while header := stream.read(GL_INPUT_HEADER.size):
        if len(header) != GL_INPUT_HEADER.size:
            raise ValueError('truncated OpenGL input header')
        magic, stage, _, _, _, _, _, _, cb_reads, size, _, _ = GL_INPUT_HEADER.unpack(header)
        if magic != GL_INPUT_MAGIC or stage > 8 or cb_reads > 256 or not 0 < size <= 0x10000:
            raise ValueError('invalid OpenGL input header')
        if len(stream.read(cb_reads * 16)) != cb_reads * 16:
            raise ValueError('truncated OpenGL constant-buffer read records')
        code = stream.read(size)
        if len(code) != size:
            raise ValueError('truncated OpenGL shader input')
        if stage in GL_STAGE.values() and size > SHADER_ENTRY:
            yield ShaderInput(stage, code)


def gl_key(code):
    value = 1469598103934665603
    for byte in code:
        value = ((value ^ byte) * 1099511628211) & 0xffffffffffffffff
    return f'{value:016x}'


def matching_gl_keys(record, candidates):
    name, blob = record
    stage = GL_STAGE.get(name[:2])
    if stage is None:
        raise ValueError(f'unsupported archive shader stage: {name[:2]}')
    # OpenGL's shader_hash scans from the entry to the terminating instruction.
    # Compare every recorded instruction word and allow trailing archive padding.
    body = blob[ARCHIVE_PREFIX + SHADER_ENTRY:-ARCHIVE_CONTROL_SIZE]
    return sorted({gl_key(candidate.code) for candidate in candidates
                   if candidate.stage == stage and body.startswith(candidate.code[SHADER_ENTRY:])})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('archive', type=Path, help='local Switch 1 .nx.bea archive')
    parser.add_argument('inputs', type=Path, help='recorded shader_cache/shader_inputs_v1.bin')
    parser.add_argument('keys', nargs='+', help='Vulkan shader keys to look up')
    args = parser.parse_args()
    keys = list(dict.fromkeys(key.lower() for key in args.keys))
    if any(not re.fullmatch('[0-9a-f]{16}', key) for key in keys):
        parser.error('each Vulkan shader key must be 16 hexadecimal digits')
    try:
        records = archive.read_archive(args.archive)
        missing = [key for key in keys if key not in records]
        if missing:
            raise ValueError(f'archive does not contain: {", ".join(missing)}')
        with args.inputs.open('rb') as stream:
            candidates = list(gl_inputs(stream))
        matches = {key: matching_gl_keys(records[key], candidates) for key in keys}
    except (OSError, ValueError) as error:
        parser.exit(1, f'Shader match failed: {error}\n')
    print('Vulkan key\tOpenGL key')
    for key, values in matches.items():
        for match in values or ['(no match)']:
            print(f'{key}\t{match}')
    return int(not all(matches.values()))


if __name__ == '__main__':
    sys.exit(main())
