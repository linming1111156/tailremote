const MAX_WASM_MEMORY = 256 * 1024 * 1024;
const SCALED_FRAME_MAX_EDGE = 640;
const MAX_ROI_COUNT = 8;
const MAX_ROI_PIXELS_PER_FRAME = 16 * 1024 * 1024;
const decoder = new TextDecoder();
let instance = null;

function pluginString(ptr, len) {
  const memory = instance?.exports?.memory;
  if (!(memory instanceof WebAssembly.Memory) || !Number.isInteger(ptr) || !Number.isInteger(len) ||
      ptr < 0 || len < 0 || ptr + len > memory.buffer.byteLength || len > 256) return '';
  return decoder.decode(new Uint8Array(memory.buffer, ptr, len));
}

function hasRoiAbi(exports) {
  return ['roi_count', 'roi_x', 'roi_y', 'roi_width', 'roi_height', 'process_roi']
    .every((name) => typeof exports[name] === 'function');
}

function callWithRgba(exports, rgba, process) {
  const { memory, alloc, dealloc } = exports;
  const ptr = alloc(rgba.byteLength);
  if (!Number.isInteger(ptr) || ptr < 0 || ptr + rgba.byteLength > memory.buffer.byteLength ||
      memory.buffer.byteLength > MAX_WASM_MEMORY) {
    throw new Error('Plugin returned an invalid or oversized frame buffer.');
  }
  try {
    new Uint8Array(memory.buffer, ptr, rgba.byteLength).set(rgba);
    process(ptr);
  } finally {
    dealloc(ptr, rgba.byteLength);
  }
}

function sendRequestedRois(bitmap, timestamp) {
  const exports = instance.exports;
  if (!hasRoiAbi(exports)) return;
  const count = Math.min(MAX_ROI_COUNT, Math.max(0, exports.roi_count() | 0));
  let totalPixels = 0;
  for (let index = 0; index < count; index += 1) {
    const x = exports.roi_x(index) | 0;
    const y = exports.roi_y(index) | 0;
    const width = exports.roi_width(index) | 0;
    const height = exports.roi_height(index) | 0;
    if (x < 0 || y < 0 || width < 1 || height < 1 || x + width > bitmap.width || y + height > bitmap.height) continue;
    const pixels = width * height;
    if (!Number.isSafeInteger(pixels) || totalPixels + pixels > MAX_ROI_PIXELS_PER_FRAME) continue;
    totalPixels += pixels;

    const canvas = new OffscreenCanvas(width, height);
    const ctx = canvas.getContext('2d', { willReadFrequently: true });
    if (!ctx) throw new Error('Could not create a UI crop reader.');
    ctx.drawImage(bitmap, x, y, width, height, 0, 0, width, height);
    const rgba = ctx.getImageData(0, 0, width, height).data;
    callWithRgba(exports, rgba, (ptr) => exports.process_roi(ptr, width, height, x, y, timestamp));
  }
}

self.onmessage = async (event) => {
  const msg = event.data;
  if (msg?.type === 'start') {
    try {
      const module = await WebAssembly.compile(msg.bytes);
      const imports = WebAssembly.Module.imports(module);
      const memoryImports = imports.filter((item) => item.module === 'env' && item.kind === 'memory' && item.name === 'memory');
      if (imports.some((item) => !(
        (item.module === 'host' && item.kind === 'function' && ['request_key', 'log'].includes(item.name)) ||
        (item.module === 'env' && item.kind === 'memory' && item.name === 'memory')
      ))) {
        throw new Error('Plugin imports an unsupported host capability.');
      }
      if (memoryImports.length !== 1) throw new Error('Plugin must import the bounded env.memory buffer.');
      const importedMemory = new WebAssembly.Memory({ initial: 16, maximum: 4096 });
      const host = {
        request_key(ptr, len, down) {
          const code = pluginString(ptr, len);
          if (code) self.postMessage({ type: 'key', code, down: Boolean(down) });
        },
        log(ptr, len) {
          const message = pluginString(ptr, len).slice(0, 240);
          if (message) self.postMessage({ type: 'log', message });
        },
      };
      const result = await WebAssembly.instantiate(module, { host, env: { memory: importedMemory } });
      instance = result;
      const { memory: exportedMemory, alloc, dealloc, process_frame, process_frame_scaled } = instance.exports;
      if (!(exportedMemory instanceof WebAssembly.Memory) || typeof alloc !== 'function' ||
          typeof dealloc !== 'function' ||
          (typeof process_frame !== 'function' && typeof process_frame_scaled !== 'function')) {
        throw new Error('Plugin must export memory, alloc(size), dealloc(ptr, size), and process_frame or process_frame_scaled.');
      }
      if (exportedMemory !== importedMemory) throw new Error('Plugin must re-export env.memory as memory.');
      if (exportedMemory.buffer.byteLength > MAX_WASM_MEMORY) throw new Error('Plugin memory exceeds 256 MiB.');
      instance.exports.start?.();
      self.postMessage({ type: 'ready' });
    } catch (error) {
      self.postMessage({ type: 'error', message: error?.message || String(error) });
      self.close();
    }
    return;
  }
  if (msg?.type === 'frame' && instance) {
    const bitmap = msg.bitmap;
    try {
      // New plugins can opt into a downscaled full-frame path. Draw the ImageBitmap
      // directly at the smaller size so we never materialize a full-resolution RGBA
      // ImageData buffer for those plugins. Keep the original ABI for older plugins.
      const useScaledFrame = typeof instance.exports.process_frame_scaled === 'function';
      const scale = useScaledFrame
        ? Math.min(1, SCALED_FRAME_MAX_EDGE / Math.max(bitmap.width, bitmap.height))
        : 1;
      const width = Math.max(1, Math.round(bitmap.width * scale));
      const height = Math.max(1, Math.round(bitmap.height * scale));
      const canvas = new OffscreenCanvas(width, height);
      const ctx = canvas.getContext('2d', { willReadFrequently: true });
      if (!ctx) throw new Error('Could not create a frame reader.');
      ctx.drawImage(bitmap, 0, 0, canvas.width, canvas.height);
      const rgba = ctx.getImageData(0, 0, canvas.width, canvas.height).data;
      const { process_frame, process_frame_scaled } = instance.exports;
      callWithRgba(instance.exports, rgba, (ptr) => {
        (useScaledFrame ? process_frame_scaled : process_frame)(ptr, canvas.width, canvas.height, msg.timestamp);
      });
      if (useScaledFrame) sendRequestedRois(bitmap, msg.timestamp);
      self.postMessage({ type: 'frame_done' });
    } catch (error) {
      self.postMessage({ type: 'error', message: error?.message || String(error) });
    } finally {
      bitmap?.close?.();
    }
  }
};
