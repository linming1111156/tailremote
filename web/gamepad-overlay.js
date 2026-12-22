import { onLanguageChange, t } from './i18n.js';
import { el, segmentedField } from './panel-stream.js';

const DEFAULT_GAMEPAD = {
  enabled: false,
  joystick: { x: 0.06, y: 0.4, size: 0.68 },
  bindings: { up: 'KeyW', down: 'KeyS', left: 'KeyA', right: 'KeyD' },
  buttons: [
    { id: 'space', code: 'Space', label: 'SPACE', x: 0.79, y: 0.7, w: 0.17, h: 0.08, pill: true },
    { id: 'key-e', code: 'KeyE', label: 'E', x: 0.87, y: 0.5, w: 0.08, h: 0.08, pill: false },
    { id: 'shift', code: 'ShiftLeft', label: 'SHIFT', x: 0.7, y: 0.5, w: 0.17, h: 0.08, pill: true },
  ],
};

const MODIFIERS = new Set(['ShiftLeft', 'ShiftRight', 'ControlLeft', 'ControlRight', 'AltLeft', 'AltRight', 'MetaLeft', 'MetaRight']);
const clamp = (value, min, max) => Math.max(min, Math.min(max, value));

function defaultSettings() {
  return {
    ...DEFAULT_GAMEPAD,
    joystick: { ...DEFAULT_GAMEPAD.joystick },
    bindings: { ...DEFAULT_GAMEPAD.bindings },
    buttons: DEFAULT_GAMEPAD.buttons.map((button) => ({ ...button })),
  };
}

function cleanCode(code) {
  return typeof code === 'string' && /^[A-Za-z][A-Za-z0-9]*$/.test(code) ? code : '';
}

function parseKey(value) {
  const raw = String(value || '').trim();
  const upper = raw.toUpperCase();
  if (upper === 'SPACE' || raw === ' ') return { code: 'Space', label: 'SPACE' };
  if (upper === 'SHIFT') return { code: 'ShiftLeft', label: 'SHIFT' };
  if (upper === 'CTRL' || upper === 'CONTROL') return { code: 'ControlLeft', label: 'CTRL' };
  if (upper === 'ALT') return { code: 'AltLeft', label: 'ALT' };
  if (upper === 'ENTER' || upper === 'RETURN') return { code: 'Enter', label: 'ENTER' };
  if (upper === 'TAB') return { code: 'Tab', label: 'TAB' };
  if (upper === 'ESC' || upper === 'ESCAPE') return { code: 'Escape', label: 'ESC' };
  const arrows = { UP: ['ArrowUp', '↑'], DOWN: ['ArrowDown', '↓'], LEFT: ['ArrowLeft', '←'], RIGHT: ['ArrowRight', '→'] };
  if (arrows[upper]) return { code: arrows[upper][0], label: arrows[upper][1] };
  if (/^[A-Z]$/.test(upper)) return { code: `Key${upper}`, label: upper };
  if (/^[0-9]$/.test(raw)) return { code: `Digit${raw}`, label: raw };
  if (/^F([1-9]|1[0-2])$/i.test(raw)) return { code: raw.toUpperCase(), label: raw.toUpperCase() };
  return null;
}

function displayCode(code) {
  const known = {
    Space: 'SPACE', ShiftLeft: 'SHIFT', ShiftRight: 'SHIFT', ControlLeft: 'CTRL', ControlRight: 'CTRL',
    AltLeft: 'ALT', AltRight: 'ALT', MetaLeft: 'CMD', MetaRight: 'CMD', Enter: 'ENTER', Tab: 'TAB',
    ArrowUp: '↑', ArrowDown: '↓', ArrowLeft: '←', ArrowRight: '→', Escape: 'ESC',
  };
  return known[code] || code.replace(/^Key/, '').replace(/^Digit/, '');
}

