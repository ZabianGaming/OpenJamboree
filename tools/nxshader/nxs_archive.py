#!/usr/bin/env python3
# SwitchRecomp - Copyright 2026 MZ Labs
# Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
# Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen.

"""Prepare the local Vulkan shader cache from selected Switch 1 RomFS archives."""

import argparse
import collections
from concurrent.futures import ProcessPoolExecutor, as_completed
from compression import zstd
import hashlib
import mmap
from pathlib import Path
import re
import subprocess
import struct
import sys
import tempfile
import time

HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE), str(HERE.parents[1] / 'recompiler')]
from nxloader import lz4_block
import nxs_cache as C
import nxs_front as F
from nxs_live import stage_of, translate_batch
import nxshader as N


SHADER_TAGS = {b'_VFX2SH', b'_SHARCPK', b'_LYTSH'}
BNSH_MAGIC = b'BNSH\0\0\0\0'
MAX_ASSET = 128 << 20
CONTROL_TAG = bytes.fromhex('3412769801000000')


def fits(size, offset, length):
    return 0 <= offset <= size and 0 <= length <= size - offset


def archive_assets(data, tags=SHADER_TAGS, *, include_untagged_shaders=False):
    if len(data) < 0x58 or data[:4] != b'SCNE' or data[0xc:0xe] != b'\xff\xfe':
        raise ValueError('expected a little-endian SCNE archive')
    count, = struct.unpack_from('<I', data, 0x20)
    table, = struct.unpack_from('<Q', data, 0x30)
    if not fits(len(data), table, count * 8):
        raise ValueError('SCNE asset table is outside the archive')
    for (entry,) in struct.iter_unpack('<Q', data[table:table + count * 8]):
        if not fits(len(data), entry, 0x48) or data[entry:entry + 4] != b'ASST':
            raise ValueError('invalid SCNE asset entry')
        tag = data[entry + 0x1c:entry + 0x28].rstrip(b'\0')
        untagged = not tag
        if tag not in tags and not (untagged and include_untagged_shaders):
            continue
        packed, size = struct.unpack_from('<II', data, entry + 0x14)
        offset, = struct.unpack_from('<Q', data, entry + 0x38)
        if not 0 < size <= MAX_ASSET or not 0 < packed <= MAX_ASSET or not fits(len(data), offset, packed):
            if untagged:
                continue
            raise ValueError('SCNE asset size is outside the supported range')
        # The resident graphics archive stores standalone BNSH assets without a tag.
        # Inspect their header before inflating unrelated untagged assets.
        magic = data[offset:offset + min(packed, 8)]
        compressed = magic.startswith(b'\x28\xb5\x2f\xfd')
        if untagged and not compressed and magic != BNSH_MAGIC:
            continue
        payload = data[offset:offset + packed]
        if compressed:
            frame = zstd.ZstdDecompressor()
            if untagged:
                prefix = frame.decompress(payload, max_length=len(BNSH_MAGIC))
                if prefix != BNSH_MAGIC:
                    continue
                payload = prefix
                if not frame.eof:
                    payload += frame.decompress(b'', max_length=max(1, size + 1 - len(prefix)))
            else:
                payload = frame.decompress(payload, max_length=size + 1)
            if not frame.eof or frame.unused_data:
                raise ValueError('invalid compressed SCNE asset')
        if len(payload) != size:
            raise ValueError('SCNE asset length does not match the archive')
        yield payload


def shader_programs(asset):
    """Yield (container base, container size, stage descriptors) for each program: the stages that draw together."""
    for match in re.finditer(BNSH_MAGIC, asset):
        base = match.start()
        if not fits(len(asset), base, 0x20) or asset[base + 0xc:base + 0xe] != b'\xff\xfe':
            continue
        header, = struct.unpack_from('<H', asset, base + 0x16)
        size, = struct.unpack_from('<I', asset, base + 0x1c)
        if not fits(len(asset), base, size) or not fits(size, header, 0x30):
            continue
        if asset[base + header:base + header + 4] != b'grsc':
            continue
        count, table = struct.unpack_from('<IQ', asset, base + header + 0x1c)
        if not fits(size, table, count * 0x40):
            continue
        # Each variation's binary program points to up to six NVN stage descriptors.
        for i in range(count):
            program, = struct.unpack_from('<Q', asset, base + table + i * 0x40 + 0x10)
            if not program or not fits(size, program, 0x38):
                continue
            descriptors = [descriptor for descriptor in struct.unpack_from('<6Q', asset, base + program + 8)
                           if descriptor and fits(size, descriptor, 0x20)]
            if descriptors:
                yield base, size, descriptors


