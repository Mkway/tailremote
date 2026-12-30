import test from 'node:test';
import assert from 'node:assert/strict';
import { installGamepad, readGamepad } from '../web/input-gamepad.js';
import { inputSender } from '../web/input-sender.js';

const button = (value = 0) => ({ pressed: value > 0.5, value });
function makePad(pressed = {}, axes = [0, 0, 0, 0]) {
  return { connected: true, mapping: 'standard', axes, buttons: Array.from({ length: 17 }, (_, i) => button(pressed[i])) };
}

test('readGamepad maps the standard layout onto XInput', () => {
  const state = readGamepad(makePad({ 0: 1, 6: 0.5, 7: 1, 12: 1, 16: 1 }, [-1, -1, 1, 1]));
  assert.deepEqual(state, {
    buttons: 0x1000 | 0x0001 | 0x0400,
    leftTrigger: 128, rightTrigger: 255,
    leftX: -32768, leftY: 32767, rightX: 32767, rightY: -32768,
  });
});

test('inputSender encodes a 16-byte gamepad frame', () => {
  const frames = [];
  const send = inputSender({ readyState: 'open', bufferedAmount: 0, send(d) { frames.push(Array.from(new Uint8Array(d))); } });
  send({ type: 'gamepad', connected: true, buttons: 0x1000, leftTrigger: 10, rightTrigger: 255, leftX: -32768, leftY: 32767, rightX: 1, rightY: -1 });
  assert.deepEqual(frames, [[0x0a, 0, 1, 0, 0x00, 0x10, 10, 255, 0x00, 0x80, 0xff, 0x7f, 0x01, 0x00, 0xff, 0xff]]);
});

function harness(host) {
  const events = [];
  const win = new EventTarget();
  const frames = [];
  Object.assign(win, { requestAnimationFrame: (fn) => frames.push(fn), cancelAnimationFrame() {}, setInterval: () => 1, clearInterval() {} });
  const doc = Object.assign(new EventTarget(), { hidden: false, focused: true, hasFocus() { return this.focused; } });
  let pads = [];
  const current = { sendInput: (event) => { events.push(event); return true; } };
  installGamepad({ getHost: () => host, getCurrent: () => current, nav: { getGamepads: () => pads }, win, doc });
  return {
    events, doc, win,
    plug(pad) { pads = [pad]; win.dispatchEvent(new Event('gamepadconnected')); },
    unplug() { pads = [null]; win.dispatchEvent(new Event('gamepaddisconnected')); },
    step() { frames.shift()?.(); },
  };
}

test('forwards changes, neutralizes on blur and reports removal', () => {
  const h = harness({ gamepad: true });
  h.plug(makePad({ 0: 1 }));
  h.step();
  h.step();
  assert.equal(h.events.length, 1, 'an unchanged state is not resent every frame');
  assert.equal(h.events[0].buttons, 0x1000);
  h.doc.focused = false;
  h.win.dispatchEvent(new Event('blur'));
  assert.equal(h.events.at(-1).buttons, 0);
  assert.equal(h.events.at(-1).connected, true);
  h.unplug();
  assert.equal(h.events.at(-1).connected, false);
});

test('stays silent for unsupported hosts and on the host machine', () => {
  for (const host of [{}, { gamepad: false }, { gamepad: true, sameDevice: true }]) {
    const h = harness(host);
    h.plug(makePad({ 0: 1 }));
    h.step();
    assert.equal(h.events.length, 0);
  }
});
