"""Real macOS WKWebView E2E check for WebKit video presentation stability."""

from __future__ import annotations

import json
import shutil
import subprocess
import sys


def run_webkit_jitter_buffer_check(url: str) -> None:
    if sys.platform != "darwin" or not shutil.which("swift"):
        return
    target_url = json.dumps(url + "display/ds-h264")
    swift_src = f"""
import AppKit
import Foundation
import WebKit

let app = NSApplication.shared
app.setActivationPolicy(.prohibited)

final class Handler: NSObject, WKScriptMessageHandler {{
    func userContentController(_ ucc: WKUserContentController, didReceive msg: WKScriptMessage) {{
        let text = String(describing: msg.body)
        if text.hasPrefix("RESULT:") {{
            print(String(text.dropFirst(7)))
            fflush(stdout)
            exit(0)
        }}
        if text.hasPrefix("ERROR:") {{
            fputs(String(text.dropFirst(6)) + "\\n", stderr)
            exit(1)
        }}
    }}
}}

let userJS = \"\"\"
(() => {{
  const post = (s) => window.webkit?.messageHandlers?.out?.postMessage(s);
  window.addEventListener('error', (e) => post('ERROR:pageerror:' + (e.message || e.error)));
  window.addEventListener('unhandledrejection', (e) => post('ERROR:rejection:' + e.reason));
  window.__jbtWrites = [];
  window.__pdhWrites = [];
  const wrapProp = (prop, log) => {{
    const desc = Object.getOwnPropertyDescriptor(RTCRtpReceiver.prototype, prop);
    if (!desc?.set) return;
    Object.defineProperty(RTCRtpReceiver.prototype, prop, {{
      configurable: true,
      get() {{ return desc.get.call(this); }},
      set(v) {{ log.push(v); desc.set.call(this, v); }},
    }});
  }};
  wrapProp('jitterBufferTarget', window.__jbtWrites);
  wrapProp('playoutDelayHint', window.__pdhWrites);

  const OrigPC = window.RTCPeerConnection;
  let viewerPc = null;
  let fakeRttSec = 0.035;
  window.RTCPeerConnection = function (...args) {{
    const pc = new OrigPC(...args);
    const origAddTransceiver = pc.addTransceiver.bind(pc);
    pc.addTransceiver = (...tArgs) => {{
      if (tArgs[0] === 'video') viewerPc = pc;
      return origAddTransceiver(...tArgs);
    }};
    const origGetStats = pc.getStats.bind(pc);
    pc.getStats = async () => {{
      const report = await origGetStats();
      if (pc !== viewerPc) return report;
      const out = new Map(report);
      out.set('wk-tr', {{ type: 'transport', selectedCandidatePairId: 'wk-cp' }});
      out.set('wk-cp', {{
        type: 'candidate-pair',
        selected: true,
        nominated: true,
        state: 'succeeded',
        currentRoundTripTime: fakeRttSec,
      }});
      return out;
    }};
    return pc;
  }};
  window.RTCPeerConnection.prototype = OrigPC.prototype;

  const fetchApi = window.fetch.bind(window);
  let host = null;
  let drawTimer = null;
  window.fetch = async (path, options) => {{
    if (path !== '/api/offer') return fetchApi(path, options);
    if (host) host.close();
    if (drawTimer) clearInterval(drawTimer);
    host = new OrigPC();
    const canvas = document.createElement('canvas');
    canvas.width = 160;
    canvas.height = 120;
    const ctx = canvas.getContext('2d');
    let frame = 0;
    const paint = () => {{
      ctx.fillStyle = (frame++ % 2) ? '#1188ff' : '#ff5522';
      ctx.fillRect(0, 0, 160, 120);
      ctx.fillStyle = '#ffffff';
      ctx.fillRect((frame * 7) % 140, 24, 16, 16);
    }};
    paint();
    drawTimer = setInterval(paint, 33);
    const stream = canvas.captureStream(30);
    await host.setRemoteDescription({{ type: 'offer', sdp: JSON.parse(options.body).sdp }});
    host.addTrack(stream.getVideoTracks()[0], stream);
    const gathered = new Promise((resolve) => {{
      const done = () => resolve();
      host.onicecandidate = (e) => {{ if (!e.candidate) done(); }};
      host.onicegatheringstatechange = () => {{ if (host.iceGatheringState === 'complete') done(); }};
      setTimeout(done, 1500);
    }});
    await host.setLocalDescription(await host.createAnswer());
    await gathered;
    return new Response(JSON.stringify({{ sessionID: 'wk-jbt', sdp: host.localDescription.sdp }}), {{
      status: 200,
      headers: {{ 'Content-Type': 'application/json' }},
    }});
  }};

  const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
  const waitFor = async (pred, timeoutMs) => {{
    const end = performance.now() + timeoutMs;
    while (performance.now() < end) {{
      if (pred()) return true;
      await sleep(50);
    }}
    return pred();
  }};
  const readDecoded = async () => {{
    const stats = await viewerPc.getStats();
    for (const r of stats.values()) {{
      if (r.type === 'inbound-rtp' && r.kind === 'video') return r.framesDecoded || 0;
    }}
    return 0;
  }};

  window.addEventListener('load', () => {{
    (async () => {{
      const ready = await waitFor(() => {{
        const v = document.getElementById('screen');
        return Boolean(viewerPc && viewerPc.connectionState === 'connected' && v && v.readyState >= 2);
      }}, 10000);
      if (!ready) {{
        post('ERROR:WKWebView viewer did not reach connected readyState >= 2');
        return;
      }}
      const video = document.getElementById('screen');
      if (typeof video.requestVideoFrameCallback !== 'function') {{
        post('ERROR:requestVideoFrameCallback unavailable in WKWebView');
        return;
      }}
      let rvfc = 0;
      let active = true;
      const onFrame = () => {{
        if (!active) return;
        rvfc++;
        video.requestVideoFrameCallback(onFrame);
      }};
      video.requestVideoFrameCallback(onFrame);

      await sleep(300);
      const dec0 = await readDecoded();
      const rvfc0 = rvfc;
      await sleep(1000);
      const dec1 = await readDecoded();
      const rvfc1 = rvfc;
      fakeRttSec = 0.095;
      await sleep(600);
      fakeRttSec = 0.002;
      await sleep(700);
      const dec2 = await readDecoded();
      const rvfc2 = rvfc;
      active = false;
      const rx = viewerPc.getReceivers().find((r) => r.track?.kind === 'video');
      const hasJbt = Boolean(rx && 'jitterBufferTarget' in rx);
      const out = {{
        ua: navigator.userAgent,
        vendor: navigator.vendor,
        hasJbt,
        jbt: hasJbt ? (rx.jitterBufferTarget === undefined ? 'undefined' : rx.jitterBufferTarget) : 'missing',
        jbtWrites: window.__jbtWrites,
        pdhWrites: window.__pdhWrites,
        dec: [dec0, dec1, dec2],
        rvfc: [rvfc0, rvfc1, rvfc2],
      }};
      if (drawTimer) clearInterval(drawTimer);
      host?.close();
      post('RESULT:' + JSON.stringify(out));
    }})().catch((e) => post('ERROR:' + String(e)));
  }});
}})();
\"\"\"

let cfg = WKWebViewConfiguration()
cfg.mediaTypesRequiringUserActionForPlayback = []
let ucc = WKUserContentController()
ucc.addUserScript(WKUserScript(source: userJS, injectionTime: .atDocumentStart, forMainFrameOnly: true))
cfg.userContentController = ucc
let handler = Handler()
ucc.add(handler, name: "out")

let win = NSWindow(
    contentRect: NSRect(x: 0, y: 0, width: 320, height: 240),
    styleMask: [.borderless],
    backing: .buffered,
    defer: false
)
win.alphaValue = 0.01
win.ignoresMouseEvents = true
let wv = WKWebView(frame: NSRect(x: 0, y: 0, width: 320, height: 240), configuration: cfg)
win.contentView = wv
win.orderBack(nil)
wv.load(URLRequest(url: URL(string: {target_url})!))

DispatchQueue.main.asyncAfter(deadline: .now() + 18) {{
    fputs("WKWebView E2E check timed out\\n", stderr)
    exit(1)
}}
app.run()
"""
    proc = subprocess.run(["swift", "-"], input=swift_src, text=True, capture_output=True, timeout=25)
    if proc.returncode != 0:
        raise RuntimeError(
            f"macOS WKWebView E2E check failed (rc={proc.returncode}): "
            f"{proc.stderr.strip() or proc.stdout.strip()}"
        )
    result = json.loads(proc.stdout.strip().splitlines()[-1])
    if "Apple" not in str(result.get("vendor", "")) or "AppleWebKit" not in str(result.get("ua", "")):
        raise RuntimeError(f"Expected real WebKit environment, got: {result!r}")
    if (
        result.get("hasJbt") is not True
        or "jbt" not in result
        or result["jbt"] is not None
        or result.get("jbtWrites")
        or result.get("pdhWrites")
    ):
        raise RuntimeError(f"WebKit viewer unexpectedly wrote jitter buffer target: {result!r}")
    dec0, dec1, dec2 = result["dec"]
    rvfc0, rvfc1, rvfc2 = result["rvfc"]
    if not (dec1 > dec0 and dec2 > dec1 and (rvfc1 - rvfc0) >= 10 and (rvfc2 - rvfc1) >= 10):
        raise RuntimeError(f"WebKit viewer presented frames stalled across probe windows: {result!r}")
    print(f"WKWebView WebRTC presentation check: dec={result['dec']}, rvfc={result['rvfc']}, jbt={result['jbt']}")
