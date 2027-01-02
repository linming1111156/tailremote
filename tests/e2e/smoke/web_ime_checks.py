"""IME key and soft keyboard ordering checks through the minified app."""

from .ime.soft_keyboard_checks import CAPS_LOCK_JS, run_soft_keyboard_selection_checks


def meta_shortcut(code):
    return [
        {"op": 5, "mods": 8, "code": "MetaLeft"},
        {"op": 5, "mods": 8, "code": code}, {"op": 6, "mods": 8, "code": code},
        {"op": 6, "mods": 0, "code": "MetaLeft"},
    ]


def run_ime_checks(cdp, session_id, status_state, wait_until):
    cdp.evaluate(
        """(() => {
          // Keep the test channel open while the mock server has no valid SDP answer.
          window.__imeFetch = window.fetch;
          window.fetch = (url, ...args) => url === '/api/offer' ? new Promise(() => {}) : window.__imeFetch(url, ...args);
          window.__imeOriginalCreateDC = RTCPeerConnection.prototype.createDataChannel;
          window.__imeFrames = [];
          window.__imeKeyEvents = [];
          const decoder = new TextDecoder();
          RTCPeerConnection.prototype.createDataChannel = function(label, options) {
            if (label !== 'input') return window.__imeOriginalCreateDC.call(this, label, options);
            window.__imeInputOpen = true;
            return {
              readyState: 'open', bufferedAmount: 0,
              addEventListener() {}, removeEventListener() {}, close() {},
              send(data) {
                const bytes = new Uint8Array(data.buffer || data, data.byteOffset || 0, data.byteLength);
                if (bytes[0] === 5 || bytes[0] === 6) {
                  const code = decoder.decode(bytes.subarray(4, 4 + bytes[3]));
                  window.__imeFrames.push({op: bytes[0], code});
                  window.__imeKeyEvents.push({op: bytes[0], mods: bytes[1], code});
                } else if (bytes[0] === 7) {
                  window.__imeFrames.push({op: 7, text: decoder.decode(bytes.subarray(3))});
                }
              },
            };
          };
        })()""",
        session_id,
    )
    try:
        for platform in ("windows", "macos", "linux"):
            display_id = f"ime-{platform}"
            status_state["platform"] = platform
            status_state["displays"][0]["id"] = display_id
            cdp.evaluate("window.__imeInputOpen = false; document.getElementById('reconnect').click()", session_id)
            wait_until(
                lambda: cdp.evaluate(f"location.pathname === '/display/{display_id}' && window.__imeInputOpen", session_id),
                f"Timed out opening IME input channel for {platform}",
            )
            result = cdp.evaluate(
                f"""(async () => {{
                  const hostPlatform = {platform!r};
                  const hangulCode = hostPlatform === 'macos' ? 'HangulMode' : 'Lang1';
                  const stage = document.getElementById('stage');
                  const field = document.getElementById('softKeyboard');
                  const failures = [];
                  const check = (name, expected, actual = window.__imeFrames) => {{
                    if (JSON.stringify(actual) !== JSON.stringify(expected)) {{
                      failures.push({{name, expected, actual: actual.slice()}});
                    }}
                    window.__imeFrames.length = window.__imeKeyEvents.length = 0;
                  }};
                  const checkKeys = (name, expected) => check(name, expected, window.__imeKeyEvents);
                  const pair = code => [{{op: 5, code}}, {{op: 6, code}}];
                  const fire = (type, key, code, extra = {{}}) => stage.dispatchEvent(new KeyboardEvent(type, {{
                    key, code, bubbles: true, cancelable: true, ...extra,
                  }}));
                  stage.focus();
                  window.__imeFrames.length = 0;
{CAPS_LOCK_JS}
                  for (const key of ['Hankaku', 'Zenkaku', 'ZenkakuHankaku']) {{
                    for (const raw of ['Backquote', '', 'Lang5', 'ZenkakuHankaku']) {{
                      fire('keyup', key, raw);
                      check(key + '/' + raw + ' release', pair('Backquote'));
                    }}
                  }}
                  for (const [down, up] of [['Backquote', 'Backquote'], ['', ''], ['', 'Backquote']]) {{
                    fire('keydown', 'Zenkaku', down);
                    fire('keyup', 'Zenkaku', up);
                    fire('keydown', 'Process', '', {{repeat: true, keyCode: 229}});
                    fire('keyup', 'Process', '', {{keyCode: 229}});
                    check('Zenkaku ' + down + '/' + up + ' then Process repeat', pair('Backquote'));
                  }}
                  if (/Mac|iPhone|iPad|iPod/i.test(navigator.platform)) {{
                    const metaToggle = () => {{
                      fire('keydown', 'Meta', 'MetaLeft', {{metaKey: true}});
                      fire('keydown', 'Zenkaku', 'Backquote', {{metaKey: true}});
                      fire('keyup', 'Meta', 'MetaLeft');
                      check('Meta released first', [{{op: 5, code: 'MetaLeft'}}, ...pair('Backquote'), {{op: 6, code: 'MetaLeft'}}]);
                    }};
                    metaToggle();
                    fire('keyup', 'Zenkaku', 'Backquote');
                    check('late Zenkaku release', []);
                    metaToggle();
                    fire('keydown', 'a', 'KeyA');
                    fire('keyup', 'a', 'KeyA');
                    fire('keyup', 'Hankaku', 'Backquote');
                    check('Hankaku after suppressed release and A', [...pair('KeyA'), ...pair('Backquote')]);
                  }}
                  fire('keyup', '`', 'Backquote');
                  check('Backquote release', [{{op: 6, code: 'Backquote'}}]);
                  const mappings = [
                    ['HangulMode', hangulCode], ['HanjaMode', 'Lang2'],
                    ...['KanaMode', 'Hiragana', 'Katakana', 'HiraganaKatakana'].map(key => [key, 'KanaMode']),
                    ['Convert', 'Convert'], ['NonConvert', 'NonConvert'], ['Eisu', 'Lang2'], ['Alphanumeric', 'Lang2'],
                  ];
                  for (const [key, resolved] of mappings) {{
                    for (const raw of ['', 'Unidentified']) {{
                      fire('keydown', key, raw);
                      fire('keyup', key, raw);
                      check(key + '/' + raw, pair(resolved));
                    }}
                    fire('keydown', key, 'AltRight');
                    fire('keyup', key, 'AltRight');
                    check(key + '/AltRight', pair(key === 'HangulMode' ? hangulCode : 'AltRight'));
                  }}
                  fire('keydown', 'HangulMode', 'Lang1', {{keyCode: 21}});
                  fire('keyup', 'HangulMode', 'Lang1', {{keyCode: 21}});
                  check('HangulMode/Lang1', pair(hangulCode));
                  fire('keydown', 'KanaMode', 'Lang1', {{keyCode: 104}});
                  fire('keyup', 'KanaMode', 'Lang1', {{keyCode: 104}});
                  check('KanaMode/Lang1', pair('Lang1'));
                  fire('keydown', 'HangulMode', 'AltRight', {{keyCode: 21, location: 2}});
                  fire('keydown', 'Process', 'AltRight', {{keyCode: 229, location: 2, repeat: true}});
                  fire('keyup', 'Alt', 'AltRight', {{keyCode: 18, location: 2}});
                  check('degraded Hangul repeat and release', [{{op: 5, code: hangulCode}}, ...pair(hangulCode)]);
                  fire('keydown', 'Shift', '', {{location: 2, shiftKey: true}});
                  fire('keydown', 'A', 'KeyA', {{shiftKey: true}});
                  fire('keyup', 'A', 'KeyA', {{shiftKey: true}});
                  fire('keyup', 'Shift', '', {{location: 2, shiftKey: false}});
                  fire('keydown', 'a', 'KeyA', {{shiftKey: false}});
                  fire('keyup', 'a', 'KeyA', {{shiftKey: false}});
                  checkKeys('empty-code Right Shift + KeyA + release', [
                    {{op: 5, mods: 1, code: 'ShiftRight'}}, {{op: 5, mods: 1, code: 'KeyA'}},
                    {{op: 6, mods: 1, code: 'KeyA'}}, {{op: 6, mods: 0, code: 'ShiftRight'}},
                    {{op: 5, mods: 0, code: 'KeyA'}}, {{op: 6, mods: 0, code: 'KeyA'}},
                  ]);
                  fire('keydown', 'Shift', '', {{location: 2, shiftKey: true}});
                  fire('keyup', 'Shift', '', {{location: 0, shiftKey: false}});
                  checkKeys('empty-code Right Shift degraded keyup location 0', [
                    {{op: 5, mods: 1, code: 'ShiftRight'}}, {{op: 6, mods: 0, code: 'ShiftRight'}},
                  ]);
                  fire('keydown', 'Shift', 'ShiftLeft', {{location: 1, shiftKey: true}});
                  fire('keydown', 'Shift', '', {{location: 2, shiftKey: true}});
                  fire('keyup', 'Shift', 'ShiftLeft', {{location: 1, shiftKey: true}});
                  fire('keyup', 'Shift', '', {{location: 2, shiftKey: false}});
                  checkKeys('overlapping ShiftLeft + empty-code ShiftRight', [
                    {{op: 5, mods: 1, code: 'ShiftLeft'}}, {{op: 5, mods: 1, code: 'ShiftRight'}},
                    {{op: 6, mods: 1, code: 'ShiftLeft'}}, {{op: 6, mods: 0, code: 'ShiftRight'}},
                  ]);
                  fire('keydown', 'Shift', '', {{location: 2, shiftKey: true}});
                  fire('keydown', 'Shift', '', {{location: 0, repeat: true, shiftKey: true}});
                  fire('keyup', 'Shift', '', {{location: 0, shiftKey: false}});
                  checkKeys('empty-code Right Shift degraded repeat and release', [
                    {{op: 5, mods: 1, code: 'ShiftRight'}}, {{op: 5, mods: 1, code: 'ShiftRight'}},
                    {{op: 6, mods: 0, code: 'ShiftRight'}},
                  ]);
                  fire('keydown', 'Shift', '', {{location: 1, shiftKey: true}});
                  fire('keydown', 'Shift', '', {{location: 2, shiftKey: true}});
                  fire('keyup', 'Shift', '', {{location: 0, shiftKey: true}});
                  fire('keyup', 'Shift', '', {{location: 0, shiftKey: false}});
                  checkKeys('overlapping empty-code Shifts ambiguous release', [
                    {{op: 5, mods: 1, code: 'ShiftLeft'}}, {{op: 5, mods: 1, code: 'ShiftRight'}},
                    {{op: 6, mods: 1, code: 'ShiftRight'}}, {{op: 6, mods: 0, code: 'ShiftLeft'}},
                  ]);
                  fire('keydown', 'Shift', '', {{location: 2, shiftKey: true}});
                  stage.blur();
                  checkKeys('stage blur releases empty-code ShiftRight', [
                    {{op: 5, mods: 1, code: 'ShiftRight'}}, {{op: 6, mods: 0, code: 'ShiftRight'}},
                  ]);
                  stage.focus();
                  const settle = () => new Promise(resolve => setTimeout(resolve, 10));
                  const compose = text => {{
                    field.dispatchEvent(new CompositionEvent('compositionstart', {{bubbles: true}}));
                    field.value = '\\u200b' + text;
                    field.dispatchEvent(new CompositionEvent('compositionend', {{data: text, bubbles: true}}));
                  }};
                  field.focus();
                  window.__imeFrames.length = 0;
                  for (const text of ['한국어', '日本語', '中文']) {{
                    for (const inputType of ['insertLineBreak', 'insertParagraph']) {{
                      compose(text);
                      field.dispatchEvent(new InputEvent('beforeinput', {{inputType, bubbles: true, cancelable: true}}));
                      check(text + '/' + inputType, [{{op: 7, text}}, ...pair('Enter')]);
                      await settle();
                      check('no duplicate text after Enter', []);
                    }}
                  }}
                  const edit = (value, inputType, data, caret = value.length) => {{
                    field.value = value;
                    field.setSelectionRange(caret, caret);
                    field.dispatchEvent(new InputEvent('input', {{inputType, data, bubbles: true}}));
                  }};
                  for (const value of ['a\\u200bbc', '\\u200ba\\u200bbc', 'abc\\u200b']) {{
                    field.blur();
                    field.focus();
                    edit(value, 'insertText', 'abc', value.lastIndexOf('\\u200b'));
                    check('strip sentinel in ' + value, [{{op: 7, text: 'abc'}}]);
                  }}
                  field.setSelectionRange(4, 4);
                  field.dispatchEvent(new InputEvent('beforeinput', {{inputType: 'deleteContentBackward', bubbles: true}}));
                  edit('abc', 'deleteContentBackward');
                  check('backspace on trailing sentinel', pair('Backspace'));
                  edit(field.value + '1', 'insertText', '1');
                  if (field.value !== '\\u200b1') failures.push({{name: 'digit buffer preserved', actual: field.value}});
                  field.dispatchEvent(new CompositionEvent('compositionstart', {{bubbles: true}}));
                  field.value = '\\u200b12';
                  field.dispatchEvent(new InputEvent('input', {{inputType: 'insertCompositionText', data: '12', isComposing: true, bubbles: true}}));
                  field.value = '\\u200b123';
                  field.dispatchEvent(new InputEvent('input', {{inputType: 'insertCompositionText', data: '123', isComposing: true, bubbles: true}}));
                  field.dispatchEvent(new CompositionEvent('compositionend', {{data: '123', bubbles: true}}));
                  await settle();
                  edit('\\u200b1234', 'insertText', '4');
                  check('predictive digit composition 1234', [{{op: 7, text: '1'}}, {{op: 7, text: '23'}}, {{op: 7, text: '4'}}]);
                  field.blur();
                  field.focus();
                  for (const ch of '1123') edit(field.value + ch, 'insertText', ch);
                  check('repeated digit PIN 1123', [{{op: 7, text: '1'}}, {{op: 7, text: '1'}}, {{op: 7, text: '2'}}, {{op: 7, text: '3'}}]);
                  edit('\\u200b112', 'deleteContentBackward');
                  edit('\\u200b11', 'deleteContentBackward');
                  edit('\\u200b', 'deleteContentBackward');
                  field.dispatchEvent(new InputEvent('beforeinput', {{inputType: 'deleteContentBackward', bubbles: true, cancelable: true}}));
                  check('backspace across buffer and empty spacer', [
                    ...pair('Backspace'), ...pair('Backspace'), ...pair('Backspace'), ...pair('Backspace'), ...pair('Backspace'),
                  ]);
                  edit('\\u200bteh', 'insertText', 'teh');
                  edit('\\u200bthe ', 'insertText', ' ');
                  check('post-commit autocorrect diff', [
                    {{op: 7, text: 'teh'}}, ...pair('Backspace'), ...pair('Backspace'), {{op: 7, text: 'he '}},
                  ]);
                  field.blur();
                  field.focus();
                  edit('\\u200bhello\\n', 'insertLineBreak');
                  check('non-cancelable line break flushes text then Enter', [{{op: 7, text: 'hello'}}, ...pair('Enter')]);
                  if (field.value !== '\\u200b') failures.push({{name: 'line break resets buffer', actual: field.value}});
                  edit('\\u200ba\\u{{1f469}}\\u200d\\u{{1f4bb}}', 'insertText', 'a\\u{{1f469}}\\u200d\\u{{1f4bb}}');
                  edit('\\u200ba', 'deleteContentBackward');
                  check('grapheme cluster deletion sends single Backspace', [
                    {{op: 7, text: 'a\\u{{1f469}}\\u200d\\u{{1f4bb}}'}}, ...pair('Backspace'),
                  ]);
                  field.blur();
                  field.focus();
                  edit('\\u200bhello\\nworld', 'insertFromPaste', 'hello\\nworld');
                  check('multiline insertion keeps embedded newline as text', [{{op: 7, text: 'hello\\nworld'}}]);
                  stage.focus();
                  return failures;
                }})()""",
                session_id,
            )
            if result:
                raise RuntimeError(f"IME input checks failed for {platform}: {result!r}")
        origin = cdp.evaluate("location.origin", session_id)
        android_tid = cdp.call("Target.createTarget", {"url": "about:blank"})["targetId"]
        android_sid = cdp.call("Target.attachToTarget", {"targetId": android_tid, "flatten": True})["sessionId"]
        try:
            cdp.call("Page.enable", session_id=android_sid)
            cdp.call("Runtime.enable", session_id=android_sid)
            cdp.call("Emulation.setTouchEmulationEnabled", {"enabled": True, "maxTouchPoints": 5}, session_id=android_sid)
            cdp.call(
                "Emulation.setDeviceMetricsOverride",
                {"width": 412, "height": 915, "deviceScaleFactor": 2, "mobile": True},
                session_id=android_sid,
            )
            cdp.call(
                "Emulation.setUserAgentOverride",
                {
                    "userAgent": "Mozilla/5.0 (Linux; Android 15; SM-S928B) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/135.0.0.0 Mobile Safari/537.36",
                    "platform": "Linux armv8l",
                },
                session_id=android_sid,
            )
            cdp.call(
                "Page.addScriptToEvaluateOnNewDocument",
                {
                    "source": """(() => {
                      const orig = RTCPeerConnection.prototype.createDataChannel;
                      const origFetch = window.fetch.bind(window);
                      RTCPeerConnection.prototype.setRemoteDescription = () => new Promise(() => {});
                      window.__androidFrames = [];
                      window.__androidClipboardPosts = [];
                      window.__androidClipboardText = 'clip-paste';
                      Object.defineProperty(navigator, 'clipboard', {
                        configurable: true,
                        value: {
                          readText: async () => window.__androidClipboardText,
                          writeText: async (text) => { window.__androidClipboardText = text; },
                        },
                      });
                      window.fetch = async (path, options) => {
                        if (path === '/api/clipboard' && options?.method === 'POST') {
                          window.__androidClipboardPosts.push(JSON.parse(options.body));
                        }
                        return origFetch(path, options);
                      };
                      const dec = new TextDecoder();
                      RTCPeerConnection.prototype.createDataChannel = function(label, options) {
                        if (label !== 'input') return orig.call(this, label, options);
                        window.__androidInputOpen = true;
                        return {
                          readyState: 'open', bufferedAmount: 0,
                          addEventListener() {}, removeEventListener() {}, close() {},
                          send(data) {
                            const bytes = new Uint8Array(data.buffer || data, data.byteOffset || 0, data.byteLength);
                            if (bytes[0] === 2 || bytes[0] === 3) {
                              window.__androidFrames.push({op: bytes[0]});
                            } else if (bytes[0] === 5 || bytes[0] === 6) {
                              window.__androidFrames.push({op: bytes[0], mods: bytes[1], code: dec.decode(bytes.subarray(4, 4 + bytes[3]))});
                            } else if (bytes[0] === 7) {
                              window.__androidFrames.push({op: 7, text: dec.decode(bytes.subarray(3))});
                            }
                          },
                        };
                      };
                    })()""",
                },
                session_id=android_sid,
            )
            status_state["platform"] = "windows"
            status_state["displays"][0]["id"] = "ime-android"
            cdp.call("Page.navigate", {"url": f"{origin}/display/ime-android"}, session_id=android_sid)
            wait_until(
                lambda: cdp.evaluate("Boolean(window.__androidInputOpen && document.getElementById('dockKeyboard') && !document.getElementById('dockKeyboard').hidden)", android_sid),
                "Timed out opening Android soft keyboard channel",
            )
            android_res = cdp.evaluate(
                """(async () => {
                  const failures = [];
                  const field = document.getElementById('softKeyboard');
                  document.getElementById('dockKeyboard').click();
                  window.__androidFrames.length = 0;
                  const settle = () => new Promise(resolve => setTimeout(resolve, 10));
                  const check = (name, expected) => {
                    if (JSON.stringify(window.__androidFrames) !== JSON.stringify(expected)) {
                      failures.push({name, expected, actual: window.__androidFrames.slice()});
                    }
                    window.__androidFrames.length = 0;
                  };
                  field.dispatchEvent(new KeyboardEvent('keydown', {key: 'Unidentified', code: '', keyCode: 229, bubbles: true, cancelable: true}));
                  field.value = '\\u200b1';
                  field.setSelectionRange(2, 2);
                  field.dispatchEvent(new InputEvent('input', {inputType: 'insertText', data: '1', bubbles: true}));
                  field.dispatchEvent(new CompositionEvent('compositionstart', {bubbles: true}));
                  field.value = '\\u200b12';
                  field.dispatchEvent(new InputEvent('input', {inputType: 'insertCompositionText', data: '12', isComposing: true, bubbles: true}));
                  field.value = '\\u200b123';
                  field.dispatchEvent(new InputEvent('input', {inputType: 'insertCompositionText', data: '123', isComposing: true, bubbles: true}));
                  field.dispatchEvent(new CompositionEvent('compositionend', {data: '123', bubbles: true}));
                  await settle();
                  field.value = '\\u200b1234';
                  field.setSelectionRange(5, 5);
                  field.dispatchEvent(new InputEvent('input', {inputType: 'insertText', data: '4', bubbles: true}));
                  check('android predictive PIN 1234', [{op: 7, text: '1'}, {op: 7, text: '23'}, {op: 7, text: '4'}]);
                  field.dispatchEvent(new KeyboardEvent('keydown', {key: 'Enter', code: '', keyCode: 13, bubbles: true, cancelable: true}));
                  field.dispatchEvent(new KeyboardEvent('keyup', {key: 'Enter', code: '', keyCode: 13, bubbles: true, cancelable: true}));
                  check('android Enter after digits', [{op: 5, mods: 0, code: 'Enter'}, {op: 6, mods: 0, code: 'Enter'}]);
                  if (field.value !== '\\u200b') failures.push({name: 'android Enter resets buffer', actual: field.value});
                  field.dispatchEvent(new CompositionEvent('compositionstart', {bubbles: true}));
                  field.value = '\\u200bhello';
                  field.dispatchEvent(new InputEvent('input', {inputType: 'insertCompositionText', data: 'hello', isComposing: true, bubbles: true}));
                  field.dispatchEvent(new CompositionEvent('compositionend', {data: 'hello', bubbles: true}));
                  field.dispatchEvent(new KeyboardEvent('keydown', {key: 'Enter', code: '', keyCode: 13, bubbles: true, cancelable: true}));
                  field.dispatchEvent(new KeyboardEvent('keyup', {key: 'Enter', code: '', keyCode: 13, bubbles: true, cancelable: true}));
                  check('android compositionend then immediate keydown Enter', [
                    {op: 7, text: 'hello'}, {op: 5, mods: 0, code: 'Enter'}, {op: 6, mods: 0, code: 'Enter'},
                  ]);
                  await settle();
                  check('android no duplicate text after immediate Enter', []);
                  return failures;
                })()""",
                android_sid,
            )
            if android_res:
                raise RuntimeError(f"Android soft keyboard checks failed: {android_res!r}")
            cdp.evaluate(
                """(async () => {
                  const canvas = document.createElement('canvas');
                  canvas.width = 1280;
                  canvas.height = 720;
                  canvas.getContext('2d').fillRect(0, 0, 1280, 720);
                  const stream = canvas.captureStream(1);
                  window.__androidStream = stream;
                  const video = document.getElementById('screen');
                  video.srcObject = stream;
                  await video.play().catch(() => {});
                  document.getElementById('connection').style.display = 'none';
                  const mouseBtn = document.getElementById('mouseButton');
                  if (mouseBtn?.getAttribute('aria-pressed') === 'true') mouseBtn.click();
                  document.getElementById('dockKeyboard').click();
                })()""",
                android_sid,
            )
            wait_until(
                lambda: cdp.evaluate("document.getElementById('screen').videoWidth > 0 && !document.getElementById('keyBar').hidden", android_sid),
                "Timed out initializing Android direct touch and keyBar",
            )
            tap_pt = cdp.evaluate(
                "(() => { const r = document.getElementById('screen').getBoundingClientRect(); return {x: Math.round(r.left + r.width / 2), y: Math.round(r.top + r.height / 2)}; })()",
                android_sid,
            )
            cdp.call("Input.insertText", {"text": "old"}, session_id=android_sid)
            cdp.evaluate("window.__androidFrames.length = 0", android_sid)
            cdp.call("Input.dispatchTouchEvent", {"type": "touchStart", "touchPoints": [{"x": tap_pt["x"], "y": tap_pt["y"], "id": 1}]}, session_id=android_sid)
            cdp.call("Input.dispatchTouchEvent", {"type": "touchEnd", "touchPoints": []}, session_id=android_sid)
            cdp.call("Input.insertText", {"text": "1"}, session_id=android_sid)
            cdp.call("Input.insertText", {"text": "2"}, session_id=android_sid)
            tap_pin_frames = cdp.evaluate("window.__androidFrames.slice()", android_sid)
            expected_tap_pin = [{"op": 2}, {"op": 3}, {"op": 7, "text": "1"}, {"op": 7, "text": "2"}]
            if tap_pin_frames != expected_tap_pin:
                raise RuntimeError(f"Direct tap pending window corrupted PIN typing: expected={expected_tap_pin!r} actual={tap_pin_frames!r}")
            cdp.evaluate("window.__androidFrames.length = 0", android_sid)
            cdp.call("Input.insertText", {"text": "teh"}, session_id=android_sid)
            cdp.call("Input.imeSetComposition", {"text": "the", "selectionStart": 3, "selectionEnd": 3}, session_id=android_sid)
            cdp.evaluate("window.__androidFrames.length = 0; [...document.querySelectorAll('#keyBar button')].find(b => b.textContent === '◀').click()", android_sid)
            cdp.call("Input.imeSetComposition", {"text": "", "selectionStart": 0, "selectionEnd": 0}, session_id=android_sid)
            cdp.call("Input.insertText", {"text": "x"}, session_id=android_sid)
            left_frames = cdp.evaluate("window.__androidFrames.slice()", android_sid)
            expected_left = [
                {"op": 5, "mods": 0, "code": "ArrowLeft"},
                {"op": 6, "mods": 0, "code": "ArrowLeft"},
                {"op": 7, "text": "x"},
            ]
            if left_frames != expected_left:
                raise RuntimeError(f"Active composition + ArrowLeft leaked stale diff: expected={expected_left!r} actual={left_frames!r}")
            cdp.call("Input.insertText", {"text": "teh"}, session_id=android_sid)
            cdp.call("Input.imeSetComposition", {"text": "the", "selectionStart": 3, "selectionEnd": 3}, session_id=android_sid)
            cdp.evaluate("window.__androidFrames.length = 0; [...document.querySelectorAll('#keyBar button')].find(b => b.textContent === 'Ctrl').click()", android_sid)
            cdp.call("Input.imeSetComposition", {"text": "", "selectionStart": 0, "selectionEnd": 0}, session_id=android_sid)
            cdp.call("Input.insertText", {"text": "a"}, session_id=android_sid)
            ctrl_frames = cdp.evaluate("window.__androidFrames.slice()", android_sid)
            expected_ctrl = [
                {"op": 7, "text": "the"},
                {"op": 5, "mods": 2, "code": "ControlLeft"},
                {"op": 5, "mods": 2, "code": "KeyA"},
                {"op": 6, "mods": 2, "code": "KeyA"},
                {"op": 6, "mods": 0, "code": "ControlLeft"},
            ]
            if ctrl_frames != expected_ctrl:
                raise RuntimeError(f"Active composition + Ctrl failed to flush pending text cleanly before Ctrl+A: expected={expected_ctrl!r} actual={ctrl_frames!r}")
            # Composing single-char shortcuts with latched Meta, Ctrl+Alt, and digits
            cdp.evaluate(
                "window.__androidFrames.length = 0; window.__androidClipboardPosts.length = 0; window.__androidClipboardText = 'clip-paste'; [...document.querySelectorAll('#keyBar button')].find(b => ['Win', 'Super', '⌘'].includes(b.textContent)).click()",
                android_sid,
            )
            cdp.call("Input.imeSetComposition", {"text": "v", "selectionStart": 1, "selectionEnd": 1}, session_id=android_sid)
            cdp.evaluate(
                """(async () => {
                  const field = document.getElementById('softKeyboard');
                  field.value = '\\u200bv';
                  field.dispatchEvent(new CompositionEvent('compositionend', {data: 'v', bubbles: true}));
                  field.dispatchEvent(new InputEvent('input', {inputType: 'insertFromComposition', data: 'v', bubbles: true}));
                })()""",
                android_sid,
            )
            wait_until(
                lambda: len(cdp.evaluate("window.__androidFrames", android_sid) or []) >= 4,
                "Timed out waiting for Meta + composing v paste shortcut frames",
            )
            meta_paste_frames = cdp.evaluate("window.__androidFrames.slice()", android_sid)
            meta_paste_posts = cdp.evaluate("window.__androidClipboardPosts.slice()", android_sid)
            meta_paste_pressed = cdp.evaluate(
                "[...document.querySelectorAll('#keyBar button')].find(b => ['Win', 'Super', '⌘'].includes(b.textContent))?.getAttribute('aria-pressed')",
                android_sid,
            )
            expected_meta_paste = meta_shortcut("KeyV")
            if meta_paste_frames != expected_meta_paste or meta_paste_posts != [{"text": "clip-paste"}] or meta_paste_pressed != "false":
                raise RuntimeError(f"Meta + composing v failed: pressed={meta_paste_pressed!r} posts={meta_paste_posts!r} expected={expected_meta_paste!r} actual={meta_paste_frames!r}")
            cdp.evaluate(
                "window.__androidFrames.length = 0; [...document.querySelectorAll('#keyBar button')].find(b => ['Win', 'Super', '⌘'].includes(b.textContent)).click()",
                android_sid,
            )
            cdp.call("Input.imeSetComposition", {"text": "c", "selectionStart": 1, "selectionEnd": 1}, session_id=android_sid)
            cdp.evaluate(
                """(async () => {
                  const field = document.getElementById('softKeyboard');
                  field.value = '\\u200bcat';
                  field.dispatchEvent(new InputEvent('input', {inputType: 'insertCompositionText', data: 'cat', isComposing: true, bubbles: true}));
                  field.dispatchEvent(new CompositionEvent('compositionend', {data: 'cat', bubbles: true}));
                  field.dispatchEvent(new InputEvent('input', {inputType: 'insertFromComposition', data: 'cat', bubbles: true}));
                  await new Promise(resolve => setTimeout(resolve, 10));
                })()""",
                android_sid,
            )
            meta_comp_frames = cdp.evaluate("window.__androidFrames.slice()", android_sid)
            meta_pressed = cdp.evaluate(
                "[...document.querySelectorAll('#keyBar button')].find(b => ['Win', 'Super', '⌘'].includes(b.textContent))?.getAttribute('aria-pressed')",
                android_sid,
            )
            expected_meta_comp = meta_shortcut("KeyC")
            if meta_comp_frames != expected_meta_comp or meta_pressed != "false":
                raise RuntimeError(f"Meta + composing c failed: pressed={meta_pressed!r} expected={expected_meta_comp!r} actual={meta_comp_frames!r}")
            cdp.evaluate(
                "window.__androidFrames.length = 0; window.__androidClipboardPosts.length = 0; window.__androidClipboardText = 'clip-after-copy'; [...document.querySelectorAll('#keyBar button')].find(b => ['Win', 'Super', '⌘'].includes(b.textContent)).click()",
                android_sid,
            )
            cdp.call("Input.imeSetComposition", {"text": "v", "selectionStart": 1, "selectionEnd": 1}, session_id=android_sid)
            cdp.evaluate(
                """(async () => {
                  const field = document.getElementById('softKeyboard');
                  field.value = '\\u200bv';
                  field.dispatchEvent(new CompositionEvent('compositionend', {data: 'v', bubbles: true}));
                  field.dispatchEvent(new InputEvent('input', {inputType: 'insertFromComposition', data: 'v', bubbles: true}));
                })()""",
                android_sid,
            )
            wait_until(
                lambda: len(cdp.evaluate("window.__androidFrames", android_sid) or []) >= 4,
                "Timed out waiting for post-copy Meta + composing v frames",
            )
            post_copy_posts = cdp.evaluate("window.__androidClipboardPosts.slice()", android_sid)
            if post_copy_posts:
                raise RuntimeError(f"Meta + composing c did not claim remote clipboard ownership: posts={post_copy_posts!r}")
            cdp.evaluate(
                "window.__androidFrames.length = 0; [...document.querySelectorAll('#keyBar button')].find(b => ['Win', 'Super', '⌘'].includes(b.textContent)).click()",
                android_sid,
            )
            cdp.call("Input.imeSetComposition", {"text": "ㅎ", "selectionStart": 1, "selectionEnd": 1}, session_id=android_sid)
            non_ascii_mid = cdp.evaluate("window.__androidFrames.slice()", android_sid)
            if non_ascii_mid != [{"op": 5, "mods": 8, "code": "MetaLeft"}]:
                raise RuntimeError(f"Meta + composing non-ASCII fired premature shortcut: {non_ascii_mid!r}")
            cdp.call("Input.insertText", {"text": "한"}, session_id=android_sid)
            non_ascii_frames = cdp.evaluate("window.__androidFrames.slice()", android_sid)
            non_ascii_pressed = cdp.evaluate(
                "[...document.querySelectorAll('#keyBar button')].find(b => ['Win', 'Super', '⌘'].includes(b.textContent))?.getAttribute('aria-pressed')",
                android_sid,
            )
            expected_non_ascii = [
                {"op": 5, "mods": 8, "code": "MetaLeft"},
                {"op": 7, "text": "한"},
                {"op": 6, "mods": 0, "code": "MetaLeft"},
            ]
            if non_ascii_frames != expected_non_ascii or non_ascii_pressed != "false":
                raise RuntimeError(f"Meta + composing non-ASCII commit failed: pressed={non_ascii_pressed!r} expected={expected_non_ascii!r} actual={non_ascii_frames!r}")
            cdp.evaluate(
                "window.__androidFrames.length = 0; [...document.querySelectorAll('#keyBar button')].find(b => b.textContent === 'Ctrl').click(); [...document.querySelectorAll('#keyBar button')].find(b => b.textContent === 'Alt').click()",
                android_sid,
            )
            cdp.call("Input.imeSetComposition", {"text": "t", "selectionStart": 1, "selectionEnd": 1}, session_id=android_sid)
            cdp.evaluate(
                """(async () => {
                  const field = document.getElementById('softKeyboard');
                  field.value = '\\u200bt';
                  field.dispatchEvent(new CompositionEvent('compositionend', {data: 't', bubbles: true}));
                  field.dispatchEvent(new InputEvent('input', {inputType: 'insertFromComposition', data: 't', bubbles: true}));
                  await new Promise(resolve => setTimeout(resolve, 10));
                })()""",
                android_sid,
            )
            ctrl_alt_frames = cdp.evaluate("window.__androidFrames.slice()", android_sid)
            expected_ctrl_alt = [
                {"op": 5, "mods": 2, "code": "ControlLeft"},
                {"op": 5, "mods": 6, "code": "AltLeft"},
                {"op": 5, "mods": 6, "code": "KeyT"},
                {"op": 6, "mods": 6, "code": "KeyT"},
                {"op": 6, "mods": 4, "code": "ControlLeft"},
                {"op": 6, "mods": 0, "code": "AltLeft"},
            ]
            if ctrl_alt_frames != expected_ctrl_alt:
                raise RuntimeError(f"Ctrl+Alt + composing t failed: expected={expected_ctrl_alt!r} actual={ctrl_alt_frames!r}")
            cdp.evaluate(
                "window.__androidFrames.length = 0; [...document.querySelectorAll('#keyBar button')].find(b => b.textContent === 'Ctrl').click()",
                android_sid,
            )
            cdp.call("Input.imeSetComposition", {"text": "1", "selectionStart": 1, "selectionEnd": 1}, session_id=android_sid)
            cdp.evaluate(
                """(async () => {
                  const field = document.getElementById('softKeyboard');
                  field.value = '\\u200b1';
                  field.dispatchEvent(new CompositionEvent('compositionend', {data: '1', bubbles: true}));
                  field.dispatchEvent(new InputEvent('input', {inputType: 'insertFromComposition', data: '1', bubbles: true}));
                  await new Promise(resolve => setTimeout(resolve, 10));
                })()""",
                android_sid,
            )
            ctrl_digit_frames = cdp.evaluate("window.__androidFrames.slice()", android_sid)
            expected_ctrl_digit = [
                {"op": 5, "mods": 2, "code": "ControlLeft"},
                {"op": 5, "mods": 2, "code": "Digit1"},
                {"op": 6, "mods": 2, "code": "Digit1"},
                {"op": 6, "mods": 0, "code": "ControlLeft"},
            ]
            if ctrl_digit_frames != expected_ctrl_digit:
                raise RuntimeError(f"Ctrl + composing digit 1 failed: expected={expected_ctrl_digit!r} actual={ctrl_digit_frames!r}")
            cdp.evaluate("window.__androidFrames.length = 0", android_sid)
            cdp.call("Input.imeSetComposition", {"text": "pre", "selectionStart": 3, "selectionEnd": 3}, session_id=android_sid)
            cdp.evaluate(
                "[...document.querySelectorAll('#keyBar button')].find(b => ['Win', 'Super', '⌘'].includes(b.textContent)).click()",
                android_sid,
            )
            cdp.call("Input.imeSetComposition", {"text": "", "selectionStart": 0, "selectionEnd": 0}, session_id=android_sid)
            cdp.call("Input.imeSetComposition", {"text": "c", "selectionStart": 1, "selectionEnd": 1}, session_id=android_sid)
            cdp.evaluate(
                """(async () => {
                  const field = document.getElementById('softKeyboard');
                  field.value = '\\u200bc';
                  field.dispatchEvent(new CompositionEvent('compositionend', {data: 'c', bubbles: true}));
                  field.dispatchEvent(new InputEvent('input', {inputType: 'insertFromComposition', data: 'c', bubbles: true}));
                  await new Promise(resolve => setTimeout(resolve, 10));
                })()""",
                android_sid,
            )
            pre_meta_frames = cdp.evaluate("window.__androidFrames.slice()", android_sid)
            expected_pre_meta = [{"op": 7, "text": "pre"}, *meta_shortcut("KeyC")]
            if pre_meta_frames != expected_pre_meta:
                raise RuntimeError(f"Composing prefix + Meta + composing c failed: expected={expected_pre_meta!r} actual={pre_meta_frames!r}")
            cdp.evaluate(
                "window.__androidFrames.length = 0; [...document.querySelectorAll('#keyBar button')].find(b => b.textContent === 'Shift').click()",
                android_sid,
            )
            cdp.call("Input.imeSetComposition", {"text": "C", "selectionStart": 1, "selectionEnd": 1}, session_id=android_sid)
            shift_mid_frames = cdp.evaluate("window.__androidFrames.slice()", android_sid)
            if shift_mid_frames != [{"op": 5, "mods": 1, "code": "ShiftLeft"}]:
                raise RuntimeError(f"Shift-only + composing single char hijacked shortcut: {shift_mid_frames!r}")
            cdp.call("Input.imeSetComposition", {"text": "Cat", "selectionStart": 3, "selectionEnd": 3}, session_id=android_sid)
            cdp.call("Input.insertText", {"text": "Cat"}, session_id=android_sid)
            cdp.call("Input.imeSetComposition", {"text": "hello", "selectionStart": 5, "selectionEnd": 5}, session_id=android_sid)
            cdp.call("Input.insertText", {"text": "hello"}, session_id=android_sid)
            cdp.call("Input.imeSetComposition", {"text": "한국어", "selectionStart": 3, "selectionEnd": 3}, session_id=android_sid)
            cdp.call("Input.insertText", {"text": "한국어"}, session_id=android_sid)
            plain_comp_frames = cdp.evaluate("window.__androidFrames.slice()", android_sid)
            expected_plain_comp = [
                {"op": 5, "mods": 1, "code": "ShiftLeft"},
                {"op": 7, "text": "Cat"},
                {"op": 6, "mods": 0, "code": "ShiftLeft"},
                {"op": 7, "text": "hello"},
                {"op": 7, "text": "한국어"},
            ]
            if plain_comp_frames != expected_plain_comp:
                raise RuntimeError(f"Shift/Latin/CJK composition regressed: expected={expected_plain_comp!r} actual={plain_comp_frames!r}")

            def finish_android_composition():
                cdp.evaluate(
                    """(async () => {
                      const field = document.getElementById('softKeyboard');
                      field.value = '\\u200bthe';
                      field.dispatchEvent(new CompositionEvent('compositionend', {data: 'the', bubbles: true}));
                      field.dispatchEvent(new InputEvent('input', {inputType: 'insertFromComposition', data: 'the', bubbles: true}));
                      await new Promise(resolve => setTimeout(resolve, 10));
                    })()""",
                    android_sid,
                )

            cdp.call("Input.insertText", {"text": "teh"}, session_id=android_sid)
            cdp.call("Input.imeSetComposition", {"text": "the", "selectionStart": 3, "selectionEnd": 3}, session_id=android_sid)
            cdp.evaluate("window.__androidFrames.length = 0", android_sid)
            cdp.call("Input.dispatchKeyEvent", {"type": "rawKeyDown", "key": "Control", "code": "ControlLeft", "windowsVirtualKeyCode": 17, "modifiers": 2}, session_id=android_sid)
            finish_android_composition()
            cdp.call("Input.dispatchKeyEvent", {"type": "keyUp", "key": "Control", "code": "ControlLeft", "windowsVirtualKeyCode": 17, "modifiers": 0}, session_id=android_sid)
            hw_ctrl_frames = cdp.evaluate("window.__androidFrames.slice()", android_sid)
            expected_hw_ctrl = [
                {"op": 5, "mods": 2, "code": "ControlLeft"},
                {"op": 6, "mods": 0, "code": "ControlLeft"},
            ]
            if hw_ctrl_frames != expected_hw_ctrl:
                raise RuntimeError(f"Hardware Ctrl hold during active composition leaked stale diff: expected={expected_hw_ctrl!r} actual={hw_ctrl_frames!r}")
            cdp.call("Input.dispatchKeyEvent", {"type": "rawKeyDown", "key": "Control", "code": "ControlLeft", "windowsVirtualKeyCode": 17, "modifiers": 2}, session_id=android_sid)
            cdp.call("Input.insertText", {"text": "teh"}, session_id=android_sid)
            cdp.call("Input.imeSetComposition", {"text": "the", "selectionStart": 3, "selectionEnd": 3}, session_id=android_sid)
            cdp.evaluate("window.__androidFrames.length = 0", android_sid)
            cdp.call("Input.dispatchKeyEvent", {"type": "rawKeyDown", "key": "a", "code": "KeyA", "windowsVirtualKeyCode": 65, "modifiers": 2}, session_id=android_sid)
            cdp.call("Input.dispatchKeyEvent", {"type": "keyUp", "key": "a", "code": "KeyA", "windowsVirtualKeyCode": 65, "modifiers": 2}, session_id=android_sid)
            cdp.call("Input.dispatchKeyEvent", {"type": "keyUp", "key": "Control", "code": "ControlLeft", "windowsVirtualKeyCode": 17, "modifiers": 0}, session_id=android_sid)
            finish_android_composition()
            hw_ctrla_frames = cdp.evaluate("window.__androidFrames.slice()", android_sid)
            expected_hw_ctrla = [
                {"op": 5, "mods": 2, "code": "KeyA"},
                {"op": 6, "mods": 2, "code": "KeyA"},
                {"op": 6, "mods": 0, "code": "ControlLeft"},
            ]
            if hw_ctrla_frames != expected_hw_ctrla:
                raise RuntimeError(f"Hardware Ctrl+A during active composition leaked stale diff: expected={expected_hw_ctrla!r} actual={hw_ctrla_frames!r}")
            cdp.call("Input.dispatchKeyEvent", {"type": "rawKeyDown", "key": "Control", "code": "ControlLeft", "windowsVirtualKeyCode": 17, "modifiers": 2}, session_id=android_sid)
            cdp.call("Input.insertText", {"text": "teh"}, session_id=android_sid)
            cdp.call("Input.imeSetComposition", {"text": "the", "selectionStart": 3, "selectionEnd": 3}, session_id=android_sid)
            ctrlv_res = cdp.evaluate(
                """(async () => {
                  const field = document.getElementById('softKeyboard');
                  window.__androidFrames.length = 0;
                  const down = new KeyboardEvent('keydown', {key: 'v', code: 'KeyV', keyCode: 86, ctrlKey: true, bubbles: true, cancelable: true});
                  field.dispatchEvent(down);
                  window.dispatchEvent(new Event('paste', {bubbles: true, cancelable: true}));
                  field.value = '\\u200bthe';
                  field.dispatchEvent(new CompositionEvent('compositionend', {data: 'the', bubbles: true}));
                  field.dispatchEvent(new InputEvent('input', {inputType: 'insertFromComposition', data: 'the', bubbles: true}));
                  field.dispatchEvent(new KeyboardEvent('keyup', {key: 'v', code: 'KeyV', keyCode: 86, ctrlKey: true, bubbles: true, cancelable: true}));
                  await new Promise(resolve => setTimeout(resolve, 25));
                  return {defaultPrevented: down.defaultPrevented, frames: window.__androidFrames.slice()};
                })()""",
                android_sid,
            )
            cdp.call("Input.dispatchKeyEvent", {"type": "keyUp", "key": "Control", "code": "ControlLeft", "windowsVirtualKeyCode": 17, "modifiers": 0}, session_id=android_sid)
            if ctrlv_res["defaultPrevented"] or any(f.get("op") == 7 or f.get("code") == "Backspace" for f in ctrlv_res["frames"]):
                raise RuntimeError(f"Unprevented native Ctrl+V during active composition leaked stale diff: {ctrlv_res!r}")
            bfs_res = cdp.evaluate(
                """(async () => {
                  const field = document.getElementById('softKeyboard');
                  const keyBtn = (label) => [...document.querySelectorAll('#keyBar button')].find(b => b.textContent === label);
                  const shiftBtn = keyBtn('Shift');
                  const settle = () => new Promise(resolve => setTimeout(resolve, 15));
                  const failures = [];
                  const check = (name, expected, button) => {
                    const actual = window.__androidFrames.splice(0);
                    const pressed = button.getAttribute('aria-pressed');
                    if (pressed !== 'false' || JSON.stringify(actual) !== JSON.stringify(expected)) {
                      failures.push({name, pressed, expected, actual});
                    }
                  };
                  const preedit = (text, data = text) => {
                    field.dispatchEvent(new CompositionEvent('compositionstart', {bubbles: true}));
                    field.value = '\\u200b' + text;
                    field.dispatchEvent(new InputEvent('input', {inputType: 'insertCompositionText', data, isComposing: true, bubbles: true}));
                  };
                  field.blur();
                  field.focus();
                  window.__androidFrames.length = 0;
                  preedit('a');
                  field.dispatchEvent(new CompositionEvent('compositionend', {data: 'a', bubbles: true}));
                  preedit('ab', 'b');
                  shiftBtn.click();
                  field.dispatchEvent(new CompositionEvent('compositionend', {data: 'b', bubbles: true}));
                  field.dispatchEvent(new InputEvent('input', {inputType: 'insertFromComposition', data: 'b', bubbles: true}));
                  await settle();
                  shiftBtn.click();
                  check('compositionend->compositionstart->Shift', [
                    {op: 7, text: 'a'},
                    {op: 5, mods: 1, code: 'ShiftLeft'},
                    {op: 6, mods: 0, code: 'ShiftLeft'},
                  ], shiftBtn);
                  const ctrlBtn = keyBtn('Ctrl');
                  ctrlBtn.click();
                  preedit('ab');
                  field.dispatchEvent(new CompositionEvent('compositionend', {data: 'ab', bubbles: true}));
                  preedit('abx', 'x');
                  field.dispatchEvent(new CompositionEvent('compositionend', {data: 'x', bubbles: true}));
                  await settle();
                  check('Ctrl+multichar->next composition', [
                    {op: 5, mods: 2, code: 'ControlLeft'},
                    {op: 7, text: 'ab'},
                    {op: 6, mods: 0, code: 'ControlLeft'},
                    {op: 7, text: 'x'},
                  ], ctrlBtn);
                  for (const [data, commit] of [['테스트', true], ['한', false]]) {
                    field.focus();
                    shiftBtn.click();
                    preedit(data);
                    if (commit) field.dispatchEvent(new CompositionEvent('compositionend', {data, bubbles: true}));
                    field.blur();
                    check('blur ' + data, [
                      {op: 5, mods: 1, code: 'ShiftLeft'},
                      ...(commit ? [{op: 7, text: data}] : []),
                      {op: 6, mods: 0, code: 'ShiftLeft'},
                    ], shiftBtn);
                    await settle();
                    field.dispatchEvent(new InputEvent('input', {inputType: 'insertFromComposition', data, bubbles: true}));
                    check('late input ' + data, [], shiftBtn);
                  }
                  const dock = document.getElementById('dockKeyboard');
                  field.focus();
                  for (const finish of [shiftBtn, dock]) {
                    if (finish === dock) dock.click();
                    const shift = keyBtn('Shift');
                    shift.click();
                    preedit('a');
                    field.dispatchEvent(new CompositionEvent('compositionend', {data: 'a', bubbles: true}));
                    finish.click();
                    await settle();
                    check(finish === dock ? 'Shift + A on close' : 'Shift unlatch', [
                      {op: 5, mods: 1, code: 'ShiftLeft'},
                      {op: 5, mods: 1, code: 'KeyA'},
                      {op: 6, mods: 1, code: 'KeyA'},
                      {op: 6, mods: 0, code: 'ShiftLeft'},
                    ], shift);
                  }
                  return failures;
                })()""",
                android_sid,
            )
            if bfs_res:
                raise RuntimeError(f"Composition race regression checks failed: {bfs_res!r}")
            run_soft_keyboard_selection_checks(cdp, android_sid, "window.__androidFrames", check_latched=True)
            cdp.evaluate("window.__androidStream?.getTracks().forEach(t => t.stop())", android_sid)
        finally:
            cdp.call("Target.closeTarget", {"targetId": android_tid})
        cdp.call("Page.bringToFront", {}, session_id=session_id)
        run_soft_keyboard_selection_checks(cdp, session_id, "window.__imeFrames", check_latched=False)
    finally:
        cdp.evaluate(
            "window.fetch = window.__imeFetch; delete window.__imeFetch; "
            "RTCPeerConnection.prototype.createDataChannel = window.__imeOriginalCreateDC; delete window.__imeOriginalCreateDC",
            session_id,
        )
