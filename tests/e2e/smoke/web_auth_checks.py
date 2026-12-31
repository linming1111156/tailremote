"""Direct Network approval and code checks in headless Chrome."""

import base64
import hashlib
import json
import os
import socket
import ssl
import threading
import time
from pathlib import Path
from urllib.parse import urlsplit

from . import CheckResult
from .cdp import CDPClient
from .web_harness import Diagnostics, LOOPBACK_OFFER_JS, SmokeHTTPHandler


def certificate_spki(cert: bytes) -> bytes:
    def tlv(offset: int) -> tuple[int, int]:
        length = cert[offset + 1]
        start = offset + 2
        if length & 0x80:
            count = length & 0x7f
            length = int.from_bytes(cert[start:start + count], "big")
            start += count
        return start, start + length

    tbs, _ = tlv(0)
    field, end = tlv(tbs)
    if cert[field] == 0xa0:  # explicit version
        _, field = tlv(field)
    for _ in range(5):  # serialNumber, signature, issuer, validity, subject
        _, field = tlv(field)
    _, stop = tlv(field)
    if cert[field] != 0x30 or stop > end:
        raise ValueError("Invalid SubjectPublicKeyInfo")
    return cert[field:stop]


def tls_host_key(origin: str) -> str:
    url = urlsplit(origin)
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    context.check_hostname = False
    context.verify_mode = ssl.CERT_NONE
    context.minimum_version = context.maximum_version = ssl.TLSVersion.TLSv1_2
    with socket.create_connection((url.hostname, url.port or 80), timeout=8) as conn:
        with context.wrap_socket(conn, server_hostname=url.hostname) as tls:
            cert = tls.getpeercert(binary_form=True)
    spki = certificate_spki(cert)
    return base64.urlsafe_b64encode(hashlib.sha256(spki).digest()).decode().rstrip("=")


def unlock_direct(cdp: CDPClient, session: str, origin: str, code: str, timeout: float) -> CheckResult:
    code = code.strip().upper()
    key = tls_host_key(origin)
    deadline = time.monotonic() + timeout
    while not (info := cdp.evaluate("window.__smoke.authInfo", session)):
        if time.monotonic() >= deadline:
            raise RuntimeError("Missing HTTP GET /api/auth-info")
        time.sleep(.05)
    if not isinstance(info.get("deviceId"), str) or not info["deviceId"].strip():
        raise RuntimeError("Missing Direct deviceId")
    if info.get("hostKey") != key or "credential" in info:
        raise RuntimeError("TLS SPKI mismatch or credential in HTTP auth-info")
    gate = cdp.evaluate("""(() => {
      const card = document.querySelector('.connectionCard');
      const cells = card.querySelectorAll('#authForm input');
      return location.origin === %s && cells.length === 6 && [...cells].every(c => c.checkVisibility())
        && document.activeElement === cells[0] && !card.querySelector('#connectionSub').checkVisibility()
        && ![...card.querySelectorAll('button, [role=button]')].some(b => b.checkVisibility());
    })()""" % json.dumps(origin), session)
    if not gate or len(code) != 6:
        raise RuntimeError("Expected six visible code cells without buttons or subtitle")
    for char in code:
        cdp.call("Input.insertText", {"text": char}, session_id=session)
    while not (auth := cdp.evaluate("window.__smoke.auth", session)):
        if time.monotonic() >= deadline:
            raise RuntimeError("Missing successful HTTP POST /api/auth")
        time.sleep(.05)
    if auth["request"] != {"method": "code", "code": code} or "credential" in auth["response"]:
        raise RuntimeError("Unexpected code request or credential in HTTP auth response")
    cookies = cdp.call("Network.getCookies", {"urls": [origin]}, session_id=session)["cookies"]
    if not any(c["name"] == "tr_sess" and c["value"] and c["httpOnly"] and not c.get("secure") for c in cookies):
        raise RuntimeError("Expected HttpOnly tr_sess cookie without Secure")
    if not cdp.evaluate("fetch('/api/status').then(r => r.ok)", session):
        raise RuntimeError("Direct session failed to authenticate")
    return CheckResult("1a. Direct", True, f"{origin}, TLS 1.2 SPKI matches hostKey, HTTP code gate, tr_sess, no credential")


