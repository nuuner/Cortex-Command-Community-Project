"""Packs the built site into build-web/fly, small and ready for Fly.io. Run after Web/build.py: uv run --no-project python Web/pack.py

Needs ffmpeg, ffprobe and brotli. Then, in build-web/fly: fly deploy --ha=false
"""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import re
import shutil
import subprocess

root = Path(__file__).resolve().parents[1]
site, out = root / 'build-web/site', root / 'build-web/fly'
game, sounds = out / 'game', out / 'sounds'
SOUNDS = ('.flac', '.ogg', '.wav', '.mp3')


def is_fresh(target, source):
    return target.exists() and target.stat().st_mtime == source.stat().st_mtime


def copy(source, target):
    if not is_fresh(target, source):
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, target)


def compress(name):
    source, target = game / name, game / (name + '.br')
    if not is_fresh(target, source):
        subprocess.run(['brotli', '-f', '-q', '11', '-w', '24', source, '-o', target], check=True)
        shutil.copystat(source, target)


def pack_sound(source):
    """Lossless sounds become AAC under the same name, because browsers go by the content. They decode it without a shift, unlike MP3."""
    target = sounds / source.relative_to(root)
    if is_fresh(target, source):
        return
    target.parent.mkdir(parents=True, exist_ok=True)
    # Written by Web/build.py. The game streams longer ones through an audio element, which does go by the name.
    length = float((root / 'build-web/audio' / source.relative_to(root)).read_text())
    if source.suffix.lower() in ('.flac', '.wav') and length <= 20000:
        channels = int(subprocess.check_output(['ffprobe', '-v', 'error', '-show_entries', 'stream=channels', '-of', 'csv=p=0', source]).split()[0])
        small = target.with_name(target.name + '.m4a')
        subprocess.run(['ffmpeg', '-v', 'error', '-y', '-i', source, '-vn', '-map_metadata', '-1', '-c:a', 'aac', '-b:a', '96k' if channels > 1 else '64k', small], check=True)
        if small.stat().st_size < source.stat().st_size:
            shutil.copystat(source, small)
            small.replace(target)
            return
        small.unlink()
    shutil.copy2(source, target)


names = [p.name for p in site.iterdir() if p.is_file()]
for name in names:
    copy(site / name, game / name)
for picture in re.findall(r'Data/[^)"\s]+\.png', (site / 'index.html').read_text() + (site / 'style.css').read_text()):
    copy(root / picture, game / picture)
# Players should find the site, but a search engine reading all of it would cost money.
(game / 'robots.txt').write_text('User-agent: *\nAllow: /$\nDisallow: /\n')
for config in (root / 'Web/fly').iterdir():
    shutil.copy2(config, out)
with ThreadPoolExecutor(8) as pool:
    small = [pool.submit(compress, name) for name in names if name.endswith(('.data', '.wasm', '.js', '.css', '.html'))]
    list(pool.map(pack_sound, [p for p in (root / 'Data').rglob('*') if p.suffix.lower() in SOUNDS]))
    for job in small:
        job.result()


def megabytes(files):
    return sum(p.stat().st_size for p in files if p.is_file()) / 1e6


first = [game / (n + '.br') if (game / (n + '.br')).exists() else game / n for n in names]
print(f'First visit {megabytes(first):.1f} MB, all sounds {megabytes(sounds.rglob("*")):.1f} MB, everything on the server {megabytes(out.rglob("*")):.0f} MB')
