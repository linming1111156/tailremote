CAPS_LOCK_JS = """
                  const caps = (type, locked = false) => fire(type, 'CapsLock', 'CapsLock', {modifierCapsLock: locked});
                  const checkCaps = (name, down, up) => checkKeys(name, [{op: 5, mods: down, code: 'CapsLock'}, {op: 6, mods: up, code: 'CapsLock'}]);
                  const tap = hostPlatform === 'macos' ? 32 : 0;
                  caps('keydown'); caps('keyup'); checkCaps('unlock on connect', 0, 0);
                  caps('keydown'); caps('keyup'); checkCaps('tap', 0, tap);
                  caps('keydown', true); caps('keyup', true); checkCaps('lock', 16, 16);
                  caps('keydown'); caps('keyup'); checkCaps('unlock', 0, 0);
                  caps('keydown'); window.dispatchEvent(new Event('blur')); caps('keyup'); checkCaps('blur', 0, 0);
                  window.dispatchEvent(new Event('focus')); caps('keydown'); caps('keyup'); checkCaps('unlock after blur', 0, 0);
                  window.dispatchEvent(new Event('blur')); caps('keydown', true); caps('keyup'); checkCaps('tap after blur', 16, tap);
                  caps('keydown'); await new Promise(resolve => setTimeout(resolve, 520)); caps('keyup'); checkCaps('hold', 0, 0);
"""

"""Black-box soft keyboard selection-deletion checks through the minified app."""