class AuthSmokeHTTPHandler(SmokeHTTPHandler):
    auth_active = False
    approval = False
    requests = []
    results = []
    polls = []
    poll_gate = threading.Event()
    poll_seen = threading.Event()
    accepted = threading.Event()
    auth_requests = []
    auth_gate = threading.Event()
    auth_seen = threading.Event()

    def end_headers(self):
        if getattr(self, 'issue_cookie', False):
            self.send_header('Set-Cookie', 'tr_sess=accepted; Path=/; HttpOnly')
        if getattr(self, 'backoff', False):
            self.send_header('Retry-After', '3')
        super().end_headers()

    def do_GET(self):
        if self.path.startswith('/i18n/zh-Hans.json?'):
            pack = Path(__file__).resolve().parents[3] / 'web/i18n/zh-Hans.json'
            return self._send_json(json.loads(pack.read_text()))
        if self.path == '/api/auth-info':
            methods = ['code', 'credential']
            if self.approval:
                methods.insert(0, 'approval')
            return self._send_json({'deviceId': 'desktop', 'hostKey': 'key', 'methods': methods})
        if self.path == '/api/status' and self.auth_active:
            if 'tr_sess=accepted' not in self.headers.get('Cookie', ''):
                return self._send_json({'authRequired': True}, 401)
            self.accepted.set()
        super().do_GET()

    def do_POST(self):
        if self.path == '/api/pair-request':
            self.requests.append(json.loads(self.rfile.read(int(self.headers['Content-Length']))))
            return self._send_json({'request': 'handle', 'expiresIn': 60}, 202)
        if self.path == '/api/pair-result':
            body = json.loads(self.rfile.read(int(self.headers['Content-Length'])))
            assert body == {'request': 'handle'}, body
            self.polls.append(time.monotonic())
            status = self.results.pop(0)
            self.poll_seen.set()
            self.poll_gate.wait(10)
            self.backoff = status == 429
            self.issue_cookie = status == 200
            try:
                return self._send_json({}, status)
            except (BrokenPipeError, ConnectionResetError):
                return
        if self.path == '/api/auth':
            body = json.loads(self.rfile.read(int(self.headers['Content-Length'])))
            assert body == {'method': 'code', 'code': body['code']}, body
            self.auth_requests.append(body['code'])
            self.auth_seen.set()
            self.auth_gate.wait(10)
            if body['code'] == 'DENIED':
                return self._send_json({}, 403)
            self.issue_cookie = body['code'] == 'ABCDEF'
            return self._send_json({}, 200 if self.issue_cookie else 401)
        super().do_POST()


