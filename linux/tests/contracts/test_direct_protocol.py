import concurrent.futures
import contextlib
import errno
import hashlib
import http.client
import json
import os
from pathlib import Path
import re
import socket
import socketserver
import ssl
import subprocess
import sys
import tempfile
import threading
import time
import unittest


HOST, CLI = sys.argv[1:3]
del sys.argv[1:3]
DEVICE = {"name": "iPad", "platform": "iPadOS"}
CODE = {"method": "code", "code": "A3K9M7"}
TAILNET = {"Host": "desk.ts.net:7443", "X-Forwarded-For": "100.64.0.2"}
OFFER = {"displayID": "monitor", "sdp": "\r\n".join([
    "v=0", "o=- 6003 2 IN IP4 127.0.0.1", "s=-", "t=0 0", "a=group:BUNDLE 0",
    "m=video 9 UDP/TLS/RTP/SAVPF 104", "c=IN IP4 127.0.0.1",
    "a=ice-ufrag:candufrag", "a=ice-pwd:candpassword123456789012",
    "a=fingerprint:sha-256 " + ":".join(["11"] * 32),
    "a=setup:active", "a=mid:0", "a=recvonly", "a=rtcp-mux",
    "a=rtpmap:104 H264/90000", "a=fmtp:104 packetization-mode=1;profile-level-id=640032", ""
])}


