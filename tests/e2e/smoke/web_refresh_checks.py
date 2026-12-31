"""Real-browser Chrome CDP checks for viewer refresh-rate probing and live FPS upgrades."""

from __future__ import annotations

import copy
import threading
import time
from typing import Any

from .web_harness import LOOPBACK_JS, _wait_next, _wait_until, assert_no_browser_errors, cdp_case, max_h264_level


_RAF_HARNESS_JS = """
(() => {
  window.__rafCfg = window.__rafCfg || { dt: 16.67, seq: [] };
  window.__rafCalls = 0;
  let now = 1000;
  let nextId = 1;
  const timers = new Map();
  window.requestAnimationFrame = (cb) => {
    window.__rafCalls += 1;
    const id = nextId++;
    const timer = setTimeout(() => {
      timers.delete(id);
      const cfg = window.__rafCfg;
      const step = cfg.seq.length ? cfg.seq.shift() : cfg.dt;
      now += step;
      cb(now);
    }, 1);
    timers.set(id, timer);
    return id;
  };
  window.cancelAnimationFrame = (id) => {
    const timer = timers.get(id);
    if (timer !== undefined) {
      clearTimeout(timer);
      timers.delete(id);
    }
  };
})();
"""

_VISIBILITY_STUB_JS = """
(() => {
  window.__visState = 'visible';
  Object.defineProperty(document, 'visibilityState', {
    configurable: true,
    get() { return window.__visState; },
  });
  window.addEventListener('pagehide', () => { window.__visState = 'hidden'; });
})();
"""

_DECODER_120_STUB_JS = """
(() => {
  const mc = navigator.mediaCapabilities;
  if (!mc || typeof mc.decodingInfo !== 'function') return;
  mc.decodingInfo = async () => ({ supported: true, smooth: true, powerEfficient: true });
})();
"""

_LOOPBACK_VIDEO_JS = LOOPBACK_JS + """
(() => {
  const origFetch = window.fetch.bind(window);
  window.__streamHandled = [];
  window.fetch = async (path, options) => {
    const res = await origFetch(path, options);
    if (typeof path === 'string' && path.endsWith('/stream')) {
      const status = res.status;
      const origText = res.text.bind(res);
      res.text = async () => {
        const body = await origText();
        setTimeout(() => { window.__streamHandled.push(status); }, 0);
        return body;
      };
      return res;
    }
    if (path !== '/api/offer') return res;
    const data = await res.json();
    return window.__answerLoopback(options, data.sessionID, {small: true, manual: true});
  };
})();
"""


def _display(disp_id: str, hz: int) -> dict[str, Any]:
    return {
        "id": disp_id,
        "name": f"Display {hz}Hz",
        "width": 1920,
        "height": 1080,
        "pixelWidth": 1920,
        "pixelHeight": 1080,
        "refreshRate": hz,
        "primary": True,
        "isPrimary": True,
        "isVirtual": False,
    }


