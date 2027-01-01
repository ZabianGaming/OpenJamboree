# OpenJamboree setup step: builds Super Mario Party Jamboree on the player's PC from THEIR OWN copy.
# Run by the start screen (OpenJamboree.exe, Game files), by the Recomp Launcher (the "prepare" in recomplauncher.json), or
# by hand:
#   python launcher/prepare.py --game <game .nsp/.xci, or a folder with exefs/ and romfs/> [--keys prod.keys] [--data <folder>]
#
# Nothing from Nintendo is in the release or downloaded by it. The keys and the game never leave the PC.
# Prints "progress <0..1> <text>" lines. Exit 0 = the game is ready. On a failure the reason is the last line printed
# (the Recomp Launcher shows the last 10 lines).
#
# Layout, all under <data> (the launcher's {data}, else recompdata/ in the release folder):
#   dump/   exefs/ + romfs/ unpacked from a .nsp/.xci (a picked folder is used where it is instead)
#   game/   Jamboree.exe, Jamboree_code.dll, Jamboree.ini, Jamboree_data/save, caches
# Based on launcher/prepare.py from the Fulixts/OpenJamboree fork.
import argparse, hashlib, json, os, re, shutil, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))   # the release folder ({install})
RECOMPILER = os.path.join(HERE, 'recompiler')                        # switchrecomp.py and bin/ (the built runtime)
DEPS = os.path.join(HERE, 'deps')                                    # what setup downloads: gcc/, lib/ (SDL3), python/
WIN = os.name == 'nt'
GAME = 'Jamboree'
TITLE = '0100965017338000'
# exefs/main of each game version this port builds: the port is made for the game's code 1.1.0. Newer copies of the
# base game already have it (title version 0, shown as 1.1.0); older ones (1.0.0, the launch build) get it from the
# 1.1.0 update, which setup then applies. Later updates (2.x) change the code, and the port's version-specific fixes
# don't fit them yet. Known by the file's SHA-256 or by the NSO build ID (the same code however the file was packed).
KNOWN_MAIN = {
    '3d58c3215ca0e8e8c13d2150fc075f3a944e11a201f012d466ae5c0502884af8': '1.1.0',
}
KNOWN_BUILD_ID = {
    '5a7a58268e5f214883526141dbe4bf2ed2ccc691': '1.1.0',
}
SUPPORTED = '1.1.0'
# the archives whose textures setup converts: the menus and shared ones, every character model (not the chara~pcMot_* motion
# sets) and board object, and every board and minigame
SHARED_ARCHIVES = (
    'bq.nx.bea', 'flow~op.nx.bea', 'menu~menu00.nx.bea', 'menu~menu01.nx.bea',
    'libbex~libbexgfx~libexgfx_resident.nx.bea', 'menu~menu_common.nx.bea',
)
TEXTURE_ARCHIVE = re.compile(r'(?:chara~(?:pc|npc)[0-9]+|object~obj[0-9]+_[A-Za-z0-9_]+'
                             r'|bd~(?:qt)?bd[0-9]+|mg~mg[A-Za-z0-9]+|mgm~mgm[A-Za-z0-9]+)\.nx\.bea')
VULKAN_RECEIPT = os.path.join(GAME + '_nvn', 'cache', 'vk', 'preview-setup.txt')   # the name from the preview packages, kept so that their caches stay valid
VULKAN_PARTS_RECEIPT = os.path.join(GAME + '_nvn', 'vk', 'parts-setup.txt')
VULKAN_PAIRS = os.path.join(GAME + '_nvn', 'vk', 'pipeline-pairs.bin')
VULKAN_TEXTURE_RECEIPT = os.path.join('astc_cache', 'setup.txt')   # beside the runtime's pack2.bin / index2.bin


def known_code(sha, build_id):
    """the game version this port builds for a given exefs/main, or None"""
    return KNOWN_MAIN.get(sha or '') or KNOWN_BUILD_ID.get((build_id or '')[:40])


def nso_build_id(path):
    try:
        with open(path, 'rb') as f: h = f.read(0x60)
        return h[0x40:0x60].hex() if h[:4] == b'NSO0' else None
    except OSError: return None


def older_than_supported(version):
    try: return tuple(int(x) for x in version.split('.')[:3]) < tuple(int(x) for x in SUPPORTED.split('.'))
    except (AttributeError, ValueError): return False
# bump when what the build makes changes in a way the file hashes below don't see
BUILD_VERSION = 1
BUILD_SHARE = 0.68   # the game's part of the bar when setup prepares Vulkan too: 17 of 25 minutes on the test PC


def release():
    """the release this folder is (VERSION.txt, written by make_release.ps1), or 'dev' in a source checkout. It goes in
    the build marker, so the start screen sees when an update was unzipped over a built game and runs this step again."""
    try:
        v = open(os.path.join(HERE, 'VERSION.txt'), encoding='utf-8').read().strip()
        return v or 'dev'
    except OSError: return 'dev'
PY = sys.executable


# setup.log in <data>: everything this run printed, so a failed install leaves a file to attach to a bug report (the
# setup window and RecompLauncher only show the last lines). The previous run's stays as setup.prev.log.
_setup_log = None
_last_step = None


def log_line(line):
    if _setup_log:
        try: _setup_log.write(line + '\n'); _setup_log.flush()
        except OSError: pass


