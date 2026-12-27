"""The versioned shader cache (research/01 lesson 2). Content-addressed, in two stages, so a change invalidates exactly what it affects:
  xlate/<d1>.spv.z + .res.json   d1 = sha256(translator identity, the job: code bytes, c1, answer-table facts, translation options)
  final/<d2>.spv.z + .json       d2 = sha256(d1, the name, version and options of every edit that applied to this shader, the reflection's version)
  vk/<key>.spv + <key>.json      what the runtime loads, by shader key; the json carries the chain id, d1, d2 and the inputs it was made from
  vk/shaders.pack   the same entries in one file (pack), which setup writes: 50,000 small files took over a minute to read. An entry is in the pack or loose
  vk/new-*.pack     what setup translated since, a pack for each batch, until pack() joins them
  vk/CHAIN                       the chain id of the current tools (translator, edits, reflection): an entry whose chain differs is stale
A translator rebuild changes d1 for every shader; a new version of one edit changes d2 only for the shaders it applies to (vertex outputs: vertex and geometry
shaders); new facts for one shader change that shader's d1. The two inner stages are zlib-compressed (the translator's debug-mode SPIR-V shrinks about
fivefold), the runtime's view is plain. Writes go through a temporary file and a rename, so a killed run leaves no half entry; `gc` drops the inner entries
no published shader refers to (older generations)."""
from concurrent.futures import ThreadPoolExecutor
import hashlib, json, mmap, os, re, struct, threading, zlib

LAYOUT = 'nxshader-cache 2'   # 2: compressed inner stages
REFLECT_VERSION = 2   # 2: uses_subgroups from the operations a module runs, not the capabilities it declares


def sha(*parts):
    h = hashlib.sha256()
    for p in parts: h.update(p if isinstance(p, (bytes, bytearray)) else str(p).encode()); h.update(b'\0')
    return h.hexdigest()


def atomic_write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    tmp = path + '.tmp-%d-%d' % (os.getpid(), threading.get_ident())   # unique per writer thread
    with open(tmp, 'wb') as f: f.write(data if isinstance(data, (bytes, bytearray)) else data.encode('utf-8'))
    os.replace(tmp, path)


