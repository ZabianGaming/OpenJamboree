#!/usr/bin/env python3
# OpenJamboree - see LICENSE.txt and NOTICE.txt.
"""Write pipeline-pairs.bin: every shader program in the player's own game copy, and which files use it.

A driver compiles a vertex shader and a fragment shader for each pipeline. The game's files already say which ones
belong together, so setup can prepare them before the game first draws them. The idea and the lone and compute records
follow mkw-recomp's tools/shaders/pipeline_pairs.py (docs/MKW_RECOMP_STUDY.md). The source lists are ours, so that a
board or minigame can load only its own shaders.

  nxs_pairs.py write --game DIR --out FILE        read exefs/main and romfs/Archive in DIR and write the list
  nxs_pairs.py report FILE HISTORY... [--cache VK] compare the list with recorded pipeline histories

Layout, little-endian, no padding:
  header      8s magic "OJ_PAIRS", u32 version, u32 records, u32 source references, u32 sources
  records     u64 vertex key, u64 geometry key, u64 fragment key, u32 flags, u32 first reference, u32 reference count
  references  u16 source index
  sources     NUL-terminated names, sorted: an archive's file name, or "exefs/main" for the game's executable
A shader key is the renderer's 16 hex digits as a number, zero for no shader. With flag 1 the vertex slot holds a
compute shader.
"""

import argparse
import collections
from compression import zstd
from concurrent.futures import ProcessPoolExecutor
import mmap
import os
from pathlib import Path
import struct
import sys

HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE), str(HERE.parents[1] / 'recompiler')]
from nxs_archive import archive_assets, fits, shader_programs, shader_stage
from nxloader import lz4_block

MAGIC, VERSION = b'OJ_PAIRS', 1
FLAG_COMPUTE = 1
EXECUTABLE = 'exefs/main'
HEADER, RECORD = struct.Struct('<8s4I'), struct.Struct('<3Q3I')
HISTORY_HEADER = '# OpenJamboree pipelines v1 '


def program_record(stages):
    """One program's {stage: key} as (vertex, geometry, fragment, flags)"""
    unknown = stages.keys() - {'vs', 'gs', 'ps', 'cs'}
    if unknown or 'cs' in stages and len(stages) > 1:
        raise ValueError(f'unsupported shader stages in one program: {", ".join(sorted(stages))}')
    if 'cs' in stages:
        return stages['cs'], '', '', FLAG_COMPUTE
    return stages.get('vs', ''), stages.get('gs', ''), stages.get('ps', ''), 0


def asset_programs(asset):
    for base, size, descriptors in shader_programs(asset):
        found = (shader_stage(asset, base, size, descriptor) for descriptor in descriptors)
        stages = {stage[1]: stage[0] for stage in found if stage}
        if stages:
            yield program_record(stages)


def executable_data(path):
    """The data segment of a Switch executable (NSO), which holds the shaders the game's own code draws with"""
    data = path.read_bytes()
    if len(data) < 0x100 or data[:4] != b'NSO0':
        raise ValueError(f'{path.name} is not a Switch executable')
    flags, = struct.unpack_from('<I', data, 0xc)
    offset, _, size = struct.unpack_from('<3I', data, 0x30)
    packed = struct.unpack_from('<I', data, 0x68)[0] if flags & 4 else size
    if not fits(len(data), offset, packed):
        raise ValueError(f'{path.name} is cut short')
    segment = data[offset:offset + packed]
    if flags & 4:
        segment = lz4_block(segment, size)
    if len(segment) != size:
        raise ValueError(f'{path.name} has a damaged data segment')
    return segment


def read_programs(path):
    if path.name == 'main':
        return set(asset_programs(executable_data(path)))
    with path.open('rb') as stream, mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as data:
        return {record for asset in archive_assets(data, include_untagged_shaders=True)
                for record in asset_programs(asset)}


def merge(sources):
    """{source: records} → {record: sources}"""
    places = collections.defaultdict(set)
    for name, records in sources.items():
        for record in records:
            places[record].add(name)
    return dict(places)


