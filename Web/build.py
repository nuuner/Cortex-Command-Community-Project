"""Throwaway browser build of the full game. Run: uv run --no-project python Web/build.py

shortcut: borrows the source list and generated Allegro headers from another worktree's desktop build at the
same commit. The real port needs its own Meson cross file.
"""
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import shlex
import subprocess
import tarfile

root = Path(__file__).resolve().parents[1]
workspace = root.parent
native = workspace / 'worktrees-goto-stock/build'
tools = workspace / '.web-tools'
out = root / 'build-web'
site = out / 'site'
site.mkdir(parents=True, exist_ok=True)
os.environ['PATH'] = f"{tools / 'emsdk/upstream/emscripten'}{os.pathsep}{os.environ['PATH']}"
os.environ['EM_CONFIG'] = str(tools / 'emsdk/.emscripten')

lua = out / 'lua-5.1.5'
if not lua.exists():
    with tarfile.open(tools / 'lua-5.1.5.tar.gz') as tar:
        tar.extractall(out, filter='data')
    # The bindings pass unsigned 32-bit IDs, which don't fit wasm32's ptrdiff_t.
    config = lua / 'src/luaconf.h'
    config.write_text(config.read_text().replace('#define LUA_INTEGER\tptrdiff_t', '#define LUA_INTEGER long long'))


def pack_length(sound):
    # The game only needs each sound's length up front. The browser fetches the audio itself when it's played.
    dest = out / 'audio' / sound.relative_to(root)
    if dest.exists() and dest.stat().st_mtime > sound.stat().st_mtime:
        return
    header = sound.read_bytes()[:26]
    # FLAC STREAMINFO packs the sample rate and total frames into one 64-bit field.
    info = int.from_bytes(header[18:26], 'big') if header.startswith(b'fLaC') else 0
    rate, frames = info >> 44, info & ((1 << 36) - 1)
    seconds = frames / rate if rate and frames else float(subprocess.check_output(
        ['ffprobe', '-v', 'error', '-show_entries', 'format=duration', '-of', 'csv=p=0', sound]))
    dest.parent.mkdir(parents=True, exist_ok=True)
    dest.write_text(f'{seconds * 1000:.0f}\n')


sounds = [p for p in (root / 'Data').rglob('*') if p.suffix.lower() in ('.flac', '.ogg', '.wav', '.mp3')]
with ThreadPoolExecutor(8) as pool:
    list(pool.map(pack_length, sounds))
for source in [root / 'Data'] + [root / 'Web' / name for name in ('index.html', 'main.js', 'touch.js', 'icons.js', 'style.css', 'font.woff2', 'manifest.webmanifest', 'icon.png')]:
    if not (site / source.name).exists():
        (site / source.name).symlink_to(source)

db = json.loads((native / 'compile_commands.json').read_text())
main = next(d for d in db if d['file'] == '../Source/Main.cpp')


def include(flag):
    path = flag[2:]
    if path.startswith('/') or 'LuaJIT' in path:
        return None
    return '-I' + str(root / path[3:] if path.startswith('../') else root if path == '..' else native / path)


minizip = root / 'external/sources/minizip-ng-4.0.0'
includes = [f'-I{lua}/src', f'-I{lua}/etc', f'-I{minizip}/include', f'-I{minizip}/src']
includes += [i for f in shlex.split(main['command']) if f.startswith('-I') and (i := include(f))]
flags = ['-pthread', '-fwasm-exceptions', '-O2', '-w', '-DNDEBUG', '-DRELEASE_BUILD', '-ffp-contract=off',
         '-DIMGUI_IMPL_OPENGL_ES3', '--use-port=sdl3', '--use-port=libpng', *includes]
