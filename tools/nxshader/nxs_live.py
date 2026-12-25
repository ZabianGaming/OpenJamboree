#!/usr/bin/env python3
# SwitchRecomp - Copyright 2026 MZ Labs
# Licensed under the GNU Affero General Public License v3.0, see LICENSE.txt and NOTICE.txt.
# Forks and derived works have to keep the credit to SwitchRecomp by MZ Labs and the startup screen.
"""nxs_live: shaders translated while the game runs (renderer=vulkan), with no build step before.

The runtime starts this once. The NVN layer (gfx/nxs_rt.c) writes each shader it has no translation for into the dump
folder (<key>.ctl, <key>.code) and looks for <key> in the cache twice a second. This loop picks up new dumps, translates
every one found in a batch with one run of nxnative's translator (dmsh_xlate: Ryujinx's shader translator, which reads
Switch 2 Ampere code itself), applies the same edits and reflection as nxshader.py and publishes into the cache. The game
never waits: a draw whose shader is not there yet is skipped until it arrives.

Use --prewarm to translate an existing dump folder once before launching the game.

  nxs_live.py --dump DIR --cache DIR [--xlate DIR] [--dotnet dotnet] [--facts shader_facts.tsv] [--parent PID | --prewarm]"""
import argparse, json, os, shutil, struct, sys, tempfile, time, traceback
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import nxs_front as F, nxs_cache as C, nxshader as N

SPH_STAGE = {1: 'vs', 2: 'hs', 3: 'ds', 4: 'gs', 5: 'ps'}


def stage_of(ctl, code):
    """nxnative shader_split.py nvn2_stage / sph_stage (MIT): compute, task and mesh by the control's stage byte (+0x56),
    else the graphics SPH word 0 of the code area"""
    if F.dmsh_ampere.is_nvn2(ctl) and len(ctl) > 0x56 and ctl[0x56] in (5, 6, 7): return {5: 'cs', 6: 'ts', 7: 'ms'}[ctl[0x56]]
    if len(code) < 4: return None
    w = struct.unpack_from('<I', code, 0)[0] if F.dmsh_ampere.is_nvn2(ctl) else (struct.unpack_from('<I', code, 0x30)[0] if len(code) >= 0x34 else 0)
    if (w >> 10) & 0xf == 0 and w & 0x1f == 1: return 'vs'
    return SPH_STAGE.get((w >> 10) & 0xf) or ('cs' if not F.dmsh_ampere.is_nvn2(ctl) and code[:4] == bytes.fromhex('79563412') else None)


class DumpCorpus:
    """nxs_front.Corpus over the runtime's dumps: a record is 0x38 header bytes, the code area, the control section"""
    def __init__(self, dump, facts_path=None):
        self.dump = dump
        self.facts_raw, self.facts, self.source = {}, {}, {}
        if facts_path and os.path.isfile(facts_path):
            for l in open(facts_path, encoding='utf-8'):
                if l.strip() and not l.startswith('#'):
                    k, v = l.rstrip('\r\n').split('\t', 1)
                    self.facts_raw[k] = v; self.facts[k] = json.loads(v)
        self.stage = {}

    def record(self, key):
        ctl = open(os.path.join(self.dump, key + '.ctl'), 'rb').read()
        code = open(os.path.join(self.dump, key + '.code'), 'rb').read()
        if F.dmsh_ampere.is_nvn2(ctl): ctl = ctl[:0xe0]
        st = stage_of(ctl, code)
        if not st: raise ValueError('a shader of no known stage')
        self.stage[key] = st
        return st + '_live.bin', bytes(0x38) + code + ctl


def parent_alive(pid):
    """Is the game still running? On Windows os.kill(pid, 0) sends CTRL_C_EVENT (signal 0) to a console process group
    instead of checking the process: it raised OSError for the game and the translator quit right after 'ready'"""
    if os.name != 'nt':
        try: os.kill(pid, 0); return True
        except OSError: return False
    import ctypes
    k = ctypes.windll.kernel32
    h = k.OpenProcess(0x1000, False, pid)   # PROCESS_QUERY_LIMITED_INFORMATION
    if not h: return False
    code = ctypes.c_ulong()
    ok = k.GetExitCodeProcess(h, ctypes.byref(code)); k.CloseHandle(h)
    return bool(ok) and code.value == 259   # STILL_ACTIVE