def run_auth_checks(ws_url, url, handler):
    saved_status = handler.status_state
    handler.status_state = dict(saved_status, displays=[], codecs=['H264'], platform='macos')
    handler.auth_active = True
    handler.poll_gate.set()
    handler.auth_gate.clear()
    handler.auth_seen.clear()
    cdp = CDPClient(ws_url, timeout=15, handshake_timeout=15)
    target = cdp.call('Target.createTarget', {'url': 'about:blank'})['targetId']
    session = cdp.call('Target.attachToTarget', {'targetId': target, 'flatten': True})['sessionId']
    cdp.call('Page.enable', session_id=session)
    diag = Diagnostics()
    cdp.on_event(diag.handle_event)
    cdp.call('Runtime.enable', session_id=session)
    cdp.call('Network.enable', session_id=session)

    def js(expression):
        return cdp.evaluate(expression, session)

    def wait(expression):
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            if js(expression):
                return
            time.sleep(.03)
        raise AssertionError(f'Access code timeout: {expression}')

    def key(name):
        for kind in ('keyDown', 'keyUp'):
            cdp.call('Input.dispatchKeyEvent', {'type': kind, 'key': name}, session_id=session)

    def type_text(text):
        for char in text:
            cdp.call('Input.insertText', {'text': char}, session_id=session)

    def paste(text):
        js("(() => { const data = new DataTransfer(); data.setData('text/plain', " + json.dumps(text) +
           "); document.activeElement.dispatchEvent(new ClipboardEvent('paste', {clipboardData: data, bubbles: true, cancelable: true})); })()")

    def auth_design():
        assert js("""(() => {
          const title = document.getElementById('connectionTitle');
          const card = document.querySelector('.connectionCard');
          const form = document.getElementById('authForm');
          return title.textContent === 'Access code' &&
            [...card.querySelectorAll('*')].filter(e => e.checkVisibility() && e.textContent.trim() === 'Access code').length === 1 &&
            !document.querySelector('.connectionBadge').checkVisibility() &&
            !document.querySelector('.alertIcon').checkVisibility() &&
            getComputedStyle(card).borderColor === 'rgba(255, 255, 255, 0.16)' &&
            form.querySelector('.authCode').getAttribute('aria-labelledby') === title.id &&
            [...form.querySelectorAll('input')].every(c => c.getAttribute('aria-describedby') === 'connectionTitle authError');
        })()"""), 'Access code title, badge, card, or accessible label'

    def screen(name, width=1280, height=800):
        cdp.call('Emulation.setDeviceMetricsOverride', {
            'width': width, 'height': height, 'deviceScaleFactor': 1, 'mobile': width < 500,
        }, session_id=session)
        cdp.call('Emulation.setEmulatedMedia', {'features': [
            {'name': 'prefers-color-scheme', 'value': 'dark'},
            {'name': 'prefers-reduced-motion', 'value': 'reduce'},
        ]}, session_id=session)
        js('document.fonts.ready.then(() => new Promise(r => requestAnimationFrame(() => requestAnimationFrame(r))))')
        assert js("""(() => {
          const card = document.querySelector('.connectionCard').getBoundingClientRect();
          const cells = [...document.querySelectorAll('.authCode input')].map(c => c.getBoundingClientRect());
          return card.x >= 0 && card.right <= innerWidth && card.bottom <= innerHeight &&
            cells.every(c => c.x >= card.x && c.right <= card.right && c.width >= 44 && c.height >= 44) &&
            Math.abs((cells[3].x - cells[2].right) - (cells[1].x - cells[0].right)) < 2;
        })()"""), name
        assert js("getComputedStyle(document.querySelector('.authCode')).animationName === 'none'")
        auth_design()
        capture(name)

    def capture(name):
        folder = os.environ.get('WEB_SMOKE_SCREEN_DIR')
        if folder:
            path = Path(folder)
            path.mkdir(parents=True, exist_ok=True)
            data = cdp.call('Page.captureScreenshot', {'format': 'png'}, session_id=session)['data']
            (path / (name + '.png')).write_bytes(base64.b64decode(data))

    def open_auth():
        handler.accepted.clear()
        cdp.call('Network.deleteCookies', {'name': 'tr_sess', 'url': url}, session_id=session)
        cdp.call('Page.navigate', {'url': url + '?id=host&k=key&token=old&keep=1#test'}, session_id=session)
        wait("document.getElementById('authForm')?.hidden === false && document.activeElement.id === 'authToken'")
        assert js("location.search === '?keep=1' && location.hash === '#test'")
        assert js("!authForm.querySelector('button') && authForm.querySelector('.authCode').checkVisibility()")
        if handler.approval:
            wait("performance.getEntriesByName(location.origin + '/api/pair-request').length === 1")
            assert js("!authForm.innerText.trim()")

    def connected():
        assert handler.accepted.wait(5)
        wait("authForm.hidden && !document.cookie.includes('tr_sess')")

    try:
        open_auth()
        assert js("document.querySelectorAll('.authCode input').length === 6 && !document.getElementById('authSubmit')")
        screen('desktop-dark-empty')
        type_text('ab')
        assert js("document.getElementById('authToken').value === 'A' && document.getElementById('authDigit2').value === 'B' && document.activeElement.id === 'authDigit3'")
        screen('desktop-dark-partial')
        key('Backspace')
        assert js("document.activeElement.id === 'authDigit2' && !document.activeElement.value")
        type_text('b')
        key('ArrowLeft')
        key('Backspace')
        assert js("document.activeElement.id === 'authDigit2' && !document.activeElement.value")
        type_text('b')
        key('ArrowLeft')
        key('ArrowRight')
        type_text('cdef')
        wait("document.getElementById('authForm').classList.contains('pending')")
        screen('desktop-dark-full')
        type_text('g')
        assert js("document.getElementById('authDigit6').value === 'G'")
        key('Backspace')
        type_text('f')
        js("document.getElementById('authForm').requestSubmit(); document.getElementById('authForm').requestSubmit()")
        assert handler.auth_seen.wait(5), 'Missing auth request'
        assert handler.auth_requests == ['ABCDEF'], handler.auth_requests
        handler.auth_gate.set()
        connected()
        for text in ('abc-def', 'abc def'):
            open_auth()
            before = len(handler.auth_requests)
            paste(text)
            connected()
            assert handler.auth_requests[before:] == ['ABCDEF']
        open_auth()
        before = len(handler.auth_requests)
        for text in ('a', 'ab'):
            cdp.call('Input.imeSetComposition', {
                'text': text, 'selectionStart': len(text), 'selectionEnd': len(text),
            }, session_id=session)
            assert js("document.activeElement.id === 'authToken' && [...document.querySelectorAll('.authCode input')].slice(1).every(c => !c.value)")
            assert len(handler.auth_requests) == before
        cdp.call('Input.insertText', {'text': 'ab'}, session_id=session)
        assert js("[...document.querySelectorAll('.authCode input')].map(c => c.value).join('') === 'AB' && document.activeElement.id === 'authDigit3'")
        type_text('cdef')
        connected()
        assert handler.auth_requests[before:] == ['ABCDEF'], handler.auth_requests[before:]
        open_auth()
        paste('xxxxxx')
        wait("document.getElementById('authError').hidden && document.getElementById('authForm').classList.contains('invalid')")
        assert js("[...document.querySelectorAll('.authCode input')].every(c => c.getAttribute('aria-invalid') === 'true' && !c.value) && !document.getElementById('authForm').classList.contains('pending') && document.activeElement.id === 'authToken'")
        cdp.call('Emulation.setEmulatedMedia', {'features': [
            {'name': 'prefers-reduced-motion', 'value': 'no-preference'},
        ]}, session_id=session)
        assert js("getComputedStyle(document.querySelector('.authCode')).animationName === 'authShake'")
        screen('desktop-dark-error')
        paste('denied')
        wait("authForm.classList.contains('invalid') && !authForm.classList.contains('pending')")
        assert js("!authError.hidden && authError.innerText.trim().length > 0")
        capture('code-denied')
        denied = js("authError.innerText")
        js("window.__TAILREMOTE_I18N_BASE__ = '/i18n';"
           "Object.defineProperty(navigator, 'languages', {configurable: true, value: ['zh-Hans']});"
           "dispatchEvent(new Event('languagechange'))")
        wait(f"!authError.hidden && authError.innerText !== {json.dumps(denied)}")
        capture('code-denied-zh')
        js("delete navigator.languages; dispatchEvent(new Event('languagechange'))")
        wait(f"authError.innerText === {json.dumps(denied)}")
        before = len(handler.auth_requests)
        type_text('a')
        assert js("document.getElementById('authError').hidden && !document.getElementById('authForm').classList.contains('invalid')")
        assert len(handler.auth_requests) == before
        type_text('bcdef')
        connected()
        assert handler.auth_requests[before:] == ['ABCDEF'], handler.auth_requests[before:]
        open_auth()
        before = len(handler.auth_requests)
        paste('abcdef0123456789' * 4)
        wait("document.getElementById('authError').hidden && document.getElementById('authForm').classList.contains('invalid')")
        assert js("!document.getElementById('authForm').classList.contains('pending') && [...document.querySelectorAll('.authCode input')].every(c => !c.value)")
        assert len(handler.auth_requests) == before
        type_text('ABCDEF')
        connected()
        assert handler.auth_requests[before:] == ['ABCDEF'], handler.auth_requests[before:]
        open_auth()
        type_text('abc')
        screen('desktop-dark')
        screen('mobile-dark', 390, 844)
        assert not handler.requests
        handler.approval = True
        for status in (403, 410, 409):
            handler.results = [status]
            open_auth()
            type_text('abc')
            capture('waiting')
            wait("performance.getEntriesByName(location.origin + '/api/pair-result').length === 1")
            if status == 403:
                wait("!authError.hidden && authError.innerText.trim().length > 0")
            else:
                assert js("!authForm.innerText.trim() && authError.hidden")
            assert js("authToken.value === 'A' && document.activeElement.id === 'authDigit4'")
            capture(str(status))
        type_text('def')
        connected()
        wait("reconnect.checkVisibility()")
        cdp.call('Network.deleteCookies', {'name': 'tr_sess', 'url': url}, session_id=session)
        js("reconnect.click()")
        wait("!authForm.hidden && performance.getEntriesByName(location.origin + '/api/pair-request').length === 2")
        capture('reconnect')
        js("dispatchEvent(new PageTransitionEvent('pagehide', {persisted:true}));"
           "dispatchEvent(new PageTransitionEvent('pageshow', {persisted:true}))")
        wait("performance.getEntriesByName(location.origin + '/api/pair-request').length === 3")
        capture('restored')
        handler.auth_active = False
        js("dispatchEvent(new PopStateEvent('popstate'))")
        wait("authForm.hidden && reconnect.checkVisibility()")
        handler.auth_active = True
        polls = len(handler.polls)
        time.sleep(1.5)
        assert len(handler.polls) == polls
        handler.results = [202]
        handler.poll_seen.clear()
        handler.poll_gate.clear()
        open_auth()
        assert handler.poll_seen.wait(5)
        type_text('abcdef')
        connected()
        polls = len(handler.polls)
        handler.poll_gate.set()
        time.sleep(1.5)
        assert len(handler.polls) == polls
        cdp.call('Page.addScriptToEvaluateOnNewDocument', {'source': LOOPBACK_OFFER_JS}, session_id=session)
        cdp.call('Emulation.clearDeviceMetricsOverride', session_id=session)
        handler.status_state['displays'] = [dict(id='demo', name='Desktop', primary=True,
                                                 width=1280, height=720, pixelWidth=1280, pixelHeight=720)]
        handler.results = [202, 429, 200]
        open_auth()
        capture('approval')
        type_text('abc')
        wait("authForm.hidden")
        connected()
        wait("document.getElementById('screen').readyState >= 2 && connection.hidden")
        assert handler.polls[-1] - handler.polls[-2] >= 3
        assert handler.polls[-2] - handler.polls[-3] >= 1
        assert len(handler.requests) == 7
        for body in handler.requests:
            assert body == {'name': body['name'], 'platform': 'web'} and body['name'].startswith('Chrome on ')
        capture('approved')
        with diag.lock:
            unexpected = [error for error in diag.http_errors
                          if error not in (f'HTTP 401 {url}api/status', f'HTTP 401 {url}api/auth', f'HTTP 403 {url}api/auth')
                          and error not in {f'HTTP {code} {url}api/pair-result' for code in (403, 410, 409, 429)}]
            assert not (diag.console_errors or diag.page_errors or unexpected), (
                diag.console_errors, diag.page_errors, unexpected)
        print('web_smoke.py: access code typing, navigation, paste, submit, rejection, IME, denial, reconnect, restore, approval, cancellation, backoff, layout PASS')
    finally:
        handler.poll_gate.set()
        handler.status_state = saved_status
        handler.auth_active = False
        handler.auth_gate.set()
        cdp.call('Target.closeTarget', {'targetId': target})
        cdp.close()