def _check_startup_jitter_and_playing_upgrade(
    ws_url: str,
    url: str,
    status_state: dict[str, Any],
    offer_requests: list[dict[str, Any]],
    stream_requests: list[tuple[str, dict[str, Any]]],
    race_hooks: dict[str, Any],
) -> None:
    status_state["platform"] = "windows"
    status_state["codecs"] = ["H264"]
    status_state["displays"] = [_display("hz-120-play", 120)]

    # 1) Startup probe skips initial slow intervals and reaches 120 Hz.
    src1 = (
        "localStorage.clear();\n"
        "window.__rafCfg = { dt: 8.33, seq: [0, 75, 75, 16.67, 16.67, 16.67, 16.67, 16.67, 16.67] };\n"
        + _RAF_HARNESS_JS
        + _DECODER_120_STUB_JS
        + "RTCPeerConnection.prototype.setRemoteDescription = async () => {};\n"
    )
    with cdp_case(ws_url, src1) as (cdp, _target, session, diag):
        offers_before = len(offer_requests)
        streams_before = len(stream_requests)
        cdp.call("Page.navigate", {"url": url}, session_id=session)
        offer = _wait_next(offer_requests, offers_before, "Jitter-skip startup did not send /api/offer")
        _wait_until(
            lambda: offer.get("fps") == 120 or any(b.get("fps") == 120 for _, b in stream_requests[streams_before:]),
            f"Startup probe failed to skip noisy frames and reach 120 fps: offer={offer.get('fps')}, streams={stream_requests[streams_before:]!r}",
        )
        if max_h264_level(offer.get("sdp", "")) < 0x33:
            raise RuntimeError(f"Expected 120Hz H.264 level >= 0x33, got 0x{max_h264_level(offer.get('sdp', '')):02x}")
        assert_no_browser_errors(diag, "startup-jitter-skip")

    # 2) Startup at 60 Hz upgrades to 120 Hz on video playing and retries after a failed /stream POST.
    src2 = (
        "localStorage.clear();\n"
        "window.__rafCfg = { dt: 16.67, seq: [0, 40, 40, 8, 8, 8, 8, 16.67, 16.67, 16.67, 16.67, 16.67, 16.67, 16.67, 16.67, 16.67, 16.67] };\n"
        + _RAF_HARNESS_JS
        + _VISIBILITY_STUB_JS
        + _DECODER_120_STUB_JS
        + _LOOPBACK_VIDEO_JS
    )
    with cdp_case(ws_url, src2) as (cdp, _target, session, diag):
        try:
            offers_before = len(offer_requests)
            streams_before = len(stream_requests)
            cdp.call("Page.navigate", {"url": url}, session_id=session)
            offer = _wait_next(offer_requests, offers_before, "60Hz startup did not send /api/offer")
            _wait_until(
                lambda: (cdp.evaluate("window.__rafCalls", session) or 0) >= 17 and cdp.evaluate("window.__loopbackReady === true", session),
                "Startup rAF probe or WebRTC loopback did not settle",
            )
            time.sleep(0.15)
            if offer.get("fps") != 60:
                raise RuntimeError(f"Expected initial /api/offer fps=60 under 60Hz startup rAF, got {offer.get('fps')!r}")
            lvl = max_h264_level(offer.get("sdp", ""))
            if lvl < 0x33:
                raise RuntimeError(f"Expected upfront 120Hz SDP H.264 level >= 0x33, got 0x{lvl:02x}")
            if len(stream_requests) != streams_before:
                raise RuntimeError(f"Unexpected live stream update before playing upgrade: {stream_requests[streams_before:]!r}")

            # Inject a single HTTP 500 on /stream and verify retry on visibilitychange.
            race_hooks["fail_stream_once"] = True
            cdp.evaluate("window.__rafCfg = { dt: 8.33, seq: [] };", session)
            cdp.evaluate("window.__startLoopbackVideo()", session)
            first_path, first_body = _wait_next(
                stream_requests,
                streams_before,
                "Video playing did not trigger 120Hz re-probe and /stream POST",
            )
            if first_body.get("fps") != 120 or first_body.get("maxBitrateMbps") is not None:
                raise RuntimeError(f"Unexpected first /stream payload on {first_path}: {first_body!r}")
            if len(offer_requests) != offers_before + 1:
                raise RuntimeError("120Hz upgrade on video playing unexpectedly reconnected")

            ui_state = cdp.evaluate(
                """(() => {
                  const saved = JSON.parse(localStorage.getItem('tailremote.display.hz-120-play') || '{}');
                  const btn = document.querySelector('#qualityButton .btnLabel');
                  return { fps: saved.fps, badge: btn?.textContent?.trim() };
                })()""",
                session,
            )
            if ui_state != {"fps": 120, "badge": "Maxxing"}:
                raise RuntimeError(f"Expected persisted fps=120 and Maxxing badge after upgrade, got {ui_state!r}")

            _wait_until(
                lambda: 500 in (cdp.evaluate("window.__streamHandled", session) or []),
                "Browser did not finish handling injected HTTP 500",
            )
            raf_after_upgrade = cdp.evaluate("window.__rafCalls", session)
            streams_after_fail = len(stream_requests)

            # Dispatch visibilitychange to trigger retry.
            cdp.evaluate(
                """(() => {
                  window.__visState = 'hidden';
                  document.dispatchEvent(new Event('visibilitychange'));
                  window.__visState = 'visible';
                  document.dispatchEvent(new Event('visibilitychange'));
                })()""",
                session,
            )
            retry_path, retry_body = _wait_next(
                stream_requests,
                streams_after_fail,
                "Failed applyViewerFps did not retry on subsequent visibilitychange (cur.fps corrupted)",
            )
            if retry_body.get("fps") != 120 or retry_body.get("maxBitrateMbps") is not None:
                raise RuntimeError(f"Unexpected retry /stream payload on {retry_path}: {retry_body!r}")
            if len(offer_requests) != offers_before + 1:
                raise RuntimeError("Retry after failed applyViewerFps unexpectedly reconnected")

            _wait_until(
                lambda: 200 in (cdp.evaluate("window.__streamHandled", session) or []),
                "Browser did not finish handling retry HTTP 200",
            )
            if cdp.evaluate("window.__rafCalls", session) != raf_after_upgrade:
                raise RuntimeError("Extra rAF probe ran after viewerHz already reached hostRefreshTier()")

            # After succeeding, another visibilitychange must send zero extra /stream POSTs.
            streams_after_ok = len(stream_requests)
            cdp.evaluate(
                """(() => {
                  window.__visState = 'hidden';
                  document.dispatchEvent(new Event('visibilitychange'));
                  window.__visState = 'visible';
                  document.dispatchEvent(new Event('visibilitychange'));
                })()""",
                session,
            )
            time.sleep(0.15)
            if len(stream_requests) != streams_after_ok:
                raise RuntimeError(f"Unexpected duplicate /stream POST after cur.fps succeeded: {stream_requests[streams_after_ok:]!r}")

            cdp.evaluate("window.__stopLoopbackVideo()", session)
            assert_no_browser_errors(diag, "playing-upgrade-and-retry", allowed_http=("HTTP 500",))
        finally:
            race_hooks.pop("fail_stream_once", None)