def shader_stage(asset, base, size, descriptor):
    """One stage as (key, stage, instructions, control), or None when it is not a supported Switch 1 shader."""
    ctl, code, code_len, ctl_len = struct.unpack_from('<QQII', asset, base + descriptor + 8)
    if (not ctl or not code or ctl_len < 0x880 or not 0 < code_len < 1 << 24
            or not fits(size, ctl, ctl_len) or not fits(size, code, code_len)):
        return None
    control = asset[base + ctl:base + ctl + 0x880]
    if not control.startswith(CONTROL_TAG) or struct.unpack_from('<I', control, 0x704)[0] != code_len:
        return None
    instructions = asset[base + code:base + code + code_len]
    if instructions[:4] not in (b'\x78\x56\x34\x12', b'\x79\x56\x34\x12'):
        return None
    stage = stage_of(control, instructions)
    if not stage:
        return None
    # Match the Switch 1 NVN cache key used by keys_hash in hle_nvn.c.
    own, = struct.unpack_from('<I', control, 0x20)
    key_control = control[:own] if 0x760 <= own < 0x880 else control
    return hashlib.sha256(key_control + instructions).hexdigest()[:16], stage, instructions, control


def shader_records(asset):
    for base, size, descriptors in shader_programs(asset):
        for descriptor in descriptors:
            found = shader_stage(asset, base, size, descriptor)
            if found:
                key, stage, instructions, control = found
                yield key, (stage + '_archive.bin', bytes(0x38) + instructions + control)


class ArchiveCorpus:
    def __init__(self):
        self.records = {}
        self.facts = {}
        self.facts_raw = {}
        self.source = {}

    def record(self, key):
        return self.records[key]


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


def read_archive(path):
    with path.open('rb') as stream, mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as data:
        assets = archive_assets(data, include_untagged_shaders=True)
        return dict(pair for asset in assets for pair in shader_records(asset))


def read_executable(path):
    return dict(shader_records(executable_data(path)))


def say(message):
    print(message, flush=True)


BATCH = 48
MAX_JOBS = 16


def plan_batches(archives, published):
    """(name, {key: record}) per archive → ({key: record}, batches): each unpublished key once, from the first archive
    that has it, in sorted batches of BATCH per archive (the same batches the sequential run makes)"""
    records, batches = {}, []
    for name, found in archives:
        if not found:
            raise ValueError(f'{name}: no supported shader records found')
        pending = [key for key in sorted(found) if key not in records and not published(key)]
        records.update((key, found[key]) for key in pending)
        batches.extend(pending[start:start + BATCH] for start in range(0, len(pending), BATCH))
        print(f'{name}: {len(found)} shader keys, {len(found) - len(pending)} reused', flush=True)
    return records, batches


WORKER = {}
_JOB = []   # the job object handle; it closes when this process ends, however it ends


def end_workers_with_this_process():
    """Windows: put this process in a kill-on-close job, so the workers and their translator runs end with it
    even when only this process is stopped. Returns whether the job is in place."""
    if sys.platform != 'win32' or _JOB:
        return bool(_JOB)
    import ctypes
    from ctypes import wintypes

    class Basic(ctypes.Structure):
        _fields_ = [('PerProcessUserTimeLimit', ctypes.c_int64), ('PerJobUserTimeLimit', ctypes.c_int64),
                    ('LimitFlags', wintypes.DWORD), ('MinimumWorkingSetSize', ctypes.c_size_t),
                    ('MaximumWorkingSetSize', ctypes.c_size_t), ('ActiveProcessLimit', wintypes.DWORD),
                    ('Affinity', ctypes.c_size_t), ('PriorityClass', wintypes.DWORD), ('SchedulingClass', wintypes.DWORD)]

    class Extended(ctypes.Structure):
        _fields_ = [('BasicLimitInformation', Basic), ('IoInfo', ctypes.c_uint64 * 6),
                    ('ProcessMemoryLimit', ctypes.c_size_t), ('JobMemoryLimit', ctypes.c_size_t),
                    ('PeakProcessMemoryUsed', ctypes.c_size_t), ('PeakJobMemoryUsed', ctypes.c_size_t)]

    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.CreateJobObjectW.restype = wintypes.HANDLE
    kernel.GetCurrentProcess.restype = wintypes.HANDLE
    kernel.SetInformationJobObject.argtypes = (wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD)
    kernel.AssignProcessToJobObject.argtypes = (wintypes.HANDLE, wintypes.HANDLE)
    job = kernel.CreateJobObjectW(None, None)
    if not job:
        return False
    info = Extended()
    info.BasicLimitInformation.LimitFlags = 0x2000   # JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
    if (kernel.SetInformationJobObject(job, 9, ctypes.byref(info), ctypes.sizeof(info))   # extended limits
            and kernel.AssignProcessToJobObject(job, kernel.GetCurrentProcess())):
        _JOB.append(job)
        return True
    kernel.CloseHandle(job)
    return False


def start_worker(xlate, dotnet, cache_root, work):
    """one translator, cache view and work folder per worker process"""
    N.below_normal()
    corpus = ArchiveCorpus()
    folder = tempfile.mkdtemp(prefix='w', dir=work)
    WORKER['corpus'] = corpus
    WORKER['builder'] = N.Builder(corpus, C.Cache(cache_root, bundle=True), F.Translator(xlate, dotnet), folder, validate=False)


