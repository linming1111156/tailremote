"""Real-browser Chrome CDP checks for fullscreen Match Screen and seamless Windows mode changes."""

from __future__ import annotations

import json
import threading
from typing import Any


def run_match_screen_checks(
    cdp: Any,
    session_id: str,
    status_state: dict[str, Any],
    mode_requests: list[tuple[str, dict[str, Any]]],
    offer_requests: list[dict[str, Any]],
    win_modes: list[dict[str, int]],
    race_hooks: dict[str, Any],
    wait_until: Any,
) -> None:
    def read_match_state() -> dict[str, Any]:
        return cdp.evaluate(
            """(() => {
              const btn = document.querySelector('#panel [data-match]');
              const dot = document.getElementById('displayMismatchDot');
              return { label: btn?.textContent?.trim(), disabled: btn?.disabled, dotHidden: dot?.hidden };
            })()""",
            session_id,
        )

    def match_diag() -> dict[str, Any]:
        return {
            "modeRequests": len(mode_requests),
            "lastRequest": mode_requests[-1] if mode_requests else None,
            "ui": cdp.evaluate(
                """(() => {
                  const panel = document.getElementById('panel');
                  const btn = document.querySelector('#panel [data-match]');
                  const fieldset = document.querySelector('#panel fieldset');
                  const dot = document.getElementById('displayMismatchDot');
                  return {
                    path: location.pathname,
                    panelOpen: Boolean(panel?.open),
                    label: btn?.textContent?.trim() ?? null,
                    disabled: btn?.disabled ?? null,
                    hidden: btn?.hidden ?? null,
                    fieldsetDisabled: fieldset?.disabled ?? null,
                    dotHidden: dot?.hidden ?? null,
                  };
                })()""",
                session_id,
            ),
        }

    def load_display_and_open_panel(disp_id: str) -> None:
        expected_name = next(
            (d["name"] for d in status_state.get("displays") or [] if d.get("id") == disp_id),
            "",
        )
        cdp.evaluate("document.getElementById('reconnect').click()", session_id)
        wait_until(
            lambda: cdp.evaluate(
                f"location.pathname === '/display/{disp_id}' && document.getElementById('displayButton')?.textContent?.trim() === {json.dumps(expected_name)}",
                session_id,
            ),
            lambda: f"Timed out loading {disp_id} for notched fullscreen test: {match_diag()!r}",
        )
        cdp.evaluate("document.getElementById('displayButton').click()", session_id)
        wait_until(
            lambda: cdp.evaluate(
                "document.getElementById('panel')?.open === true && Boolean(document.querySelector('#panel [data-match]'))",
                session_id,
            ),
            lambda: f"Timed out opening Display panel for {disp_id}: {match_diag()!r}",
        )

    cdp.evaluate(
        """(() => {
          window.__trMock = { sw: 1280, sh: 832, dpr: 2, stageW: 1280, stageH: 800, fs: true };
          Object.defineProperty(window, 'screen', {
            configurable: true,
            get: () => ({ width: window.__trMock.sw, height: window.__trMock.sh, availWidth: window.__trMock.sw, availHeight: window.__trMock.sh }),
          });
          Object.defineProperty(window, 'devicePixelRatio', {
            configurable: true,
            get: () => window.__trMock.dpr,
          });
          const viewer = document.getElementById('viewer');
          const stage = document.getElementById('stage');
          Object.defineProperty(document, 'fullscreenElement', {
            configurable: true,
            get: () => (window.__trMock.fs ? viewer : null),
          });
          stage.getBoundingClientRect = () => ({ left: 0, top: 0, width: window.__trMock.stageW, height: window.__trMock.stageH });
        })()""",
        session_id,
    )

    # 1) Notched MacBook fullscreen against macOS host
    status_state["platform"] = "macos"
    status_state["displays"] = [
        {
            "id": "mac-1",
            "name": "Mac Display",
            "width": 1280,
            "height": 832,
            "pixelWidth": 2560,
            "pixelHeight": 1664,
            "primary": True,
            "isVirtual": False,
            "modes": [[1280, 832, 2], [1280, 800, 2], [1920, 1080, 1]],
        }
    ]
    mode_requests.clear()
    load_display_and_open_panel("mac-1")
    mac_before = read_match_state()
    if mac_before != {"label": "Match my screen (1280 × 800)", "disabled": False, "dotHidden": False}:
        raise RuntimeError(f"Notched macOS fullscreen pre-match mismatch: {mac_before!r}")

    cdp.evaluate("document.querySelector('#panel [data-match]').click()", session_id)
    wait_until(
        lambda: len(mode_requests) >= 1 and cdp.evaluate("document.querySelector('#panel [data-match]')?.disabled === true", session_id),
        lambda: f"Timed out waiting for notched macOS Match Screen POST: {match_diag()!r}",
    )
    if mode_requests[-1] != ("/api/displays/mac-1/mode", {"width": 1280, "height": 800, "hiDPI": True}):
        raise RuntimeError(f"Unexpected macOS mode POST payload: {mode_requests[-1]!r}")
    mac_after = read_match_state()
    if mac_after != {"label": "Matched (1280 × 800)", "disabled": True, "dotHidden": True}:
        raise RuntimeError(f"Notched macOS fullscreen post-match mismatch: {mac_after!r}")

    # 2) Notched MacBook fullscreen against Windows host
    status_state["platform"] = "windows"
    win_modes[:] = [{"width": 2560, "height": 1664}, {"width": 2560, "height": 1600}]
    status_state["displays"] = [
        {
            "id": "win-1",
            "name": "Win Display",
            "width": 2560,
            "height": 1664,
            "pixelWidth": 2560,
            "pixelHeight": 1664,
            "primary": True,
            "isVirtual": False,
            "modes": list(win_modes),
        }
    ]
    mode_requests.clear()
    load_display_and_open_panel("win-1")
    win_before = read_match_state()
    if win_before != {"label": "Match my screen (2560 × 1600)", "disabled": False, "dotHidden": False}:
        raise RuntimeError(f"Notched Windows fullscreen pre-match mismatch: {win_before!r}")

    cdp.evaluate("document.querySelector('#panel [data-match]').click()", session_id)
    wait_until(
        lambda: len(mode_requests) >= 1 and cdp.evaluate("document.querySelector('#panel [data-match]')?.disabled === true", session_id),
        lambda: f"Timed out waiting for notched Windows Match Screen POST: {match_diag()!r}",
    )
    win_path, win_body = mode_requests[-1]
    if win_path != "/api/displays/win-1/mode" or win_body.get("width") != 2560 or win_body.get("height") != 1600:
        raise RuntimeError(f"Unexpected Windows mode POST payload: {mode_requests[-1]!r}")
    if not cdp.evaluate("document.getElementById('displayMismatchDot').hidden === true", session_id):
        raise RuntimeError("Windows #displayMismatchDot stayed visible after matching 2560x1600")

    # 3) External 1920x1080 display fullscreen (already matched)
    cdp.evaluate(
        """(() => {
          window.__trMock = { sw: 1920, sh: 1080, dpr: 1, stageW: 1920, stageH: 1080, fs: true };
          window.dispatchEvent(new Event('resize'));
          document.dispatchEvent(new Event('fullscreenchange'));
        })()""",
        session_id,
    )
    status_state["platform"] = "macos"
    status_state["displays"] = [
        {
            "id": "ext-1",
            "name": "External 1080p",
            "width": 1920,
            "height": 1080,
            "pixelWidth": 1920,
            "pixelHeight": 1080,
            "primary": True,
            "isVirtual": False,
            "modes": [[1920, 1080, 1]],
        }
    ]
    load_display_and_open_panel("ext-1")
    ext_state = read_match_state()
    if ext_state != {"label": "Matched (1920 × 1080)", "disabled": True, "dotHidden": True}:
        raise RuntimeError(f"External 1080p fullscreen match check failed: {ext_state!r}")

    # 4) Delayed stale /api/status across panel close + reopen while mode POST is in flight
    cdp.evaluate(
        """(() => {
          window.__trMock = { sw: 1280, sh: 832, dpr: 2, stageW: 1280, stageH: 800, fs: true };
          window.dispatchEvent(new Event('resize'));
          document.dispatchEvent(new Event('fullscreenchange'));
        })()""",
        session_id,
    )
    status_state["platform"] = "macos"
    status_state["displays"] = [
        {
            "id": "mac-race",
            "name": "Mac Race Display",
            "width": 1280,
            "height": 832,
            "pixelWidth": 2560,
            "pixelHeight": 1664,
            "primary": True,
            "isVirtual": False,
            "modes": [[1280, 832, 2], [1280, 800, 2]],
        }
    ]
    mode_requests.clear()
    load_display_and_open_panel("mac-race")
    post_gate = threading.Event()
    post_seen = threading.Event()
    stale_gate = threading.Event()
    race_hooks["mode_post_gate"] = post_gate
    race_hooks["mode_post_seen"] = post_seen
    cdp.evaluate("document.querySelector('#panel [data-match]').click()", session_id)
    if not post_seen.wait(timeout=5.0):
        raise RuntimeError("Timed out waiting for in-flight mode POST in panel-reopen race test")
    with race_hooks["lock"]:
        race_hooks["stale_held"] = 0
        race_hooks["stale_sent"] = 0
    race_hooks["stale_status_gate"] = stale_gate
    cdp.evaluate("document.getElementById('displayButton').click()", session_id)
    cdp.evaluate("document.getElementById('displayButton').click()", session_id)
    wait_until(
        lambda: race_hooks["stale_held"] >= 2,
        lambda: f"Timed out holding reopened panel stale /api/status responses: {race_hooks['stale_held']}",
    )
    post_gate.set()
    wait_until(
        lambda: len(mode_requests) >= 1 and cdp.evaluate("document.querySelector('#panel [data-match]')?.disabled === true && document.getElementById('displayMismatchDot')?.hidden === true", session_id),
        lambda: f"Reopened panel failed to reflect completed mode POST: {match_diag()!r}",
    )
    stale_gate.set()
    wait_until(
        lambda: race_hooks["stale_sent"] >= 2,
        "Timed out releasing held stale /api/status responses",
    )
    cdp.evaluate("fetch('/api/config', { cache: 'no-store' }).then(() => true)", session_id)
    race_hooks.pop("mode_post_gate", None)
    race_hooks.pop("mode_post_seen", None)
    race_hooks.pop("stale_status_gate", None)
    race_after = read_match_state()
    if race_after != {"label": "Matched (1280 × 800)", "disabled": True, "dotHidden": True}:
        raise RuntimeError(f"Stale /api/status overwrote applied mode after panel reopen: {race_after!r}")

    # 5) Connected Windows mode change stays on existing WebRTC session unless reconnectRequired
    cdp.evaluate(
        """(() => {
          RTCPeerConnection.prototype.setRemoteDescription = () => Promise.resolve();
          Object.defineProperty(RTCPeerConnection.prototype, 'connectionState', {
            configurable: true,
            get() { return 'connected'; },
          });
        })()""",
        session_id,
    )
    status_state["platform"] = "windows"
    win_modes[:] = [{"width": 2560, "height": 1664}, {"width": 2560, "height": 1600}]
    status_state["displays"] = [
        {
            "id": "win-seam",
            "name": "Win Seamless",
            "width": 2560,
            "height": 1600,
            "pixelWidth": 2560,
            "pixelHeight": 1600,
            "primary": True,
            "isVirtual": True,
            "modes": list(win_modes),
        }
    ]
    offers_before_load = len(offer_requests)
    load_display_and_open_panel("win-seam")
    wait_until(
        lambda: len(offer_requests) > offers_before_load,
        "Timed out waiting for initial connected Windows offer",
    )
    wait_until(
        lambda: cdp.evaluate("Boolean(document.querySelector('#panel select'))", session_id),
        "Timed out waiting for Windows resolution <select>",
    )
    cdp.evaluate("fetch('/api/config', { cache: 'no-store' }).then(() => true)", session_id)
    mode_requests.clear()
    offers_connected = len(offer_requests)
    cdp.evaluate(
        """(() => {
          const sel = document.querySelector('#panel select');
          if (!sel) throw new Error('Windows resolution <select> not found');
          sel.value = '2560 × 1664';
          sel.dispatchEvent(new Event('change'));
        })()""",
        session_id,
    )
    wait_until(
        lambda: len(mode_requests) >= 1,
        "Timed out waiting for seamless Windows mode POST",
    )
    seam_path, seam_body = mode_requests[-1]
    if seam_path != "/api/displays/win-seam/mode" or seam_body.get("sessionID") != "smoke-1" or seam_body.get("height") != 1664:
        raise RuntimeError(f"Unexpected seamless Windows mode POST: {mode_requests[-1]!r}")
    wait_until(
        lambda: cdp.evaluate(
            "document.querySelector('#panel select')?.disabled === false && document.querySelector('#panel fieldset')?.disabled === false",
            session_id,
        ),
        "Timed out waiting for seamless Windows mode POST to settle",
    )
    cdp.evaluate("fetch('/api/config', { cache: 'no-store' }).then(() => true)", session_id)
    if len(offer_requests) != offers_connected:
        raise RuntimeError(f"Seamless Windows mode change unexpectedly reconnected: {offers_connected} -> {len(offer_requests)}")

    race_hooks["mode_reconnect_required"] = True
    cdp.evaluate(
        """(() => {
          const sel = document.querySelector('#panel select');
          if (!sel) throw new Error('Windows resolution <select> not found');
          sel.value = '2560 × 1600';
          sel.dispatchEvent(new Event('change'));
        })()""",
        session_id,
    )
    wait_until(
        lambda: len(offer_requests) == offers_connected + 1,
        lambda: f"Expected fallback reconnect when reconnectRequired=true: offers={len(offer_requests)} expected={offers_connected + 1}",
    )
    race_hooks.pop("mode_reconnect_required", None)