def open_setup_log(data, a, name='setup'):
    global _setup_log
    try:
        os.makedirs(data, exist_ok=True)
        p, q = os.path.join(data, name + '.log'), os.path.join(data, name + '.prev.log')
        if os.path.isfile(p): os.replace(p, q)
        _setup_log = open(p, 'w', encoding='utf-8')
    except OSError: return
    import platform, datetime
    by = ('RecompLauncher ' + os.environ.get('RECOMPLAUNCHER_VERSION', '(version not given)')) if os.environ.get('RECOMPLAUNCHER') == '1' \
        else 'the start screen' if os.environ.get('OPENJAMBOREE_START_SCREEN') == '1' else 'the command line'
    log_line('OpenJamboree setup, release %s, %s' % (release(), datetime.datetime.now().strftime('%Y-%m-%d %H:%M:%S')))
    log_line('system: %s, Python %s, started by %s' % (platform.platform(), platform.python_version(), by))
    game = a.game or '(none: rebuild from the kept copy)'
    log_line('game: %s%s' % (game, ' (%d bytes)' % os.path.getsize(a.game) if a.game and os.path.isfile(a.game) else ''))


_range = (0.0, 1.0)   # the part of the whole bar the running step fills


def progress(f, text):
    global _last_step
    f = _range[0] + (_range[1] - _range[0]) * max(0.0, min(1.0, f))
    print('progress %.3f %s' % (max(0.0, min(1.0, f)), text), flush=True)
    if text != _last_step: _last_step = text; log_line('step: ' + text)


def say(m):
    print(m, flush=True)
    log_line(m)


def fail(msg):
    say(msg)
    raise SystemExit(1)


# RecompLauncher before 0.90.0-beta.68 stops a setup step after 5 minutes ("Its setup step took too long"), and before
# beta.66 it also passes {data} unfilled. A full build takes 10 to 30 minutes, so on those versions say so at once
# instead of letting the player wait for the cut-off. They show the last line printed, so the reason goes last.
LAUNCHER_MIN = (0, 90, 0, 68)   # 0.90.0-beta.68


def launcher_version(v):
    """'0.90.0-beta.67' -> (0, 90, 0, 67); a release without -beta.N sorts after every beta of it. None if unreadable"""
    m = re.match(r'\s*(\d+)\.(\d+)\.(\d+)(?:-[A-Za-z]+\.?(\d+))?', v or '')
    if not m: return None
    return (int(m.group(1)), int(m.group(2)), int(m.group(3)), int(m.group(4)) if m.group(4) else 1 << 30)


def old_launcher(data_arg, env):
    """the launcher version to name when it is too old to finish a build, else None. The start screen's own builds
    (OPENJAMBOREE_START_SCREEN, also when RecompLauncher started the start screen) have no time limit"""
    if env.get('OPENJAMBOREE_START_SCREEN') == '1': return None
    if env.get('RECOMPLAUNCHER') != '1' and '{data}' not in (data_arg or ''): return None
    v = env.get('RECOMPLAUNCHER_VERSION', '')
    if '{data}' in (data_arg or ''): return v or 'older than 0.90.0-beta.66'
    have = launcher_version(v)
    return v if have and have < LAUNCHER_MIN else None


def check_launcher(data_arg, full_build):
    v = old_launcher(data_arg, os.environ)
    # beta.64-65 put everything in a folder literally named {data}: never start there. beta.66-67 can still finish a
    # step that needs no recompile (Already built, a new runtime), so only a full build is refused
    if v and ('{data}' in (data_arg or '') or full_build):
        fail('This RecompLauncher (%s) is too old to set up OpenJamboree: it stops setup after 5 minutes, and building '
             'the game takes 10 to 30. Update RecompLauncher to 0.90.0-beta.68 or newer, then press Set Up again.' % v)


def nacp_version(root):
    """the version the game shows (control.nacp beside exefs/ and romfs/, or in control/ as hand-made dumps keep it),
    or None"""
    for c in (os.path.join(root, 'control.nacp'), os.path.join(root, 'control', 'control.nacp')):
        try:
            with open(c, 'rb') as f:
                f.seek(0x3060); v = f.read(0x10).split(bytes(1))[0].decode('utf-8', 'replace').strip()
            if v: return v
        except OSError: pass
    return None


def unsupported(code, version, had_update=False, folder=False):
    """the reason a copy's code is refused, with what to do about it"""
    if version and older_than_supported(version) and folder:
        # an update can't be added to an unpacked folder: setup applies it while unpacking a package
        why = ('A folder can\'t take an update: pick your game\'s .nsp or .xci instead, and add the game\'s %s update '
               '(start screen: Game files, "Add the %s update"; RecompLauncher: the update row), or unpack the game '
               'again with the %s update applied, and set up again.' % (SUPPORTED, SUPPORTED, SUPPORTED))
    elif version and older_than_supported(version):
        why = ('Add the game\'s %s update, dumped from your Switch: pick it as the update file (start screen: Game '
               'files, "Add the %s update"; RecompLauncher: the update row), or use a file that has it inside, and set up '
               'again.' % (SUPPORTED, SUPPORTED))
        if had_update: why = 'The update you added isn\'t %s. ' % SUPPORTED + why
    elif version == SUPPORTED:
        why = ('It says it is version %s but its code is different, so it may be modified or damaged: dump it again from '
               'your Switch.' % version)
    else:
        why = ('Other versions are not supported yet. If yours has a newer update in it (2.x), dump the base game and the '
               '%s update instead.' % SUPPORTED)
    return ('Your copy is version %s of the game (code %s); OpenJamboree needs %s. %s'
            % (version or '(unknown)', (code or '?')[:16], SUPPORTED, why))