def run_soft_keyboard_selection_checks(cdp, session_id, frames_expr, check_latched=False):
    result = cdp.evaluate(
        f"""(async () => {{
          const field = document.getElementById('softKeyboard');
          const frames = {frames_expr};
          const failures = [];
          const segmenter = new Intl.Segmenter(undefined, {{ granularity: 'grapheme' }});
          const reconstruct = (list) => {{
            let out = '';
            for (const f of list) {{
              if (f.op === 7) {{
                out += f.text;
              }} else if (f.op === 5 && f.code === 'Backspace' && !f.mods) {{
                const parts = Array.from(segmenter.segment(out), s => s.segment);
                parts.pop();
                out = parts.join('');
              }}
            }}
            return out;
          }};
          const resetSession = () => {{
            field.blur();
            field.focus();
            frames.length = 0;
          }};
          const countKeyDown = (list, code, mods = 0) =>
            list.filter(f => f.op === 5 && f.code === code && (f.mods || 0) === mods).length;
          const nativeDelete = (forward = false) => {{
            const inputType = forward ? 'deleteContentForward' : 'deleteContentBackward';
            const ev = new InputEvent('beforeinput', {{ inputType, bubbles: true, cancelable: true }});
            if (field.dispatchEvent(ev)) {{
              document.execCommand(forward ? 'forwardDelete' : 'delete');
            }}
          }};

          resetSession();
          document.execCommand('insertText', false, 'nimstak');
          field.setSelectionRange(1, 8);
          nativeDelete(false);
          document.execCommand('insertText', false, 'mistakes ');
          let batch = frames.splice(0);
          if (reconstruct(batch) !== 'mistakes ' || countKeyDown(batch, 'Backspace') !== 7) {{
            failures.push({{ name: 'suffix selection [1,8]', reconstructed: reconstruct(batch), backspaces: countKeyDown(batch, 'Backspace'), batch }});
          }}

          resetSession();
          document.execCommand('insertText', false, 'nimstak');
          field.setSelectionRange(0, 8);
          nativeDelete(false);
          const afterClear = field.value;
          document.execCommand('insertText', false, 'mistakes ');
          batch = frames.splice(0);
          if (reconstruct(batch) !== 'mistakes ' || countKeyDown(batch, 'Backspace') !== 7 || afterClear !== '\\u200b') {{
            failures.push({{ name: 'spacer+word selection [0,8]', reconstructed: reconstruct(batch), backspaces: countKeyDown(batch, 'Backspace'), afterClear, batch }});
          }}

          resetSession();
          document.execCommand('insertText', false, 'hello nimstak');
          field.setSelectionRange(7, 14);
          nativeDelete(false);
          document.execCommand('insertText', false, 'mistakes ');
          batch = frames.splice(0);
          if (reconstruct(batch) !== 'hello mistakes ' || countKeyDown(batch, 'Backspace') !== 7) {{
            failures.push({{ name: 'multi-word suffix selection [7,14]', reconstructed: reconstruct(batch), backspaces: countKeyDown(batch, 'Backspace'), batch }});
          }}

          resetSession();
          document.execCommand('insertText', false, 'hi 👩‍💻');
          frames.length = 0;
          const emojiStart = field.value.indexOf('👩');
          field.setSelectionRange(emojiStart, field.value.length);
          nativeDelete(false);
          batch = frames.splice(0);
          if (countKeyDown(batch, 'Backspace') !== 1) {{
            failures.push({{ name: 'grapheme cluster suffix selection', backspaces: countKeyDown(batch, 'Backspace'), batch }});
          }}

          resetSession();
          field.dispatchEvent(new CompositionEvent('compositionstart', {{ bubbles: true }}));
          field.value = '\\u200bnimstak';
          field.dispatchEvent(new InputEvent('input', {{ inputType: 'insertCompositionText', data: 'nimstak', isComposing: true, bubbles: true }}));
          field.dispatchEvent(new CompositionEvent('compositionend', {{ data: 'nimstak', bubbles: true }}));
          field.setSelectionRange(1, 8);
          nativeDelete(false);
          document.execCommand('insertText', false, 'mistakes ');
          await new Promise(resolve => setTimeout(resolve, 25));
          batch = frames.splice(0);
          if (reconstruct(batch) !== 'mistakes ' || countKeyDown(batch, 'Backspace') !== 7) {{
            failures.push({{ name: 'pending compositionend + suffix delete', reconstructed: reconstruct(batch), backspaces: countKeyDown(batch, 'Backspace'), batch }});
          }}

          resetSession();
          document.execCommand('insertText', false, 'nimstak');
          field.setSelectionRange(1, 8);
          nativeDelete(true);
          batch = frames.splice(0);
          if (reconstruct(batch) !== '' || countKeyDown(batch, 'Backspace') !== 7 || countKeyDown(batch, 'Delete') !== 0) {{
            failures.push({{ name: 'suffix forwardDelete', reconstructed: reconstruct(batch), batch }});
          }}

          resetSession();
          document.execCommand('insertText', false, 'abc');
          frames.length = 0;
          field.setSelectionRange(field.value.length, field.value.length);
          nativeDelete(true);
          batch = frames.splice(0);
          if (countKeyDown(batch, 'Delete') !== 1 || countKeyDown(batch, 'Backspace') !== 0) {{
            failures.push({{ name: 'collapsed forwardDelete', batch }});
          }}

          resetSession();
          document.execCommand('insertText', false, 'abc');
          frames.length = 0;
          nativeDelete(false);
          batch = frames.splice(0);
          if (countKeyDown(batch, 'Backspace') !== 1) {{
            failures.push({{ name: 'ordinary collapsed Backspace', batch }});
          }}

          resetSession();
          field.setSelectionRange(1, 1);
          nativeDelete(false);
          batch = frames.splice(0);
          if (countKeyDown(batch, 'Backspace') !== 1 || field.value !== '\\u200b') {{
            failures.push({{ name: 'empty field Backspace', value: field.value, batch }});
          }}

          resetSession();
          document.execCommand('insertText', false, 'abc');
          frames.length = 0;
          field.setSelectionRange(0, 1);
          nativeDelete(false);
          batch = frames.splice(0);
          if (countKeyDown(batch, 'Backspace') !== 1) {{
            failures.push({{ name: 'spacer-only selection delete', batch }});
          }}

          if ({'true' if check_latched else 'false'}) {{
            const ctrlBtn = [...document.querySelectorAll('#keyBar button')].find(b => b.textContent === 'Ctrl');
            resetSession();
            document.execCommand('insertText', false, 'nimstak');
            frames.length = 0;
            ctrlBtn.click();
            const clearedValue = field.value;
            nativeDelete(false);
            batch = frames.splice(0);
            if (
              clearedValue !== '\\u200b' ||
              countKeyDown(batch, 'Backspace', 2) !== 1 ||
              countKeyDown(batch, 'Backspace', 0) !== 0 ||
              ctrlBtn.getAttribute('aria-pressed') !== 'false'
            ) {{
              failures.push({{ name: 'latched Ctrl + Backspace on cleared proxy', clearedValue, pressed: ctrlBtn.getAttribute('aria-pressed'), batch }});
            }}
          }}

          return failures;
        }})()""",
        session_id,
    )
    if result:
        raise RuntimeError(f"Soft keyboard selection deletion checks failed ({frames_expr}): {result!r}")