def dump_keys(dump, done=(), failed=()):
    """Return shader keys with both files present, ignoring unrelated files."""
    directory = Path(dump)
    keys = []
    for name in os.listdir(dump):
        if len(name) != 20 or not name.endswith('.ctl'):
            continue
        key = name[:-4]
        if key in done or key in failed or any(c not in '0123456789abcdef' for c in key):
            continue
        if (directory / name).is_file() and (directory / (key + '.code')).is_file():
            keys.append(key)
    return sorted(keys)


def translate_batch(builder, keys, say):
    start = time.monotonic()
    try:
        results = builder.make(keys)
    except Exception:
        say(traceback.format_exc())
        results = {}
    done, failed = set(), set()
    for key in keys:
        result = results.get(key, {})
        if result.get('status') == 'ok':
            done.add(key)
        else:
            failed.add(key)
            say(f"{key}: {result.get('status', 'failed')} {result.get('error', '')}")
    say(f'{len(done)} translated in {time.monotonic() - start:.2f} s ({len(failed)} failed)')
    return done, failed


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--dump', required=True); ap.add_argument('--cache', required=True)
    ap.add_argument('--xlate', default=os.path.join(HERE, 'xlate_bin')); ap.add_argument('--dotnet', default='dotnet')
    ap.add_argument('--facts')
    mode = ap.add_mutually_exclusive_group()
    mode.add_argument('--parent', type=int, default=0)
    mode.add_argument('--prewarm', action='store_true', help='translate existing dump pairs once and exit')
    ap.add_argument('--batch', type=int, default=48)
    a = ap.parse_args()
    if a.batch <= 0:
        ap.error('--batch must be positive')
    if a.prewarm and not os.path.isdir(a.dump):
        ap.error('--prewarm requires an existing dump directory')
    if a.prewarm:
        N.below_normal()
    os.makedirs(a.dump, exist_ok=True); os.makedirs(os.path.join(a.cache, 'vk'), exist_ok=True)
    log = open(os.path.join(a.cache, 'nxs_live.log'), 'a', buffering=1)
    def say(message):
        log.write(time.strftime('%H:%M:%S ') + message + '\n')
        if a.prewarm:
            print(message, flush=True)
    try: xl = F.Translator(a.xlate, a.dotnet)
    except Exception as e:
        say('no translator: %s (.NET 10 runtime installed?)' % e)
        log.close()
        return 1
    cache = C.Cache(a.cache)
    w = tempfile.mkdtemp(prefix='nxs_live_')
    try:
        b = N.Builder(DumpCorpus(a.dump, a.facts), cache, xl, w, validate=False)
        cache.set_chain(b.chain)
        say('ready: translator %s, chain %s, dumps %s' % (xl.id, b.chain, a.dump))
        keys = dump_keys(a.dump)
        done = {key for key in keys if cache.lookup(key, b.chain) is not None}
        failed = set()
        if a.prewarm:
            if not keys:
                say('prewarm: no complete shader dump pairs found')
                return 1
            reuse = len(done)
            todo = [key for key in keys if key not in done]
            for i in range(0, len(todo), a.batch):
                translated, errors = translate_batch(b, todo[i:i + a.batch], say)
                done.update(translated)
                failed.update(errors)
            say(f'prewarm: {len(keys)} shader dumps, {reuse} reused, {len(done) - reuse} translated, {len(failed)} failed')
            return int(bool(failed))
        while True:
            if a.parent and not parent_alive(a.parent):
                break
            todo = dump_keys(a.dump, done, failed)
            if not todo:
                time.sleep(0.05)
                continue
            time.sleep(0.03)
            for i in range(0, len(todo), a.batch):
                if a.parent and not parent_alive(a.parent):
                    return 0
                translated, errors = translate_batch(b, todo[i:i + a.batch], say)
                done.update(translated)
                failed.update(errors)
    finally:
        shutil.rmtree(w, ignore_errors=True)
        log.close()
    return 0


if __name__ == '__main__':
    sys.exit(main())