def recomp_progress(line):
    """switchrecomp.py's counters: C generation is the first 15% of its time, compiling the rest"""
    m = re.match(r'\s*C generated: (\d+)/(\d+)', line)
    if m: return 0.15 * int(m.group(1)) / int(m.group(2)), 'Translating the game code to C'
    m = re.match(r'\s*compiled (\d+)/(\d+)', line)
    if m: return 0.15 + 0.85 * int(m.group(1)) / int(m.group(2)), 'Compiling the game code (%s of %s)' % (m.group(1), m.group(2))
    return None


def run(args, what, scale=None, parse=None, *, creationflags=0):
    """runs a step; with scale=(start, end), its own progress lines (or what parse(line) reads from its output) are
    passed on mapped into that range"""
    p = subprocess.Popen(args, cwd=HERE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                         encoding='utf-8', errors='replace', bufsize=1, creationflags=creationflags)
    tail = []
    for line in p.stdout:
        line = line.rstrip('\r\n')
        if scale and line.startswith('progress '):
            parts = line.split(' ', 2)
            try: progress(scale[0] + (scale[1] - scale[0]) * float(parts[1]), parts[2] if len(parts) > 2 else what)
            except ValueError: say(line)
            continue
        if scale and parse:
            r = parse(line)
            if r: progress(scale[0] + (scale[1] - scale[0]) * r[0], r[1])
        say(line)
        tail = (tail + [line])[-3:]
    p.wait()
    if p.returncode:
        last = next((t for t in reversed(tail) if t.strip()), '')
        fail('%s failed (exit %d). %s' % (what, p.returncode, last))


def write_marker(marker, data):
    tmp = marker + '.tmp'
    with open(tmp, 'w', encoding='utf-8') as f: json.dump(data, f, indent=1)
    os.replace(tmp, marker)


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''): h.update(b)
    return h.hexdigest()


def tree_key(paths):
    """what the game code is made from on our side: the recompiler and the runtime headers it includes"""
    h = hashlib.sha256()
    for p in sorted(paths, key=os.path.basename):   # by name only, so moving a folder doesn't rebuild the game
        h.update(os.path.basename(p).encode()); h.update(sha256(p).encode())
    return h.hexdigest()


def setup_tool():
    own = os.environ.get('OPENJAMBOREE_SETUP')   # set when OpenJamboree.exe started this build
    if own and os.path.isfile(own): return own
    names = ('OpenJamboree.exe',) if WIN else ('OpenJamboree',)
    for n in names:
        for d in (HERE,):
            p = os.path.join(d, n)
            if os.path.isfile(p): return p
    fail('OpenJamboree.exe is missing from this folder: use a release package, or run launcher/build_launcher.ps1 (.NET 10 SDK).')


def compiler():
    """GCC for this system, fetched once into gcc/ (hash-checked) when there is none"""
    sys.path.insert(0, os.path.join(HERE, 'tools'))
    import get_deps
    if not os.path.isfile(get_deps.CC):
        run([PY, '-u', '-I', os.path.join(HERE, 'tools', 'get_deps.py'), 'gcc'], 'Getting the compiler')
    if not os.path.isfile(get_deps.CC): fail('The compiler could not be set up. Check the internet connection and try again.')
    return get_deps.CC


def gamepads():
    """Windows: SDL3 for PlayStation and Switch pads (deps/lib/SDL3.dll, hash-checked); XInput works without it"""
    if not WIN: return
    if not os.path.isfile(os.path.join(DEPS, 'lib', 'SDL3.dll')):
        subprocess.run([PY, '-u', '-I', os.path.join(HERE, 'tools', 'get_deps.py'), 'sdl3'], cwd=HERE)


def installed_ram():
    """in GB, or None when it cannot be read"""
    try:
        if not WIN: return os.sysconf('SC_PAGE_SIZE') * os.sysconf('SC_PHYS_PAGES') / (1 << 30)
        import ctypes
        kb = ctypes.c_ulonglong()
        return kb.value / (1 << 20) if ctypes.windll.kernel32.GetPhysicallyInstalledSystemMemory(ctypes.byref(kb)) else None
    except (AttributeError, OSError, ValueError):
        return None