def encode(places):
    names = sorted(set().union(*places.values()))
    if len(names) > 0xffff:
        raise ValueError('too many sources for the pair list')
    index = {name: i for i, name in enumerate(names)}
    records, references = bytearray(), []
    for (*keys, flags), where in sorted(places.items()):
        records += RECORD.pack(*(int(key or '0', 16) for key in keys), flags, len(references), len(where))
        references += sorted(index[name] for name in where)
    return (HEADER.pack(MAGIC, VERSION, len(places), len(references), len(names)) + records
            + struct.pack(f'<{len(references)}H', *references) + b''.join(name.encode() + b'\0' for name in names))


def decode(data):
    if len(data) < HEADER.size:
        raise ValueError('pair list is too short')
    magic, version, count, total, sources = HEADER.unpack_from(data)
    if magic != MAGIC or version != VERSION:
        raise ValueError('not a pair list of this version')
    start = HEADER.size + count * RECORD.size
    text = start + total * 2
    if text > len(data):
        raise ValueError('pair list is cut short')
    names = data[text:].split(b'\0')
    if names.pop() or len(names) != sources:
        raise ValueError('pair list has a damaged source table')
    names = [name.decode() for name in names]
    references = struct.unpack_from(f'<{total}H', data, start)
    if any(i >= sources for i in references):
        raise ValueError('pair list refers to an unknown source')
    places = {}
    for *keys, flags, first, used in RECORD.iter_unpack(data[HEADER.size:start]):
        if first + used > total:
            raise ValueError('pair list refers past its source references')
        record = tuple(f'{key:016x}' if key else '' for key in keys) + (flags,)
        places[record] = {names[i] for i in references[first:first + used]}
    return places


def write(game, out, jobs):
    archives = sorted((game / 'romfs' / 'Archive').glob('*.bea'))
    if not archives:
        raise ValueError('no archives found in romfs/Archive')
    paths = [game / 'exefs' / 'main'] + archives
    names = [EXECUTABLE] + [path.name for path in archives]
    with ProcessPoolExecutor(jobs) as pool:
        places = merge(dict(zip(names, pool.map(read_programs, paths, chunksize=8))))
    if not places:
        raise ValueError('no supported shader programs found')
    out.parent.mkdir(parents=True, exist_ok=True)
    temporary = out.with_name(out.name + '.tmp')
    temporary.write_bytes(encode(places))
    temporary.replace(out)
    return places


def describe(places):
    compute = sum(1 for record in places if record[3] & FLAG_COMPUTE)
    pairs = sum(1 for vertex, _, fragment, _ in places if vertex and fragment)
    geometry = sum(1 for record in places if record[1])
    shaders = {key for record in places for key in record[:3] if key}
    return (f'{len(places)} programs ({pairs} vertex + fragment, {geometry} of them with geometry, '
            f'{len(places) - pairs - compute} with one shader, {compute} compute) using {len(shaders)} shaders')


def read_history(path):
    """Recorded graphics pipelines and compute shaders from one history, as lists of columns"""
    lines = path.read_text(encoding='utf-8', errors='replace').splitlines()
    if not lines or not lines[0].startswith(HISTORY_HEADER):
        raise ValueError(f'{path.name}: not a v1 pipeline history')
    for line in lines[1:]:
        columns = tuple(line.split('\t'))
        # A killed run can leave a cut last line.
        if columns[0] == 'G' and len(columns) == 7 or columns[0] == 'C' and len(columns) == 2:
            yield columns


