// Forwards the first standard-mapping controller as an XInput-style state.
const HEARTBEAT_MS = 500; // the host releases everything after 1.5 s of silence
// Standard Gamepad button index -> XINPUT_GAMEPAD bit. Indices 6 and 7 are the
// analog triggers and travel separately.
const BUTTON_BITS = [0x1000, 0x2000, 0x4000, 0x8000, 0x0100, 0x0200, 0, 0, 0x0020, 0x0010, 0x0040, 0x0080, 0x0001, 0x0002, 0x0004, 0x0008, 0x0400];

const trigger = (button) => Math.round(Math.max(0, Math.min(1, button?.value || 0)) * 255);
const axis = (value) => {
  const v = Math.max(-1, Math.min(1, value || 0));
  return Math.round(v < 0 ? v * 32768 : v * 32767);
};

export function readGamepad(pad) {
  let buttons = 0;
  for (let i = 0; i < BUTTON_BITS.length; i++) if (pad.buttons[i]?.pressed) buttons |= BUTTON_BITS[i];
  return {
    buttons,
    leftTrigger: trigger(pad.buttons[6]),
    rightTrigger: trigger(pad.buttons[7]),
    // Browsers report +y as down, XInput as up.
    leftX: axis(pad.axes[0]),
    leftY: axis(-pad.axes[1]),
    rightX: axis(pad.axes[2]),
    rightY: axis(-pad.axes[3]),
  };
}

const NEUTRAL = { buttons: 0, leftTrigger: 0, rightTrigger: 0, leftX: 0, leftY: 0, rightX: 0, rightY: 0 };
const keyOf = (s) => `${s.buttons},${s.leftTrigger},${s.rightTrigger},${s.leftX},${s.leftY},${s.rightX},${s.rightY}`;

export function installGamepad({ getHost, getCurrent, nav = navigator, win = window, doc = document }) {
  if (typeof nav.getGamepads !== 'function') return;
  let frame = 0;
  let timer = 0;
  let session = null; // the session that currently sees a connected pad
  let lastKey = '';
  let lastButtons = 0;
  let lastSent = 0;

  const activePad = () => Array.from(nav.getGamepads()).find((p) => p?.connected && p.mapping === 'standard');

  function send(target, connected, state) {
    return target.sendInput({ type: 'gamepad', connected, ...state });
  }

  function poll() {
    const current = getCurrent();
    const host = getHost();
    // On the host machine itself the virtual pad would be read back in a loop.
    const pad = current && host?.gamepad && !host.sameDevice ? activePad() : null;
    if (!pad) {
      if (session && session === current) send(session, false, NEUTRAL);
      session = null;
      return;
    }
    const state = doc.hidden || !doc.hasFocus() ? NEUTRAL : readGamepad(pad);
    const key = keyOf(state);
    const now = performance.now();
    if (session === current && key === lastKey && now - lastSent < HEARTBEAT_MS) return;
    // Under backpressure drop stick motion, never a button change.
    if (session === current && state.buttons === lastButtons && current.isInputBusy?.()) return;
    if (send(current, true, state) === false) return;
    session = current;
    lastKey = key;
    lastButtons = state.buttons;
    lastSent = now;
  }

  function tick() {
    poll();
    frame = activePad() ? win.requestAnimationFrame(tick) : 0;
  }

  function start() {
    if (!frame) frame = win.requestAnimationFrame(tick);
    // Hidden tabs get no animation frames; the timer keeps the state honest.
    if (!timer) timer = win.setInterval(poll, HEARTBEAT_MS);
  }

  function stopIfIdle() {
    if (activePad()) return;
    poll();
    if (frame) win.cancelAnimationFrame(frame);
    if (timer) win.clearInterval(timer);
    frame = 0;
    timer = 0;
  }

  win.addEventListener('gamepadconnected', start);
  win.addEventListener('gamepaddisconnected', stopIfIdle);
  win.addEventListener('blur', poll);
  doc.addEventListener('visibilitychange', poll);
  if (activePad()) start();
}