def run_batch(records):
    """translate one batch (key → record); → (failed keys, printed lines, stage seconds)"""
    builder, lines = WORKER['builder'], []
    WORKER['corpus'].records = records
    builder.times.clear()
    _, failed = translate_batch(builder, sorted(records), lines.append)
    builder.cache.write_bundle(builder.chain)
    return failed, lines, dict(builder.times)


def archive_paths(parser, romfs, names):
    root = (romfs / 'Archive').resolve()
    paths = []
    for name in dict.fromkeys(names):
        if not re.fullmatch(r'[A-Za-z0-9_.~-]+\.nx\.bea', name) or (root / name).resolve().parent != root:
            parser.error('select archive file names inside RomFS/Archive')
        paths.append(root / name)
    return paths


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--romfs', type=Path, required=True)
    parser.add_argument('--cache', type=Path, required=True)
    which = parser.add_mutually_exclusive_group(required=True)
    which.add_argument('--archive', action='append', help='file name inside RomFS/Archive')
    which.add_argument('--all', action='store_true', help='every archive that holds shaders')
    parser.add_argument('--executable', type=Path, help="the game's exefs/main, to prepare the shaders its own code draws with")
    parser.add_argument('--dotnet', default='dotnet')
    parser.add_argument('--jobs', type=int, default=1, help=f'translation batches run at once (1-{MAX_JOBS}, default 1)')
    args = parser.parse_args()
    paths = (sorted((args.romfs / 'Archive').glob('*.bea')) if args.all else archive_paths(parser, args.romfs, args.archive))
    if not paths:
        parser.error('no archives found in RomFS/Archive')
    if not 1 <= args.jobs <= MAX_JOBS:
        parser.error(f'--jobs takes a value from 1 to {MAX_JOBS}')

    N.below_normal()
    corpus = ArchiveCorpus()
    try:
        if not N.vk_tool('spirv-opt'):
            raise FileNotFoundError('SPIRV-Tools (spirv-opt) is required')
        translator = F.Translator(HERE / 'xlate_bin', args.dotnet)
        cache = C.Cache(args.cache, bundle=True)
        started = time.monotonic()
        with tempfile.TemporaryDirectory(prefix='nxs_archive_') as work:
            builder = N.Builder(corpus, cache, translator, work, validate=False)
            cache.set_chain(builder.chain)
            sources = [(path.name, read_archive(path)) for path in paths]
            if args.all:
                sources = [(name, found) for name, found in sources if found]
            if args.executable:
                sources.append(('exefs/main', read_executable(args.executable)))
            records, batches = plan_batches(sources, lambda key: cache.published(key, builder.chain))
            read_time = time.monotonic() - started
            corpus.records = records
            total, done, failures = len(records), 0, 0
            stages = collections.Counter()

            def finished(failed, count):
                nonlocal done, failures
                done += count
                failures += len(failed)
                print(f'progress {done / max(total, 1):.3f} Preparing Vulkan shaders ({done} of {total})', flush=True)

            print(f'progress 0.000 Preparing Vulkan shaders (0 of {total})', flush=True)
            if args.jobs == 1 or len(batches) < 2:
                for batch in batches:
                    _, failed = translate_batch(builder, batch, say)
                    cache.write_bundle(builder.chain)
                    finished(failed, len(batch))
                stages.update(builder.times)
            else:
                # separate processes: the edits and reflection are Python work that threads would serialize
                if sys.platform == 'win32' and not end_workers_with_this_process():
                    print('Note: could not tie the shader workers to this process; stop the whole process tree to cancel.', flush=True)
                with ProcessPoolExecutor(min(args.jobs, len(batches)), initializer=start_worker,
                                         initargs=(str(HERE / 'xlate_bin'), args.dotnet, str(args.cache), work)) as pool:
                    futures = {pool.submit(run_batch, {key: records[key] for key in batch}): len(batch) for batch in batches}
                    try:
                        for future in as_completed(futures):
                            failed, lines, times = future.result()
                            for line in lines:
                                say(line)
                            stages.update(times)
                            finished(failed, futures[future])
                    except BaseException:
                        pool.shutdown(cancel_futures=True)
                        raise
            cache.pack()   # one file for the game to read, whatever this run or an earlier one left beside it
            summary = ', '.join(f'{stage} {seconds:.2f} s' for stage, seconds in stages.items())
            print(f'Shader preparation took {time.monotonic() - started:.2f} s with {args.jobs} job(s): '
                  f'archive reads {read_time:.2f} s; summed batch stages: {summary}', flush=True)
        if failures:
            print(f'Vulkan shader preparation finished with {failures} failed translations.', flush=True)
            return 1
    except (OSError, ValueError, RuntimeError, subprocess.TimeoutExpired, zstd.ZstdError) as error:
        print(f'Vulkan shader preparation failed: {error}', flush=True)
        return 1
    print('progress 1.000 Vulkan shader cache prepared', flush=True)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