def shader_jobs(cpus=None, ram=None):
    """translation batches at once: half the logical processors, one for each 2 GB of RAM, from 1 to 12"""
    cpus = os.cpu_count() if cpus is None else cpus
    ram = installed_ram() if ram is None else ram
    return max(1, min(12, (cpus or 1) // 2, int((ram or 8) // 2)))


def works(args):
    """True when the program starts and ends well: a missing runtime or DLL makes it fail"""
    try:
        return subprocess.run(args, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=120,
                              creationflags=subprocess.CREATE_NO_WINDOW if WIN else 0).returncode == 0
    except (OSError, subprocess.TimeoutExpired):
        return False


def missing_vulkan_need():
    """What has to be installed before the shaders can be prepared, as a message for the player, or None. The .NET 10 runtime is
    downloaded when the PC has none. One that is not on this program's PATH is added to it."""
    xlate = os.path.join(HERE, 'tools', 'nxshader', 'xlate_bin', 'dmsh_xlate.dll')
    own = os.path.join(DEPS, 'dotnet', 'dotnet.exe')
    found = [shutil.which('dotnet')] + [os.path.join(os.environ[v], *sub, 'dotnet' + ('.exe' if WIN else ''))
                                        for v, sub in (('DOTNET_ROOT', ()), ('ProgramFiles', ('dotnet',))) if os.environ.get(v)] + [own]
    dotnet = next((d for d in found if d and os.path.isfile(d) and works([d, xlate, '--source-sha'])), None)
    if not dotnet and WIN:   # like the compiler: fetched once into deps/, nothing installed on the system
        progress(0.01, 'Getting the .NET runtime for Vulkan (once, 37 MB)')
        subprocess.run([PY, '-u', '-I', os.path.join(HERE, 'tools', 'get_deps.py'), 'dotnet'], cwd=HERE)
        if os.path.isfile(own) and works([own, xlate, '--source-sha']): dotnet = own
    if not dotnet:
        return ('Vulkan needs the .NET 10 Runtime (x64) from Microsoft, and it could not be downloaded. Check the internet connection and '
                'try again, install it from https://dotnet.microsoft.com/download/dotnet/10.0, or choose OpenGL in Settings > Graphics.')
    if dotnet != found[0]:
        os.environ['PATH'] = os.path.dirname(dotnet) + os.pathsep + os.environ.get('PATH', '')
    opt = os.path.join(HERE, 'deps', 'vulkan', 'spirv-opt.exe')
    if WIN and os.path.isfile(opt) and not works([opt, '--version']):
        return ('Vulkan needs the Microsoft Visual C++ Redistributable (x64): https://aka.ms/vs/17/release/vc_redist.x64.exe. '
                'Install it and try again, or choose OpenGL in Settings > Graphics.')
    return None


def prepare_vulkan_shaders(root, games, scale):
    """translates every shader of the game: the archives' and the executable's"""
    script = os.path.join(HERE, 'tools', 'nxshader', 'nxs_archive.py')
    if not os.path.isfile(script):
        fail('Preparing Vulkan shaders requires the tools of a Windows release.')
    args = [PY, '-I', script, '--romfs', os.path.join(root, 'romfs'),
            '--cache', os.path.join(games, GAME + '_nvn', 'cache')]
    args.extend(('--all', '--executable', os.path.join(root, 'exefs', 'main'), '--jobs', str(shader_jobs())))
    run(args, 'Preparing Vulkan shaders', scale=scale)


def prepare_runtime_shaders(games, at=0.99):
    """Shaders the game builds while it runs are in no archive. The runtime keeps the ones it met in cache/dumps, so
    after a cache reset or an update they are translated again here instead of during play. Not fatal: anything left
    out is translated live as before."""
    cache = os.path.join(games, GAME + '_nvn', 'cache')
    dump = os.path.join(cache, 'dumps')
    script = os.path.join(HERE, 'tools', 'nxshader', 'nxs_live.py')
    try:
        pairs = any(n.endswith('.ctl') for n in os.listdir(dump))
    except OSError:
        pairs = False
    if not pairs or not os.path.isfile(script):
        return
    progress(at, 'Preparing shaders the game made in earlier sessions')
    p = subprocess.run([PY, '-I', script, '--prewarm', '--dump', dump, '--cache', cache], cwd=HERE,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding='utf-8', errors='replace')
    for line in p.stdout.splitlines():
        if line.startswith('prewarm:'): say(line)
    if p.returncode:
        say('Some earlier game-made shaders were not prepared. The game translates them while it runs.')


def romfs_archives(romfs, pattern):
    """the archives in the player's RomFS whose names match pattern, sorted"""
    try:
        names = os.listdir(os.path.join(romfs, 'Archive'))
    except OSError:
        return ()
    return tuple(sorted(n for n in names if pattern.fullmatch(n)))


def archive_selection(archives):
    return hashlib.sha256('\n'.join(archives).encode()).hexdigest()[:16]


def receipt_matches(path, lines):
    try:
        with open(path, encoding='utf-8') as stream:
            return stream.read().splitlines() == lines
    except (OSError, ValueError):
        return False


def write_receipt(path, lines):
    temp = None
    try:
        with tempfile.NamedTemporaryFile(mode='w', encoding='utf-8', dir=os.path.dirname(path), delete=False) as stream:
            temp = stream.name
            stream.write(''.join(line + '\n' for line in lines))
        os.replace(temp, path)
    finally:
        if temp and os.path.exists(temp):
            os.unlink(temp)


def current_chain(vk):
    try:
        with open(os.path.join(vk, 'CHAIN'), encoding='utf-8') as stream:
            return stream.read().strip()
    except (OSError, ValueError):
        return ''


def game_source(data, build):
    root = build.get('source', {}).get('folder') or os.path.join(data, 'dump')
    if not os.path.isfile(os.path.join(root, 'exefs', 'main')) or not os.path.isdir(os.path.join(root, 'romfs')):
        fail('Game files are missing. Set up the game again from your copy.')
    return root


def texture_archives(root):
    """every archive whose textures setup converts"""
    return SHARED_ARCHIVES + romfs_archives(os.path.join(root, 'romfs'), TEXTURE_ARCHIVE)


def start_vulkan_textures(root, games):
    """Converts the ASTC textures of the selected archives into the runtime's texture pack (astc_cache beside the
    game), so boards and minigames do not wait for conversion when they first open. About half a minute and 0.7 GB
    on the test desktop. The game holds the pack open while it runs, so this belongs to setup.
    Returns (process, log, receipt lines) to pass to finish_vulkan_textures, or None when nothing is needed."""
    script = os.path.join(HERE, 'tools', 'nxshader', 'nxs_texture_cache.py')
    archives = texture_archives(root)
    receipt = os.path.join(games, VULKAN_TEXTURE_RECEIPT)
    lines = [release(), archive_selection(archives)]
    if not archives or not os.path.isfile(script) or receipt_matches(receipt, lines):
        return None
    args = [PY, '-I', script, '--romfs', os.path.join(root, 'romfs'), '--cache', os.path.dirname(receipt)]
    for archive in archives:
        args.extend(('--archive', archive))
    log = tempfile.TemporaryFile(mode='w+', encoding='utf-8', errors='replace')
    try:
        proc = subprocess.Popen(args, cwd=HERE, stdout=log, stderr=subprocess.STDOUT, text=True, encoding='utf-8',
                                errors='replace', creationflags=subprocess.CREATE_NO_WINDOW if WIN else 0)
    except OSError as error:
        log.close()
        say(f'Vulkan textures were not prepared ({error}). The game converts them while it runs.')
        return None
    return proc, log, receipt, lines


def finish_vulkan_textures(job):
    """Waits for start_vulkan_textures. Not fatal: textures left out are converted during play as before."""
    if not job:
        return
    proc, log, receipt, lines = job
    with log:
        code = proc.wait()
        log.seek(0)
        out = [l.rstrip('\n') for l in log if not l.startswith('progress ')]
    for line in out:
        if line.startswith('Vulkan texture'): say(line)
    if code:
        say('Some Vulkan textures were not prepared. The game converts them while it runs.')
        return
    os.makedirs(os.path.dirname(receipt), exist_ok=True)
    write_receipt(receipt, lines)


def run_tool(name, *args):
    """one of tools/nxshader's helpers, not fatal: its last line goes to the setup log. True when it worked"""
    script = os.path.join(HERE, 'tools', 'nxshader', name)
    if not os.path.isfile(script):
        return False
    p = subprocess.run([PY, '-I', script, *args], cwd=HERE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                       encoding='utf-8', errors='replace')
    for line in p.stdout.splitlines()[-1:]: say(line)
    return p.returncode == 0


def list_shader_programs(root, games):
    """pipeline-pairs.bin: which shaders the game draws together. The parts step and the renderer read it"""
    return run_tool('nxs_pairs.py', 'write', '--game', root, '--out', os.path.join(games, VULKAN_PAIRS),
                    '--cache', os.path.dirname(os.path.join(games, VULKAN_RECEIPT)))


def vulkan_device(games, exe=None):
    """the graphics card and driver the game will use, as one word, or None"""
    try:
        p = subprocess.run([exe or os.path.join(games, GAME + '.exe'), '--vulkan-device-key'], cwd=games, stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, text=True, encoding='utf-8', errors='replace', timeout=60,
                           creationflags=subprocess.CREATE_NO_WINDOW if WIN else 0)
    except (OSError, subprocess.TimeoutExpired):
        return None
    return next((l.split()[1] for l in p.stdout.splitlines() if l.startswith('vulkan-device ')), None)


def read_lines(path):
    try:
        with open(path, encoding='utf-8') as stream: return stream.read().splitlines()
    except (OSError, ValueError):
        return []


def prepare_vulkan_parts(games, chain, scale):
    """Has the graphics driver compile the shader parts of every program now, so that a first visit during play only
    joins them. Not fatal: the game compiles what is missing while it draws. A driver that crashes or hangs is started
    again and leaves out what it was on (runtime/nvn/vk/vk_pairs.c). The receipt keeps a failure from repeating at every
    Play; another release, card or driver tries again."""
    pairs, receipt = os.path.join(games, VULKAN_PAIRS), os.path.join(games, VULKAN_PARTS_RECEIPT)
    device = vulkan_device(games) if os.path.isfile(pairs) else None
    if not device:
        say('The graphics driver was not prepared. The game compiles its pipelines while it runs.')
        return
    made_from = [chain, sha256(pairs)[:16]]
    old, lines = read_lines(receipt), [release(), device, *made_from]
    if old[:4] == lines:
        return
    folder = os.path.dirname(receipt)
    if old and old[2:4] != made_from:   # parts of shaders the game no longer has would only take space
        for name in os.listdir(folder):
            if re.fullmatch(r'parts-[0-9a-f]{4}-[0-9a-f]{4}\.(bin|idx)', name): os.remove(os.path.join(folder, name))
    result = 'failed'
    for attempt in range(4):
        p = subprocess.Popen([os.path.join(games, GAME + '.exe'), '--prepare-vulkan-parts'], cwd=games, stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, text=True, encoding='utf-8', errors='replace', bufsize=1,
                             creationflags=(subprocess.CREATE_NO_WINDOW | subprocess.BELOW_NORMAL_PRIORITY_CLASS) if WIN else 0)
        for line in p.stdout:
            line = line.rstrip('\r\n')
            if line.startswith('progress '):
                parts = line.split(' ', 2)
                progress(scale[0] + (scale[1] - scale[0]) * float(parts[1]), parts[2])
            elif line.startswith('pipeline parts:'): say(line[0].upper() + line[1:])
            else: log_line(line)
        code = p.wait()
        if code == 0: result = 'ready'
        elif code == 1: result = 'unsupported'
        elif code == 2: result = 'partial'
        else:
            say('The graphics driver stopped while preparing (exit %d)%s.' % (code, '; trying again' if attempt < 3 else ''))
            continue
        break
    if result != 'ready':
        say('Some graphics pipelines were not prepared. The game compiles them while it runs.')
    write_receipt(receipt, lines + [result])


def prepare_vulkan(data, games, build):
    """Everything Vulkan needs before Play, each step skipped when its own receipt or cache is current: translate every
    shader of the game, convert the textures, pack the shaders, list the programs, and have the driver compile their parts.
    A cancelled run continues where it was."""
    root = game_source(data, build)
    receipt = os.path.join(games, VULKAN_RECEIPT)
    vk = os.path.dirname(receipt)
    version = release()
    chain = current_chain(vk)
    translate = not chain or not receipt_matches(receipt, [version, chain, 'all'])
    if translate:
        need = missing_vulkan_need()
        if need: fail(need)
    job = start_vulkan_textures(root, games)   # runs beside the shader batches: one helper process, below normal priority
    if translate:
        progress(0, 'Preparing Vulkan shaders for first play')
        try:
            prepare_vulkan_shaders(root, games, (0.01, 0.75))
        except BaseException:
            if job:
                job[0].kill(); job[0].wait(); job[1].close()
            raise
        finish_vulkan_textures(job)
        prepare_runtime_shaders(games, 0.76)
        chain = current_chain(vk)
        if not chain:
            fail('The Vulkan shader cache could not be verified.')
        progress(0.77, 'Packing the shaders')
        if not run_tool('nxs_pack.py', '--cache', os.path.dirname(vk)):
            say('Shaders from earlier sessions were left as separate files. The game reads those too.')
        progress(0.79, 'Listing the shader programs')
        list_shader_programs(root, games)
        write_receipt(receipt, [version, chain, 'all'])
    else:
        if job: progress(0.7, 'Preparing Vulkan textures')
        finish_vulkan_textures(job)
        if not os.path.isfile(os.path.join(games, VULKAN_PAIRS)):
            list_shader_programs(root, games)
    if WIN:
        prepare_vulkan_parts(games, chain, (0.80, 0.99))
    progress(1.0, 'Vulkan graphics ready')


def has_vulkan():
    """this folder has what Vulkan needs: a Windows release, not a source checkout (Paths.HasVulkan)"""
    return WIN and os.path.isfile(os.path.join(HERE, 'deps', 'vulkan', 'spirv-opt.exe'))


def wants_vulkan(games, runtime):
    """whether the next Play will use Vulkan, as the start screen decides it (Paths.UsesVulkan and ChooseRenderer): by the
    player's choice, else by the card: one that can use Vulkan and is not Intel's, which nobody has tested yet. runtime: the release's own copy, so
    that this can be asked before the game is built"""
    if not has_vulkan():
        return False
    for line in read_lines(os.path.join(games, GAME + '.ini')):
        key, eq, value = line.partition('=')
        if eq and key.strip() == 'renderer' and value.strip():
            return value.strip() == 'vulkan'
    with tempfile.TemporaryDirectory(prefix='openjamboree_', ignore_cleanup_errors=True) as folder:   # it writes a log beside itself
        try: exe = shutil.copy2(runtime, folder)
        except OSError: return False
        device = vulkan_device(folder, exe)   # vendor-device-driver-...
        return device is not None and not device.lower().startswith('8086-')


def add_vulkan(data, games, build, start):
    """The Vulkan part of a setup whose game is built: it fills the bar from start on. It never fails the setup. What is
    missing is prepared at the next Play, which also shows why it could not be."""
    global _range
    _range = (start, 1.0)
    try:
        prepare_vulkan(data, games, build)
    except (SystemExit, Exception) as error:
        if not isinstance(error, SystemExit): say('Preparing Vulkan failed: %s' % error)
        say('The game is built, but Vulkan is not ready. Play tries again.')
    finally:
        _range = (0.0, 1.0)


def main():
    ap = argparse.ArgumentParser(description='Builds OpenJamboree from your own copy of the game.')
    ap.add_argument('--game', help='the game: a .nsp or .xci, or a folder with exefs/ and romfs/')
    ap.add_argument('--keys', help='prod.keys (needed for a .nsp or .xci)')
    ap.add_argument('--title-keys', help='title.keys (only if the package has no ticket; next to prod.keys is found by itself)')
    ap.add_argument('--update', help='the game\'s %s update (.nsp), for a base game older than %s' % (SUPPORTED, SUPPORTED))
    ap.add_argument('--data', default=os.environ.get('RECOMPLAUNCHER_DATA') or os.path.join(HERE, 'recompdata'))
    ap.add_argument('--prepare-vulkan', action='store_true',
                    help='prepare everything Vulkan needs for an already built game')
    a = ap.parse_args()
    if not a.prepare_vulkan:
        check_launcher(a.data, False)

    data = os.path.abspath(a.data)
    open_setup_log(data, a, 'setup')
    dump = os.path.join(data, 'dump')
    games = os.path.join(data, 'game')
    marker = os.path.join(games, 'openjamboree_build.json')
    exe = os.path.join(games, GAME + ('.exe' if WIN else ''))
    module = os.path.join(games, GAME + ('_code.dll' if WIN else '_code.so'))
    runtime = os.path.join(RECOMPILER, 'bin', 'runtime_win64_win32.exe' if WIN else 'runtime_linux_x11')
    old = {}
    if os.path.isfile(marker):
        try: old = json.load(open(marker, encoding='utf-8'))
        except ValueError: old = {}
    if a.prepare_vulkan:
        if not old or not os.path.isfile(exe) or not os.path.isfile(module):
            fail('Set up the game before preparing Vulkan shaders.')
        prepare_vulkan(data, games, old)
        return

    # 0) the copy: a folder is used where it is; a package is checked with the keys, in seconds
    progress(0.01, 'Checking your copy of the game')
    folder = None
    if a.game and os.path.isdir(a.game):
        folder = os.path.abspath(a.game)
        if os.path.isfile(os.path.join(folder, 'exefs', 'main')): pass
        elif os.path.isfile(os.path.join(folder, 'main')) and os.path.isdir(os.path.join(os.path.dirname(folder), 'romfs')):
            folder = os.path.dirname(folder)   # the exefs folder itself was picked
        else: fail('That folder has no exefs/main. Pick the folder that holds exefs/ and romfs/, or the game .nsp/.xci file.')
        if not os.path.isdir(os.path.join(folder, 'romfs')): fail('That folder has exefs/ but no romfs/: the game data is missing.')
        source = {'folder': folder}
    elif a.game:
        if not os.path.isfile(a.game): fail('Your game file is missing: %s' % a.game)
        if not a.keys: fail('A .nsp or .xci needs your prod.keys too. Pick prod.keys, dumped from your own Switch.')
        if not os.path.isfile(a.keys): fail('Your prod.keys file is missing: %s' % a.keys)
        source = {'package': [os.path.basename(a.game), os.path.getsize(a.game), int(os.path.getmtime(a.game))]}
        if a.update:
            if not os.path.isfile(a.update): fail('Your update file is missing: %s' % a.update)
            source['update'] = [os.path.basename(a.update), os.path.getsize(a.update), int(os.path.getmtime(a.update))]
    elif os.path.isfile(os.path.join(dump, 'exefs', 'main')) or old.get('source', {}).get('folder'):
        source = old.get('source') or {'kept': True}   # rebuild from what the last setup kept (keeps_copy)
        if source.get('folder'):
            folder = source['folder']
            if not os.path.isfile(os.path.join(folder, 'exefs', 'main')): fail('The game folder used last time is gone: %s. Pick your game again.' % folder)
    else:
        fail('Pick your game: the .nsp or .xci file (with prod.keys), or a folder with exefs/ and romfs/.')

    tool = None
    unpack = ['--base-only']   # what extract applies: the base game alone, or a given update
    packages = [a.game] + ([a.update] if a.update and not folder else [])
    if a.update and folder:
        say('Note: the update file is not used with a folder (an update is applied while unpacking a .nsp/.xci).')
    if a.game and not folder:
        tool = setup_tool()
        args = [tool, 'info', '--keys=' + a.keys] + (['--title-keys=' + a.title_keys] if a.title_keys else []) + packages
        p = subprocess.run(args, capture_output=True, text=True, encoding='utf-8', errors='replace')
        if p.returncode: fail((p.stdout + p.stderr).strip().splitlines()[-1] if (p.stdout + p.stderr).strip() else 'Your game file could not be read.')
        metas = [l.split() for l in p.stdout.splitlines() if l.startswith('meta ')]
        apps = [m for m in metas if m[3] == 'Application']
        if not any(m[1] == TITLE for m in apps):
            other = ', '.join(m[1] for m in apps) or 'no game'
            fail('That file is another game (%s). Pick Super Mario Party Jamboree (%s).' % (other, TITLE))
        say('Copy checked: %s' % ', '.join('%s v%s %s' % (m[1], m[2], m[3]) for m in metas))
        # the code of the base game and of each update, read from the packages: pick what to build from now, and refuse
        # an unsupported copy before unpacking 5 GB
        lines = p.stdout.splitlines()
        disp = {(l.split()[1], l.split()[2]): l.split(None, 3)[3] for l in lines if l.startswith('version ') and len(l.split()) >= 4}
        codes = {(l.split()[1], l.split()[2]): l.split()[3:5] for l in lines if l.startswith('code ') and len(l.split()) >= 5}
        app = next(m for m in apps if m[1] == TITLE)
        patch_id = '%016x' % (int(TITLE, 16) | 0x800)
        patches = sorted((m for m in metas if m[3] == 'Patch' and m[1] == patch_id), key=lambda m: int(m[2]))
        ver = disp.get((TITLE, app[2]))
        if ver: say('Game version: %s' % ver)
        base_code = codes.get((TITLE, app[2]))
        if base_code and known_code(*base_code):
            if patches: say('Note: the update in your files is not used: your base game already has the %s code.' % SUPPORTED)
        elif base_code:
            good = [m for m in patches if codes.get((patch_id, m[2])) and known_code(*codes[(patch_id, m[2])])]
            if not good:
                if not patches: fail(unsupported(base_code[0], ver))
                upd = ', '.join(disp.get((patch_id, m[2])) or 'v' + m[2] for m in patches)
                fail('Your game is version %s and the update in your files is %s; OpenJamboree needs the %s code. Add the '
                     "game's %s update itself (not a newer one), dumped from your Switch, and set up again."
                     % (ver or '(unknown)', upd, SUPPORTED, SUPPORTED))
            use = good[-1]
            unpack = ['--patch-version=' + use[2]]
            say('Game version: %s with the %s update (v%s): building from the base game and that update.'
                % (ver or '?', disp.get((patch_id, use[2])) or SUPPORTED, use[2]))

    root = folder or dump
    main_bin = os.path.join(root, 'exefs', 'main')
    code_key = tree_key([os.path.join(RECOMPILER, f) for f in ('switchrecomp.py', 'codegen.py', 'a64.py', 'nxloader.py')]
                        + [os.path.join(HERE, 'runtime', f) for f in os.listdir(os.path.join(HERE, 'runtime')) if f.endswith('.h')])
    slow = old_launcher(a.data, os.environ)   # it stops setup after 5 minutes: Play prepares Vulkan then
    if not os.path.isfile(runtime): fail('The game runtime is missing (%s): use a release package.' % os.path.relpath(runtime, HERE))
    rt_hash = sha256(runtime)

    same_copy = old.get('source') == source and os.path.isfile(main_bin)
    if same_copy and old.get('code') == code_key and old.get('build') == BUILD_VERSION and os.path.isfile(module):
        if old.get('runtime') == rt_hash and os.path.isfile(exe):
            if old.get('release') != release():
                old['release'] = release(); write_marker(marker, old)
            if not slow and wants_vulkan(games, runtime): add_vulkan(data, games, old, 0.0)
            progress(1.0, 'Already built')
            return
        # only the runtime is new (a release that changed nothing in the game code): put it in, no recompile
        shutil.copy2(runtime, exe)
        old['runtime'] = rt_hash
        old['release'] = release()
        write_marker(marker, old)
        if not slow and wants_vulkan(games, runtime): add_vulkan(data, games, old, 0.0)
        progress(1.0, 'Updated the game runtime')
        return
    check_launcher(a.data, True)
    vulkan = wants_vulkan(games, runtime)
    if vulkan:   # before the long build, not after it
        need = missing_vulkan_need()
        if need and os.environ.get('RECOMPLAUNCHER') == '1' and os.environ.get('OPENJAMBOREE_START_SCREEN') != '1':
            say('Note: ' + need)   # no renderer setting to change there
        elif need: fail(need)
    global _range
    if vulkan: _range = (0.0, BUILD_SHARE)
    try: os.remove(os.path.join(games, VULKAN_RECEIPT))
    except FileNotFoundError: pass
    if os.path.isfile(marker): os.remove(marker)   # a build cut short must never look finished

    # 1) compiler (once) and, on Windows, SDL3 for PlayStation/Switch pads
    progress(0.03, 'Getting the compiler (once, about 100 MB)')
    cc = compiler()
    gamepads()

    # 2) unpack a .nsp/.xci (skipped when the same file was already unpacked)
    if tool and not same_copy:
        progress(0.06, 'Unpacking your game (about 5.3 GB)')
        if os.path.isdir(dump): shutil.rmtree(dump)
        os.makedirs(data, exist_ok=True)
        run([tool, 'extract', '--keys=' + a.keys] + (['--title-keys=' + a.title_keys] if a.title_keys else [])
            + ['--title=' + TITLE] + unpack + ['--out=' + dump] + packages, 'Unpacking the game', scale=(0.06, 0.30))
    if not os.path.isfile(main_bin): fail('The game code (exefs/main) is missing after unpacking. Pick your game again.')

    # 3) the code is the one this port knows
    h = sha256(main_bin)
    ver = known_code(h, nso_build_id(main_bin))
    if not ver:
        fail(unsupported(h, nacp_version(root), folder=bool(folder)))
    say('Game code: %s' % ver)

    # 4) recompile (GCC: the first build takes 10 to 30 minutes; the C it writes is kept for later builds)
    progress(0.32, 'Recompiling the game code (10 to 30 minutes the first time)')
    os.makedirs(games, exist_ok=True)
    run([PY, '-u', '-I', os.path.join(RECOMPILER, 'switchrecomp.py'), root, '--link', '-o', GAME, '--outdir', games,
         '--cc', cc, '--runtime', runtime], 'Recompiling the game', scale=(0.32, 0.97), parse=recomp_progress)
    for f in (exe, module):
        if not os.path.isfile(f): fail('The build left no %s.' % os.path.basename(f))
    if WIN and os.path.isfile(os.path.join(DEPS, 'lib', 'SDL3.dll')):
        shutil.copy2(os.path.join(DEPS, 'lib', 'SDL3.dll'), os.path.join(games, 'SDL3.dll'))

    # from here on the game is ready: stopping during the Vulkan part keeps it
    made = {'source': source, 'main_sha256': h, 'version': ver, 'code': code_key, 'runtime': rt_hash,
            'build': BUILD_VERSION, 'release': release()}
    write_marker(marker, made)
    if vulkan: add_vulkan(data, games, made, BUILD_SHARE)
    progress(1.0, 'Ready')


if __name__ == '__main__':
    try:
        main()
    except SystemExit:
        raise
    except BaseException as e:
        # an error nobody planned for: the whole traceback goes to setup.log, the reason to the player (last line)
        import traceback
        for line in traceback.format_exc().splitlines(): log_line(line)
        print(traceback.format_exc(), file=sys.stderr, flush=True)
        fail('Setup stopped on an unexpected error (%s: %s). Please report it with setup.log from the recompdata folder.'
             % (type(e).__name__, e))