def _check_data_saver_and_visibility_reprobes(
    ws_url: str,
    url: str,
    status_state: dict[str, Any],
    offer_requests: list[dict[str, Any]],
    stream_requests: list[tuple[str, dict[str, Any]]],
    race_hooks: dict[str, Any],
) -> None:
    status_state["platform"] = "windows"
    status_state["codecs"] = ["H264"]
    status_state["displays"] = [_display("hz-120-ds", 120)]

    # 3) Starting in Data Saver skips repeat probes on playing, then disabling Data Saver
    #    triggers one bounded re-probe that upgrades 60 -> 120 fps live without reconnecting.
    src3 = (
        "localStorage.clear();\n"
        "localStorage.setItem('tailremote.lastDisplay', 'hz-120-ds');\n"
        "localStorage.setItem('tailremote.display.hz-120-ds', JSON.stringify({ dataSaver: true }));\n"
        "window.__rafCfg = { dt: 16.67, seq: [] };\n"
        + _RAF_HARNESS_JS
        + _VISIBILITY_STUB_JS
        + _DECODER_120_STUB_JS
        + "RTCPeerConnection.prototype.setRemoteDescription = async () => {};\n"
    )
    with cdp_case(ws_url, src3) as (cdp, _target, session, diag):
        try:
            offers_before = len(offer_requests)
            streams_before = len(stream_requests)
            cdp.call("Page.navigate", {"url": url}, session_id=session)
            offer = _wait_next(offer_requests, offers_before, "Data Saver 120Hz host did not send /api/offer")
            _wait_until(
                lambda: (cdp.evaluate("window.__rafCalls", session) or 0) >= 17,
                "Data Saver startup rAF probe did not finish",
            )
            if offer.get("fps") != 30 or offer.get("maxBitrateMbps") != 3:
                raise RuntimeError(f"Unexpected Data Saver offer on 120Hz host: fps={offer.get('fps')}, bitrate={offer.get('maxBitrateMbps')}")
            if max_h264_level(offer.get("sdp", "")) < 0x33:
                raise RuntimeError("Data Saver offer on 120Hz host did not negotiate 120Hz H.264 SDP level")

            time.sleep(0.1)
            raf_in_saver = cdp.evaluate("window.__rafCalls", session)
            cdp.evaluate(
                """(() => {
                  document.getElementById('screen').dispatchEvent(new Event('playing'));
                  window.__visState = 'hidden';
                  document.dispatchEvent(new Event('visibilitychange'));
                  window.__visState = 'visible';
                  document.dispatchEvent(new Event('visibilitychange'));
                })()""",
                session,
            )
            time.sleep(0.15)
            if cdp.evaluate("window.__rafCalls", session) != raf_in_saver:
                raise RuntimeError("Repeat rAF probe ran while in Data Saver mode")

            stream_gate = threading.Event()
            stream_seen = threading.Event()
            race_hooks["stream_post_gate"] = stream_gate
            race_hooks["stream_post_seen"] = stream_seen
            cdp.evaluate("window.__rafCfg = { dt: 8.33, seq: [] };", session)
            cdp.evaluate(
                """(() => {
                  document.getElementById('qualityButton').click();
                  const btn = document.querySelector('#panel .segmented button');
                  if (!btn) throw new Error('Auto button missing');
                  btn.click();
                })()""",
                session,
            )
            if not stream_seen.wait(timeout=5.0):
                raise RuntimeError("Timed out holding Data Saver disable /stream POST")
            cdp.evaluate(
                """(() => {
                  document.getElementById('screen').dispatchEvent(new Event('playing'));
                  window.__visState = 'hidden';
                  document.dispatchEvent(new Event('visibilitychange'));
                  window.__visState = 'visible';
                  document.dispatchEvent(new Event('visibilitychange'));
                })()""",
                session,
            )
            time.sleep(0.1)
            if len(stream_requests) != streams_before + 1:
                raise RuntimeError(
                    f"Concurrent /stream request arrived while Data Saver POST was held: {stream_requests[streams_before:]!r}"
                )
            race_hooks.pop("stream_post_gate", None)
            race_hooks.pop("stream_post_seen", None)
            stream_gate.set()
            _wait_until(
                lambda: any(b.get("fps") == 120 and b.get("maxBitrateMbps") is None for _, b in stream_requests[streams_before:]),
                f"Disabling Data Saver did not upgrade live stream to 120 fps: {stream_requests[streams_before:]!r}",
            )
            time.sleep(0.1)
            sent_fps = [b.get("fps") for _, b in stream_requests[streams_before:]]
            if sent_fps != [60, 120]:
                raise RuntimeError(f"Expected serialized [60, 120] /stream updates with zero duplicates, got {sent_fps!r}")
            if len(offer_requests) != offers_before + 1:
                raise RuntimeError("Disabling Data Saver and upgrading to 120 fps unexpectedly reconnected")
            saved_fps = cdp.evaluate("JSON.parse(localStorage.getItem('tailremote.display.hz-120-ds') || '{}').fps", session)
            if saved_fps != 120:
                raise RuntimeError(f"Expected persisted fps=120 after disabling Data Saver, got {saved_fps!r}")
            assert_no_browser_errors(diag, "data-saver-disable-upgrade")
        finally:
            race_hooks.pop("stream_post_gate", None)
            race_hooks.pop("stream_post_seen", None)

    # 4) Visibility recovery: hidden tab skips probes; becoming visible upgrades 60 -> 120 live.
    src4 = (
        "localStorage.clear();\nwindow.__rafCfg = { dt: 16.67, seq: [] };\n"
        + _RAF_HARNESS_JS
        + _VISIBILITY_STUB_JS
        + _DECODER_120_STUB_JS
        + "RTCPeerConnection.prototype.setRemoteDescription = async () => {};\n"
    )
    with cdp_case(ws_url, src4) as (cdp, _target, session, diag):
        offers_before = len(offer_requests)
        streams_before = len(stream_requests)
        cdp.call("Page.navigate", {"url": url}, session_id=session)
        _wait_next(offer_requests, offers_before, "Visibility check did not send /api/offer")
        _wait_until(
            lambda: (cdp.evaluate("window.__rafCalls", session) or 0) >= 17,
            "Visibility check startup rAF probe did not finish",
        )
        time.sleep(0.1)
        raf_before_hide = cdp.evaluate("window.__rafCalls", session)
        cdp.evaluate(
            """(() => {
              window.__rafCfg = { dt: 8.33, seq: [] };
              window.__visState = 'hidden';
              document.dispatchEvent(new Event('visibilitychange'));
              document.getElementById('screen').dispatchEvent(new Event('playing'));
            })()""",
            session,
        )
        time.sleep(0.15)
        if cdp.evaluate("window.__rafCalls", session) != raf_before_hide:
            raise RuntimeError("Repeat rAF probe ran while document was hidden")

        cdp.evaluate("window.__visState = 'visible'; document.dispatchEvent(new Event('visibilitychange'));", session)
        _, body = _wait_next(stream_requests, streams_before, "Becoming visible did not upgrade stream to 120 fps")
        if body.get("fps") != 120:
            raise RuntimeError(f"Expected visibility recovery fps=120, got {body!r}")
        if len(offer_requests) != offers_before + 1:
            raise RuntimeError("Visibility 120Hz upgrade unexpectedly reconnected")
        assert_no_browser_errors(diag, "visibility-upgrade")