def compare(places, rows):
    """Count the recorded pipelines the list predicts and give a cause for each miss."""
    compute = {record[0] for record in places if record[3] & FLAG_COMPUTE}
    programs = {record[:3] for record in places if not record[3]}
    known = {name: {program[slot] for program in programs} | {''} for slot, name in enumerate(('vertex', 'geometry', 'fragment'))}
    totals, causes, variants = collections.Counter(), collections.Counter(), collections.Counter()
    missing = collections.defaultdict(set)
    for kind, *columns in rows:
        keys = []
        for column in columns[:5 if kind == 'G' else 1]:
            key, *suffixes = column.split('/')
            keys.append('' if key == '-' else key)
            variants.update('/' + suffix[0] for suffix in suffixes if suffix)
        kind = 'graphics' if kind == 'G' else 'compute'
        totals[kind] += 1
        if kind == 'compute':
            absent = {} if keys[0] in compute else {'compute': keys[0]}
            found = not absent
        else:
            vertex, fragment, geometry, *tessellation = keys
            absent = {name: key for name, key in (('vertex', vertex), ('geometry', geometry), ('fragment', fragment))
                      if key not in known[name]}
            found = (vertex, geometry, fragment) in programs and not any(tessellation)
        totals[kind + ' predicted'] += found
        for name, key in absent.items():
            missing[name].add(key)
        if not found:
            causes[f'{kind}: ' + (' and '.join(absent) + ' shader not in the list' if absent else
                                  'shaders known, never in one program')] += 1
    return totals, causes, variants, missing


def varying_locations(words, storage):
    """(locations, 32-bit float vec4 locations) of a SPIR-V interface, or None when the renderer leaves it alone.
    The same rule as varying_locations() in runtime/nvn/vk/vk_shader.c."""
    if len(words) < 5 or words[0] != 0x07230203:
        return None
    types, variables, locations, components, entries, i = {}, {}, {}, set(), 0, 5
    while i < len(words):
        count, op = words[i] >> 16, words[i] & 0xffff
        x = words[i:i + count]
        if not count or i + count > len(words):
            return None
        entries += op == 15                                               # OpEntryPoint
        if op in (74, 75) or op == 72 and count >= 4 and x[3] == 30:      # group decorations, member Location
            return None
        if 21 <= op <= 32 and count >= 2:                                 # OpTypeInt .. OpTypePointer
            types[x[1]] = x
        elif op == 59 and count >= 4 and x[3] == storage:                 # OpVariable
            variables[x[2]] = x[1]
        elif op == 71 and count >= 4:                                     # OpDecorate
            if x[2] == 30:
                if x[3] >= 32:
                    return None
                locations[x[1]] = x[3]
            elif x[2] == 31 and x[3]:
                components.add(x[1])
        i += count
    used = full = 0
    if entries != 1:
        return None
    for variable, pointer in variables.items():
        if variable not in locations:
            continue
        shape = types.get(pointer)
        if variable in components or not shape or shape[0] != 4 << 16 | 32:
            return None
        shape, width = types.get(shape[3]), 1
        if shape and shape[0] == 4 << 16 | 23:                            # OpTypeVector
            width, shape = shape[3], types.get(shape[2])
        if not shape or not 1 <= width <= 4 or shape[0] not in (3 << 16 | 22, 4 << 16 | 21) or shape[2] != 32:
            return None
        bit = 1 << locations[variable]
        if used & bit:
            return None
        used |= bit
        if width == 4 and shape[0] == 3 << 16 | 22:
            full |= bit
    return used, full


