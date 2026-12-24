import { createTouchControls } from './touch.js';

const query = new URLSearchParams(location.search);
const canvas = document.getElementById('canvas');
const byId = id => document.getElementById(id);
// Progress goes from 0 to 1. NaN is for an unknown time, and null for no bar.
const status = (text, progress = null) => {
  byId('status').textContent = text;
  const bar = byId('bar');
  bar.hidden = progress === null;
  bar.classList.toggle('busy', Number.isNaN(progress));
  bar.style.setProperty('--done', progress || 0);
  if (progress) bar.ariaValueNow = Math.floor(progress * 100);
  else bar.removeAttribute('aria-valuenow');
};
// Phones and tablets: a finger is the main way to point. ?touch=1 and ?touch=0 override it.
const touch = query.has('touch') ? query.get('touch') !== '0' : matchMedia('(pointer: coarse)').matches;
const landscape = matchMedia('(orientation: landscape)');
document.documentElement.classList.toggle('touch', touch);

const Module = window.Module = {
  canvas,
  arguments: query.getAll('arg'),
  setStatus(text) {
    const [, done] = /\((\d+)\/\d+\)$/.exec(text) ?? [];
    if (done) {
      const progress = Math.min(1, done / this.dataSize);
      status(progress < 1 ? `Downloading ${Math.floor(progress * 100)}%` : byId('play').hidden ? 'Starting the game' : 'Ready to play', progress);
    } else if (text === 'Running...') status('Starting the game', NaN); // The page can't change while the game starts, but the bar's animation goes on.
  },
  getPreloadedPackage(name, size) { this.dataSize = size; }, // Only for the size, as the server's number is of the compressed file.
  onAbort: reason => status('Stopped: ' + reason),
  frames: 0,
  onFrame() {
    if (this.frames++) return;
    status('');
    byId('start').hidden = true;
    // Only now, because SDL measures the canvas when it opens its window.
    if (touch) canvas.classList.add('fit');
  },
};

async function goFullscreen() {
  // iPhones only have fullscreen for games on the home screen, and only Android can lock the rotation.
  await document.documentElement.requestFullscreen?.({ navigationUI: 'hide' }).catch(() => {});
  await screen.orientation?.lock?.('landscape').catch(() => {});
}

function untilLandscape() {
  if (landscape.matches) return;
  return new Promise(resolve => landscape.addEventListener('change', resolve, { once: true }));
}

function setUpTouch() {
  Module.touch = createTouchControls(byId('touch'), canvas);
  document.exitFullscreen = async () => {}; // SDL leaves fullscreen when it opens its window, but here it's the page's.
  byId('play').hidden = false;
  const iPhone = /iPhone|iPod/.test(navigator.userAgent);
  if (iPhone && !navigator.standalone) byId('tip').textContent = 'For fullscreen, tap Share, then Add to Home Screen.';
  for (const type of ['contextmenu', 'gesturestart', 'dblclick']) document.addEventListener(type, event => event.preventDefault());
  // Safari zooms and selects text on double taps and long presses unless the touch itself is cancelled.
  byId('touch').addEventListener('touchstart', event => event.preventDefault(), { passive: false });

  const ready = new Promise(resolve => byId('play').addEventListener('click', async () => {
    await goFullscreen();
    byId('play').hidden = true;
    if (byId('status').textContent === 'Ready to play') status('Starting the game', NaN);
    byId('tip').hidden = true;
    await untilLandscape();
    await new Promise(done => setTimeout(done, 300)); // Let the browser's bars slide away before measuring.
    byId('touch').hidden = false;
    resolve();
  }, { once: true }));
  document.addEventListener('visibilitychange', () => { if (!document.hidden && Module.frames && !document.fullscreenElement) byId('touch').addEventListener('pointerup', goFullscreen, { once: true }); });

  // The download goes on behind the start screen, but the game waits for the final screen size.
  Module.preRun = [() => {
    addRunDependency('player');
    ready.then(() => removeRunDependency('player'));
  }];
  Module.onRuntimeInitialized = () => {
    // The smallest height the game supports, for the largest text, and as wide as the screen's shape asks for.
    const height = 360, box = canvas.parentElement.getBoundingClientRect();
    const width = 2 * Math.round(Math.min(Math.max(box.width / box.height, 16 / 9), 2.4) * height / 2);
    const file = 'Userdata/Settings.ini';
    const settings = FS.readFile(file, { encoding: 'utf8' });
    FS.writeFile(file, settings.replace(/(\s*)ResolutionX = \d+/, `$1ResolutionX = ${width}$1SubPieMenuHoverOpenDelay = 400`).replace(/ResolutionY = \d+/, 'ResolutionY = ' + height));
    canvas.style.setProperty('--ratio', width / height);
  };
}

if (!crossOriginIsolated) status('This page needs a secure connection and the COOP and COEP headers. Use Web/serve.py.');
else {
  // Phones can refuse to set aside the full 2 GB (32768 pages), so settle for less room to grow. The first size is INITIAL_MEMORY.
  for (const maximum of [32768, 24576, 16384]) {
    try {
      Module.wasmMemory = new WebAssembly.Memory({ initial: 8192, maximum, shared: true });
      break;
    } catch (error) { console.warn(error); }
  }
  addEventListener('error', event => { if (!Module.frames) status('Stopped: ' + event.message); });
  addEventListener('unhandledrejection', event => { if (!Module.frames) status('Stopped: ' + event.reason); });
  if (touch) setUpTouch();
  document.body.append(Object.assign(document.createElement('script'), { src: 'cc.js' }));
}
