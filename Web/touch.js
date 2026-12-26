// Touch controls. The game sees them as an Xbox gamepad and reports back what the player is doing, so that only useful controls show.
//
// Left thumb: move, up flies, down crouches, past the ring runs. Right thumb: aim, past the ring fires.
// Hold UNITS and move to look around, let go to take control of the nearest unit. Or tap UNITS, then drag the map and tap a unit.
// Hold MENU with the right thumb and drag to a slice, or tap MENU and tap a slice. The left thumb can keep moving.
import { icon } from './icons.js';

const MODES = ['menu', 'play', 'cursor', 'landing', 'edit', 'over', 'select']; // Same order as in UInputMan::UpdateTouchControls.
const USEFUL = ['reload', 'swap', 'pickup']; // Same order as the bits there.
const LEADS_TO_SECOND = 1, SECOND = 2, CLOSE_SECOND = 1, START_SELECT = 2, MAP_TAPPED = 4, MOVE_CURSOR = 8; // From the lists there too.
const A = 0, B = 1, X = 2, Y = 3, LB = 4, RB = 5, LT = 6, RT = 7, START = 9, L3 = 10, R3 = 11;

export function createTouchControls(root, canvas) {
  const buttons = Array.from({ length: 17 }, () => ({ pressed: false, touched: false, value: 0 }));
  const pad = { id: 'Touch controls (XInput STANDARD GAMEPAD)', index: 0, connected: true, mapping: 'standard', axes: [0, 0, 0, 0], buttons, timestamp: 1 };
  navigator.getGamepads = () => [pad];

  const press = (button, down) => {
    buttons[button].pressed = buttons[button].touched = down;
    buttons[button].value = +down;
    pad.timestamp++;
  };
  const setStick = (stick, x, y) => {
    pad.axes[stick * 2] = x;
    pad.axes[stick * 2 + 1] = y;
    pad.timestamp++;
  };
  const wait = ms => new Promise(resolve => setTimeout(resolve, ms));
  // Long enough for the game to notice at 20 frames a second.
  const tap = async (...which) => {
    for (const button of which) press(button, true);
    await wait(80);
    for (const button of which) press(button, false);
  };

  const element = (className, text = '', parent = root) => {
    const node = document.createElement('div');
    node.className = className;
    node.textContent = text;
    parent.append(node);
    return node;
  };
  // Follows one finger from landing to lifting. The browser can also take the finger away, which counts as lifting it.
  const track = (node, start, move, end) => {
    let finger = null;
    const lift = event => {
      if (event.pointerId !== finger) return;
      finger = null;
      end?.(event);
    };
    node.addEventListener('pointerdown', event => {
      event.preventDefault();
      if (finger !== null) return;
      finger = event.pointerId;
      node.setPointerCapture(finger);
      start(event);
    });
    node.addEventListener('pointermove', event => { if (event.pointerId === finger) move?.(event); });
    for (const type of ['pointerup', 'pointercancel', 'lostpointercapture']) node.addEventListener(type, lift);
  };

  const state = { mode: '', useful: 0, ring: 0, pieX: 0, pieY: 0 };

  // Sticks appear under the thumb, anywhere on their side of the screen.
  const makeStick = (side, picture, hint, onMove, onLift) => {
    const zone = element('zone ' + side);
    const base = element('stick', '', zone);
    const knob = element('knob', '', base);
    knob.innerHTML = icon(picture);
    element('hint', hint, base);
    let x = 0, y = 0;
    const follow = event => {
      const radius = base.offsetWidth / 2;
      let dx = (event.clientX - x) / radius, dy = (event.clientY - y) / radius;
      const distance = Math.hypot(dx, dy);
      // Drag the base along so that turning around never takes a long swipe back. Directions always count from the middle of the circle that shows.
      const slack = 1.7;
      if (distance > slack) {
        x += dx * radius * (1 - slack / distance);
        y += dy * radius * (1 - slack / distance);
        dx *= slack / distance;
        dy *= slack / distance;
        place();
      }
      const reach = Math.min(distance, slack);
      const shown = 1 / Math.max(1, Math.hypot(dx, dy));
      knob.style.transform = `translate(${dx * shown * radius}px, ${dy * shown * radius}px)`;
      onMove(dx * shown, dy * shown, reach, base);
    };
    const place = () => {
      const box = zone.getBoundingClientRect();
      base.style.left = x - box.left + 'px';
      base.style.top = y - box.top + 'px';
    };
    track(zone, event => {
      x = event.clientX;
      y = event.clientY;
      place();
      base.classList.add('held', 'used');
      follow(event);
    }, follow, () => {
      base.classList.remove('held', 'hot');
      base.style.left = base.style.top = knob.style.transform = '';
      onLift(base);
    });
  };

  let climbing = false, running = false;
  makeStick('left', 'move', 'Left thumb: push up to fly', (x, y, reach) => {
    // Up and down need a clear push, or walking would set off the jetpack.
    climbing = Math.abs(y) > (climbing ? 0.4 : 0.55);
    setStick(0, Math.abs(x) > 0.2 ? x : 0, climbing ? y : 0);
    if (reach < 1) running = false;
    else if (reach > 1.35 && !running && !climbing && state.mode === 'play') {
      running = true;
      tap(L3);
    }
  }, () => {
    climbing = running = false;
    setStick(0, 0, 0);
  });

  let firing = false;
  const setFiring = (on, base) => {
    if (on !== firing) {
      firing = on;
      base?.classList.toggle('hot', on);
      if (on) navigator.vibrate?.(8);
      press(RT, on); // Held, the game itself pulls it again for guns that fire once per pull.
    }
  };
  let aimStart = 0, aimed = false;
  makeStick('right', 'aim', 'Right thumb: push far to fire', (x, y, reach, base) => {
    if (!aimStart) aimStart = performance.now();
    if (reach > 0.2) {
      aimed = true;
      setStick(1, x, y);
      setFiring(reach > (firing ? 0.75 : 0.9), base);
    }
  }, async base => {
    const wasTap = !aimed && performance.now() - aimStart < 200;
    aimStart = 0;
    aimed = false;
    setFiring(false, base);
    if (wasTap) await tap(RT);
    // Keep aiming until the trigger is released, or thrown weapons would go off in the wrong direction.
    await wait(60);
    if (!aimStart && !wheel.open) setStick(1, 0, 0);
  });

  const setFace = (node, picture, name, word = '') => {
    node.innerHTML = icon(picture) + word;
    node.ariaLabel = name;
  };
  const makeButton = (className, picture, name, onPress) => {
    const node = element('button ' + className);
    node.role = 'button';
    setFace(node, picture, name);
    track(node, () => { node.classList.add('held'); navigator.vibrate?.(8); onPress(); }, null, () => node.classList.remove('held'));
    return node;
  };
  makeButton('reload', 'reload', 'Reload', () => tap(X));
  makeButton('swap', 'swap', 'Swap weapon', () => tap(Y));
  makeButton('pickup', 'pickup', 'Pick up', () => tap(R3));
  makeButton('pause', 'pause', 'Pause', () => tap(START));
  const confirm = makeButton('confirm', 'check', 'Select', () => tap(A));
  makeButton('cancel', 'cross', 'Cancel', () => tap(B));

  // The command wheel stays open while the left trigger is held, the right stick points at a slice and A picks it.
  // Touching MENU makes that spot the middle of the wheel, and a dot in the wheel copies the finger from there. Distances are in game pixels.
  const DOT_SPEED = 1.5; // Per pixel the finger moves, so the whole wheel is within reach of a thumb at the edge of the screen.
  const MIDDLE = 22, EDGE = 84, FARTHEST = 100, OUTSIDE = 130;
  const TAP_TIME = 300, TAP_SLIP = 36; // A quick touch that slips this little is still a tap.
  const wheel = { open: false, held: false, moved: false, busy: false, x: 0, y: 0, downAt: 0, ringAt: 0, ringAngle: 0, ringX: 0, ringY: 0, ringTime: 0, closeRing: false };
  const wheelBase = element('stick wheel-base');
  const wheelKnob = element('knob', '', wheelBase);
  const wheelDot = element('wheel-dot');
  // The game keeps the whole wheel on the screen.
  const wheelCenter = () => {
    const box = canvas.getBoundingClientRect(), scale = box.width / canvas.width;
    const inside = (value, size) => Math.min(Math.max(value, 90), size - 90);
    return { scale, x: box.left + inside(state.pieX, canvas.width) * scale, y: box.top + inside(state.pieY, canvas.height) * scale };
  };
  const setWheel = open => {
    wheel.open = open;
    wheel.held = wheel.closeRing = false;
    root.classList.toggle('wheel', open);
    if (open) setFace(wheelButton, 'cross', 'Close');
    else setFace(wheelButton, 'menu', 'Menu', 'MENU');
    root.classList.remove('wheel-held');
    press(LT, open);
    setStick(1, 0, 0);
  };
  const isPointing = () => Math.hypot(wheel.x, wheel.y) > MIDDLE;
  // Runs for every move and every frame, because the wheel follows the soldier and rings open while the finger rests.
  const steer = () => {
    const distance = Math.hypot(wheel.x, wheel.y), shown = Math.min(1, FARTHEST / distance || 1);
    const center = wheelCenter();
    wheelDot.style.transform = `translate(${center.x + wheel.x * shown * center.scale}px, ${center.y + wheel.y * shown * center.scale}px)`;
    if (wheel.busy || !wheel.moved) return;
    // SDL initializes XInput axis 2 at -1 (a trigger), so a first swipe straight left at full reach can be ignored.
    const reach = isPointing() ? 0.95 / distance : 0;
    setStick(1, wheel.x * reach, wheel.y * reach);
    if (state.ring === SECOND) {
      const turned = Math.abs(Math.atan2(wheel.y, wheel.x) - wheel.ringAngle);
      // Pull back or turn well past the ring's ends to leave it.
      wheel.ringAt = Math.max(wheel.ringAt, distance);
      wheel.closeRing ||= distance < wheel.ringAt * 0.6 || Math.min(turned, 2 * Math.PI - turned) > 1.15;
    } else if (state.ring === LEADS_TO_SECOND && distance > EDGE) openRing();
  };
  const openRing = async () => {
    wheel.busy = true;
    await tap(A);
    wheel.busy = false;
  };
  const pick = async () => {
    wheel.busy = true;
    while (wheel.closeRing) await wait(10);
    await wait(80); // The game first has to see which slice this points at.
    const wasInRing = state.ring === SECOND;
    await tap(A);
    await wait(50);
    wheel.busy = false;
    // Slices that lead to another ring keep the wheel open for the next choice. Centering the stick would close that ring.
    if (state.ring !== SECOND || wasInRing) setWheel(false);
  };
  // Every new touch starts over, also when the second ring is already open.
  const touchWheel = event => Object.assign(wheel, { downAt: event.timeStamp, moved: false, x: 0, y: 0, ringAt: 0, ringX: Infinity });
  const letGo = event => {
    wheel.held = false;
    root.classList.remove('wheel-held');
    if (wheel.busy || !wheel.open) return;
    // A ring that only just opened under the finger hasn't been chosen from yet.
    const ringIsNew = performance.now() - wheel.ringTime < 250 || Math.hypot(wheel.x - wheel.ringX, wheel.y - wheel.ringY) < 10;
    if (event.type === 'pointercancel') setWheel(false);
    else if (!wheel.moved || !isPointing()) setWheel(!wheel.moved && !wheel.wasOpen); // The first tap leaves the wheel open. A second one closes it, and so does the middle.
    else if (state.ring !== SECOND || !ringIsNew) pick();
  };
  const wheelButton = element('button wheel-button');
  wheelButton.role = 'button';
  let touchX = 0, touchY = 0;
  track(wheelButton, event => {
    if (wheel.busy) return;
    navigator.vibrate?.(8);
    wheel.wasOpen = wheel.open;
    if (!wheel.open) setWheel(true);
    touchWheel(event);
    touchX = event.clientX;
    touchY = event.clientY;
    wheel.held = true;
    wheelBase.style.left = touchX + 'px';
    wheelBase.style.top = touchY + 'px';
    wheelKnob.style.transform = '';
    root.classList.add('wheel-held');
    steer();
  }, event => {
    if (!wheel.held) return;
    const dx = event.clientX - touchX, dy = event.clientY - touchY;
    const shown = Math.min(1, wheelBase.offsetWidth / 2 / Math.hypot(dx, dy) || 1);
    wheelKnob.style.transform = `translate(${dx * shown}px, ${dy * shown}px)`;
    wheel.x = dx * DOT_SPEED;
    wheel.y = dy * DOT_SPEED;
    wheel.moved ||= isPointing();
    steer();
  }, event => {
    if (event.timeStamp - wheel.downAt < TAP_TIME && Math.hypot(wheel.x, wheel.y) < TAP_SLIP) {
      wheel.moved = false;
      if (!wheel.busy && state.ring !== SECOND) setStick(1, 0, 0);
    }
    letGo(event);
  });
  // The map: drag it with a finger, flick it to let it glide on, tap a unit to take control of it.
  const map = [0, 0, 0, 0]; // For the game to read: how far the view moves in this update, then where a tap landed. In game pixels.
  const drag = { x: 0, y: 0, speedX: 0, speedY: 0, lastX: 0, lastY: 0, lastTime: 0, far: false, tapped: false };
  const mapZone = element('map-zone', 'Drag to look around, tap a unit');
  root.prepend(mapZone); // Under the buttons.
  track(mapZone, event => {
    Object.assign(drag, { startX: event.clientX, startY: event.clientY, lastX: event.clientX, lastY: event.clientY, lastTime: event.timeStamp, speedX: 0, speedY: 0, far: false });
  }, event => {
    drag.far ||= Math.hypot(event.clientX - drag.startX, event.clientY - drag.startY) > 12;
    if (!drag.far) return;
    const scale = canvas.getBoundingClientRect().width / canvas.width;
    const x = (drag.lastX - event.clientX) / scale, y = (drag.lastY - event.clientY) / scale, time = Math.max(event.timeStamp - drag.lastTime, 1);
    drag.x += x;
    drag.y += y;
    drag.speedX += (x / time - drag.speedX) * 0.4;
    drag.speedY += (y / time - drag.speedY) * 0.4;
    Object.assign(drag, { lastX: event.clientX, lastY: event.clientY, lastTime: event.timeStamp });
  }, event => {
    if (drag.far) {
      if (event.timeStamp - drag.lastTime < 90) drag.gliding = true;
    } else if (event.type === 'pointerup') {
      const box = canvas.getBoundingClientRect(), scale = box.width / canvas.width;
      map[2] = (event.clientX - box.left) / scale;
      map[3] = (event.clientY - box.top) / scale;
      drag.tapped = true;
    }
  });
  mapZone.addEventListener('pointerdown', () => { drag.gliding = false; });

  // UNITS and the arrows next to it. The spot that was touched becomes the middle of a stick that moves the view.
  const units = { held: false, moved: false, wanted: false, x: 0, y: 0 };
  const makeUnitButton = (className, picture, name, shortPress) => {
    let wasOpen = false, startX = 0, startY = 0, holdTimer = 0;
    const open = () => {
      Object.assign(units, { held: true, moved: false, x: 0, y: 0 });
      units.wanted = state.mode === 'play';
      wheelBase.style.left = startX + 'px';
      wheelBase.style.top = startY + 'px';
      wheelKnob.style.transform = '';
      root.classList.add('units-held');
    };
    const node = element('button ' + className);
    node.role = 'button';
    setFace(node, picture, name);
    track(node, event => {
      navigator.vibrate?.(8);
      node.classList.add('held');
      wasOpen = state.mode === 'select';
      startX = event.clientX;
      startY = event.clientY;
      if (shortPress === undefined) open();
      else holdTimer = setTimeout(() => { if (state.mode === 'play') open(); }, 250); // As long as in the game.
    }, event => {
      if (!units.held) return;
      const dx = event.clientX - startX, dy = event.clientY - startY, radius = wheelBase.offsetWidth / 2;
      const distance = Math.hypot(dx, dy), shown = Math.min(1, radius / distance || 1);
      units.moved ||= distance > 16;
      // Slow near the middle for picking a unit, at the ring a bit more than a screen a second. In game pixels per update.
      const reach = Math.min(1, distance / radius), speed = units.moved && distance > 10 ? (0.7 + 16 * reach * reach) / distance : 0;
      units.x = dx * speed;
      units.y = dy * speed;
      wheelKnob.style.transform = `translate(${dx * shown}px, ${dy * shown}px)`;
    }, event => {
      clearTimeout(holdTimer);
      node.classList.remove('held');
      root.classList.remove('units-held');
      if (!units.held) {
        if (event.type === 'pointerup') tap(shortPress);
        return;
      }
      units.held = false;
      if (state.mode !== 'select') return;
      if (event.type !== 'pointerup') tap(B);
      else if (units.moved) tap(A);
      else if (wasOpen) tap(B); // The first tap leaves it open, a second one closes it.
    });
    return node;
  };
  makeUnitButton('prev', 'prev', 'Previous unit', LB);
  makeUnitButton('next', 'next', 'Next unit', RB);
  const unitsButton = makeUnitButton('units', 'body', 'Units');

  // Once a tap has opened the wheel, its slices can be touched directly.
  const wheelZone = element('wheel-zone', 'Tap an icon');
  const wheelTarget = element('wheel-target', '', wheelZone);
  const placeWheelTarget = () => {
    const center = wheelCenter(), radius = OUTSIDE * center.scale;
    wheelTarget.style.width = wheelTarget.style.height = 2 * radius + 'px';
    wheelTarget.style.transform = `translate(${center.x - radius}px, ${center.y - radius}px)`;
  };
  const pointAt = event => {
    if (wheel.busy || !wheel.open) return;
    const center = wheelCenter();
    wheel.x = (event.clientX - center.x) / center.scale;
    wheel.y = (event.clientY - center.y) / center.scale;
    wheel.moved = true;
    steer();
  };
  track(wheelZone, event => {
    if (wheel.busy) return;
    touchWheel(event);
    pointAt(event);
    const distance = Math.hypot(wheel.x, wheel.y);
    if (distance > OUTSIDE) setWheel(false);
    else if (state.ring === SECOND && distance < EDGE) wheel.closeRing = true; // The first ring was touched.
  }, pointAt, letGo);

  // Menus: tap clicks, swiping up or down scrolls, holding or swiping sideways drags.
  const mouse = (type, event, held, button = -1) => canvas.dispatchEvent(new PointerEvent(type, {
    pointerType: 'mouse', pointerId: 1, clientX: event.clientX, clientY: event.clientY, button, buttons: +held, bubbles: true,
  }));
  const menuZone = element('menu-zone');
  let first = null, action = '', scrolled = 0, holdTimer = 0;
  const startDrag = () => { action = 'drag'; mouse('pointerdown', first, true, 0); };
  track(menuZone, event => {
    first = event;
    action = '';
    scrolled = event.clientY;
    mouse('pointermove', event, false);
    holdTimer = setTimeout(startDrag, 350);
  }, event => {
    const dx = event.clientX - first.clientX, dy = event.clientY - first.clientY;
    if (!action && Math.hypot(dx, dy) > 12) {
      clearTimeout(holdTimer);
      if (Math.abs(dy) > Math.abs(dx)) action = 'scroll';
      else startDrag();
    }
    if (action === 'drag') mouse('pointermove', event, true);
    const step = 18;
    while (action === 'scroll' && Math.abs(event.clientY - scrolled) > step) {
      const direction = Math.sign(scrolled - event.clientY);
      scrolled -= direction * step;
      canvas.dispatchEvent(new WheelEvent('wheel', { deltaY: direction * 100, clientX: first.clientX, clientY: first.clientY, bubbles: true, cancelable: true }));
    }
  }, async event => {
    clearTimeout(holdTimer);
    if (action === 'drag') mouse('pointerup', event, false, 0);
    else if (!action && event.type === 'pointerup') {
      mouse('pointerdown', event, true, 0);
      await wait(80);
      mouse('pointerup', event, false, 0);
    }
  });

  const overZone = element('over-zone', 'Tap to continue');
  track(overZone, () => tap(START));

  const release = () => {
    firing = false;
    buttons.forEach((_, button) => press(button, false));
    setStick(0, 0, 0);
    setWheel(false);
  };
  document.addEventListener('visibilitychange', () => {
    release();
    if (!document.hidden && state.mode === 'play') tap(START); // Come back to a paused game.
  });

  return {
    state,
    map,
    confirm: () => tap(A),
    // Returns what the game should do, see the list there.
    report(mode, useful, ring, pieX, pieY) {
      if (useful !== state.useful) USEFUL.forEach((name, bit) => root.classList.toggle('can-' + name, !!(useful & 1 << bit)));
      if (ring === SECOND && state.ring !== SECOND) {
        wheel.ringAt = 0;
        wheel.ringAngle = Math.atan2(wheel.y, wheel.x);
        Object.assign(wheel, { ringX: wheel.x, ringY: wheel.y, ringTime: performance.now() });
      }
      Object.assign(state, { useful, ring, pieX, pieY });
      if (wheel.held) steer();
      else if (wheel.open) placeWheelTarget();
      if (drag.gliding) {
        drag.x += drag.speedX * 16;
        drag.y += drag.speedY * 16;
        drag.speedX *= 0.94;
        drag.speedY *= 0.94;
        drag.gliding = Math.hypot(drag.speedX, drag.speedY) > 0.03;
      }
      [map[0], map[1]] = units.held ? [units.x, units.y] : [drag.x, drag.y];
      drag.x = drag.y = 0;
      if (state.mode === MODES[mode]) {
        const requests = (wheel.closeRing && CLOSE_SECOND) | (units.wanted && START_SELECT) | (drag.tapped && MAP_TAPPED) | (units.held && MOVE_CURSOR);
        wheel.closeRing = units.wanted = drag.tapped = false;
        return requests;
      }
      state.mode = root.dataset.mode = MODES[mode];
      release();
      units.wanted = drag.tapped = drag.gliding = false;
      if (state.mode === 'select') setFace(unitsButton, 'cross', 'Cancel');
      else setFace(unitsButton, 'body', 'Units', 'UNITS');
      setFace(confirm, state.mode === 'landing' ? 'land' : 'check', { landing: 'Land', edit: 'Place' }[state.mode] ?? 'Select');
    },
  };
}