def _check_60hz_host_skips_repeat_probes(
    ws_url: str,
    url: str,
    status_state: dict[str, Any],
    offer_requests: list[dict[str, Any]],
    stream_requests: list[tuple[str, dict[str, Any]]],
) -> None:
    status_state["platform"] = "windows"
    status_state["codecs"] = ["H264"]
    status_state["displays"] = [_display("hz-60-host", 60)]

    src60 = (
        "localStorage.clear();\nwindow.__rafCfg = { dt: 16.67, seq: [] };\n"
        + _RAF_HARNESS_JS
        + _VISIBILITY_STUB_JS
        + "RTCPeerConnection.prototype.setRemoteDescription = async () => {};\n"
    )
    with cdp_case(ws_url, src60) as (cdp, _target, session, diag):
        offers_before = len(offer_requests)
        streams_before = len(stream_requests)
        cdp.call("Page.navigate", {"url": url}, session_id=session)
        offer = _wait_next(offer_requests, offers_before, "60Hz host did not send /api/offer")
        _wait_until(
            lambda: (cdp.evaluate("window.__rafCalls", session) or 0) >= 17,
            "60Hz host startup rAF probe did not finish",
        )
        if offer.get("fps") != 60:
            raise RuntimeError(f"Expected 60Hz host offer fps=60, got {offer.get('fps')!r}")

        time.sleep(0.1)
        raf_after_startup = cdp.evaluate("window.__rafCalls", session)

        # Trigger playing, Data Saver on->off, and visibilitychange hidden->visible.
        cdp.evaluate(
            """(() => {
              document.getElementById('screen').dispatchEvent(new Event('playing'));
              document.getElementById('qualityButton').click();
              const btns = document.querySelectorAll('#panel .segmented button');
              btns[1].click();
              btns[0].click();
              window.__visState = 'hidden';
              document.dispatchEvent(new Event('visibilitychange'));
              window.__visState = 'visible';
              document.dispatchEvent(new Event('visibilitychange'));
            })()""",
            session,
        )
        _wait_until(
            lambda: len(stream_requests) >= streams_before + 2,
            "Data Saver toggle on 60Hz host did not complete",
        )
        time.sleep(0.15)
        raf_after_triggers = cdp.evaluate("window.__rafCalls", session)
        if raf_after_triggers != raf_after_startup:
            raise RuntimeError(
                f"60Hz host ran unexpected repeat rAF probes: startup={raf_after_startup}, after={raf_after_triggers}"
            )
        assert_no_browser_errors(diag, "60hz-host-no-repeat")


