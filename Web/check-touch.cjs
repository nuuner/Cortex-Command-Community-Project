// Run with Node, Playwright and Chrome installed: node Web/check-touch.cjs
// Test browser hit testing and pointer capture with two fingers, without loading the game.
const assert = require('node:assert/strict');
const path = require('node:path');
const { chromium } = require('playwright');

async function check(browser) {
  const page = await browser.newPage({ viewport: { width: 800, height: 360 }, hasTouch: true, isMobile: true });
  await page.route('http://localhost/**', route => {
    const name = new URL(route.request().url()).pathname.slice(1);
    if (name) return route.fulfill({ path: path.join(__dirname, name) });
    return route.fulfill({ contentType: 'text/html', body: `<!DOCTYPE html>
      <html class="touch"><meta name="viewport" content="width=device-width">
      <link rel="stylesheet" href="style.css">
      <canvas width="800" height="360"></canvas><div id="touch"></div>
      <script type="module">
        import { createTouchControls } from './touch.js';
        window.controls = createTouchControls(document.querySelector('#touch'), document.querySelector('canvas'));
        controls.report(1, 7, 0, 400, 180);
      </script>` });
  });
  await page.goto('http://localhost/');
  const session = await page.context().newCDPSession(page);
  const send = async (type, ...touchPoints) => {
    await session.send('Input.dispatchTouchEvent', { type, touchPoints });
    // Chrome can batch pointermove events until the next paint.
    await page.evaluate(() => new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve))));
  };
  const left = (x, y) => ({ id: 1, x, y });
  const right = (x, y) => ({ id: 2, x, y });
  const button = await page.locator('.wheel-button').boundingBox();
  const menu = right(button.x + button.width / 2, button.y + button.height / 2);
  const slice = right(menu.x - 50, menu.y);
  const rest = left(100, 260), walk = left(155, 260), jet = left(100, 200), crouch = left(100, 320);
  const expectInput = async (x, y, pointingLeft, open) => {
    const pad = await page.evaluate(() => navigator.getGamepads()[0]);
    assert.deepEqual(pad.axes.map(Math.round), [x, y, pointingLeft ? -1 : 0, 0]);
    assert.equal(pad.buttons[6].pressed, open);
    assert.equal(pad.buttons[7].pressed, false);
  };

  await send('touchStart', rest);
  await send('touchMove', walk);
  await send('touchStart', walk, menu);
  await expectInput(1, 0, false, true);
  await send('touchMove', jet, slice);
  await expectInput(0, -1, true, true);
  await send('touchMove', crouch, slice);
  await expectInput(0, 1, true, true);
  await send('touchEnd', crouch);
  await expectInput(0, 0, true, true);
  await send('touchStart', slice, rest);
  await send('touchMove', slice, walk);
  await expectInput(1, 0, true, true);
  await send('touchEnd', slice);
  await page.waitForSelector('.wheel', { state: 'detached' });
  await expectInput(1, 0, false, false);
  await send('touchEnd', walk);

  // Tap MENU first, then move. A slice that overlaps the left zone must still be tappable.
  await send('touchStart', menu);
  await send('touchEnd', menu);
  await page.evaluate(() => controls.report(1, 7, 0, 340, 180));
  await send('touchStart', rest);
  await send('touchMove', jet);
  await expectInput(0, -1, false, true);
  const icon = right(280, 180);
  await send('touchStart', jet, icon);
  await expectInput(0, -1, true, true);
  await send('touchEnd', icon);
  await page.waitForSelector('.wheel', { state: 'detached' });
  await expectInput(0, -1, false, false);
  await send('touchEnd', jet);
  await expectInput(0, 0, false, false);

  // Pull the right thumb back to cancel while crouching.
  await send('touchStart', menu);
  await send('touchStart', menu, rest);
  await send('touchMove', slice, crouch);
  await expectInput(0, 1, true, true);
  await page.waitForTimeout(310); // Longer than the quick tap gesture.
  await send('touchMove', menu, crouch);
  await send('touchEnd', menu);
  await expectInput(0, 1, false, false);
  await send('touchEnd', crouch);
  await expectInput(0, 0, false, false);
}

(async () => {
  const browser = await chromium.launch({ channel: 'chrome' });
  try { await check(browser); } finally { await browser.close(); }
})();