export function installGamepadOverlay({ stage, input, getPrefs, save }) {
  const overlay = document.getElementById('gamepadOverlay');
  const joystick = document.getElementById('virtualJoystick');
  const knob = joystick.querySelector('.gamepadKnob');
  const resizeHandle = joystick.querySelector('.gamepadResize');
  const buttonLayer = document.getElementById('gamepadButtons');
  const toggle = document.getElementById('gamepadButton');
  const sources = new Map();
  const activeCodes = new Set();
  const pointers = new Map();
  const sequenceStates = new Map();
  const repeatTimers = new Map();
  let config;
  let editMode = false;

  // iPad Safari also emits legacy touch events for Pointer Events. Keep those
  // touches inside the overlay so input-touch.js cannot interpret joystick
  // movement as remote mouse movement.
  for (const type of ['touchstart', 'touchmove', 'touchend', 'touchcancel']) {
    overlay.addEventListener(type, (event) => {
      if (event.cancelable) event.preventDefault();
      event.stopPropagation();
    }, { capture: true, passive: false });
  }

  function settings() {
    const prefs = getPrefs();
    if (!prefs) return null;
    const saved = prefs.gamepad;
    if (!saved || typeof saved !== 'object' || Array.isArray(saved)) prefs.gamepad = defaultSettings();
    config = prefs.gamepad;
    config.joystick = { ...DEFAULT_GAMEPAD.joystick, ...(config.joystick || {}) };
    config.joystick.x = clamp(Number(config.joystick.x) || 0, 0, 1);
    config.joystick.y = clamp(Number(config.joystick.y) || 0, 0, 1);
    config.joystick.size = clamp(Number(config.joystick.size) || DEFAULT_GAMEPAD.joystick.size, 0.25, 1);
    config.bindings = { ...DEFAULT_GAMEPAD.bindings, ...(config.bindings || {}) };
    for (const direction of Object.keys(DEFAULT_GAMEPAD.bindings)) {
      if (!cleanCode(config.bindings[direction])) config.bindings[direction] = DEFAULT_GAMEPAD.bindings[direction];
    }
    config.buttons = Array.isArray(config.buttons) ? config.buttons : defaultSettings().buttons;
    config.buttons = config.buttons.filter((button) => button && (cleanCode(button.code) || (button.mode === 'macro' && typeof button.macroId === 'string')) && typeof button.id === 'string').map((button) => ({
      ...button,
      mode: button.mode === 'macro' && typeof button.macroId === 'string' ? 'macro' : button.mode === 'sequence' && Array.isArray(button.codes) && button.codes.length ? 'sequence' : 'key',
      codes: button.mode === 'sequence' && Array.isArray(button.codes) ? button.codes.filter(cleanCode).slice(0, 12) : button.mode === 'macro' ? [] : [button.code],
    }));
    return config;
  }

  function stopRepeat(code) {
    const state = repeatTimers.get(code);
    if (!state) return;
    clearTimeout(state.delayTimer);
    if (state.intervalTimer) clearInterval(state.intervalTimer);
    repeatTimers.delete(code);
  }

  function startRepeat(code) {
    if (repeatTimers.has(code)) return;
    const timing = input.getVirtualRepeatTiming?.() || { delayMs: 500, intervalMs: 33 };
    const state = { delayTimer: 0, intervalTimer: 0 };
    state.delayTimer = setTimeout(() => {
      if (!activeCodes.has(code)) { stopRepeat(code); return; }
      input.virtualKeyRepeat?.(code);
      state.intervalTimer = setInterval(() => {
        if (activeCodes.has(code)) input.virtualKeyRepeat?.(code);
        else stopRepeat(code);
      }, Math.max(20, Math.min(250, Number(timing.intervalMs) || 33)));
    }, Math.max(200, Math.min(1800, Number(timing.delayMs) || 500)));
    repeatTimers.set(code, state);
  }

  function setSource(id, codes) {
    if (codes?.length) sources.set(id, new Set(codes));
    else sources.delete(id);
    const next = new Set();
    for (const values of sources.values()) for (const code of values) next.add(code);
    const sends = [];
    for (const code of activeCodes) if (!next.has(code)) {
      stopRepeat(code);
      sends.push(input.virtualKeyUp(code));
    }
    for (const code of next) if (!activeCodes.has(code)) {
      sends.push(input.virtualKeyDown(code));
      startRepeat(code);
    }
    activeCodes.clear();
    for (const code of next) activeCodes.add(code);
    return Promise.all(sends.map((send) => Promise.resolve(send)));
  }

  function releaseAll() {
    input.setVirtualControlPointerActive?.(false);
    for (const pointer of pointers.values()) if (pointer.mode === 'macro-button') input.stopMacroMapping?.(pointer.macroId);
    for (const state of sequenceStates.values()) { state.held = false; state.cancelled = true; }
    sequenceStates.clear();
    sources.clear();
    for (const code of activeCodes) {
      stopRepeat(code);
      input.virtualKeyUp(code);
    }
    activeCodes.clear();
    pointers.clear();
    joystick.classList.remove('active');
    knob.style.left = '50%';
    knob.style.top = '50%';
    buttonLayer.querySelectorAll('.gamepadKey.active').forEach((node) => node.classList.remove('active'));
  }

  function stageSize() {
    return { width: stage.clientWidth || 1, height: stage.clientHeight || 1 };
  }

  function applyLayout() {
    const value = settings();
    if (!value) return;
    const { width, height } = stageSize();
    const size = Math.max(120, Math.min(Math.min(width, height) * value.joystick.size, Math.min(width, height) - 8));
    const left = clamp(value.joystick.x * width, 0, Math.max(0, width - size));
    const top = clamp(value.joystick.y * height, 0, Math.max(0, height - size));
    joystick.style.left = `${left}px`;
    joystick.style.top = `${top}px`;
    joystick.style.width = `${size}px`;
    joystick.style.height = `${size}px`;
    value.joystick.x = left / width;
    value.joystick.y = top / height;
    buttonLayer.replaceChildren();
    for (const button of value.buttons) buttonLayer.append(createButton(button));
    overlay.hidden = !value.enabled;
    toggle.setAttribute('aria-pressed', String(Boolean(value.enabled)));
    toggle.title = t(value.enabled ? 'gamepad.disable' : 'gamepad.toggle');
    toggle.setAttribute('aria-label', toggle.title);
    setEditMode(editMode, false);
  }

  function persist() {
    save();
  }

  function updateStick(event) {
    const value = settings();
    if (!value) return;
    const rect = joystick.getBoundingClientRect();
    const dx = event.clientX - (rect.left + rect.width / 2);
    const dy = event.clientY - (rect.top + rect.height / 2);
    const limit = rect.width * 0.275;
    const length = Math.hypot(dx, dy) || 1;
    const scale = Math.min(1, limit / length);
    const x = dx * scale;
    const y = dy * scale;
    knob.style.left = `${50 + x / rect.width * 100}%`;
    knob.style.top = `${50 + y / rect.height * 100}%`;
    const threshold = limit * 0.22;
    const keys = [];
    if (x < -threshold) keys.push(value.bindings.left);
    if (x > threshold) keys.push(value.bindings.right);
    if (y < -threshold) keys.push(value.bindings.up);
    if (y > threshold) keys.push(value.bindings.down);
    setSource('joystick', keys);
  }

  function startSequence(id, button, codes) {
    if (sequenceStates.has(id)) return;
    const state = { held: true, cancelled: false };
    sequenceStates.set(id, state);
    const prefs = getPrefs();
    const minDelay = clamp(Number(prefs?.macro?.jitterMinMs ?? 20) || 0, 0, 5000);
    const maxDelay = clamp(Number(prefs?.macro?.jitterMaxMs ?? 80) || minDelay, minDelay, 5000);
    const wait = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
    (async () => {
      try {
        do {
          for (let index = 0; index < codes.length; index++) {
            if (state.cancelled) break;
            await setSource(id, [codes[index]]);
            await wait(35);
            await setSource(id, []);
            if (index + 1 < codes.length && !state.cancelled) {
              const jitter = minDelay + Math.random() * (maxDelay - minDelay);
              await wait(Math.max(0, 100 + (Math.random() < 0.5 ? -jitter : jitter)));
            }
          }
        } while (state.held && !state.cancelled);
      } finally {
        setSource(id, []);
        button.classList.remove('active');
        if (sequenceStates.get(id) === state) sequenceStates.delete(id);
      }
    })();
  }

  function beginPointer(event, mode, node, extra = {}) {
    node.setPointerCapture(event.pointerId);
    pointers.set(event.pointerId, { mode, node, startX: event.clientX, startY: event.clientY, ...extra });
    input.setVirtualControlPointerActive?.(true);
  }

  joystick.addEventListener('pointerdown', (event) => {
    if (settings()?.enabled !== true || editMode || event.target.closest('.gamepadResize')) return;
    event.preventDefault();
    event.stopPropagation();
    beginPointer(event, 'joystick', joystick);
    joystick.classList.add('active');
    updateStick(event);
  });

  resizeHandle.addEventListener('pointerdown', (event) => {
    event.preventDefault();
    event.stopPropagation();
    const value = settings();
    if (!value?.enabled || !editMode) return;
    const rect = joystick.getBoundingClientRect();
    beginPointer(event, 'resize-joystick', resizeHandle, { size: rect.width });
  });

  function addHandle(button, className, label, svg, onDown, onClick) {
    const node = document.createElement('button');
    node.type = 'button';
    node.className = className;
    node.setAttribute('aria-label', label);
    node.title = label;
    node.innerHTML = svg;
    node.addEventListener('pointerdown', (event) => {
      event.preventDefault();
      event.stopPropagation();
      onDown(event);
    });
    node.addEventListener('click', (event) => {
      event.preventDefault();
      event.stopPropagation();
      onClick?.();
    });
    button.append(node);
    return node;
  }

  function createButton(buttonConfig) {
    const { width, height } = stageSize();
    const minWidth = 44 / width;
    const maxWidth = Math.min(0.5, 260 / width);
    const minHeight = 44 / height;
    const maxHeight = Math.min(0.25, 180 / height);
    const node = document.createElement('div');
    node.className = 'gamepadKey';
    node.dataset.id = buttonConfig.id;
    node.setAttribute('role', 'button');
    node.tabIndex = 0;
    node.setAttribute('aria-label', `${buttonConfig.label}: ${displayCode(buttonConfig.code)}`);
    node.style.left = `${clamp(Number(buttonConfig.x) || 0, 0, 1) * 100}%`;
    node.style.top = `${clamp(Number(buttonConfig.y) || 0, 0, 1) * 100}%`;
    node.style.width = `${clamp(Number(buttonConfig.w) || 0.09, minWidth, maxWidth) * 100}%`;
    node.style.height = `${clamp(Number(buttonConfig.h) || 0.08, minHeight, maxHeight) * 100}%`;
    if (buttonConfig.pill) node.classList.add('pill');
    const label = document.createElement('span');
    label.className = 'gamepadKeyLabel';
    label.textContent = buttonConfig.label || displayCode(buttonConfig.code);
    node.append(label);

    addHandle(node, 'gamepadDelete', t('gamepad.deleteButton'), '<svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" aria-hidden="true"><path d="m4 4 8 8M12 4l-8 8"/></svg>', () => {}, () => removeButton(buttonConfig.id));
    addHandle(node, 'gamepadKeyResize', t('gamepad.resizeButton'), '<svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.5" stroke-linecap="round" aria-hidden="true"><path d="M5 12 12 5M8 12h4V8M4 9v3h3"/></svg>', (event) => {
      if (!editMode) return;
      const rect = node.getBoundingClientRect();
      beginPointer(event, 'resize-button', node, { width: rect.width, height: rect.height });
    });

    node.addEventListener('pointerdown', (event) => {
      const value = settings();
      if (!value?.enabled || event.target.closest('.gamepadDelete, .gamepadResize, .gamepadKeyResize')) return;
      event.preventDefault();
      event.stopPropagation();
      if (editMode) {
        const rect = node.getBoundingClientRect();
        beginPointer(event, 'move-button', node, { offsetX: event.clientX - rect.left, offsetY: event.clientY - rect.top });
      } else {
        const pointerMode = buttonConfig.mode === 'macro' ? 'macro-button' : 'button';
        beginPointer(event, pointerMode, node, { macroId: buttonConfig.macroId });
        node.classList.add('active');
        if (buttonConfig.mode === 'sequence' && Array.isArray(buttonConfig.codes) && buttonConfig.codes.length) {
          startSequence(buttonConfig.id, node, buttonConfig.codes);
        } else if (buttonConfig.mode === 'macro') {
          if (!input.startMacroMapping?.(buttonConfig.macroId)) node.classList.remove('active');
        } else {
          setSource(buttonConfig.id, [buttonConfig.code]);
        }
      }
    });
    return node;
  }

  function removeButton(id) {
    const value = settings();
    if (!value) return;
    const sequence = sequenceStates.get(id);
    if (sequence) { sequence.held = false; sequence.cancelled = true; sequenceStates.delete(id); }
    setSource(id, []);
    value.buttons = value.buttons.filter((button) => button.id !== id);
    persist();
    applyLayout();
  }

  function moveJoystick(state, event) {
    const { width, height } = stageSize();
    const rect = joystick.getBoundingClientRect();
    const left = clamp(event.clientX - state.offsetX, 0, width - rect.width);
    const top = clamp(event.clientY - state.offsetY, 0, height - rect.height);
    joystick.style.left = `${left}px`;
    joystick.style.top = `${top}px`;
    const value = settings();
    value.joystick.x = left / width;
    value.joystick.y = top / height;
  }

  joystick.addEventListener('pointerdown', (event) => {
    const value = settings();
    if (!value?.enabled || !editMode || event.target.closest('.gamepadResize')) return;
    event.preventDefault();
    event.stopPropagation();
    const rect = joystick.getBoundingClientRect();
    beginPointer(event, 'move-joystick', joystick, { offsetX: event.clientX - rect.left, offsetY: event.clientY - rect.top });
  });

  window.addEventListener('pointermove', (event) => {
    const state = pointers.get(event.pointerId);
    if (!state) return;
    event.preventDefault();
    const value = settings();
    if (!value) return;
    if (state.mode === 'joystick') updateStick(event);
    if (state.mode === 'move-joystick') moveJoystick(state, event);
    if (state.mode === 'resize-joystick') {
      const { width, height } = stageSize();
      const rect = joystick.getBoundingClientRect();
      const stageRect = stage.getBoundingClientRect();
      const available = Math.min(width - (rect.left - stageRect.left), height - (rect.top - stageRect.top), Math.min(width, height));
      const size = clamp(state.size + Math.max(event.clientX - state.startX, event.clientY - state.startY), 120, Math.max(120, available));
      joystick.style.width = `${size}px`;
      joystick.style.height = `${size}px`;
      value.joystick.size = size / Math.min(width, height);
    }
    if (state.mode === 'button') return;
    if (state.mode === 'move-button' || state.mode === 'resize-button') {
      const rect = state.node.getBoundingClientRect();
      const { width, height } = stageSize();
      const button = value.buttons.find((item) => item.id === state.node.dataset.id);
      if (!button) return;
      if (state.mode === 'move-button') {
        const left = clamp(event.clientX - state.offsetX, 0, width - rect.width);
        const top = clamp(event.clientY - state.offsetY, 0, height - rect.height);
        state.node.style.left = `${left / width * 100}%`;
        state.node.style.top = `${top / height * 100}%`;
        button.x = left / width;
        button.y = top / height;
      } else {
        const buttonWidth = clamp(state.width + event.clientX - state.startX, 44, Math.min(width * 0.5, 260));
        const buttonHeight = clamp(state.height + event.clientY - state.startY, 44, Math.min(height * 0.25, 180));
        state.node.style.width = `${buttonWidth / width * 100}%`;
        state.node.style.height = `${buttonHeight / height * 100}%`;
        button.w = buttonWidth / width;
        button.h = buttonHeight / height;
      }
    }
  }, { passive: false });

  function finishPointer(event) {
    const state = pointers.get(event.pointerId);
    if (!state) return;
    pointers.delete(event.pointerId);
    if (!pointers.size) input.setVirtualControlPointerActive?.(false);
    const value = settings();
    if (state.mode === 'joystick') {
      joystick.classList.remove('active');
      knob.style.left = '50%';
      knob.style.top = '50%';
      setSource('joystick', []);
    }
    if (state.mode === 'button') {
      state.node.classList.remove('active');
      const sequence = sequenceStates.get(state.node.dataset.id);
      if (sequence) sequence.held = false;
      else setSource(state.node.dataset.id, []);
    }
    if (state.mode === 'macro-button') {
      state.node.classList.remove('active');
      input.stopMacroMapping?.(state.macroId);
    }
    if (value && ['move-joystick', 'resize-joystick', 'move-button', 'resize-button'].includes(state.mode)) persist();
  }

  window.addEventListener('pointerup', finishPointer);
  window.addEventListener('pointercancel', finishPointer);
  window.addEventListener('blur', releaseAll);
  document.addEventListener('visibilitychange', () => { if (document.hidden) releaseAll(); });
  window.addEventListener('resize', () => { releaseAll(); applyLayout(); });

  function setEnabled(enabled) {
    const value = settings();
    if (!value) return;
    value.enabled = Boolean(enabled);
    if (!value.enabled) releaseAll();
    persist();
    applyLayout();
  }

  function setEditMode(enabled, saveChanges = true) {
    if (!settings()) return;
    editMode = Boolean(enabled);
    joystick.classList.toggle('editing', editMode);
    overlay.classList.toggle('editing', editMode);
    buttonLayer.querySelectorAll('.gamepadKey').forEach((node) => node.classList.toggle('editing', editMode));
    if (!editMode) releaseAll();
    if (saveChanges) persist();
  }

  function addButton(binding) {
    const value = settings();
    if (!value || value.buttons.length >= 12) return false;
    const id = `key-${globalThis.crypto?.randomUUID?.() || Date.now().toString(36)}`;
    const index = value.buttons.length;
    const code = binding.code || binding.codes?.[0];
    if (!cleanCode(code)) return false;
    const button = { id, code, codes: binding.codes || [code], macroId: binding.macroId, mode: binding.mode, label: binding.label, x: 0.72 + (index % 3) * 0.07, y: 0.35 + Math.floor(index / 3) * 0.1, w: 0.09, h: 0.08, pill: false };
    value.buttons.push(button);
    persist();
    buttonLayer.append(createButton(button));
    setEditMode(true, false);
    return true;
  }

  function renderSettings(content) {
    const value = settings();
    if (!value) return;
    content.replaceChildren();
    const title = el('div', t('gamepad.title'), 'macroTitle');
    content.append(title, el('p', t('gamepad.description'), 'sub'));
    segmentedField(content, t('gamepad.enabled'), [['off', t('panel.off')], ['on', t('panel.on')]], value.enabled ? 'on' : 'off', (next) => setEnabled(next === 'on'));
    segmentedField(content, t('gamepad.editLayout'), [['off', t('panel.off')], ['on', t('panel.on')]], editMode ? 'on' : 'off', (next) => setEditMode(next === 'on', false));

    const bindings = el('div', null, 'gamepadBindingGrid');
    const bindingFields = {};
    for (const [direction, key] of [['up', 'gamepad.up'], ['down', 'gamepad.down'], ['left', 'gamepad.left'], ['right', 'gamepad.right']]) {
      const label = el('label', t(key), 'gamepadBinding');
      const field = document.createElement('input');
      field.type = 'text'; field.autocomplete = 'off'; field.maxLength = 12; field.value = displayCode(value.bindings[direction]);
      label.append(field); bindings.append(label); bindingFields[direction] = field;
    }
    const apply = el('button', t('gamepad.applyBindings'), 'panelActionBtn');
    apply.type = 'button';
    apply.onclick = () => {
      const next = {};
      for (const direction of Object.keys(bindingFields)) {
        const parsed = parseKey(bindingFields[direction].value);
        if (!parsed) { bindingFields[direction].setCustomValidity(t('gamepad.invalidKey')); bindingFields[direction].reportValidity(); bindingFields[direction].focus(); return; }
        bindingFields[direction].setCustomValidity('');
        next[direction] = parsed.code;
        bindingFields[direction].value = parsed.label;
      }
      Object.assign(value.bindings, next);
      persist();
    };
    Object.values(bindingFields).forEach((field) => field.addEventListener('input', () => field.setCustomValidity('')));
    content.append(bindings, apply);

    const addRow = el('div', null, 'gamepadAddRow');
    const modeSelect = document.createElement('select');
    modeSelect.add(new Option(t('gamepad.singleKey'), 'key'));
    modeSelect.add(new Option(t('gamepad.keySequence'), 'sequence'));
    modeSelect.add(new Option(t('gamepad.hotkey'), 'macro'));
    modeSelect.setAttribute('aria-label', t('gamepad.bindingType'));
    const addInput = document.createElement('input');
    addInput.type = 'text'; addInput.autocomplete = 'off'; addInput.maxLength = 80; addInput.placeholder = t('gamepad.keyPlaceholder');
    addInput.setAttribute('aria-label', t('gamepad.addButton'));
    const hotkeySelect = document.createElement('select');
    hotkeySelect.setAttribute('aria-label', t('gamepad.hotkey'));
    hotkeySelect.hidden = true;
    const hotkeyOptions = () => {
      const macro = getPrefs()?.macro || {};
      if (Array.isArray(macro.mappings)) return macro.mappings.filter((item) => item && item.trigger && Array.isArray(item.actions) && item.actions.length).map((item) => ({
        id: item.id,
        trigger: item.trigger,
        label: `${displayCode(item.trigger)} → ${item.actions.map((action) => displayCode(action.code)).join(' + ')}${item.enabled ? '' : ` · ${t('gamepad.hotkeyOff')}`}`,
        enabled: Boolean(item.enabled),
      }));
      if (macro.trigger && Array.isArray(macro.sequence) && macro.sequence.length) return [{
        id: 'migrated-shortcut', trigger: macro.trigger,
        label: `${displayCode(macro.trigger)} → ${macro.sequence.map(displayCode).join(' + ')}${macro.enabled ? '' : ` · ${t('gamepad.hotkeyOff')}`}`,
        enabled: Boolean(macro.enabled),
      }];
      return [];
    };
    const refreshHotkeyOptions = () => {
      hotkeySelect.replaceChildren(new Option(t('gamepad.selectHotkey'), ''));
      for (const mapping of hotkeyOptions()) {
        const option = new Option(mapping.label, mapping.id);
        option.disabled = !mapping.enabled;
        hotkeySelect.add(option);
      }
      hotkeySelect.disabled = hotkeySelect.options.length <= 1;
      if (hotkeySelect.disabled) hotkeySelect.options[0].textContent = t('gamepad.noHotkeys');
    };
    refreshHotkeyOptions();
    const add = el('button', t('gamepad.addButton'), 'panelActionBtn');
    add.type = 'button';
    add.onclick = () => {
      let binding;
      if (modeSelect.value === 'macro') {
        const mapping = hotkeyOptions().find((item) => item.id === hotkeySelect.value);
        if (!mapping) { hotkeySelect.focus(); return; }
        binding = { mode: 'macro', macroId: mapping.id, code: mapping.trigger, label: displayCode(mapping.trigger) };
      } else if (modeSelect.value === 'sequence') {
        const parts = addInput.value.split(/[+,]/).map((part) => parseKey(part.trim()));
        if (parts.length < 2 || parts.length > 12 || parts.some((part) => !part)) {
          addInput.setCustomValidity(t('gamepad.invalidSequence')); addInput.reportValidity(); addInput.focus(); return;
        }
        binding = { mode: 'sequence', codes: parts.map((part) => part.code), label: parts.map((part) => part.label).join(' + ') };
      } else {
        const parsed = parseKey(addInput.value);
        if (!parsed) { addInput.setCustomValidity(t('gamepad.invalidKey')); addInput.reportValidity(); addInput.focus(); return; }
        binding = { mode: 'key', codes: [parsed.code], label: parsed.label };
      }
      addInput.setCustomValidity('');
      if (addButton(binding)) { addInput.value = ''; hotkeySelect.value = ''; }
    };
    addInput.addEventListener('input', () => addInput.setCustomValidity(''));
    modeSelect.addEventListener('change', () => {
      const isMacro = modeSelect.value === 'macro';
      addInput.hidden = isMacro;
      hotkeySelect.hidden = !isMacro;
      addInput.placeholder = modeSelect.value === 'sequence' ? t('gamepad.sequencePlaceholder') : t('gamepad.keyPlaceholder');
      addInput.value = ''; addInput.setCustomValidity('');
      if (isMacro) refreshHotkeyOptions();
    });
    addRow.append(modeSelect, addInput, hotkeySelect, add);
    content.append(el('p', t('gamepad.addHint'), 'sub'), addRow);
  }

  toggle.addEventListener('click', () => setEnabled(!settings()?.enabled));
  onLanguageChange(() => applyLayout());
  sync();
  function sync() {
    releaseAll();
    editMode = false;
    applyLayout();
  }

  return { releaseAll, renderSettings, setEnabled, setEditMode, sync };
}