link = ['-pthread', '-fwasm-exceptions', '-O2', '--profiling-funcs', '-sSTACK_SIZE=8MB', '-sINITIAL_MEMORY=512MB',
        '-sALLOW_MEMORY_GROWTH', '-sMAXIMUM_MEMORY=2GB', '-sPTHREAD_POOL_SIZE=16', '-sEXIT_RUNTIME', '-sENVIRONMENT=web,worker',
        '-sMIN_WEBGL_VERSION=2', '-sMAX_WEBGL_VERSION=2', '-sERROR_ON_UNDEFINED_SYMBOLS=0', '-sEXPORTED_RUNTIME_METHODS=FS',
        '--js-library', str(root / 'Web/cores.js'), '--js-library', str(root / 'Web/audio.js'),
        '--preload-file', f'{root}/Data@Data',
        '--preload-file', f'{root}/Web/Settings.ini@Userdata/Settings.ini']
for pattern in ('*.flac', '*.ogg', '*.wav', '*.mp3', '*/.*'):
    link += ['--exclude-file', pattern]
# The length files have the sounds' names, so let them back in.
link += ['--preload-file', f'{out}/audio/Data@Data', '--exclude-file', f'!{out}/audio/*']
link += ['--use-port=sdl3', '--use-port=libpng']

rules = [f'flags = {shlex.join(flags)}', f'linkflags = {shlex.join(link)}', """cpp = -std=c++20 -DALLEGRO_NO_COMPATIBILITY
rule pch
  command = em++ $flags $cpp -x c++-header $in -MD -MF $out.d -o $out
  depfile = $out.d
rule cpp
  command = em++ $flags $cpp -include-pch cc.pch -MD -MF $out.d -c $in -o $out
  depfile = $out.d
  description = C++ $in
rule c
  command = emcc $flags $extra -MD -MF $out.d -c $in -o $out
  depfile = $out.d
  description = C $in
rule link
  command = em++ @$out.rsp $linkflags -o $out
  rspfile = $out.rsp
  rspfile_content = $in
  description = Link""", f"build cc.pch: pch {root}/Source/System/StandardIncludes.h"]
objects = []


def add(src, extra=''):
    name = f'obj/{src.name}.o'
    if name in objects:
        raise ValueError(f'Duplicate object {name}')
    objects.append(name)
    cpp = src.suffix == '.cpp'
    rules.append(f"build {name}: {'cpp' if cpp else 'c'} {str(src).replace(' ', '$ ')}{' | cc.pch' if cpp else ''}")
    if extra:
        rules.append('  extra = ' + extra)


for d in db:
    src = Path(d['file'])
    path = root / str(src).removeprefix('../')
    if str(src).startswith('../Source') and src.suffix in ('.cpp', '.c'):
        add(path)
    elif 'allegro ' in str(src) and src.suffix == '.c':
        add(path, '-DALLEGRO_SRC')
    elif 'SDL3_image' in str(src) and src.suffix == '.c':
        add(path, '-DLOAD_PNG -DLOAD_BMP -DLOAD_XPM')
add(root / 'Web/fmod_web.cpp')
for src in sorted((lua / 'src').glob('*.c')):
    if src.stem not in ('lua', 'luac', 'print'):
        add(src)
# Lua scripts are embedded in cc.data at link time. A script-only fix must refresh the package too.
scripts = ' '.join(str(path).replace(' ', '$ ') for path in sorted((root / 'Data').rglob('*.lua')))
rules.append(f"build site/cc.js: link {' '.join(objects)} | {root}/Web/Settings.ini {root}/Web/cores.js {root}/Web/audio.js {root}/Data/Base.rte/Shaders/Background.frag {scripts}")

(out / 'build.ninja').write_text('\n'.join(rules) + '\n')
# Build the ports once before the parallel compile needs their headers.
subprocess.run(['emcc', *flags[:1], '--use-port=sdl3', '--use-port=libpng', '-c', lua / 'src/lapi.c', '-o', out / 'ports.o'], check=True)
subprocess.run(['ninja', '-C', out, '-j8', '-k0'], check=True)
