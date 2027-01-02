import { el } from './panel-stream.js';
import { t } from './i18n.js';

const MAX_FILE_BYTES = 64 * 1024 * 1024;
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
  let roiFields = [];
  let roiSizeNode = null;
  let resultOverlay = null;

  const setStatus = (message, tone = '') => {
    if (!statusNode) return;
    statusNode.textContent = message;
    statusNode.dataset.tone = tone;
  };

  function updateRoiSize() {
    if (!roiSizeNode) return;
    roiSizeNode.textContent = t('plugin.roiSize', {
      width: video.videoWidth || 0,
      height: video.videoHeight || 0,
    });
  }

  function readRoi() {
    const values = roiFields.map((field) => field.value.trim());
    if (values.every((value) => value === '')) return { ok: true, roi: null };
    if (values.some((value) => value === '')) return { ok: false, message: t('plugin.roiIncomplete') };
    const [x, y, width, height] = values.map(Number);
    if (![x, y, width, height].every(Number.isSafeInteger) || x < 0 || y < 0 || width < 64 || height < 64 ||
        x + width > video.videoWidth || y + height > video.videoHeight) {
      return { ok: false, message: t('plugin.roiInvalid') };
    }
    return { ok: true, roi: { x, y, width, height } };
  }

  function ensureResultOverlay() {
    if (resultOverlay?.isConnected) return;
    const stage = video.parentElement;
    if (!stage) return;
    resultOverlay = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
    resultOverlay.classList.add('wasmResultOverlay');
    resultOverlay.setAttribute('aria-hidden', 'true');
    stage.append(resultOverlay);
  }

  function clearResultOverlay() {
    if (!resultOverlay) return;
    resultOverlay.replaceChildren();
    resultOverlay.setAttribute('viewBox', '0 0 1 1');
  }

  function renderObservations(message) {
    ensureResultOverlay();
    if (!resultOverlay) return;
    const width = Number(message.width);
    const height = Number(message.height);
    if (!Number.isFinite(width) || !Number.isFinite(height) || width < 1 || height < 1 || !Array.isArray(message.items)) {
      clearResultOverlay();
      return;
    }
    resultOverlay.setAttribute('viewBox', `0 0 ${width} ${height}`);
    resultOverlay.replaceChildren();
    const displayScale = Math.max(0.01, Math.min(resultOverlay.clientWidth / width, resultOverlay.clientHeight / height));
    const videoStyle = getComputedStyle(video);
    resultOverlay.style.transform = videoStyle.transform === 'none' ? '' : videoStyle.transform;
    resultOverlay.style.transformOrigin = videoStyle.transformOrigin;
    for (const item of message.items.slice(0, 64)) {
      const x = Number(item.x), y = Number(item.y), w = Number(item.width), h = Number(item.height);
      if (![x, y, w, h].every(Number.isFinite) || w <= 0 || h <= 0) continue;
      if (item.mask instanceof Uint8Array && item.maskWidth > 0 && item.maskHeight > 0 &&
          item.mask.length === item.maskWidth * item.maskHeight) {
        const maskCanvas = document.createElement('canvas');
        maskCanvas.width = item.maskWidth;
        maskCanvas.height = item.maskHeight;
        const context = maskCanvas.getContext('2d');
        if (context) {
          const pixels = context.createImageData(item.maskWidth, item.maskHeight);
          for (let pixel = 0; pixel < item.mask.length; pixel += 1) {
            const offset = pixel * 4;
            pixels.data[offset] = 34;
            pixels.data[offset + 1] = 211;
            pixels.data[offset + 2] = 238;
            pixels.data[offset + 3] = Math.round(item.mask[pixel] * 0.55);
          }
          context.putImageData(pixels, 0, 0);
          const image = document.createElementNS('http://www.w3.org/2000/svg', 'image');
          image.setAttribute('x', String(x)); image.setAttribute('y', String(y));
          image.setAttribute('width', String(w)); image.setAttribute('height', String(h));
          image.setAttribute('preserveAspectRatio', 'none');
          image.setAttribute('href', maskCanvas.toDataURL('image/png'));
          resultOverlay.append(image);
        }
      }
      const rect = document.createElementNS('http://www.w3.org/2000/svg', 'rect');
      rect.setAttribute('x', String(x)); rect.setAttribute('y', String(y));
      rect.setAttribute('width', String(w)); rect.setAttribute('height', String(h));
      rect.setAttribute('class', Number(item.kind) === 1
        ? 'wasmResultRoi'
        : Number(item.kind) === 2 ? 'wasmResultMask' : 'wasmResultDetection');
      resultOverlay.append(rect);
      const text = document.createElementNS('http://www.w3.org/2000/svg', 'text');
      text.setAttribute('x', String(x + 5));
      text.setAttribute('y', String(Math.max(16, y - 5)));
      text.textContent = Number(item.kind) === 1
        ? t('plugin.resultRoi', { count: Number(item.aux) || 0 })
        : Number(item.kind) === 2
          ? t('plugin.resultMask', { width: Number(item.maskWidth) || 0, height: Number(item.maskHeight) || 0, count: Number(item.aux) || 0 })
        : t('plugin.resultDetection', { classId: Number(item.classId) || 0, score: Math.round((Number(item.score) || 0) * 100) });
      text.style.fontSize = `${Math.max(13, Math.min(64, 13 / displayScale))}px`;
      text.style.strokeWidth = `${Math.max(3, Math.min(12, 3 / displayScale))}px`;
      resultOverlay.append(text);
    }
  }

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
    clearResultOverlay();
    if (toggleButton) {
      toggleButton.textContent = t('plugin.enable');
      toggleButton.disabled = !wasmBytes;
      toggleButton.setAttribute('aria-pressed', 'false');
    }
    for (const field of roiFields) field.disabled = false;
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
      for (const field of roiFields) field.disabled = true;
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
    } else if (msg?.type === 'observations') {
      renderObservations(msg);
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
    updateRoiSize();
    const roi = readRoi();
    if (!roi.ok) {
      setStatus(roi.message, 'error');
      return;
    }
    try {
      worker = new Worker(new URL('./wasm-plugin-worker.js', import.meta.url), { type: 'module' });
      worker.onmessage = onWorkerMessage;
      worker.onerror = (event) => stop(t('plugin.error', { message: event.message || t('plugin.unknownError') }));
      if (toggleButton) toggleButton.disabled = true;
      for (const field of roiFields) field.disabled = true;
      setStatus(t('plugin.loading'));
      frameWatchdog = setTimeout(() => stop(t('plugin.startTimeout')), 10000);
      worker.postMessage({ type: 'start', bytes: wasmBytes.slice(0), roi: roi.roi });
    } catch (error) {
      stop(t('plugin.error', { message: error?.message || String(error) }));
    }
  }

  function render(content) {
    ensureResultOverlay();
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
    const roiSection = el('div', null, 'wasmPluginRoi');
    roiSection.append(el('div', t('plugin.roiTitle'), 'wasmPluginSubTitle'));
    roiSection.append(el('p', t('plugin.roiDescription'), 'sub'));
    roiSizeNode = el('div', '', 'wasmPluginRoiSize');
    updateRoiSize();
    roiSection.append(roiSizeNode);
    const roiGrid = el('div', null, 'wasmPluginRoiGrid');
    roiFields = [];
    for (const [key, min] of [['plugin.roiX', 0], ['plugin.roiY', 0], ['plugin.roiWidth', 64], ['plugin.roiHeight', 64]]) {
      const label = el('label', t(key), 'wasmPluginRoiField');
      const field = el('input');
      field.type = 'number';
      field.min = String(min);
      field.step = '1';
      field.inputMode = 'numeric';
      field.setAttribute('aria-label', t(key));
      label.append(field);
      roiGrid.append(label);
      roiFields.push(field);
    }
    roiSection.append(roiGrid);
    section.append(file, fileNameNode, roiSection, controls, statusNode);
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
  video.addEventListener('loadedmetadata', updateRoiSize);
  video.addEventListener('resize', updateRoiSize);

  return { render, stop, releaseKeys };
}
