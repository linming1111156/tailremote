import { readStorage, writeStorage } from './api.js';

export function installToolbarPosition(viewer, toolbar, reveal, { pauseHide, resumeHide }) {
  const handle = document.getElementById('toolbarDragHandle');
  const storageKey = 'tailremote.barOffset';
  let ratio = Math.max(-1, Math.min(1, Number(readStorage('localStorage', storageKey)) || 0));
  let limit = 0;
  let offset = 0;
  let drag = null;
  let suppressClick = false;
  const clamp = x => Math.max(-limit, Math.min(limit, x));
  function position(x) {
    offset = clamp(x);
    viewer.style.setProperty('--bar-x', offset + 'px');
    const panelLimit = Math.max(0, (window.innerWidth - Math.min(368, window.innerWidth - 24)) / 2 - 8);
    viewer.style.setProperty('--panel-x', Math.max(-panelLimit, Math.min(panelLimit, offset)) + 'px');
  }
  function resize() {
    const width = toolbar.offsetWidth;
    if (width) limit = Math.max(0, (window.innerWidth - width) / 2 - 8);
    position(drag ? offset : ratio * limit);
  }
  function save() {
    ratio = limit ? offset / limit : 0;
    writeStorage('localStorage', storageKey, String(ratio));
  }
  function finish(event) {
    if (!drag || (event.type !== 'blur' && event.pointerId !== drag.id)) return;
    const current = drag;
    drag = null;
    viewer.classList.remove('bar-dragging');
    if (current.moved) {
      suppressClick = true;
      save();
    }
    if (current.target.hasPointerCapture(current.id)) current.target.releasePointerCapture(current.id);
    window.removeEventListener('pointermove', move, true);
    window.removeEventListener('pointerup', finish, true);
    window.removeEventListener('pointercancel', finish, true);
    window.removeEventListener('blur', finish);
    current.target.removeEventListener('lostpointercapture', finish);
    resumeHide();
  }
  function move(event) {
    if (!drag || event.pointerId !== drag.id) return;
    if (!(event.buttons & 1)) return finish(event);
    const dx = event.clientX - drag.start;
    if (!drag.moved && Math.abs(dx) < 5) return;
    drag.moved = true;
    const x = drag.offset + dx;
    position(Math.abs(x) < 20 ? 0 : x);
  }
  function start(event) {
    if (!event.isPrimary || event.button !== 0 || drag) return;
    suppressClick = false;
    resize();
    if (!limit) return;
    drag = { id: event.pointerId, target: event.currentTarget, start: event.clientX, offset, moved: false };
    pauseHide();
    viewer.classList.add('bar-dragging');
    try { event.currentTarget.setPointerCapture(event.pointerId); } catch {}
    event.currentTarget.addEventListener('lostpointercapture', finish);
    window.addEventListener('pointermove', move, true);
    window.addEventListener('pointerup', finish, true);
    window.addEventListener('pointercancel', finish, true);
    window.addEventListener('blur', finish);
  }
  for (const target of [handle, reveal]) {
    target.addEventListener('pointerdown', start);
    target.addEventListener('click', event => {
      if (suppressClick && event.detail) {
        suppressClick = false;
        event.preventDefault();
        event.stopImmediatePropagation();
      }
    }, true);
  }
  handle.addEventListener('keydown', event => {
    if (!['ArrowLeft', 'ArrowRight', 'Home'].includes(event.key)) return;
    event.preventDefault();
    position(event.key === 'Home' ? 0 : offset + (event.key === 'ArrowLeft' ? -24 : 24));
    save();
  });
  new ResizeObserver(resize).observe(toolbar);
  window.addEventListener('resize', resize);
  resize();
}