def extra_outputs(places, cache):
    """How many vertex shaders need outputs a partner reads but they do not write. Uses translated shaders in cache."""
    # A geometry shader sits between the two, so the renderer leaves those programs alone.
    pairs = sorted({(vertex, fragment) for vertex, geometry, fragment, _ in places if vertex and fragment and not geometry})

    def interface(key, storage):
        try:
            data = (cache / f'{key}.spv').read_bytes()
        except FileNotFoundError:
            return None
        return varying_locations(struct.unpack(f'<{len(data) // 4}I', data[:len(data) // 4 * 4]), storage) or ()

    outputs = {key: interface(key, 3) for key in {vertex for vertex, _ in pairs}}
    inputs = {key: interface(key, 1) for key in {fragment for _, fragment in pairs}}
    result, masks = collections.Counter(), collections.defaultdict(set)
    for vertex, fragment in pairs:
        out, into = outputs[vertex], inputs[fragment]
        if out is None or into is None:
            result['pairs not translated yet'] += 1
        elif not out or not into:
            result['pairs with an interface the renderer leaves alone'] += 1
        else:
            result['pairs checked'] += 1
            masks[vertex].add(into[1] & ~out[0])
    needing = {vertex: found - {0} for vertex, found in masks.items() if found - {0}}
    result['pairs needing extra outputs'] = sum(
        1 for vertex, fragment in pairs if outputs[vertex] and inputs[fragment] and inputs[fragment][1] & ~outputs[vertex][0])
    result['vertex shaders checked'] = len(masks)
    result['vertex shaders needing extra outputs'] = len(needing)
    result['vertex shaders with several different sets'] = sum(1 for vertex in needing if len(masks[vertex]) > 1)
    result['vertex shaders over the 8 variant limit'] = sum(1 for found in needing.values() if len(found) > 8)
    return result


def percent(part, whole):
    return f'{part} of {whole} ({100 * part / whole:.1f}%)' if whole else 'none recorded'


def report(places, histories, cache, floor):
    rows, unreadable = set(), 0
    for path in histories:
        try:
            rows.update(read_history(path))
        except (OSError, ValueError) as error:
            unreadable += 1
            print(f'skipped {error}')
    totals, causes, variants, missing = compare(places, rows)
    print(f'list: {describe(places)}')
    print(f'histories: {len(histories) - unreadable} read')
    for kind in ('graphics', 'compute'):
        print(f'{kind} pipelines predicted: {percent(totals[kind + " predicted"], totals[kind])}')
    for cause, count in causes.most_common():
        print(f'  missed, {cause}: {count}')
    for kind, keys in sorted(missing.items()):
        if keys:
            print(f'  {kind} shaders not in the list ({len(keys)}): {" ".join(sorted(keys))}')
    print('variant suffixes: ' + (', '.join(f'{name} {count}' for name, count in sorted(variants.items())) or 'none'))
    if cache:
        for name, count in extra_outputs(places, cache).items():
            print(f'{name}: {count}')
    if not totals['graphics']:
        print('No recorded graphics pipelines to compare.')
        return 1
    return 0 if 100 * totals['graphics predicted'] >= floor * totals['graphics'] else 1


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    commands = parser.add_subparsers(dest='command', required=True)
    writer = commands.add_parser('write', help='read the game files and write the list')
    writer.add_argument('--game', type=Path, required=True, help='folder with exefs/ and romfs/')
    writer.add_argument('--out', type=Path, required=True)
    writer.add_argument('--jobs', type=int, default=max(1, min(8, (os.cpu_count() or 2) // 2)))
    reporter = commands.add_parser('report', help='compare the list with recorded pipeline histories')
    reporter.add_argument('list', type=Path)
    reporter.add_argument('history', type=Path, nargs='+', help='pipelines-v1-*.tsv, or a folder to search')
    reporter.add_argument('--cache', type=Path, help='translated shader folder (vk), to count extra vertex outputs')
    reporter.add_argument('--min-percent', type=float, default=97, help='exit 1 below this coverage (default: 97)')
    args = parser.parse_args()
    try:
        if args.command == 'write':
            if args.jobs < 1:
                parser.error('--jobs takes a positive number')
            places = write(args.game, args.out, args.jobs)
            print(f'{args.out.name}: {describe(places)}', flush=True)
            return 0
        histories = [found for path in args.history
                     for found in (sorted(path.rglob('pipelines-v1-*.tsv')) if path.is_dir() else [path])]
        return report(decode(args.list.read_bytes()), histories, args.cache, args.min_percent)
    except (OSError, ValueError, zstd.ZstdError) as error:
        print(f'Pipeline pair list failed: {error}', flush=True)
        return 1


if __name__ == '__main__':
    raise SystemExit(main())