def _check_display_switch_and_native_chrome(
    ws_url: str,
    url: str,
    status_state: dict[str, Any],
    offer_requests: list[dict[str, Any]],
    stream_requests: list[tuple[str, dict[str, Any]]],
    race_hooks: dict[str, Any],
) -> None:
    # 5) Refresh upgrade during an in-flight /display switch defers /stream until /display completes.
    disp_60 = _display("disp-60", 60)
    disp_120 = {**_display("disp-120", 120), "primary": False, "isPrimary": False}
    status_state["platform"] = "windows"
    status_state["codecs"] = ["H264"]
    status_state["displays"] = [disp_60, disp_120]

    src5 = (
        "localStorage.clear();\n"
        "window.__rafCfg = { dt: 16.67, seq: [] };\n"
        + _RAF_HARNESS_JS
        + _VISIBILITY_STUB_JS
        + _DECODER_120_STUB_JS
        + "RTCPeerConnection.prototype.setRemoteDescription = async () => {};\n"
        + "Object.defineProperty(RTCPeerConnection.prototype, 'connectionState', { configurable: true, get: () => 'connected' });\n"
    )
    with cdp_case(ws_url, src5) as (cdp, _target, session, diag):
        try:
            offers_before = len(offer_requests)
            streams_before = len(stream_requests)
            cdp.call("Page.navigate", {"url": url}, session_id=session)
            _wait_next(offer_requests, offers_before, "Display switch race check did not send /api/offer")
            _wait_until(
                lambda: (cdp.evaluate("window.__rafCalls", session) or 0) >= 17,
                "Display switch race check startup rAF probe did not finish",
            )
            display_gate = threading.Event()
            display_seen = threading.Event()
            race_hooks["display_post_gate"] = display_gate
            race_hooks["display_post_seen"] = display_seen
            cdp.evaluate("document.querySelector('.disp-item[data-display-id=\"disp-120\"]').click()", session)
            if not display_seen.wait(timeout=5.0):
                raise RuntimeError("Timed out holding seamless /display POST")
            cdp.evaluate(
                """(() => {
                  window.__rafCfg = { dt: 8.33, seq: [] };
                  window.__visState = 'hidden';
                  document.dispatchEvent(new Event('visibilitychange'));
                  window.__visState = 'visible';
                  document.dispatchEvent(new Event('visibilitychange'));
                })()""",
                session,
            )
            _wait_until(
                lambda: cdp.evaluate("JSON.parse(localStorage.getItem('tailremote.display.disp-120') || '{}').fps === 120", session),
                "Refresh probe did not finish while /display was in flight",
            )
            if len(stream_requests) != streams_before:
                raise RuntimeError(f"/stream fired before pending /display completed: {stream_requests[streams_before:]!r}")
            race_hooks.pop("display_post_gate", None)
            race_hooks.pop("display_post_seen", None)
            display_gate.set()
            _, body = _wait_next(stream_requests, streams_before, "Pending refresh upgrade did not reconcile after /display")
            if body.get("fps") != 120 or len(offer_requests) != offers_before + 1:
                raise RuntimeError(f"Unexpected post-display reconciliation: body={body!r}, offers={len(offer_requests) - offers_before}")
            assert_no_browser_errors(diag, "display-switch-reconcile")
        finally:
            race_hooks.pop("display_post_gate", None)
            race_hooks.pop("display_post_seen", None)

    # 6) Native Chrome path: unmodified rAF, MediaCapabilities, and real CDP tab visibility switching.
    status_state["platform"] = "windows"
    status_state["codecs"] = ["H264"]
    status_state["displays"] = [_display("hz-native", 120)]

    native_loopback_js = LOOPBACK_JS + """
    (() => {
      localStorage.clear();
      const origFetch = window.fetch.bind(window);
      window.fetch = async (path, options) => {
        const res = await origFetch(path, options);
        if (path !== '/api/offer') return res;
        const data = await res.json();
        return window.__answerLoopback(options, data.sessionID, {small: true});
      };
    })();
    """
    bg_target = None
    with cdp_case(ws_url, native_loopback_js) as (cdp, target, session, diag):
        try:
            offers_before = len(offer_requests)
            cdp.call("Page.navigate", {"url": url}, session_id=session)
            offer = _wait_next(offer_requests, offers_before, "Native Chrome check did not send /api/offer")
            _wait_until(
                lambda: cdp.evaluate(
                    "(() => { const v = document.getElementById('screen'); return Boolean(v && v.readyState >= 2 && v.videoWidth > 0 && !v.paused); })()",
                    session,
                ),
                "Native Chrome WebRTC video did not start playing",
            )
            time.sleep(0.5)
            native_probe = cdp.evaluate(
                """(async () => {
                  const info = await navigator.mediaCapabilities.decodingInfo({
                    type: 'webrtc',
                    video: { contentType: 'video/H264;packetization-mode=1;profile-level-id=42e033', width: 1920, height: 1080, framerate: 120, bitrate: 29859840 },
                  });
                  return {
                    mcCache: Boolean(localStorage.getItem('tr.mc.v1')),
                    can120: Boolean(info?.supported && info?.smooth),
                    savedFps: JSON.parse(localStorage.getItem('tailremote.display.hz-native') || '{}').fps,
                    vis: document.visibilityState,
                  };
                })()""",
                session,
            )
            if not native_probe or not native_probe["mcCache"] or native_probe["vis"] != "visible":
                raise RuntimeError(f"Native Chrome MediaCapabilities/visibility check failed: {native_probe!r}")
            if offer.get("fps") not in (60, 90, 120) or native_probe["savedFps"] not in (60, 90, 120):
                raise RuntimeError(f"Unexpected native Chrome FPS values: offer={offer.get('fps')!r}, saved={native_probe['savedFps']!r}")
            min_lvl = 0x33 if native_probe["can120"] else 0x2A
            if max_h264_level(offer.get("sdp", "")) < min_lvl:
                raise RuntimeError(f"Native Chrome SDP H.264 level 0x{max_h264_level(offer.get('sdp', '')):02x} < 0x{min_lvl:02x}")

            offers_before_vis = len(offer_requests)
            bg_target = cdp.call("Target.createTarget", {"url": "about:blank"})["targetId"]
            cdp.call("Target.activateTarget", {"targetId": bg_target})
            _wait_until(
                lambda: cdp.evaluate("document.visibilityState", session) == "hidden",
                "CDP tab switch did not hide viewer tab",
            )
            cdp.call("Target.activateTarget", {"targetId": target})
            _wait_until(
                lambda: cdp.evaluate("document.visibilityState", session) == "visible",
                "CDP tab switch did not restore viewer tab visibility",
            )
            time.sleep(0.5)
            after_vis = cdp.evaluate(
                """(() => {
                  const v = document.getElementById('screen');
                  return {
                    vis: document.visibilityState,
                    playing: Boolean(v && !v.paused && v.readyState >= 2),
                    savedFps: JSON.parse(localStorage.getItem('tailremote.display.hz-native') || '{}').fps,
                  };
                })()""",
                session,
            )
            if not after_vis or after_vis["vis"] != "visible" or not after_vis["playing"] or after_vis["savedFps"] not in (60, 90, 120):
                raise RuntimeError(f"Native Chrome post-visibility state invalid: {after_vis!r}")
            if len(offer_requests) != offers_before_vis:
                raise RuntimeError("Native Chrome tab hide/show unexpectedly reconnected")
            status_state["sessions"] = [{"id": "smoke-1", "displayId": "hz-native", "tailVisionMode": "bitrate",
                                         "sourceWidth": 4096, "sourceHeight": 2304, "targetBitrateBps": 6000000}]
            cdp.call("Browser.grantPermissions", {"origin": url.rstrip("/"), "permissions": ["clipboardReadWrite", "clipboardSanitizedWrite"]})
            cdp.evaluate("document.querySelector('#qualityButton').click()", session)
            if "Copy for AI" in cdp.evaluate("document.querySelector('#panel').innerText", session):
                raise RuntimeError("Copy for AI visible with Advanced closed")
            cdp.evaluate("document.querySelector('#panel summary').click()", session)
            cdp.evaluate("[...document.querySelectorAll('#panel details button')].find(b => b.textContent === 'Copy for AI').click()", session, user_gesture=True)
            _wait_until(lambda: cdp.evaluate("navigator.clipboard.readText()", session).startswith("TailRemote stream quality"),
                        "Connected diagnostics did not reach the clipboard")
            copied = cdp.evaluate("navigator.clipboard.readText()", session)
            for field in ["displayId=hz-native", "decodedSize=320x180", "dpr=", "effectiveScale=", "viewerCodec=video/H264",
                          "sourceWidth=4096", "tailVisionMode=bitrate", "receiveBitrateBps=", "targetBitrateBps=6000000"]:
                if field not in copied:
                    raise RuntimeError(f"Missing {field} in connected diagnostics: {copied}")
            assert_no_browser_errors(diag, "native-chrome-refresh")
        finally:
            if bg_target:
                try:
                    cdp.call("Target.closeTarget", {"targetId": bg_target})
                except Exception:
                    pass


def run_refresh_rate_checks(
    ws_url: str,
    url: str,
    status_state: dict[str, Any],
    offer_requests: list[dict[str, Any]],
    stream_requests: list[tuple[str, dict[str, Any]]],
    race_hooks: dict[str, Any],
) -> None:
    saved_status = copy.deepcopy(status_state)
    try:
        _check_startup_jitter_and_playing_upgrade(
            ws_url, url, status_state, offer_requests, stream_requests, race_hooks
        )
        _check_data_saver_and_visibility_reprobes(
            ws_url, url, status_state, offer_requests, stream_requests, race_hooks
        )
        _check_60hz_host_skips_repeat_probes(
            ws_url, url, status_state, offer_requests, stream_requests
        )
        _check_display_switch_and_native_chrome(
            ws_url, url, status_state, offer_requests, stream_requests, race_hooks
        )
    finally:
        status_state.clear()
        status_state.update(saved_status)