class DirectProtocol(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.env = dict(os.environ, HOME=tmp.name, TAILREMOTE_SETTINGS_PATH=str(self.root / 'settings.json'))

    @contextlib.contextmanager
    def host(self, mode='on', *args):
        with subprocess.Popen([HOST, mode, *args], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              env=self.env) as proc:
            self.proc = proc
            try:
                self.main, self.direct = map(int, proc.stdout.readline().split())
                self.env["TAILREMOTE_HOST_PORT"] = str(self.main)
                yield
            finally:
                proc.stdin.close()
                self.assertEqual(proc.wait(timeout=5), 0)
                self.remaining = set(proc.stdout.read().decode().splitlines())

    def call(self, path, body=None, *, tls=False, cookie=None, tailnet=False, method=None,
             status=200, source="127.0.0.1", headers=None):
        port = self.main if tailnet else self.direct
        opts = dict(timeout=5, source_address=(source, 0))
        if tls:
            opts["context"] = ssl._create_unverified_context()
        cls = http.client.HTTPSConnection if tls else http.client.HTTPConnection
        conn = cls("127.0.0.1", port, **opts)
        hdr = dict(TAILNET if tailnet else {})
        hdr.update(headers or {})
        if cookie:
            hdr["Cookie"] = cookie
        try:
            conn.request(method or ("POST" if body is not None else "GET"), path,
                         None if body is None else json.dumps(body), hdr)
            response = conn.getresponse()
            data = response.read()
            if status:
                self.assertEqual(response.status, status, (path, data))
            if response.status == 302:
                self.assertEqual(response.getheader('Location'), '/')
                self.assertEqual(response.getheader('Cache-Control'), 'no-store')
                self.assertEqual(response.getheader('Referrer-Policy'), 'no-referrer')
            session = response.getheader("Set-Cookie")
            if session:
                self.assertRegex(session, r"^tr_sess=[a-f0-9]{64}; Path=/; HttpOnly; SameSite=Strict" +
                                 ("; Secure" if tls else "") + "$")
                session = session.split(';')[0]
            return response.status, json.loads(data or b'{}'), session
        finally:
            conn.close()

    def request(self, tls):
        _, data, cookie = self.call('/api/pair-request', DEVICE, tls=tls, status=202,
                                    headers={"X-Forwarded-For": "192.168.1.2"})
        self.assertIsNone(cookie)
        self.assertRegex(data['request'], '^[0-9a-f]{64}$')
        self.assertEqual(data['expiresIn'], 60)
        handle = {"request": data["request"]}
        self.call('/api/pair-result', handle, tls=tls, status=202)
        return handle

    def decide(self, handle, decision, tls, expected=200):
        self.proc.stdin.write(decision)
        self.proc.stdin.flush()
        for _ in range(100):
            status, data, cookie = self.call('/api/pair-result', handle, tls=tls, status=None)
            if status != 202:
                self.assertEqual(status, expected)
                return data, cookie
            time.sleep(.01)
        self.fail('No decision received')

    def test_tailnet_reverse_probe(self):
        probed = threading.Event()

        class Peer(socketserver.BaseRequestHandler):
            def handle(self):
                probed.set()

        with socketserver.TCPServer(('127.0.0.1', 0), Peer) as peer, self.host('off', str(peer.server_address[1])):
            threading.Thread(target=peer.serve_forever, daemon=True).start()
            with contextlib.ExitStack() as stack:
                stack.callback(peer.shutdown)
                for address, expected in [('100.64.0.2', False), ('100.64.0.3', False), ('100.64.0.4', True)]:
                    self.call('/api/offer', OFFER, tailnet=True, headers={'X-Forwarded-For': address})
                    self.assertEqual(probed.is_set(), expected, address)

    def test_link_paths_and_redirects(self):
        with self.host():
            for path in ('/T/', '/t/', '/T/pair/extra', '/t/A3K9M7/'):
                self.call(path, status=404)
            for path in ('/T/A3K9M7', '/t/A3K9M7'):
                self.assertIsNotNone(self.call(path, status=302)[2])
            for path in ('/T/pair', '/T/EXPIRED', '/t/123456', '/T/000000', '/t/AAAAAA', '/T/BBBBBB'):
                self.assertIsNone(self.call(path, status=302)[2])
            self.call('/T/A3K9M7', status=429)
            self.assertIsNone(self.call('/T/pair?id=test', status=302)[2])
            self.call('/api/auth', CODE, status=429)

    def test_grant_limit_and_revocation(self):
        with self.host():
            active = self.call('/api/auth', CODE)[2]
            sid = self.call('/api/offer', OFFER, cookie=active)[1]['sessionID']
            oldest = self.call('/api/auth', CODE)[2]
            trusted, _ = self.decide(self.request(True), b'y', True)
            for _ in range(61):
                self.call('/api/auth', CODE)
            subprocess.run([CLI, 'direct', 'revoke', trusted['credentialId']], env=self.env, check=True)
            self.call('/api/auth', CODE)
            self.call('/api/device', cookie=oldest)
            newest = self.call('/api/auth', CODE)[2]
            self.call('/api/device', cookie=oldest, status=401)
            self.call('/api/device', cookie=newest)
            self.call('/api/sessions/' + sid + '/stats', cookie=active)

    def test_persistent_and_revoke(self):
        with self.host():
            self.assertEqual(self.call('/api/auth-info')[1]['methods'], ['approval', 'code', 'credential'])
            h = self.request(True)
            self.call('/api/pair-result', h, status=410)
            self.call('/api/pair-result', h, tls=True, status=410, source="127.0.0.2")
            self.call('/api/pair-request', DEVICE, status=429)
            data, session = self.decide(h, b'y', True)
            self.assertEqual(data['scope'], 'persistent')
            self.assertRegex(data['credential'], '^[a-f0-9]{64}$')
            self.assertIsNotNone(session)
            self.call('/api/device', tls=True, cookie=session)
            self.call('/api/device', cookie=session, status=401)
            self.call('/api/pair-result', h, tls=True, status=410)
            auth = dict(method='credential', id=data['credentialId'], credential=data['credential'])
            stored = self.root / ('trusted-' + auth['id'])
            self.assertEqual(stored.stat().st_mode & 0o777, 0o600)
            self.assertIn(hashlib.sha256(auth['credential'].encode()).hexdigest(), stored.read_text())
            self.assertNotIn(auth['credential'], stored.read_text())
            public, browser = self.decide(self.request(False), b'y', False)
            self.assertEqual(public, {'ok': True, 'scope': 'persistent'})
            self.assertIsNotNone(browser)
            self.call('/api/device', cookie=browser)
        with self.host():
            self.call('/api/device', cookie=browser)
            self.call('/api/auth', dict(auth, credential='0'*64), tls=True, status=401)
            _, _, second = self.call('/api/auth', auth, tls=True)
            self.assertNotEqual(session, second)
            self.call('/api/device', tls=True, cookie=second)
            cmd = [CLI, 'direct']
            listing = subprocess.check_output(cmd + ['credentials'], env=self.env, text=True)
            self.assertIn(auth['id'], listing)
            self.assertEqual(len(listing.splitlines()), 2)
            subprocess.run(cmd + ['revoke', auth['id']], env=self.env, check=True)
            self.call('/api/auth', auth, tls=True, status=401)
            self.call('/api/device', tls=True, cookie=second, status=401)
            self.call('/api/device', cookie=browser)

    def test_revoke_closes_only_trusted_sessions(self):
        for mode in ('on', 'direct'):
            with self.host(mode):
                trusted, cookie = self.decide(self.request(True), b'y', True)
                other = self.call('/api/auth', CODE)[2]
                keep = self.call('/api/offer', OFFER, cookie=other)[1]['sessionID']
                self.call('/api/offer', OFFER, tls=True, cookie=cookie)
                subprocess.run([CLI, 'direct', 'revoke', trusted['credentialId']], env=self.env, check=True)
            self.assertEqual(self.remaining, {keep})

    def test_revoke_with_saved_direct_port(self):
        with socket.socket() as control:
            try:
                control.bind(('127.0.0.1', 7442))
            except OSError as error:
                if error.errno != errno.EADDRINUSE:
                    raise
                self.skipTest(str(error))
            with self.host('direct'):
                trusted, cookie = self.decide(self.request(True), b'y', True)
                self.call('/api/offer', OFFER, tls=True, cookie=cookie)
                self.env.pop('TAILREMOTE_HOST_PORT')
                settings = {'directNetwork': {'port': self.direct}}
                (self.root / 'settings.json').write_text(json.dumps(settings))
                subprocess.run([CLI, 'direct', 'revoke', trusted['credentialId']], env=self.env, check=True)
            self.assertFalse(self.remaining)

    def test_offline_revoke(self):
        with self.host():
            trusted, _ = self.decide(self.request(True), b'y', True)
        subprocess.run([CLI, 'direct', 'revoke', trusted['credentialId']], env=self.env, check=True)
        with self.host():
            auth = dict(method='credential', id=trusted['credentialId'], credential=trusted['credential'])
            self.call('/api/auth', auth, tls=True, status=401)

    def test_viewer_takeover_across_grants(self):
        with self.host():
            a = self.call('/api/auth', CODE)[2]
            b = self.call('/api/auth', CODE)[2]
            self.assertNotEqual(a, b)

            def offer(cookie, client):
                return self.call('/api/offer', dict(OFFER, clientId=client), cookie=cookie)[1]['sessionID']

            def sessions():
                return [row['id'] for row in self.call('/api/status', tailnet=True)[1]['sessions']]

            first = offer(a, 'viewer-a')
            self.assertEqual(sessions(), [first])
            self.call('/api/sessions/' + first + '/stats', cookie=a)
            second = offer(b, 'viewer-b')
            self.assertEqual(sessions(), [second])
            self.call('/api/sessions/' + first + '/stats', cookie=a, status=404)
            path = '/api/sessions/' + second
            self.call(path + '/stats', cookie=a, status=404)
            self.call(path, cookie=a, method='DELETE', status=404)
            self.call(path + '/stats', cookie=b)
            window = offer(b, 'viewer-b')
            self.assertCountEqual(sessions(), [second, window])
        self.assertEqual(self.remaining, {second, window})

    def test_once(self):
        with self.host():
            _, _, other = self.call('/api/auth', CODE)
            data, cookie = self.decide(self.request(False), b'o', False)
            self.assertEqual(data, {'ok': True, 'scope': 'once'})
            self.assertFalse(list(self.root.glob('trusted-*')))
            def offer(_):
                return self.call('/api/offer', OFFER, cookie=cookie, status=None)
            with concurrent.futures.ThreadPoolExecutor(8) as pool:
                results = list(pool.map(offer, range(8)))
            self.assertEqual(sorted(r[0] for r in results), [200] + [403]*7, results)
            sid = next(r[1]['sessionID'] for r in results if r[0] == 200)
            path = '/api/sessions/' + sid
            self.call('/api/offer', OFFER, cookie=cookie, status=403)
            self.call(path + '/stats', cookie=other, status=404)
            self.call(path, cookie=other, method='DELETE', status=404)
            self.call(path + '/stats', cookie=cookie)
            self.call(path, cookie=cookie, method='DELETE')
            self.call('/api/device', cookie=cookie, status=401)
            self.call('/api/device', cookie=other)
            _, unused = self.decide(self.request(True), b'o', True)
        with self.host():
            self.call('/api/device', tls=True, cookie=unused, status=401)

    def test_deny_closes_only_direct_sessions_from_peer(self):
        with self.host():
            cookie = self.call('/api/auth', CODE)[2]
            self.call('/api/offer', OFFER, cookie=cookie)
            other = self.call('/api/offer', OFFER, cookie=cookie, source='127.0.0.2')[1]['sessionID']
            tail = self.call('/api/offer', OFFER, tailnet=True)[1]['sessionID']
            self.decide(self.request(False), b'n', False, expected=403)
        self.assertEqual(self.remaining, {other, tail})

    def test_deny(self):
        with self.host():
            _, _, session = self.call('/api/auth', CODE)
            handle = self.request(False)
            for _ in range(5):
                self.call('/api/auth', {}, status=401)
            self.call('/api/pair-result', handle, status=429)
            self.proc.stdin.write(b'n')
            self.proc.stdin.flush()
            for _ in range(100):
                if self.call('/api/auth-info', status=None)[0] == 403:
                    break
                time.sleep(.01)
            self.call('/api/pair-result', handle, status=403)
            self.call('/api/auth', CODE, status=403)
            for i in range(2, 72):
                self.call('/api/auth', {}, source=f'127.0.0.{i}', status=401)
            for path, body in [('/api/auth-info', None), ('/api/pair-request', DEVICE),
                               ('/api/auth', CODE), ('/t/A3K9M7', None), ('/api/device', None)]:
                self.call(path, body, tls=True, cookie=session, status=403)
            self.call('/api/auth', CODE, source='127.0.0.2')
            self.call('/api/device', tailnet=True)
        with self.host():
            self.call('/api/auth', CODE)

    def test_tailnet_ice(self):
        for mode in ('off', 'on'):
            with self.host(mode):
                _, answer, _ = self.call('/api/offer', OFFER, tailnet=True)
                candidates = re.findall(r'a=candidate:[^\r\n]+', answer['sdp'])
                self.assertTrue(any(' 100.64.0.1 ' in s for s in candidates))
                self.assertEqual(any(' 192.168.0.5 ' in s for s in candidates), mode == 'on')
                if mode == 'on':
                    self.call('/api/device', headers=TAILNET, status=401)

    def test_locked_unavailable_and_rate_limit(self):
        for mode in ('locked', 'inactive'):
            with self.host(mode):
                self.assertNotIn('approval', self.call('/api/auth-info')[1]['methods'])
                self.call('/api/pair-request', DEVICE, status=409)
        with self.host():
            for name in ('iPad\nIP: guest', 'iPad\x00hidden'):
                self.call('/api/pair-request', dict(DEVICE, name=name), status=400)
            self.decide(self.request(False), b'x', False, 409)
            for _ in range(5):
                self.call('/api/auth', {}, status=401)
            self.call('/api/auth', CODE, status=429)
            self.call('/api/pair-request', DEVICE, status=429)
            self.call('/api/pair-result', {}, status=429)


if __name__ == '__main__':
    unittest.main(verbosity=2)
