const MAX_WASM_MEMORY = 256 * 1024 * 1024;
const decoder = new TextDecoder();
let instance = null;

function pluginString(ptr, len) {
  const memory = instance?.exports?.memory;
  if (!(memory instanceof WebAssembly.Memory) || !Number.isInteger(ptr) || !Number.isInteger(len) ||
      ptr < 0 || len < 0 || ptr + len > memory.buffer.byteLength || len > 256) return '';
  return decoder.decode(new Uint8Array(memory.buffer, ptr, len));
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
      const { memory: exportedMemory, alloc, dealloc, process_frame } = instance.exports;
      if (!(exportedMemory instanceof WebAssembly.Memory) || typeof alloc !== 'function' ||
          typeof dealloc !== 'function' || typeof process_frame !== 'function') {
        throw new Error('Plugin must export memory, alloc(size), dealloc(ptr, size), and process_frame(ptr, width, height, timestamp_ms).');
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
      const canvas = new OffscreenCanvas(bitmap.width, bitmap.height);
      const ctx = canvas.getContext('2d', { willReadFrequently: true });
      if (!ctx) throw new Error('Could not create a frame reader.');
      ctx.drawImage(bitmap, 0, 0, canvas.width, canvas.height);
      const rgba = ctx.getImageData(0, 0, canvas.width, canvas.height).data;
      const { memory, alloc, dealloc, process_frame } = instance.exports;
      const ptr = alloc(rgba.byteLength);
      if (!Number.isInteger(ptr) || ptr < 0 || ptr + rgba.byteLength > memory.buffer.byteLength ||
          memory.buffer.byteLength > MAX_WASM_MEMORY) {
        throw new Error('Plugin returned an invalid or oversized frame buffer.');
      }
      new Uint8Array(memory.buffer, ptr, rgba.byteLength).set(rgba);
      process_frame(ptr, canvas.width, canvas.height, msg.timestamp);
      dealloc(ptr, rgba.byteLength);
      self.postMessage({ type: 'frame_done' });
    } catch (error) {
      self.postMessage({ type: 'error', message: error?.message || String(error) });
    } finally {
      bitmap?.close?.();
    }
  }
};