class Pack:
    """vk/shaders.pack, read in place. Little-endian: 8s magic, u32 version, u32 entries, 64s chain; then per entry, sorted by key, u64 key, u64 offset,
    u32 packed bytes, u32 SPIR-V bytes, u32 JSON bytes, u32 zero. An entry is one zlib stream of the SPIR-V, the JSON and a NUL (the translator's modules
    shrink more than threefold). runtime/nvn/gfx/nxs_rt.c reads the same."""
    MAGIC, VERSION, HEADER, ENTRY = b'OJ_SHPAK', 1, struct.Struct('<8sII64s'), struct.Struct('<QQ4I')

    def __init__(self, path):
        """raises OSError when it is missing, ValueError when it is damaged"""
        with open(path, 'rb') as f: self.data = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
        try:
            magic, version, count, chain = self.HEADER.unpack_from(self.data) if len(self.data) >= self.HEADER.size else (b'', 0, 0, b'')
            table = self.HEADER.size + count * self.ENTRY.size
            if magic != self.MAGIC or version != self.VERSION or table > len(self.data): raise ValueError('not a shader pack of this version')
            self.chain = chain.rstrip(b'\0').decode()
            self.entries = {key: (at, size, spv, meta) for key, at, size, spv, meta, _ in self.ENTRY.iter_unpack(self.data[self.HEADER.size:table])}
            if any(at < table or at + size > len(self.data) for at, size, _, _ in self.entries.values()): raise ValueError('the shader pack is cut short')
        except ValueError:
            self.close(); raise

    def close(self): self.data.close()

    def __contains__(self, key): return int(key, 16) in self.entries

    def packed(self, key):   # as stored, to copy into another pack
        at, size, spv, meta = self.entries[int(key, 16)]
        return self.data[at:at + size], spv, meta

    def get(self, key):
        """(SPIR-V, JSON text)"""
        data, spv, meta = self.packed(key)
        try: data = zlib.decompress(data)
        except zlib.error as e: raise ValueError('the shader pack is damaged') from e
        if len(data) != spv + meta + 1: raise ValueError('the shader pack is damaged')
        return data[:spv], data[spv:-1]

    @classmethod
    def write(cls, path, chain, entries):
        """entries: (key, () -> (packed bytes, SPIR-V bytes, JSON bytes)), made on a few threads and written in key order"""
        entries = sorted(entries, key=lambda e: int(e[0], 16))
        tmp = path + '.tmp-%d' % os.getpid()
        try:
            with open(tmp, 'wb') as f, ThreadPoolExecutor(max(1, min(8, (os.cpu_count() or 2) // 2))) as pool:
                table, at = [], cls.HEADER.size + len(entries) * cls.ENTRY.size
                f.seek(at)
                for start in range(0, len(entries), 256):   # a bounded amount in memory
                    part = entries[start:start + 256]
                    for (key, _), (data, spv, meta) in zip(part, pool.map(lambda e: e[1](), part)):
                        f.write(data); table.append(cls.ENTRY.pack(int(key, 16), at, len(data), spv, meta, 0)); at += len(data)
                f.seek(0); f.write(cls.HEADER.pack(cls.MAGIC, cls.VERSION, len(entries), chain.encode())); f.write(b''.join(table))
            os.replace(tmp, path)
        finally:
            if os.path.exists(tmp): os.remove(tmp)


def open_pack(vk, name='shaders.pack'):
    """the pack of a vk folder, or None when there is none to use"""
    try: return Pack(os.path.join(vk, name))
    except (OSError, ValueError): return None


class Cache:
    def __init__(self, root, bundle=False):
        """bundle: for setup, which translates the whole game. publish() gathers entries for write_bundle(), and the second stage is not kept: the pack
        holds the same modules, and final_get finds an unchanged one there"""
        self.root = root
        self.bundle = [] if bundle else None
        self._packs = None
        self.recent = {}   # stage 1 of the batch at hand, by d1
        os.makedirs(root, exist_ok=True)
        lp = os.path.join(root, 'LAYOUT')
        if os.path.exists(lp) and open(lp).read().strip() != LAYOUT: raise RuntimeError(f'{root}: cache layout {open(lp).read().strip()!r}, this nxshader writes {LAYOUT!r} (delete the folder)')
        if not os.path.exists(lp): atomic_write(lp, LAYOUT + '\n')
        self.stats = {'xlate hit': 0, 'xlate miss': 0, 'final hit': 0, 'final miss': 0}

    def _p(self, kind, d, ext): return os.path.join(self.root, kind, d[:2], d + ext)

    def _get(self, kind, d, side):
        s, j = self._p(kind, d, '.spv.z'), self._p(kind, d, side)
        if not (os.path.exists(s) and os.path.exists(j)): return None
        return zlib.decompress(open(s, 'rb').read()), json.load(open(j, encoding='utf-8'))

    def _put(self, kind, d, side, spv, meta):
        atomic_write(self._p(kind, d, side), json.dumps(meta, indent=1))
        atomic_write(self._p(kind, d, '.spv.z'), zlib.compress(spv, 6))

    # stage 1: the translator's output
    def xlate_get(self, d1, count=True):
        r = self.recent.get(d1) or self._get('xlate', d1, '.res.json')
        if r: self.recent[d1] = r
        if count: self.stats['xlate hit' if r else 'xlate miss'] += 1
        return r

    def xlate_put(self, d1, spv, res):
        self._put('xlate', d1, '.res.json', spv, res)
        self.recent[d1] = spv, res

    # the integer-input analysis of a stage-1 module, by the analysis identity (kept and dropped with its d1 entry)
    def analysis_get(self, d1, ident):
        try:
            with open(self._p('xlate', d1, '.int-%s.json' % ident), encoding='utf-8') as f: r = json.load(f)
        except (OSError, ValueError): return None
        return r if isinstance(r, dict) and all(isinstance(k, str) and isinstance(v, str) for k, v in r.items()) else None

    def analysis_put(self, d1, ident, inputs): atomic_write(self._p('xlate', d1, '.int-%s.json' % ident), json.dumps(inputs, sort_keys=True))

    # stage 2: after the edits, with the reflection
    def final_get(self, d2, key=None):
        r = self._get('final', d2, '.json') if self.bundle is None else self.lookup_any(key, d2)
        self.stats['final hit' if r else 'final miss'] += 1
        return r

    def final_put(self, d2, spv, meta):
        if self.bundle is None: self._put('final', d2, '.json', spv, meta)

    def lookup_any(self, key, d2):
        """a packed entry of any chain that was made the same way"""
        for pack in self.packs():
            if key in pack:
                try: spv, meta = pack.get(key)
                except ValueError: continue
                meta = json.loads(meta)
                if meta.get('cache', {}).get('d2') == d2: return spv, meta
        return None

    # the runtime's view
    def publish(self, key, spv, meta, variant=''):
        if self.bundle is not None and not variant:
            meta = json.dumps(meta, separators=(',', ':')).encode()
            self.bundle.append((key, (zlib.compress(spv + meta + b'\0', 6), len(spv), len(meta))))
            return
        base = os.path.join(self.root, 'vk', key + (('.' + variant) if variant else ''))
        atomic_write(base + '.json', json.dumps(meta, indent=1))
        atomic_write(base + '.spv', spv)

    def write_bundle(self, chain):
        """the entries published since the last call, as one file"""
        entries, self.bundle = self.bundle, []
        if entries:
            name = 'new-%s.pack' % sha(*(key for key, _ in entries))[:16]
            os.makedirs(os.path.join(self.root, 'vk'), exist_ok=True)
            Pack.write(os.path.join(self.root, 'vk', name), chain, [(key, lambda e=entry: e) for key, entry in entries])

    def packs(self):
        """shaders.pack and the batches beside it, as they were when first asked for"""
        if self._packs is None:
            vk = os.path.join(self.root, 'vk')
            names = os.listdir(vk) if os.path.isdir(vk) else []
            found = [open_pack(vk, n) for n in ['shaders.pack'] + sorted(n for n in names if re.fullmatch(r'new-[0-9a-f]{16}\.pack', n))]
            self._packs = [p for p in found if p]
        return self._packs

    def close(self):
        for p in self._packs or (): p.close()
        self._packs = None

    def pack(self):
        """joins shaders.pack, the batches and the loose entries, all of the current chain, into a new shaders.pack: → (entries, added). What went in is
        removed once the pack is in place. OSError when that fails: a running game holds the old pack open on Windows"""
        vk = os.path.join(self.root, 'vk')
        with open(os.path.join(vk, 'CHAIN'), encoding='utf-8') as f: chain = f.read().strip()
        self.close()
        batches = [n for n in os.listdir(vk) if n.startswith('new-') and n.endswith('.pack')]
        loose = {n[:-5] for n in os.listdir(vk) if re.fullmatch(r'[0-9a-f]{16}\.json', n)}
        old = open_pack(vk)
        before = {'%016x' % k for k in old.entries} if old and old.chain == chain else set()
        if old: old.close()
        if before and not batches and not loose: return len(before), 0
        entries = {}
        with ThreadPoolExecutor(8) as pool:   # opening a small file is mostly waiting for the virus scanner
            for key, hit in zip(loose, pool.map(lambda key: self.lookup(key, chain, packed=False), loose)):
                if hit:
                    meta = json.dumps(hit[1], separators=(',', ':')).encode()
                    entries[key] = lambda e=(zlib.compress(hit[0] + meta + b'\0', 6), len(hit[0]), len(meta)): e
        for p in self.packs():
            if p.chain == chain:
                for k in p.entries: entries.setdefault('%016x' % k, lambda p=p, k='%016x' % k: p.packed(k))
        path = os.path.join(vk, 'shaders.pack')
        try:
            Pack.write(path + '.new', chain, entries.items())
            self.close()   # Windows cannot replace a file that is mapped here
            os.replace(path + '.new', path)
        finally:
            self.close()
            if os.path.exists(path + '.new'): os.remove(path + '.new')
        with ThreadPoolExecutor(8) as pool:
            list(pool.map(os.remove, [os.path.join(vk, n) for n in batches] + [os.path.join(vk, k + ext) for k in loose for ext in ('.json', '.spv') if k in entries]))
        return len(entries), len(entries.keys() - before)

    def set_chain(self, chain): atomic_write(os.path.join(self.root, 'vk', 'CHAIN'), chain + '\n')

    def lookup(self, key, chain=None, packed=True):
        """the runtime's lookup: (spv, meta) when the pack or vk/<key> has it, made by the current chain, else None"""
        base = os.path.join(self.root, 'vk', key)
        try:
            if chain is None:
                with open(os.path.join(self.root, 'vk', 'CHAIN'), encoding='utf-8') as f:
                    chain = f.read().strip()
            for pack in self.packs() if packed and chain and re.fullmatch('[0-9a-f]{16}', key) else ():
                if pack.chain == chain and key in pack:
                    spv, meta = pack.get(key)
                    return spv, json.loads(meta)
            with open(base + '.json', encoding='utf-8') as f:
                meta = json.load(f)
            identity = meta.get('cache') if isinstance(meta, dict) else None
            if not chain or not isinstance(identity, dict) or identity.get('chain') != chain:
                return None
            with open(base + '.spv', 'rb') as f:
                spv = f.read()
        except (OSError, ValueError):
            return None
        if len(spv) < 20 or len(spv) % 4 or spv[:4] != bytes.fromhex('03022307'):
            return None
        return spv, meta

    def published(self, key, chain):
        """whether lookup would find it, without unpacking an entry of the pack"""
        return any(p.chain == chain and key in p for p in self.packs()) or self.lookup(key, chain, packed=False) is not None

    def gc(self):
        """drop the inner entries that no published shader refers to: → (files removed, bytes freed)"""
        keep = set()
        vk = os.path.join(self.root, 'vk')
        for f in os.listdir(vk) if os.path.isdir(vk) else []:
            if f.endswith('.json'):
                c = json.load(open(os.path.join(vk, f), encoding='utf-8')).get('cache', {})
                keep |= {c.get(k) for k in ('d1', 'd1_first', 'd2')}
        for pack in self.packs():
            for key in pack.entries:
                c = json.loads(pack.get('%016x' % key)[1]).get('cache', {})
                keep |= {c.get(k) for k in ('d1', 'd1_first', 'd2')}
        n = freed = 0
        for kind in ('xlate', 'final'):
            top = os.path.join(self.root, kind)
            for sub in os.listdir(top) if os.path.isdir(top) else []:
                for f in os.listdir(os.path.join(top, sub)):
                    if f.split('.')[0] not in keep:
                        p = os.path.join(top, sub, f); freed += os.path.getsize(p); os.remove(p); n += 1
        return n, freed
