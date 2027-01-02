import { setReliableChannelCloseHandler } from './input-sender.js';
import { canSwapCtrlCmd, createKeyCodeResolver, isAndroidTouchDevice, isClipboardShortcut, isMetaCode, isZenkakuHankaku, modifierBits, swapCodes, swapModBits } from './input-soft-keyboard.js';
import { installTouchInput } from './input-touch.js';
import { extractClipboardData } from './transfer-clipboard.js';

export { inputSender } from './input-sender.js';
export { canSwapCtrlCmd };

const buttonBits = [1, 4, 2, 8, 16];
const capsLockTap = 0x20; // TR_WIRE_KEY_MOD_CAPS_LOCK_TAP on macOS keyup
const clamp = (n) => Math.max(0, Math.min(1, n));
const rawKeyCode = (event) => event?.code && event.code !== 'Unidentified' ? event.code : '';

export function installInput({ stage, zoom, touchViewer, touchCursor, softKeyboard, send, cancelPending, mode, getHost, getSwapCtrlCmd, getMacroConfig, onBeforePaste, onRemoteClipboardAction, pasteTimeoutMs = 10000 }) {
  const rawTransmit = send;
  let wireButtons = 0;
  let flushPendingTapRef = null;
  function transmit(event) {
    const ok = rawTransmit(event);
    if (event?.type === 'pointer') {
      if (ok === false) {
        if (event.action === 'down' || event.action === 'up') wireButtons = 0;
      } else if (event.action === 'down') {
        wireButtons |= buttonBits[event.button] || 0;
      } else if (event.action === 'up') {
        wireButtons &= ~(buttonBits[event.button] || 0);
      }
    }
    return ok;
  }
  let pendingInput = null;
  let inputGeneration = 0;
  let queuedMove = null;
  const queuedTaps = [];
  function enqueue(command) {
    if (!pendingInput) {
      const result = command();
      if (!result?.then) return result;
      pendingInput = result;
    } else {
      const generation = inputGeneration;
      pendingInput = pendingInput.then(() => {
        if (generation === inputGeneration) return command();
      });
    }
    const tail = pendingInput;
    tail.finally(() => { if (pendingInput === tail) pendingInput = null; });
    return tail;
  }
  function commitTap(tap, emitTap) {
    if (!tap) return;
    if (!pendingInput) {
      emitTap(tap, false);
      return;
    }
    queuedTaps.push({ tap, emitTap });
    enqueue(() => {
      const idx = queuedTaps.findIndex((entry) => entry.tap === tap);
      if (idx >= 0) queuedTaps.splice(idx, 1);
      emitTap(tap, true);
    });
  }
  send = (event) => {
    if (event?.type === 'key' || event?.type === 'text') flushPendingTapRef?.();
    if (pendingInput && event.type === 'pointer' && event.action === 'move') {
      if (
        queuedMove &&
        queuedMove.event.buttons === event.buttons &&
        queuedMove.event.modifiers === event.modifiers
      ) {
        queuedMove.event = event;
      } else {
        const slot = { event };
        queuedMove = slot;
        enqueue(() => {
          if (queuedMove === slot) queuedMove = null;
          transmit(slot.event);
        });
      }
      return;
    }
    queuedMove = null;
    enqueue(() => transmit(event));
  };
  const activePasteControllers = new Set();
  function paste(command, payloadPromise, onCancel) {
    flushPendingTapRef?.();
    const generation = inputGeneration;
    const prev = pendingInput;
    const controller = new AbortController();
    activePasteControllers.add(controller);
    const ready = (async () => {
      if (prev) await prev;
      const payload = payloadPromise ? await payloadPromise : undefined;
      if (generation !== inputGeneration || controller.signal.aborted) return { cancelled: true };
      return payload;
    })();
    let resetTimer = null;
    let syncPromise;
    try {
      syncPromise = Promise.resolve(
        onBeforePaste(ready, { signal: controller.signal, keepAlive: () => resetTimer?.() }),
      ).catch(() => false);
    } catch {
      syncPromise = Promise.resolve(false);
    }
    enqueue(async () => {
      let timer = null;
      let onAbort = null;
      try {
        await ready;
        let proceed;
        if (controller.signal.aborted) {
          proceed = false;
        } else {
          const raceAbort = new Promise((resolve) => {
            onAbort = () => resolve(false);
            controller.signal.addEventListener('abort', onAbort, { once: true });
            const armTimer = () => {
              if (timer) clearTimeout(timer);
              if (pasteTimeoutMs > 0 && !controller.signal.aborted) {
                timer = setTimeout(() => {
                  controller.abort('timeout');
                  resolve(false);
                }, pasteTimeoutMs);
              }
            };
            resetTimer = armTimer;
            armTimer();
          });
          proceed = await Promise.race([syncPromise.catch(() => false), raceAbort]);
        }
        if (generation === inputGeneration && !controller.signal.aborted && proceed !== false) command();
        else if (generation === inputGeneration) onCancel?.();
      } finally {
        resetTimer = null;
        if (timer) clearTimeout(timer);
        if (onAbort) controller.signal.removeEventListener('abort', onAbort);
        activePasteControllers.delete(controller);
      }
    });
  }
  const isAppleClient =
    typeof navigator !== 'undefined' &&
    /Mac|iPhone|iPad|iPod/i.test(navigator.platform || navigator.userAgent || '');
  const isMacClient =
    isAppleClient &&
    !/iPhone|iPad|iPod/i.test(navigator.userAgent || '');
  let pasteCatcher = null;
  let capturingPaste = false;
  if (typeof document.createElement === 'function' && typeof stage.append === 'function') {
    pasteCatcher = document.createElement('div');
    pasteCatcher.tabIndex = -1;
    pasteCatcher.contentEditable = 'true';
    pasteCatcher.spellcheck = false;
    pasteCatcher.setAttribute?.('aria-hidden', 'true');
    pasteCatcher.style.cssText =
      'position:fixed;left:-9999px;top:0;width:1px;height:1px;opacity:0;overflow:hidden;pointer-events:none;font-size:16px;user-select:text;-webkit-user-select:text;';
    pasteCatcher.addEventListener?.('blur', () => {
      if (!capturingPaste) return;
      capturingPaste = false;
      pasteCatcher.textContent = '';
      releaseAll();
    });
    stage.append(pasteCatcher);
  }
  function restoreFromPasteCatcher() {
    if (!capturingPaste) return;
    capturingPaste = false;
    if (pasteCatcher) {
      pasteCatcher.textContent = '';
      if (document.activeElement === pasteCatcher) {
        stage.focus({ preventScroll: true });
      }
    }
  }
  let pendingPaste = null;
  function clearPendingPaste() {
    restoreFromPasteCatcher();
    if (!pendingPaste) return;
    const entry = pendingPaste;
    pendingPaste = null;
    clearTimeout(entry.timer);
    entry.resolve(undefined);
  }
  const state = {
    pos: { x: 0.5, y: 0.5 },
    buttons: 0,
    latched: new Set(),
  };
  let virtualControlPointerActive = false;
  let virtualControlMouseSuppressionUntil = 0;
  const isVirtualControlActive = () =>
    virtualControlPointerActive || performance.now() < virtualControlMouseSuppressionUntil;
  const isVirtualControlMouseEvent = (event) =>
    isVirtualControlActive() ||
    Boolean(event.sourceCapabilities?.firesTouchEvents) ||
    performance.now() < virtualControlMouseSuppressionUntil;
  let lastClick = { button: -1, count: 0 };
  const isAndroidTouch = isAndroidTouchDevice(touchViewer);
  const held = new Set();
  const wireHeld = new Set();
  const virtualHeld = new Set();
  const virtualKeyReleaseListeners = new Set();
  const keyResolver = createKeyCodeResolver(held, {
    androidFallback: isAndroidTouch,
    getHostPlatform: () => getHost?.()?.platform || '',
  });
  const physicalToWire = new Map();
  const metaChordKeys = new Set();
  let flushedBackquote = false;
  let capsLockActive = null;
  let capsLockTapDeadline = 0;
  const pendingModReleases = new Map();
  const { latched } = state;
  const swapEnabled = () => Boolean(getSwapCtrlCmd?.() && canSwapCtrlCmd(getHost?.()?.platform, touchViewer));
  const mapWireCode = (code) => (swapEnabled() ? (swapCodes[code] || code) : code);
  const hasPhysicalMeta = () => held.has('MetaLeft') || held.has('MetaRight');
  const hasPhysicalControl = () =>
    held.has('ControlLeft') || held.has('ControlRight') ||
    latched.has('ControlLeft') || latched.has('ControlRight');
  function flushMetaChordKeys(mods) {
    if (!metaChordKeys.size) return;
    const codes = [...metaChordKeys];
    metaChordKeys.clear();
    for (const code of codes) {
      held.delete(code);
      if (code === 'Backquote') flushedBackquote = true;
      key('up', code, mods, false);
    }
  }
  let onModifiersChange = null;
  const macroRuntime = new Map();
  let macroCapture = null;
  let virtualRepeatDelayMs = 500;
  let virtualRepeatIntervalMs = 33;
  const physicalDownAt = new Map();
  const physicalRepeatAt = new Map();
  const suppressedCaptureUps = new Set();
  function macroMappings() {
    const value = getMacroConfig?.() || {};
    if (Array.isArray(value.mappings)) {
      return value.mappings.filter((mapping) => mapping && typeof mapping.id === 'string').map((mapping) => ({
        ...mapping,
        enabled: Boolean(mapping.enabled),
        trigger: typeof mapping.trigger === 'string' ? mapping.trigger : '',
        actions: Array.isArray(mapping.actions) ? mapping.actions.filter((action) => action && typeof action.code === 'string' && action.code).slice(0, 12) : [],
        jitterMinMs: Math.max(0, Math.min(5000, Number(mapping.jitterMinMs ?? 20) || 0)),
        jitterMaxMs: Math.max(0, Math.min(5000, Number(mapping.jitterMaxMs ?? 80) || 0)),
      }));
    }
    if (!value.trigger || !Array.isArray(value.sequence) || !value.sequence.length) return [];
    const oldMin = Math.max(0, Math.min(5000, Number(value.delayMinMs) || 50));
    const oldMax = Math.max(oldMin, Math.min(5000, Number(value.delayMaxMs) || 150));
    return [{
      id: 'migrated-shortcut', enabled: Boolean(value.enabled), trigger: value.trigger,
      actions: value.sequence.filter((code) => typeof code === 'string' && code).slice(0, 12)
        .map((code, index) => ({ code, delayMs: index ? (oldMin + oldMax) / 2 : 0, holdMs: 45 })),
      jitterMinMs: 0, jitterMaxMs: Math.ceil((oldMax - oldMin) / 2),
    }];
  }
  function wait(ms) { return new Promise((resolve) => setTimeout(resolve, ms)); }
  async function runMacro(mapping, { repeatWhileHeld = false } = {}) {
    const existing = macroRuntime.get(mapping.id);
    if (existing) {
      if (repeatWhileHeld) existing.repeatWhileHeld = true;
      return;
    }
    const state = { held: true, cancelled: false, repeatWhileHeld, trigger: mapping.trigger };
    macroRuntime.set(mapping.id, state);
    try {
      do {
        const current = macroMappings().find((item) => item.id === mapping.id);
        if (!current?.enabled || !current.actions.length) break;
        const events = [];
        let downAt = 0;
        for (let i = 0; i < current.actions.length; i++) {
          const action = current.actions[i];
          if (i > 0) {
            const minJitter = Math.max(0, current.jitterMinMs);
            const maxJitter = Math.max(minJitter, current.jitterMaxMs);
            const magnitude = minJitter + Math.random() * (maxJitter - minJitter);
            const jitter = Math.random() < 0.5 ? -magnitude : magnitude;
            downAt += Math.max(0, Math.min(10000, Number(action.delayMs) || 0) + jitter);
          }
          const holdMs = Math.max(20, Math.min(5000, Number(action.holdMs) || 45));
          events.push({ at: downAt, action: 'down', code: action.code });
          events.push({ at: downAt + holdMs, action: 'up', code: action.code });
        }
        events.sort((a, b) => a.at - b.at || (a.action === 'up' ? -1 : 1));
        const startedAt = performance.now();
        const activeCodes = new Set();
        for (const event of events) {
          if (state.cancelled) break;
          await wait(Math.max(0, startedAt + event.at - performance.now()));
          if (state.cancelled) break;
          await key(event.action, event.code, 0, false);
          if (event.action === 'down') activeCodes.add(event.code);
          else activeCodes.delete(event.code);
        }
        for (const code of activeCodes) await key('up', code, 0, false);
      } while (state.held && !state.cancelled &&
        state.repeatWhileHeld &&
        macroMappings().some((item) => item.id === mapping.id && item.enabled));
    } finally {
      if (macroRuntime.get(mapping.id) === state) macroRuntime.delete(mapping.id);
    }
  }
  function captureKey(event) {
    const raw = rawKeyCode(event);
    if (!macroCapture && !(event.type === 'keyup' && suppressedCaptureUps.has(raw))) return false;
    if (!raw) return true;
    event.preventDefault();
    event.stopImmediatePropagation();
    if (event.type === 'keydown') {
      suppressedCaptureUps.add(raw);
      if (!event.repeat) {
        if (macroCapture.target === 'trigger') {
          macroCapture.onCode(raw);
          macroCapture = null;
        } else if (macroCapture.actions.length < 12) {
          const now = performance.now();
          const previous = macroCapture.actions.at(-1);
          const action = { code: raw, delayMs: previous ? Math.max(0, Math.round(now - previous.downAt)) : 0, holdMs: 45, downAt: now };
          macroCapture.actions.push(action);
          macroCapture.downByCode.set(raw, action);
          macroCapture.onActions(macroCapture.actions.map(({ downAt, ...item }) => ({ ...item })));
        }
      }
    } else {
      if (macroCapture?.target === 'sequence') {
        const action = macroCapture.downByCode.get(raw);
        if (action) {
          action.holdMs = Math.max(20, Math.min(5000, Math.round(performance.now() - action.downAt)));
          macroCapture.downByCode.delete(raw);
          macroCapture.onActions(macroCapture.actions.map(({ downAt, ...item }) => ({ ...item })));
        }
      }
      if (suppressedCaptureUps.has(raw)) suppressedCaptureUps.delete(raw);
    }
    return true;
  }
  function releasePhysicalMacroTrigger(event) {
    const code = rawKeyCode(event);
    if (!code) return;
    for (const state of macroRuntime.values()) {
      if (state.trigger === code) {
        state.held = false;
      }
    }
  }
  window.addEventListener('keyup', releasePhysicalMacroTrigger, true);
  window.addEventListener('keydown', captureKey, true);
  window.addEventListener('keyup', captureKey, true);
  function startMacroCapture(target, onValue) {
    macroCapture = target === 'sequence'
      ? { target, actions: [], downByCode: new Map(), onActions: onValue }
      : { target: 'trigger', onCode: onValue };
    return () => { if (macroCapture) macroCapture = null; };
  }
  function finishMacroCapture() {
    if (macroCapture?.target !== 'sequence') return null;
    const finishedAt = performance.now();
    for (const action of macroCapture.downByCode.values()) {
      action.holdMs = Math.max(20, Math.min(5000, Math.round(finishedAt - action.downAt)));
    }
    macroCapture.downByCode.clear();
    const actions = macroCapture.actions.map(({ downAt, ...item }) => ({ ...item }));
    macroCapture = null;
    return actions;
  }
  function cancelMacroCapture() { macroCapture = null; }
  function wireModMask() {
    let mask = 0;
    for (const code of wireHeld) mask |= modifierBits[code] || 0;
    return mask;
  }
  function emitKey(action, code, flags = 0, repeat = false, virtualHold = false) {
    if (!code || code === 'Unidentified') return false;
    const bit = modifierBits[code] || 0;
    const caps = flags & 16;
    if (action === 'up') {
      if (!wireHeld.delete(code) && code !== 'Backquote') return false;
      const outMods = wireModMask() | caps | (flags & capsLockTap);
      const ok = transmit({ type: 'key', action: 'up', code, modifiers: outMods, repeat: false, virtualHold });
      if (ok === false) {
        wireHeld.clear();
        return false;
      }
      return true;
    }
    const outMods = (bit ? (wireModMask() | bit) : (wireModMask() | (flags & 0x0f))) | caps;
    const ok = transmit({ type: 'key', action: 'down', code, modifiers: outMods, repeat: Boolean(repeat), virtualHold });
    if (ok === false) {
      wireHeld.clear();
      return false;
    }
    wireHeld.add(code);
    return true;
  }
  function rawEventModifiers(event) {
    return (
      (event?.shiftKey ? 1 : 0) |
      (event?.ctrlKey ? 2 : 0) |
      (event?.altKey ? 4 : 0) |
      (event?.metaKey ? 8 : 0) |
      (event?.getModifierState?.('CapsLock') ? 16 : 0)
    );
  }
  function modifiers(event) {
    let flags = rawEventModifiers(event);
    if (event?.getModifierState) capsLockActive = Boolean(flags & 16);
    if (swapEnabled()) flags = swapModBits(flags);
    for (const code of latched) flags |= modifierBits[code];
    return flags;
  }
  function eventModifiers(event) {
    const flags = rawEventModifiers(event);
    return swapEnabled() ? swapModBits(flags) : flags;
  }
  function key(action, code, flags = 0, repeat = false, virtualHold = false) {
    flushPendingTapRef?.();
    queuedMove = null;
    return enqueue(() => emitKey(action, code, flags, repeat, virtualHold));
  }
  function consumeLatched() {
    if (!latched.size) return [];
    const codes = [...latched];
    latched.clear();
    for (const c of codes) pendingModReleases.set(c, (pendingModReleases.get(c) || 0) + 1);
    onModifiersChange?.();
    return codes;
  }
  function releaseLatchedCodes(codes, emit) {
    const active = [];
    for (const c of codes) {
      const n = pendingModReleases.get(c) || 0;
      if (!n) continue;
      if (n === 1) pendingModReleases.delete(c);
      else pendingModReleases.set(c, n - 1);
      if (!held.has(c)) active.push(c);
    }
    for (const c of active) {
      emit('up', c, 0);
    }
  }
  function clearLatched() {
    const codes = consumeLatched();
    if (!codes.length) return;
    releaseLatchedCodes(codes, (action, code, flags) => key(action, code, flags));
  }
  function keyTap(code, shift = false) {
    const consumed = latched.size && !modifierBits[code] ? consumeLatched() : [];
    flushPendingTapRef?.();
    queuedMove = null;
    enqueue(() => {
      const pressShift = shift && !modifierBits[code] && !wireHeld.has('ShiftLeft') && !wireHeld.has('ShiftRight');
      if (pressShift) emitKey('down', 'ShiftLeft', 0);
      emitKey('down', code, 0);
      emitKey('up', code, 0);
      if (pressShift) emitKey('up', 'ShiftLeft', 0);
      if (consumed.length) releaseLatchedCodes(consumed, emitKey);
    });
  }
  function toggleModifier(code) {
    if (!modifierBits[code]) return;
    const wasLatched = latched.has(code);
    resetSoftKeyboardBuffer({ flushComposition: !wasLatched && Boolean(modifierBits[code] & 14) });
    if (wasLatched) {
      if (latched.delete(code) && !held.has(code)) key('up', code, 0);
    } else if (!latched.has(code)) {
      latched.add(code);
      key('down', code, 0);
    }
    onModifiersChange?.();
  }
  function pointAt(clientX, clientY, crop = false) {
    const frame = zoom.frame;
    if (!frame) return null;
    const { viewport } = zoom;
    if (!crop && (clientX < viewport.left || clientX >= viewport.left + viewport.width ||
                  clientY < viewport.top || clientY >= viewport.top + viewport.height)) return null;
    if (!crop && (clientX < frame.left || clientX > frame.left + frame.width ||
                  clientY < frame.top || clientY > frame.top + frame.height)) return null;
    const x = (clientX - frame.left) / Math.max(1, frame.width - 1),
      y = (clientY - frame.top) / Math.max(1, frame.height - 1);
    return { x: clamp(x), y: clamp(y) };
  }
  function pointer(action, button, flags = 0, detail = 0, direct = false, resetBuffer = !direct) {
    if (action === 'down') {
      if (resetBuffer) resetSoftKeyboardBuffer();
      const now = performance.now();
      const frame = zoom.frame;
      const adjacent =
        frame &&
        Math.abs(lastClick.x - state.pos.x) * frame.width < 5 &&
        Math.abs(lastClick.y - state.pos.y) * frame.height < 5;
      const count =
        detail ||
        (lastClick.button === button && now - lastClick.at < 480 && adjacent
          ? Math.min(3, lastClick.count + 1)
          : 1);
      lastClick = { ...state.pos, button, count, at: now };
      state.buttons |= buttonBits[button];
    } else if (action === 'up') {
      state.buttons &= ~buttonBits[button];
    }
    const event = {
      type: 'pointer',
      action,
      ...state.pos,
      button,
      buttons: state.buttons,
      clickCount: detail || lastClick.count || 1,
      modifiers: flags,
    };
    if (direct) transmit(event);
    else send(event);
    renderCursor();
  }

  function reconcileButtons(event) {
    if (!state.buttons || typeof event.buttons !== 'number' || isTouchGestureActive()) return;
    const stale = state.buttons & ~event.buttons;
    if (!stale) return;
    const mods = modifiers(event);
    for (let button = 0; button < buttonBits.length; button++) {
      if (stale & buttonBits[button]) pointer('up', button, mods);
    }
  }

  stage.addEventListener('mousedown', (event) => {
    if (isVirtualControlMouseEvent(event)) { event.preventDefault(); event.stopImmediatePropagation(); return; }
    reconcileButtons(event);
    if (event.button === 3 || event.button === 4) event.preventDefault();
    const p = pointAt(event.clientX, event.clientY);
    if (!p || !buttonBits[event.button]) return;
    event.preventDefault();
    stage.focus({ preventScroll: true });
    state.pos = p;
    pointer('down', event.button, modifiers(event), event.detail);
  });
  window.addEventListener('mousemove', (event) => {
    if (isVirtualControlMouseEvent(event)) { event.stopImmediatePropagation(); return; }
    updateHudAvoidance(event.clientX, event.clientY);
    reconcileButtons(event);
    if (!state.buttons && !stage.contains(event.target)) return;
    const p = pointAt(event.clientX, event.clientY, Boolean(state.buttons));
    if (!p) return;
    state.pos = p;
    pointer('move', 0, modifiers(event));
  });
  document.addEventListener('mouseleave', () => clearHudAvoidance());
  window.addEventListener('mouseup', (event) => {
    if (isVirtualControlMouseEvent(event)) { event.preventDefault(); event.stopImmediatePropagation(); return; }
    const bit = buttonBits[event.button];
    if (!bit || !(state.buttons & bit)) {
      if ((event.button === 3 || event.button === 4) && (event.target === stage || stage.contains(event.target))) {
        event.preventDefault();
      }
      return;
    }
    event.preventDefault();
    state.pos = pointAt(event.clientX, event.clientY, true) || state.pos;
    pointer('up', event.button, modifiers(event), event.detail);
  });
  stage.addEventListener('auxclick', (event) => {
    if (event.button === 3 || event.button === 4) event.preventDefault();
  });
  stage.addEventListener('contextmenu', (event) => event.preventDefault());
  let pinch, pinchTimer;
  function changePinch(point, amount) {
    if (!pinch) send({ type: 'magnify', phase: 'begin', ...point, amount: 0 });
    pinch = point;
    if (amount && Number.isFinite(amount)) send({ type: 'magnify', phase: 'change', ...point, amount });
  }
  function endPinch() {
    if (pinch) send({ type: 'magnify', phase: 'end', ...pinch, amount: 0 });
    pinch = null;
    clearTimeout(pinchTimer);
  }

  // Convert cumulative gesture scale to incremental delta.
  let scale = 1;
  stage.addEventListener('gesturestart', (event) => {
    event.preventDefault();
    if (isTouchGestureActive()) return;
    const point = pointAt(event.clientX, event.clientY);
    if (!point) return;
    scale = 1;
    changePinch(point, 0);
  });
  stage.addEventListener('gesturechange', (event) => {
    event.preventDefault();
    if (isTouchGestureActive() || !pinch) return;
    changePinch(pointAt(event.clientX, event.clientY, true) || pinch, event.scale / scale - 1);
    scale = event.scale;
  });
  stage.addEventListener('gestureend', (event) => {
    event.preventDefault();
    if (!pinch) return;
    endPinch();
  });

  stage.addEventListener(
    'wheel',
    (event) => {
      if (event.defaultPrevented) return;
      if (event.ctrlKey) event.preventDefault();
      const p = pointAt(event.clientX, event.clientY);
      if (!p) return;
      event.preventDefault();
      const unit = event.deltaMode === 1 ? 16 : event.deltaMode === 2 ? stage.clientHeight : 1;
      const isPinchWheel =
        event.ctrlKey &&
        !event.deltaMode &&
        !hasPhysicalControl() &&
        !(event.altKey && held.has('AltRight'));
      if (isPinchWheel) {
        const rawExp = (-event.deltaY * unit) / 100;
        const exp = Number.isFinite(rawExp) ? Math.max(-4, Math.min(4, rawExp)) : 0;
        changePinch(p, Math.expm1(exp));
        clearTimeout(pinchTimer);
        pinchTimer = setTimeout(endPinch, 120);
        return;
      }
      if (pinch) endPinch();
      send({
        type: 'wheel',
        ...p,
        dx: event.deltaX * unit,
        dy: event.deltaY * unit,
        modifiers: modifiers(event),
      });
    },
    { passive: false },
  );

  function hardwareKey(event) {
    if (macroCapture || (event.type === 'keyup' && suppressedCaptureUps.has(rawKeyCode(event)))) {
      captureKey(event);
      return;
    }
    const down = event.type === 'keydown';
    if (down) flushedBackquote = false;
    const code = keyResolver.resolveEvent(event, (prev) => {
      if (held.delete(prev)) {
        const prevWire = physicalToWire.get(prev) || prev;
        physicalToWire.delete(prev);
        key('up', prevWire, eventModifiers(event), false);
      }
    });
    if (!code) return;
    const physicalNow = performance.now();
    if (down && !event.repeat) {
      physicalDownAt.set(code, physicalNow);
      physicalRepeatAt.delete(code);
    } else if (down && event.repeat) {
      const startedAt = physicalDownAt.get(code);
      const previousRepeatAt = physicalRepeatAt.get(code);
      if (startedAt !== undefined) {
        if (previousRepeatAt === undefined) {
          virtualRepeatDelayMs = Math.max(200, Math.min(1800, physicalNow - startedAt));
        } else {
          const interval = physicalNow - previousRepeatAt;
          if (interval >= 20 && interval <= 250) {
            virtualRepeatIntervalMs = Math.max(20, Math.min(250, virtualRepeatIntervalMs * 0.65 + interval * 0.35));
          }
        }
        physicalRepeatAt.set(code, physicalNow);
      }
    } else {
      physicalDownAt.delete(code);
      physicalRepeatAt.delete(code);
    }
    const matchingMacros = macroMappings().filter((mapping) => mapping.enabled && mapping.trigger === code);
    const physicalCode = rawKeyCode(event);
    const activeMacroTrigger = [...macroRuntime.values()].some((state) => state.trigger === code || state.trigger === physicalCode);
    if (matchingMacros.length || activeMacroTrigger) {
      event.preventDefault();
      if (down) {
        matchingMacros.forEach((mapping) => runMacro(mapping, { repeatWhileHeld: true }));
      } else {
        for (const state of macroRuntime.values()) {
          if (state.trigger === code || state.trigger === physicalCode) {
            state.held = false;
          }
        }
      }
      return;
    }
    const rawMods = rawEventModifiers(event);
    const wasLocked = capsLockActive;
    capsLockActive = Boolean(rawMods & 16);
    if (!code) return;
    let mods = swapEnabled() ? swapModBits(rawMods) : rawMods;
    const deadline = capsLockTapDeadline;
    capsLockTapDeadline = 0;
    if (code === 'CapsLock' && !event.repeat && getHost?.()?.platform === 'macos') {
      const canTap = wasLocked === false || (wasLocked === null && rawMods === 16);
      if (down && canTap && !(rawMods & 15)) capsLockTapDeadline = event.timeStamp + 500;
      else if (!down && !rawMods && event.timeStamp < deadline) mods |= capsLockTap;
    }
    if (down && getHost?.()?.platform === 'windows' &&
        (mods & 2) && (mods & 4) && !(mods & 8) &&
        (code === 'End' || code === 'Delete')) {
      event.preventDefault();
      if (!event.repeat) sendSas();
      return;
    }
    const isMod = Boolean(modifierBits[code]);
    if (down && isAppleClient) {
      if (!isMod && !event.repeat && metaChordKeys.size) flushMetaChordKeys(mods);
      if (!isMod && !held.has(code) && (event.metaKey || hasPhysicalMeta())) {
        metaChordKeys.add(code);
      }
    }
    const clipAction = down && !event.repeat ? isClipboardShortcut(code, rawMods) : null;
    if (clipAction === 'paste' && onBeforePaste) {
      const isNativePaste = isMacClient
        ? (event.metaKey && !event.ctrlKey && !event.shiftKey)
        : (event.ctrlKey && !event.metaKey);
      held.add(code);
      clearPendingPaste();
      if (!isNativePaste) {
        event.preventDefault();
        paste(
          () => emitKey('down', 'KeyV', mods, false),
          undefined,
          () => { held.delete('KeyV'); metaChordKeys.delete('KeyV'); },
        );
        return;
      }
      let resolvePaste;
      const payloadPromise = new Promise((resolve) => { resolvePaste = resolve; });
      const entry = {
        resolve(payload) {
          if (pendingPaste === entry) pendingPaste = null;
          clearTimeout(entry.timer);
          restoreFromPasteCatcher();
          resolvePaste(payload);
        },
        timer: setTimeout(() => entry.resolve(undefined), 80),
      };
      pendingPaste = entry;
      if (pasteCatcher && document.activeElement === stage) {
        capturingPaste = true;
        pasteCatcher.focus({ preventScroll: true });
      }
      paste(
        () => emitKey('down', 'KeyV', mods, false),
        payloadPromise,
        () => { held.delete('KeyV'); metaChordKeys.delete('KeyV'); },
      );
      return;
    }
    if (clipAction === 'copy' && onRemoteClipboardAction) {
      enqueue(() => onRemoteClipboardAction());
    }
    event.preventDefault();
    let wireCode;
    if (down) {
      if (code === 'Backquote') flushedBackquote = false;
      held.add(code);
      wireCode = mapWireCode(code);
      if (wireCode !== code) physicalToWire.set(code, wireCode);
    } else {
      if (code === 'Backquote' && flushedBackquote) {
        flushedBackquote = false;
        return;
      }
      const wasHeld = held.delete(code);
      wireCode = physicalToWire.get(code) || code;
      physicalToWire.delete(code);
      if (metaChordKeys.size) {
        if (isMetaCode(code)) {
          if (!hasPhysicalMeta()) flushMetaChordKeys(mods);
        } else {
          metaChordKeys.delete(code);
        }
      }
      if (latched.delete(code)) onModifiersChange?.();
      if (!wasHeld && isZenkakuHankaku(event.key)) key('down', wireCode, mods, false);
    }
    key(down ? 'down' : 'up', wireCode, mods, event.repeat);
  }
  const connectionEl = document.getElementById?.('connection') || null;
  const panelEl = document.getElementById?.('panel') || null;
  const isUnclaimedFocus = (node) =>
    !node || node === window || node === document ||
    node === document.body || node === document.documentElement;
  function fallbackHardwareKey(event) {
    if (event.defaultPrevented || !keyResolver.hasResolvedKey(event)) return;
    if (!isUnclaimedFocus(document.activeElement) || !isUnclaimedFocus(event.target)) return;
    if (connectionEl && !connectionEl.hidden) return;
    if (panelEl?.open) return;
    if (event.type === 'keydown') {
      if (isAndroidTouch) focusInputProxy();
      else stage.focus?.({ preventScroll: true });
    }
    hardwareKey(event);
  }
  stage.addEventListener('keydown', hardwareKey);
  stage.addEventListener('keyup', hardwareKey);
  window.addEventListener('keydown', fallbackHardwareKey);
  window.addEventListener('keyup', fallbackHardwareKey);
  window.addEventListener('paste', (event) => {
    if (!onBeforePaste || !pendingPaste) return;
    const active = document.activeElement;
    if (active !== stage && !stage.contains(active) && !(isAndroidTouch && active === softKeyboard)) return;
    event.preventDefault();
    pendingPaste.resolve(extractClipboardData(event.clipboardData));
  });

  const {
    renderCursor,
    updateHudAvoidance,
    clearHudAvoidance,
    moveMouse,
    flushPendingTap,
    cancelGesture,
    cancelSoftKeyboard,
    resetSoftKeyboardBuffer,
    isTouchGestureActive,
    openSoftKeyboard,
    closeSoftKeyboard,
    isSoftKeyboardOpen,
    focusInputProxy,
    isAndroidProxy,
    setOnSoftKeyboardStateChange,
  } = installTouchInput({
    stage,
    zoom,
    touchViewer,
    touchCursor,
    softKeyboard,
    isVirtualControlActive,
    mode,
    state,
    modifiers,
    pointAt,
    pointer,
    commitTap,
    send,
    transmit,
    emitKey,
    enqueue,
    paste,
    keyTap,
    clearLatched,
    consumeLatched,
    releaseLatchedCodes,
    onBeforePaste,
    onRemoteClipboardAction,
    onHardwareKey: hardwareKey,
    onProxyBlur: () => releaseAll(),
    isCapturingPaste: () => capturingPaste,
  });
  flushPendingTapRef = flushPendingTap;

  function releaseAll(emitWire = true) {
    for (const state of macroRuntime.values()) { state.held = false; state.cancelled = true; }
    macroRuntime.clear();
    macroCapture = null;
    suppressedCaptureUps.clear();
    capsLockActive = null;
    capsLockTapDeadline = 0;
    cancelPending?.();
    rawTransmit.cancelPending?.();
    cancelSoftKeyboard();
    inputGeneration++;
    for (const ctrl of activePasteControllers) {
      try { ctrl.abort('release'); } catch {}
    }
    activePasteControllers.clear();
    clearPendingPaste();
    pendingInput = null;
    queuedMove = null;
    queuedTaps.length = 0;
    endPinch();
    const hadLatched = latched.size > 0;
    if (emitWire) {
      for (const code of [...wireHeld]) emitKey('up', code, 0);
    }
    held.clear();
    wireHeld.clear();
    virtualHeld.clear();
    for (const listener of virtualKeyReleaseListeners) {
      try { listener(); } catch {}
    }
    keyResolver.clear();
    physicalToWire.clear();
    metaChordKeys.clear();
    flushedBackquote = false;
    latched.clear();
    pendingModReleases.clear();
    if (hadLatched) onModifiersChange?.();
    if (emitWire) {
      const buttonsToRelease = wireButtons | state.buttons;
      for (let button = 0; button < buttonBits.length; button++)
        if (buttonsToRelease & buttonBits[button]) pointer('up', button);
    }
    state.buttons = 0;
    wireButtons = 0;
    cancelGesture();
  }
  function sendSas() {
    releaseAll();
    return transmit({ type: 'sas' });
  }
  setReliableChannelCloseHandler(() => releaseAll(false));
  // Release device state on deactivation.
  window.addEventListener('blur', () => releaseAll());
  window.addEventListener('focus', () => { capsLockActive = null; });
  stage.addEventListener('blur', (event) => {
    const target = event?.relatedTarget || document.activeElement;
    if (capturingPaste || (isAndroidTouch && (target === softKeyboard || target === stage || stage.contains?.(target)))) return;
    flushPendingTap();
    const surviving = queuedTaps.splice(0);
    releaseAll();
    for (const { tap, emitTap } of surviving) emitTap(tap, true);
  });
  document.addEventListener('visibilitychange', () => {
    if (document.hidden) releaseAll();
  });
  return {
    releaseAll,
    sendSas,
    openSoftKeyboard,
    closeSoftKeyboard,
    isSoftKeyboardOpen,
    isAndroidProxy,
    setOnSoftKeyboardStateChange,
    getAnchorClientY() {
      const { frame } = zoom;
      if (!frame) return null;
      const anchorY = lastClick.button >= 0 ? lastClick.y : state.pos.y;
      return frame.top + anchorY * frame.height;
    },
    keyTap,
    setVirtualControlPointerActive(active) {
      virtualControlPointerActive = Boolean(active);
      if (virtualControlPointerActive) {
        cancelGesture();
        endPinch();
      }
      if (!virtualControlPointerActive) virtualControlMouseSuppressionUntil = performance.now() + 300;
    },
    virtualKeyDown(code) {
      if (!code || virtualHeld.has(code)) return false;
      virtualHeld.add(code);
      return key('down', code, 0, false, true);
    },
    virtualKeyUp(code) {
      if (!virtualHeld.has(code)) return false;
      virtualHeld.delete(code);
      return key('up', code, 0, false, true);
    },
    virtualKeyRepeat(code) {
      if (!code || !virtualHeld.has(code)) return false;
      return key('down', code, 0, true, true);
    },
    onVirtualKeysReleased(listener) {
      if (typeof listener !== 'function') return () => {};
      virtualKeyReleaseListeners.add(listener);
      return () => virtualKeyReleaseListeners.delete(listener);
    },
    getVirtualRepeatTiming() {
      return { delayMs: Math.round(virtualRepeatDelayMs), intervalMs: Math.round(virtualRepeatIntervalMs) };
    },
    startMacroMapping(id) {
      const mapping = macroMappings().find((item) => item.id === id && item.enabled && item.trigger && item.actions.length);
      if (!mapping) return false;
      runMacro(mapping, { repeatWhileHeld: true });
      return true;
    },
    stopMacroMapping(id) {
      const state = macroRuntime.get(id);
      if (!state) return false;
      state.held = false;
      return true;
    },
    startMacroCapture,
    finishMacroCapture,
    cancelMacroCapture,
    keyTap(code, shift = false) {
      resetSoftKeyboardBuffer();
      keyTap(code, shift);
    },
    keyCombo(modCode, keyCode) {
      resetSoftKeyboardBuffer();
      const bit = modifierBits[modCode] || 0;
      const consumed = consumeLatched();
      const combo = () => {
        const pressed = !wireHeld.has(modCode);
        if (pressed) emitKey('down', modCode, 0);
        emitKey('down', keyCode, 0);
        emitKey('up', keyCode, 0);
        if (pressed) emitKey('up', modCode, 0);
        if (consumed.length) releaseLatchedCodes(consumed, emitKey);
      };
      if (onBeforePaste && keyCode === 'KeyV' && (bit === 2 || bit === 8)) {
        paste(combo, undefined, () => {
          if (consumed.length) releaseLatchedCodes(consumed, emitKey);
        });
      }
      else if (onRemoteClipboardAction && (keyCode === 'KeyC' || keyCode === 'KeyX') && (bit === 2 || bit === 8)) {
        enqueue(() => {
          onRemoteClipboardAction();
          combo();
        });
      } else enqueue(combo);
    },
    toggleModifier,
    clearLatched,
    hasModifier: (code) => latched.has(code),
    set onModifiersChange(fn) {
      onModifiersChange = fn;
    },
    showCursor() {
      if (zoom.frame) {
        moveMouse(0, 0);
        pointer('move', 0, modifiers());
      } else {
        renderCursor();
      }
    },
    syncCursor() {
      renderCursor();
    },
    flushPendingTap,
    mouseButtonDown(button) {
      if (!zoom.frame || !buttonBits[button]) return;
      moveMouse(0, 0);
      if (!(state.buttons & buttonBits[button])) pointer('down', button, modifiers());
    },
    mouseButtonUp(button) {
      if (state.buttons & buttonBits[button]) pointer('up', button, modifiers());
    },
    dragMouse(dx, dy) {
      if (!zoom.frame) return;
      moveMouse(dx, dy);
      pointer('move', 0, modifiers());
    },
    scroll(dx, dy) {
      if (!zoom.frame) return;
      send({ type: 'wheel', ...state.pos, dx, dy, modifiers: modifiers() });
    },
  };
}
