"""Load the build in headless Chrome and report frames, errors and screenshots.

Run with Web/serve.py up: uv run --no-project --with playwright python Web/check.py OUT_DIR SECONDS [game args...]
"""
import collections
import sys
import time
from pathlib import Path
from urllib.parse import urlencode

from playwright.sync_api import sync_playwright

out, seconds, args = Path(sys.argv[1]), float(sys.argv[2]), sys.argv[3:]
out.mkdir(parents=True, exist_ok=True)
log = collections.Counter()
with sync_playwright() as p:
    browser = p.chromium.launch(channel='chrome', args=['--use-angle=metal'])
    page = browser.new_page(viewport={'width': 960, 'height': 540})
    page.on('console', lambda m: m.type != 'log' and log.update([f'{m.type}: {m.text[:600]}']))
    page.on('pageerror', lambda e: log.update([f'pageerror: {str(e.stack or e)[:1800]}']))
    start = time.monotonic()
    page.goto('http://127.0.0.1:38190/?' + urlencode([('arg', a) for a in args]))
    shot, last = 0, 0
    try:
        while (now := time.monotonic() - start) < seconds:
            page.wait_for_timeout(min(5000, max(1, (seconds - now) * 1000)))
            page.screenshot(path=out / f'{shot:02}.png', timeout=60000)
            frames, text = page.evaluate("[Module.frames, document.getElementById('status').textContent]")
            now = time.monotonic() - start
            print(f'{now:5.1f}s shot {shot:02} frames {frames} (+{frames - last}) {text[:300]}', flush=True)
            shot, last = shot + 1, frames
            if text.startswith('Stopped'):
                break
    except Exception as e:
        print('check stopped:', str(e)[:400])
    # Sample the main thread for a few seconds to see where frame time goes.
    cdp = page.context.new_cdp_session(page)
    cdp.send('Profiler.enable')
    cdp.send('Profiler.start')
    page.wait_for_timeout(4000)
    profile = cdp.send('Profiler.stop')['profile']
    nodes = {n['id']: n for n in profile['nodes']}
    parent = {c: n['id'] for n in profile['nodes'] for c in n.get('children', [])}
    own, total = collections.Counter(), collections.Counter()
    for sample in profile['samples']:
        own[nodes[sample]['callFrame']['functionName'][:110]] += 1
        seen = set()
        while sample:
            seen.add(nodes[sample]['callFrame']['functionName'][:110])
            sample = parent.get(sample)
        total.update(seen)
    size = len(profile['samples'])
    for title, counts, limit in (('self', own, 12), ('total', total, 30)):
        print(f'--- profile {title}')
        for name, count in counts.most_common(limit):
            print(f'{100 * count / size:5.1f}% {name}')
    for text, count in log.most_common(40):
        print(f'[{count}x] {text}')
    for name in ('LogLoading.txt', 'LogConsole.txt'):
        text = page.evaluate("n => { try { return Module.FS.readFile(n, {encoding: 'utf8'}) } catch (e) { return 'missing' } }", name)
        print(f'--- {name}: {len(text.splitlines())} lines\n' + '\n'.join(line[:300] for line in text.splitlines()[-12:]))
    browser.close()
