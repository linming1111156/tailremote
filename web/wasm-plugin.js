import { el } from './panel-stream.js';
import { t } from './i18n.js';

const MAX_FILE_BYTES = 16 * 1024 * 1024;
const MAX_FRAME_BYTES = 64 * 1024 * 1024;
const MAX_ACTIONS_PER_SECOND = 30;
const MAX_HELD_KEYS = 8;
const ALLOWED_KEYS = new Set([
  ...Array.from({ length: 26 }, (_, i) => `Key${String.fromCharCode(65 + i)}`),
  ...Array.from({ length: 10 }, (_, i) => `Digit${i}`),
  ...Array.from({ length: 10 }, (_, i) => `Numpad${i}`),
  ...Array.from({ length: 12 }, (_, i) => `F${i + 1}`),
  'Space', 'Enter', 'Escape', 'Tab', 'Backspace', 'ArrowUp', 'ArrowDown', 'ArrowLeft', 'ArrowRight',
  'ShiftLeft', 'ShiftRight', 'ControlLeft', 'ControlRight', 'AltLeft', 'AltRight',
  'MetaLeft', 'MetaRight', 'Home', 'End', 'PageUp', 'PageDown', 'Insert', 'Delete',
]);

export function installWasmPlugin({ video, getCurrent, input }) {
  let wasmBytes = null;
  let loadedFileName = '';
  let worker = null;
  let enabled = false;
  let framePending = false;
  let timer = 0;
  let frameWatchdog = 0;
  let frameCount = 0;
  let lastActionTimes = [];
  const held = new Set();
  input?.onVirtualKeysReleased?.(() => held.clear());
  let statusNode = null;
  let toggleButton = null;
  let fileNameNode = null;

  const setStatus = (message, tone = '') => {
    if (!statusNode) return;
    statusNode.textContent = message;
    statusNode.dataset.tone = tone;
  };

  function releaseKeys() {
    for (const code of held) input?.virtualKeyUp?.(code);
    held.clear();
  }

  function stop(message = t('plugin.loaded')) {
    if (timer) clearInterval(timer);
    timer = 0;
    clearTimeout(frameWatchdog);
    frameWatchdog = 0;
    enabled = false;
    framePending = false;
    worker?.terminate();
    worker = null;
    releaseKeys();
    if (toggleButton) {
      toggleButton.textContent = t('plugin.enable');
      toggleButton.disabled = !wasmBytes;
      toggleButton.setAttribute('aria-pressed', 'false');
    }
    setStatus(message);
  }

  function applyKeyAction(code, down) {
    if (!enabled || !ALLOWED_KEYS.has(code)) return;
    const now = performance.now();
    lastActionTimes = lastActionTimes.filter((time) => now - time < 1000);
    if (down) {
      if (lastActionTimes.length >= MAX_ACTIONS_PER_SECOND || held.has(code) || held.size >= MAX_HELD_KEYS) return;
      if (input?.virtualKeyDown?.(code)) {
        held.add(code);
        lastActionTimes.push(now);
      }
    } else if (held.has(code)) {
      input?.virtualKeyUp?.(code);
      held.delete(code);
      if (lastActionTimes.length < MAX_ACTIONS_PER_SECOND) lastActionTimes.push(now);
    }
  }

  function onWorkerMessage(event) {
    const msg = event.data;
    if (msg?.type === 'ready') {
      clearTimeout(frameWatchdog);
      frameWatchdog = 0;
      enabled = true;
      if (toggleButton) {
        toggleButton.textContent = t('plugin.disable');
        toggleButton.disabled = false;
        toggleButton.setAttribute('aria-pressed', 'true');
      }
      frameCount = 0;
      setStatus(t('plugin.running'), 'active');
      timer = setInterval(sendFrame, 100);
    } else if (msg?.type === 'frame_done') {
      framePending = false;
      clearTimeout(frameWatchdog);
      frameWatchdog = 0;
      frameCount += 1;
      if (frameCount % 10 === 0) setStatus(t('plugin.frames', { count: frameCount }), 'active');
    } else if (msg?.type === 'key') {
      applyKeyAction(msg.code, msg.down);
    } else if (msg?.type === 'log') {
      setStatus(t('plugin.log', { message: String(msg.message || '').slice(0, 120) }));
    } else if (msg?.type === 'error') {
      stop(t('plugin.error', { message: String(msg.message || t('plugin.unknownError')).slice(0, 180) }));
    }
  }

  async function sendFrame() {
    if (!enabled || framePending) return;
    const session = getCurrent?.();
    if (!session || session.pc?.connectionState !== 'connected' || document.visibilityState !== 'visible' ||
        video.readyState < 2 || !video.videoWidth || !video.videoHeight || !video.srcObject) {
      stop(t('plugin.connectionStopped'));
      return;
    }
    const width = video.videoWidth;
    const height = video.videoHeight;
    if (width * height * 4 > MAX_FRAME_BYTES) {
      stop(t('plugin.frameTooLarge'));
      return;
    }
    framePending = true;
    frameWatchdog = setTimeout(() => stop(t('plugin.timeout')), 2000);
    try {
      const bitmap = await createImageBitmap(video);
      if (!enabled || !worker) { bitmap.close(); framePending = false; return; }
      worker.postMessage({ type: 'frame', bitmap, timestamp: Math.round(performance.now()) }, [bitmap]);
    } catch (error) {
      framePending = false;
      clearTimeout(frameWatchdog);
      frameWatchdog = 0;
      stop(t('plugin.frameError', { message: String(error?.message || error).slice(0, 160) }));
    }
  }

  async function start() {
    if (!wasmBytes || enabled || worker) return;
    const session = getCurrent?.();
    if (!session || session.pc?.connectionState !== 'connected' || !video.srcObject) {
      setStatus(t('plugin.needsConnection'), 'error');
      return;
    }
    try {
      worker = new Worker(new URL('./wasm-plugin-worker.js', import.meta.url), { type: 'module' });
      worker.onmessage = onWorkerMessage;
      worker.onerror = (event) => stop(t('plugin.error', { message: event.message || t('plugin.unknownError') }));
      if (toggleButton) toggleButton.disabled = true;
      setStatus(t('plugin.loading'));
      frameWatchdog = setTimeout(() => stop(t('plugin.startTimeout')), 10000);
      worker.postMessage({ type: 'start', bytes: wasmBytes.slice(0) });
    } catch (error) {
      stop(t('plugin.error', { message: error?.message || String(error) }));
    }
  }

  function render(content) {
    const section = el('section', null, 'wasmPluginSection');
    section.append(el('div', t('plugin.title'), 'wasmPluginTitle'));
    section.append(el('p', t('plugin.description'), 'sub'));
    section.append(el('p', t('plugin.localOnly'), 'sub'));
    const file = el('input');
    file.type = 'file';
    file.accept = '.wasm,application/wasm';
    file.className = 'wasmPluginFile';
    file.setAttribute('aria-label', t('plugin.chooseFile'));
    fileNameNode = el('div', loadedFileName || t('plugin.noFile'), 'wasmPluginFileName');
    statusNode = el('div', enabled ? t('plugin.running') : wasmBytes ? t('plugin.loaded') : t('plugin.notLoaded'), 'wasmPluginStatus');
    const controls = el('div', null, 'wasmPluginActions');
    const loadButton = el('button', t('plugin.load'), 'panelActionBtn');
    loadButton.type = 'button';
    loadButton.disabled = true;
    toggleButton = el('button', t('plugin.enable'), 'panelActionBtn');
    toggleButton.type = 'button';
    toggleButton.textContent = enabled ? t('plugin.disable') : t('plugin.enable');
    toggleButton.disabled = !wasmBytes;
    toggleButton.setAttribute('aria-pressed', String(enabled));
    controls.append(loadButton, toggleButton);
    section.append(file, fileNameNode, controls, statusNode);
    const permissions = el('ul', null, 'wasmPluginPermissions');
    permissions.append(
      el('li', t('plugin.permissionFrames')),
      el('li', t('plugin.permissionKeys')),
      el('li', t('plugin.permissionLimits')),
    );
    section.append(permissions);
    content.append(section);

    file.onchange = () => {
      const selected = file.files?.[0];
      if (enabled || worker) stop();
      wasmBytes = null;
      loadedFileName = '';
      if (toggleButton) toggleButton.disabled = true;
      loadButton.disabled = !selected;
      fileNameNode.textContent = selected?.name || t('plugin.noFile');
      setStatus(selected ? t('plugin.readyToLoad') : t('plugin.notLoaded'));
    };
    loadButton.onclick = async () => {
      const selected = file.files?.[0];
      if (!selected) return;
      if (selected.size <= 0 || selected.size > MAX_FILE_BYTES) {
        setStatus(t('plugin.fileSizeError'), 'error');
        return;
      }
      loadButton.disabled = true;
      setStatus(t('plugin.validating'));
      try {
        const bytes = await selected.arrayBuffer();
        await WebAssembly.compile(bytes);
        wasmBytes = bytes;
        loadedFileName = selected.name;
        toggleButton.disabled = false;
        setStatus(t('plugin.loaded'), 'active');
      } catch (error) {
        wasmBytes = null;
        setStatus(t('plugin.error', { message: error?.message || String(error) }), 'error');
      } finally {
        loadButton.disabled = false;
      }
    };
    toggleButton.onclick = () => {
      if (enabled || worker) stop();
      else start();
    };
  }

  document.addEventListener('visibilitychange', () => {
    if (document.visibilityState !== 'visible' && (enabled || worker)) stop(t('plugin.backgroundStopped'));
  });
  window.addEventListener('pagehide', () => stop(t('plugin.backgroundStopped')));

  return { render, stop, releaseKeys };
}
