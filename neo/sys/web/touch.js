// On-screen touch controls for phones and tablets (sys/web/touch.js, copied
// beside index.html by the build and loaded by it).
//
// Whether they are shown is the engine's call, read here once a frame
// (dhewm3_touch_state's bit 16): its in_touchControls setting, Auto by default,
// which is eacp's Graphics::primaryPointerIsTouch() - in a browser, a coarse
// primary pointer, so a phone or a tablet and never a desktop, touch screen or
// not. On and Off override it, and are remembered in dhewm.cfg: the page's
// Touch button (index.html), the Quick Start panel, `in_touchControls 1` in the
// console, or ?touch=1 / ?touch=0 / ?touch=auto in the address. With a mouse
// they work too, which is how to try them on a desktop. ?touchLook=<number>
// scales the look speed (default 2.5 engine mouse units per CSS pixel, before
// the engine's own `sensitivity`).
//
// Everything reaches the engine through the functions sys/eacp/Input.cpp
// exports for this (dhewm3_touch_*), straight into its event queue: a phone
// browser has no pointer lock, and synthesized mouse and key events would have
// to get past the rules the engine's other two feeds follow.
//
//   - left part of the screen: a floating stick, wherever the thumb lands
//     (analog: reported to the engine as a gamepad's left stick)
//   - anywhere else that is not a button: drag to look; the fire button looks
//     too while held, so one thumb can aim and shoot
//   - buttons: fire (also the click for the GUIs in the world - Doom 3 has no
//     use key), jump, crouch, reload, previous/next weapon, flashlight, PDA,
//     run (a toggle), menu (Escape) and full screen
//   - in a menu the gameplay controls are hidden and a finger is the mouse:
//     the cursor goes where it lands, and it clicks
//   - so they are while a gamepad is being used, until the next touch
(() => {
    'use strict';

    const params = new URLSearchParams(location.search);
    const lookScale = Number(params.get('touchLook')) || 2.5;
    const stickRadius = 64;      // CSS pixels from the centre to full speed
    const stickDeadZone = 0.12;  // of stickRadius
    const stickZone = 0.42;      // the part of the width, from the left, that is the stick's

    // The actions sys/eacp/Input.cpp knows, by index (touchBindings there).
    const Action = {
        menu: 0, fire: 1, jump: 2, crouch: 3, reload: 4,
        nextWeapon: 5, prevWeapon: 6, flashlight: 7, pda: 8, run: 9,
    };

    // ---- the page --------------------------------------------------------
    // viewport-fit=cover so env(safe-area-inset-*) reports the notch, and no
    // zooming: a double tap or a pinch is a game input here. Once the controls
    // are first wanted, and kept from then on.
    const viewport = document.querySelector('meta[name="viewport"]');
    let viewportSet = false;
    const setViewport = () => {
        if (viewportSet || !viewport) return;
        viewportSet = true;
        viewport.content = 'width=device-width, initial-scale=1, maximum-scale=1, ' +
                           'user-scalable=no, viewport-fit=cover';
    };

    // While the controls are wanted the page's own full-screen button goes
    // (they have theirs), and while their gameplay buttons are up the Touch
    // button goes too: it sits where the fire button does.
    const style = document.createElement('style');
    style.textContent = `
      body.touch-controls #fullscreen { display: none; }
      body.touch-playing #touchMode { display: none; }
      #touch {
        position: fixed; inset: 0; z-index: 5;
        touch-action: none; user-select: none; -webkit-user-select: none;
        -webkit-touch-callout: none; -webkit-tap-highlight-color: transparent;
        --l: env(safe-area-inset-left, 0px); --r: env(safe-area-inset-right, 0px);
        --t: env(safe-area-inset-top, 0px); --b: env(safe-area-inset-bottom, 0px);
        --u: clamp(46px, 11vmin, 70px);
      }
      #touch.hidden { display: none; }
      #touch button {
        position: absolute; box-sizing: border-box;
        width: var(--u); height: var(--u); padding: 0; margin: 0;
        border-radius: 50%; border: 2px solid rgba(255, 255, 255, 0.35);
        background: rgba(20, 20, 20, 0.35); color: rgba(255, 255, 255, 0.85);
        font: 600 clamp(9px, 2.3vmin, 13px)/1.1 system-ui, -apple-system, sans-serif;
        letter-spacing: 0.04em; text-transform: uppercase;
        touch-action: none; pointer-events: auto; outline: none;
      }
      #touch button.held, #touch button.on {
        background: rgba(190, 40, 26, 0.55); border-color: rgba(255, 140, 120, 0.7);
      }
      #touch .small { width: calc(var(--u) * 0.8); height: calc(var(--u) * 0.8); }
      #touch .fire { width: calc(var(--u) * 1.45); height: calc(var(--u) * 1.45); font-size: clamp(11px, 2.8vmin, 16px); }
      #touch .fire  { right: calc(var(--r) + 3vmin); bottom: calc(var(--b) + 4vmin); }
      #touch .jump  { right: calc(var(--r) + 3vmin + var(--u) * 1.65); bottom: calc(var(--b) + 3vmin); }
      #touch .crouch { right: calc(var(--r) + 3vmin + var(--u) * 2.8); bottom: calc(var(--b) + 3vmin); }
      #touch .reload { right: calc(var(--r) + 3vmin + var(--u) * 0.2); bottom: calc(var(--b) + 6vmin + var(--u) * 1.5); }
      #touch .light { right: calc(var(--r) + 3vmin + var(--u) * 1.4); bottom: calc(var(--b) + 6vmin + var(--u) * 1.3); }
      #touch .next  { right: calc(var(--r) + 3vmin); top: calc(var(--t) + 3vmin); }
      #touch .prev  { right: calc(var(--r) + 3vmin + var(--u) * 1.0); top: calc(var(--t) + 3vmin); }
      #touch .pda   { right: calc(var(--r) + 3vmin + var(--u) * 2.0); top: calc(var(--t) + 3vmin); }
      #touch .menu  { left: calc(var(--l) + 3vmin); top: calc(var(--t) + 3vmin); }
      #touch .full  { left: calc(var(--l) + 3vmin + var(--u) * 1.0); top: calc(var(--t) + 3vmin); }
      #touch .run   { left: calc(var(--l) + 3vmin + var(--u) * 2.0); top: calc(var(--t) + 3vmin); }
      #touch.menu-mode .game { display: none; }
      #touch.gamepad .game { display: none; }
      #touch .stick {
        position: absolute; width: ${stickRadius * 2}px; height: ${stickRadius * 2}px;
        margin: -${stickRadius}px 0 0 -${stickRadius}px; border-radius: 50%;
        border: 2px solid rgba(255, 255, 255, 0.25); background: rgba(20, 20, 20, 0.2);
        pointer-events: none; opacity: 0.6;
      }
      #touch .stick.active { opacity: 1; }
      #touch .knob {
        position: absolute; left: 50%; top: 50%; width: 46%; height: 46%;
        margin: -23% 0 0 -23%; border-radius: 50%;
        background: rgba(255, 255, 255, 0.35); pointer-events: none;
      }
      #touch .rotate {
        position: absolute; left: 50%; top: 40%; transform: translate(-50%, -50%);
        padding: 10px 16px; border-radius: 6px; background: rgba(0, 0, 0, 0.7);
        color: #fff; font: 15px system-ui, -apple-system, sans-serif; text-align: center;
        pointer-events: none; display: none;
      }
      @media (orientation: portrait) { #touch .rotate { display: block; } }
    `;
    document.head.appendChild(style);

    const root = document.createElement('div');
    root.id = 'touch';
    root.className = 'hidden';
    root.innerHTML = `
      <div class="stick game"><div class="knob"></div></div>
      <button type="button" class="fire game" data-action="fire" data-look="1">Fire</button>
      <button type="button" class="jump game" data-action="jump">Jump</button>
      <button type="button" class="crouch game small" data-action="crouch">Crouch</button>
      <button type="button" class="reload game small" data-action="reload">Reload</button>
      <button type="button" class="light game small" data-action="flashlight">Light</button>
      <button type="button" class="next game small" data-action="nextWeapon">Wpn &#9654;</button>
      <button type="button" class="prev game small" data-action="prevWeapon">&#9664; Wpn</button>
      <button type="button" class="pda game small" data-action="pda">PDA</button>
      <button type="button" class="run game small" data-toggle="run">Run</button>
      <button type="button" class="menu small" data-action="menu">Menu</button>
      <button type="button" class="full small" data-fullscreen="1">Full</button>
      <div class="rotate">Turn the device sideways to play</div>`;
    document.body.appendChild(root);

    const $ = selector => root.querySelector(selector);
    const stick = $('.stick');
    const knob = $('.knob');
    const runButton = $('.run');
    const fullButton = $('.full');
    const canvas = document.getElementById('canvas');
    const overlay = document.getElementById('overlay');

    // ---- the engine --------------------------------------------------------
    const engine = name => {
        const fn = globalThis.Module && globalThis.Module['_dhewm3_touch_' + name];
        return typeof fn === 'function' ? fn : null;
    };
    const call = (name, ...args) => {
        const fn = engine(name);
        if (!fn) return 0;
        try { return fn(...args); } catch (e) { return 0; }
    };
    const action = (index, down) => call('action', index, down ? 1 : 0);

    // ---- full screen and landscape -----------------------------------------
    const fullscreenElement = () => document.fullscreenElement || document.webkitFullscreenElement;
    const canFullscreen = !!(document.documentElement.requestFullscreen ||
                             document.documentElement.webkitRequestFullscreen);
    if (!canFullscreen) fullButton.style.display = 'none'; // the iPhone has none for a page

    const enterFullscreen = () => {
        const element = document.documentElement;
        const request = element.requestFullscreen || element.webkitRequestFullscreen;
        if (!request || fullscreenElement()) return;
        try {
            const result = request.call(element, {navigationUI: 'hide'});
            const lock = () => {
                const orientation = screen.orientation;
                if (orientation && typeof orientation.lock === 'function')
                    orientation.lock('landscape').catch(() => {});
            };
            if (result && typeof result.then === 'function') result.then(lock, () => {});
            else lock();
        } catch (e) {}
    };
    const toggleFullscreen = () => {
        if (fullscreenElement()) {
            const exit = document.exitFullscreen || document.webkitExitFullscreen;
            if (exit) try { const r = exit.call(document); if (r && r.catch) r.catch(() => {}); } catch (e) {}
        } else {
            enterFullscreen();
        }
    };

    // The click on index.html's overlay that starts the game is a user
    // gesture, so it can take the page full screen and turn it sideways too -
    // where the controls are wanted (before dhewm.cfg is read, that is Auto).
    if (overlay)
        overlay.addEventListener('click', () => {
            const play = document.getElementById('play');
            if (play && !play.classList.contains('hidden') && (call('state') & 16) !== 0)
                enterFullscreen();
        }, true);

    // ---- the fingers -------------------------------------------------------
    // pointerId -> what it is doing: {kind: 'stick', x0, y0} | {kind: 'look',
    // x, y} | {kind: 'button', element, index, look, x, y} | {kind: 'menu'}
    const fingers = new Map();
    let menuFinger = null;
    let runOn = false;

    const canvasPoint = event => {
        const rect = canvas.getBoundingClientRect();
        return [event.clientX - rect.left, event.clientY - rect.top];
    };

    const placeStick = (x, y) => {
        stick.style.left = x + 'px';
        stick.style.top = y + 'px';
    };
    const restStick = () => {
        stick.classList.remove('active');
        knob.style.transform = '';
        // Where a left thumb rests, clear of the safe-area insets.
        stick.style.left = `calc(var(--l) + 6vmin + ${stickRadius}px)`;
        stick.style.top = `calc(100% - var(--b) - 6vmin - ${stickRadius}px)`;
    };

    const moveStick = (finger, event) => {
        let dx = event.clientX - finger.x0;
        let dy = event.clientY - finger.y0;
        const length = Math.hypot(dx, dy);
        if (length > stickRadius) {
            dx *= stickRadius / length;
            dy *= stickRadius / length;
        }
        knob.style.transform = `translate(${dx}px, ${dy}px)`;
        const amount = Math.min(1, length / stickRadius);
        if (amount <= stickDeadZone) {
            call('stick', 0, 0);
            return;
        }
        const scaled = (amount - stickDeadZone) / (1 - stickDeadZone);
        call('stick', dx / Math.max(length, 1e-6) * scaled, dy / Math.max(length, 1e-6) * scaled);
    };

    const release = (id, finger) => {
        fingers.delete(id);
        if (finger.kind === 'stick') {
            call('stick', 0, 0);
            restStick();
        } else if (finger.kind === 'button') {
            finger.element.classList.remove('held');
            action(finger.index, false);
        } else if (finger.kind === 'menu') {
            if (menuFinger === id) menuFinger = null;
            const [x, y] = finger.last || [0, 0];
            call('pointer', x, y, 2);
        }
    };

    const releaseAll = () => {
        for (const [id, finger] of [...fingers]) release(id, finger);
        menuFinger = null;
        if (runOn) {
            runOn = false;
            runButton.classList.remove('on');
            action(Action.run, false);
        }
    };

    // The canvas has to keep the focus: the engine counts its loss as the
    // window's, and lets go of everything (sys/eacp/Input.cpp, setFocus).
    const keepFocus = () => {
        if (canvas && document.activeElement !== canvas) {
            try { canvas.focus({preventScroll: true}); } catch (e) {}
        }
    };

    root.addEventListener('pointerdown', event => {
        event.preventDefault();
        keepFocus();
        usePad(false);
        const target = event.target instanceof Element ? event.target.closest('button') : null;

        if (target && target.dataset.fullscreen) {
            toggleFullscreen();
            return;
        }
        if (target && target.dataset.toggle === 'run') {
            runOn = !runOn;
            runButton.classList.toggle('on', runOn);
            action(Action.run, runOn);
            return;
        }
        if (target && target.dataset.action) {
            const index = Action[target.dataset.action];
            target.classList.add('held');
            fingers.set(event.pointerId, {
                kind: 'button', element: target, index,
                look: !!target.dataset.look, x: event.clientX, y: event.clientY,
            });
            action(index, true);
            return;
        }

        if (root.classList.contains('menu-mode')) {
            // One finger is the mouse; the others do nothing.
            if (menuFinger !== null) return;
            menuFinger = event.pointerId;
            const point = canvasPoint(event);
            fingers.set(event.pointerId, {kind: 'menu', last: point});
            call('pointer', point[0], point[1], 0);
            return;
        }

        const hasStick = [...fingers.values()].some(finger => finger.kind === 'stick');
        if (!hasStick && event.clientX < window.innerWidth * stickZone) {
            fingers.set(event.pointerId, {kind: 'stick', x0: event.clientX, y0: event.clientY});
            placeStick(event.clientX, event.clientY);
            stick.classList.add('active');
            knob.style.transform = '';
            return;
        }

        fingers.set(event.pointerId, {kind: 'look', x: event.clientX, y: event.clientY});
    }, {passive: false});

    window.addEventListener('pointermove', event => {
        const finger = fingers.get(event.pointerId);
        if (!finger) return;
        event.preventDefault();

        if (finger.kind === 'stick') {
            moveStick(finger, event);
        } else if (finger.kind === 'look' || (finger.kind === 'button' && finger.look)) {
            const dx = event.clientX - finger.x;
            const dy = event.clientY - finger.y;
            finger.x = event.clientX;
            finger.y = event.clientY;
            if (dx || dy) call('look', dx * lookScale, dy * lookScale);
        } else if (finger.kind === 'menu') {
            finger.last = canvasPoint(event);
            call('pointer', finger.last[0], finger.last[1], 1);
        }
    }, {passive: false});

    const ended = event => {
        const finger = fingers.get(event.pointerId);
        if (!finger) return;
        if (finger.kind === 'menu' && event.type === 'pointerup') finger.last = canvasPoint(event);
        release(event.pointerId, finger);
    };
    window.addEventListener('pointerup', ended);
    window.addEventListener('pointercancel', ended);

    // Belt and braces for the browsers whose gestures touch-action does not
    // fully stop (iOS Safari's double-tap zoom and the rubber band).
    for (const type of ['touchstart', 'touchmove', 'touchend'])
        root.addEventListener(type, event => { if (event.cancelable) event.preventDefault(); },
                              {passive: false});
    root.addEventListener('contextmenu', event => event.preventDefault());
    document.addEventListener('gesturestart', event => event.preventDefault());

    // ---- a gamepad --------------------------------------------------------
    // The engine reads a pad itself (eacp polls navigator.getGamepads()), and
    // the touch stick and the pad's left stick both move the player. But a
    // tablet played with a pad does not want buttons over the picture: a
    // button pressed or a stick pushed on a pad the engine takes (the
    // "standard" layout) hides the gameplay controls, and the next touch
    // brings them back. Holding what a finger held is let go of first.
    let padInUse = false;
    const usePad = inUse => {
        if (inUse === padInUse) return;
        padInUse = inUse;
        if (inUse) releaseAll();
        root.classList.toggle('gamepad', inUse);
        markPlaying();
    };
    const padActive = () => {
        if (typeof navigator.getGamepads !== 'function') return false;
        let pads;
        try { pads = navigator.getGamepads(); } catch (e) { return false; }
        for (const pad of pads || []) {
            if (!pad || !pad.connected || pad.mapping !== 'standard') continue;
            if (pad.buttons.some(button => button.pressed)) return true;
            if (pad.axes.some(axis => Math.abs(axis) > 0.5)) return true;
        }
        return false;
    };

    // ---- what the engine is showing ----------------------------------------
    // Polled once a frame: bits from dhewm3_touch_state - 1 takes input, 2 in
    // game, 4 a menu, 8 the console, 16 the controls are wanted at all
    // (in_touchControls, which the page's Touch button and the Quick Start
    // panel change while the game runs).
    let wanted = null;
    let shown = null;
    let inGame = null;

    // Whether the gameplay buttons are on screen, for the page's Touch button.
    const markPlaying = () =>
        document.body.classList.toggle('touch-playing', !!shown && !!inGame && !padInUse);

    // The engine learns from this that the page draws controls (the Quick
    // Start panel says when a platform has none), once its exports are there.
    let attached = false;

    const update = () => {
        requestAnimationFrame(update);

        if (!attached && engine('host_attached')) {
            attached = true;
            call('host_attached');
        }

        const state = engine('state') ? call('state') : 0;
        const want = (state & 16) !== 0;
        if (want !== wanted) {
            wanted = want;
            document.body.classList.toggle('touch-controls', want);
            if (want) setViewport();
        }

        if (want && !padInUse && padActive()) usePad(true);

        const started = overlay ? overlay.classList.contains('hidden') : true;
        const show = started && want && (state & 1) !== 0;

        if (show !== shown) {
            shown = show;
            root.classList.toggle('hidden', !show);
            if (!show) releaseAll();
            else restStick();
            markPlaying();
        }
        if (!show) return;

        const game = (state & 2) !== 0;
        if (game !== inGame) {
            inGame = game;
            releaseAll();
            root.classList.toggle('menu-mode', !game);
            markPlaying();
        }
    };
    requestAnimationFrame(update);

    // A finger lifted while the page was hidden never sends its pointerup.
    document.addEventListener('visibilitychange', () => {
        if (document.visibilityState !== 'visible') releaseAll();
    });
    window.addEventListener('resize', () => {
        if (![...fingers.values()].some(finger => finger.kind === 'stick')) restStick();
    });
})();
