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
import argparse, hashlib, json, os, re, shutil, subprocess, sys

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))   # the release folder ({install})
RECOMPILER = os.path.join(HERE, 'recompiler')                        # switchrecomp.py and bin/ (the built runtime)
DEPS = os.path.join(HERE, 'deps')                                    # what setup downloads: gcc/, lib/ (SDL3), python/
WIN = os.name == 'nt'
GAME = 'Jamboree'
TITLE = '0100965017338000'
# exefs/main of each game version this port builds. The base game as sold (title version 0, shown as 1.1.0) is the one
# the port is made for; updates change the code, and the port's version-specific fixes don't fit them yet.
KNOWN_MAIN = {
    '3d58c3215ca0e8e8c13d2150fc075f3a944e11a201f012d466ae5c0502884af8': '1.1.0',
}
# bump when what the build makes changes in a way the file hashes below don't see
BUILD_VERSION = 1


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


def open_setup_log(data, a):
    global _setup_log
    try:
        os.makedirs(data, exist_ok=True)
        p, q = os.path.join(data, 'setup.log'), os.path.join(data, 'setup.prev.log')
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


def progress(f, text):
    global _last_step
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


def unsupported(code, version):
    """the reason a copy's code is refused, with what to do about it"""
    supported = ', '.join(sorted(set(KNOWN_MAIN.values())))
    if version and version in KNOWN_MAIN.values():
        why = ('It says it is version %s but its code is different, so it may be modified or damaged: dump it again from '
               'your Switch.' % version)
    else:
        why = ('Other versions are not supported yet. If yours has an update in it, dump the base game without the '
               'update.')
    return ('Your copy is version %s of the game (code %s); OpenJamboree supports %s only. %s'
            % (version or '(unknown)', code[:16], supported, why))


def recomp_progress(line):
    """switchrecomp.py's counters: C generation is the first 15% of its time, compiling the rest"""
    m = re.match(r'\s*C generated: (\d+)/(\d+)', line)
    if m: return 0.15 * int(m.group(1)) / int(m.group(2)), 'Translating the game code to C'
    m = re.match(r'\s*compiled (\d+)/(\d+)', line)
    if m: return 0.15 + 0.85 * int(m.group(1)) / int(m.group(2)), 'Compiling the game code (%s of %s)' % (m.group(1), m.group(2))
    return None


def run(args, what, scale=None, parse=None):
    """runs a step; with scale=(start, end), its own progress lines (or what parse(line) reads from its output) are
    passed on mapped into that range"""
    p = subprocess.Popen(args, cwd=HERE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                         encoding='utf-8', errors='replace', bufsize=1)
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


def main():
    ap = argparse.ArgumentParser(description='Builds OpenJamboree from your own copy of the game.')
    ap.add_argument('--game', help='the game: a .nsp or .xci, or a folder with exefs/ and romfs/')
    ap.add_argument('--keys', help='prod.keys (needed for a .nsp or .xci)')
    ap.add_argument('--title-keys', help='title.keys (only if the package has no ticket; next to prod.keys is found by itself)')
    ap.add_argument('--data', default=os.environ.get('RECOMPLAUNCHER_DATA') or os.path.join(HERE, 'recompdata'))
    a = ap.parse_args()
    check_launcher(a.data, False)

    data = os.path.abspath(a.data)
    open_setup_log(data, a)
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
    elif os.path.isfile(os.path.join(dump, 'exefs', 'main')) or old.get('source', {}).get('folder'):
        source = old.get('source') or {'kept': True}   # rebuild from what the last setup kept (keeps_copy)
        if source.get('folder'):
            folder = source['folder']
            if not os.path.isfile(os.path.join(folder, 'exefs', 'main')): fail('The game folder used last time is gone: %s. Pick your game again.' % folder)
    else:
        fail('Pick your game: the .nsp or .xci file (with prod.keys), or a folder with exefs/ and romfs/.')

    tool = None
    if a.game and not folder:
        tool = setup_tool()
        args = [tool, 'info', '--keys=' + a.keys] + (['--title-keys=' + a.title_keys] if a.title_keys else []) + [a.game]
        p = subprocess.run(args, capture_output=True, text=True, encoding='utf-8', errors='replace')
        if p.returncode: fail((p.stdout + p.stderr).strip().splitlines()[-1] if (p.stdout + p.stderr).strip() else 'Your game file could not be read.')
        metas = [l.split() for l in p.stdout.splitlines() if l.startswith('meta ')]
        apps = [m for m in metas if m[3] == 'Application']
        if not any(m[1] == TITLE for m in apps):
            other = ', '.join(m[1] for m in apps) or 'no game'
            fail('That file is another game (%s). Pick Super Mario Party Jamboree (%s).' % (other, TITLE))
        if any(m[3] == 'Patch' for m in metas):
            say('Note: the update inside this file is not used. OpenJamboree is built from the game as sold (1.1.0).')
        say('Copy checked: %s' % ', '.join('%s v%s %s' % (m[1], m[2], m[3]) for m in metas))
        # the base game's code, read from the package: refuse an unsupported one now, not after unpacking 5 GB
        lines = p.stdout.splitlines()
        ver = next((l.split(None, 2)[2] for l in lines if l.startswith('version ' + TITLE + ' ')), None)
        code = next((l.split()[2] for l in lines if l.startswith('code ' + TITLE + ' ')), None)
        if ver: say('Game version: %s' % ver)
        if code and code not in KNOWN_MAIN: fail(unsupported(code, ver))

    root = folder or dump
    main_bin = os.path.join(root, 'exefs', 'main')
    code_key = tree_key([os.path.join(RECOMPILER, f) for f in ('switchrecomp.py', 'codegen.py', 'a64.py', 'nxloader.py')]
                        + [os.path.join(HERE, 'runtime', f) for f in os.listdir(os.path.join(HERE, 'runtime')) if f.endswith('.h')])
    if not os.path.isfile(runtime): fail('The game runtime is missing (%s): use a release package.' % os.path.relpath(runtime, HERE))
    rt_hash = sha256(runtime)

    same_copy = old.get('source') == source and os.path.isfile(main_bin)
    if same_copy and old.get('code') == code_key and old.get('build') == BUILD_VERSION and os.path.isfile(module):
        if old.get('runtime') == rt_hash and os.path.isfile(exe):
            if old.get('release') != release():
                old['release'] = release(); write_marker(marker, old)
            progress(1.0, 'Already built'); return
        # only the runtime is new (a release that changed nothing in the game code): put it in, no recompile
        shutil.copy2(runtime, exe)
        old['runtime'] = rt_hash
        old['release'] = release()
        write_marker(marker, old)
        progress(1.0, 'Updated the game runtime')
        return
    check_launcher(a.data, True)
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
            + ['--title=' + TITLE, '--base-only', '--out=' + dump, a.game], 'Unpacking the game', scale=(0.06, 0.30))
    if not os.path.isfile(main_bin): fail('The game code (exefs/main) is missing after unpacking. Pick your game again.')

    # 3) the code is the one this port knows
    h = sha256(main_bin)
    ver = KNOWN_MAIN.get(h)
    if not ver:
        fail(unsupported(h, nacp_version(root)))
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

    write_marker(marker, {'source': source, 'main_sha256': h, 'version': ver, 'code': code_key, 'runtime': rt_hash,
                          'build': BUILD_VERSION, 'release': release()})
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
