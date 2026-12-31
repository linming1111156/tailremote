#!/usr/bin/env python3
"""L3 live-compositor StatusNotifierItem / DBusMenu tray lifecycle E2E harness."""

from __future__ import annotations

import ctypes
import os
import shutil
import signal
import subprocess
import tempfile
import threading
import time
from pathlib import Path
from typing import Callable

_FILTER_CB = ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p)


class _LibSystemd:
    def __init__(self) -> None:
        self.lib = ctypes.CDLL("libsystemd.so.0")
        self.lib.sd_bus_open_user.argtypes = [ctypes.POINTER(ctypes.c_void_p)]
        self.lib.sd_bus_open_user.restype = ctypes.c_int
        self.lib.sd_bus_request_name.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_uint64]
        self.lib.sd_bus_request_name.restype = ctypes.c_int
        self.lib.sd_bus_add_filter.argtypes = [ctypes.c_void_p, ctypes.c_void_p, _FILTER_CB, ctypes.c_void_p]
        self.lib.sd_bus_add_filter.restype = ctypes.c_int
        self.lib.sd_bus_process.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
        self.lib.sd_bus_process.restype = ctypes.c_int
        self.lib.sd_bus_wait.argtypes = [ctypes.c_void_p, ctypes.c_uint64]
        self.lib.sd_bus_wait.restype = ctypes.c_int
        self.lib.sd_bus_flush_close_unref.argtypes = [ctypes.c_void_p]
        self.lib.sd_bus_flush_close_unref.restype = ctypes.c_void_p
        self.lib.sd_bus_message_is_method_call.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_char_p]
        self.lib.sd_bus_message_is_method_call.restype = ctypes.c_int
        self.lib.sd_bus_message_read.restype = ctypes.c_int
        self.lib.sd_bus_reply_method_return.restype = ctypes.c_int


class _MockWatcher:
    def __init__(self, sd: _LibSystemd) -> None:
        self.sd = sd
        self.bus = ctypes.c_void_p()
        self.stop_ev = threading.Event()
        self.reg_count = 0
        self.thread: threading.Thread | None = None
        self._cb = _FILTER_CB(self._dispatch)

    def _dispatch(self, msg: int, _ud: int, _err: int) -> int:
        if self.sd.lib.sd_bus_message_is_method_call(
            msg, b"org.kde.StatusNotifierWatcher", b"RegisterStatusNotifierItem"
        ):
            self.reg_count += 1
            return self.sd.lib.sd_bus_reply_method_return(ctypes.c_void_p(msg), b"")
        if self.sd.lib.sd_bus_message_is_method_call(
            msg, b"org.freedesktop.DBus.Properties", b"Get"
        ):
            iface = ctypes.c_char_p()
            prop = ctypes.c_char_p()
            r = self.sd.lib.sd_bus_message_read(
                ctypes.c_void_p(msg), b"ss", ctypes.byref(iface), ctypes.byref(prop)
            )
            if r > 0 and prop.value == b"IsStatusNotifierHostRegistered":
                return self.sd.lib.sd_bus_reply_method_return(
                    ctypes.c_void_p(msg), b"v", b"b", ctypes.c_int(1)
                )
        return 0

    def start(self) -> None:
        self.stop_ev.clear()
        self.bus = ctypes.c_void_p()
        if self.sd.lib.sd_bus_open_user(ctypes.byref(self.bus)) < 0:
            raise RuntimeError("L3 mock watcher failed to open private session bus")
        if self.sd.lib.sd_bus_add_filter(self.bus, None, self._cb, None) < 0:
            raise RuntimeError("L3 mock watcher failed to install filter")
        if self.sd.lib.sd_bus_request_name(self.bus, b"org.kde.StatusNotifierWatcher", 0) < 0:
            raise RuntimeError("L3 mock watcher failed to acquire StatusNotifierWatcher")
        self.thread = threading.Thread(target=self._serve, daemon=True)
        self.thread.start()

    def _serve(self) -> None:
        while not self.stop_ev.is_set():
            r = self.sd.lib.sd_bus_process(self.bus, None)
            if r < 0:
                break
            if r == 0:
                self.sd.lib.sd_bus_wait(self.bus, 10000)

    def stop(self) -> None:
        self.stop_ev.set()
        if self.thread is not None:
            self.thread.join(timeout=2.0)
            self.thread = None
        if self.bus.value:
            self.sd.lib.sd_bus_flush_close_unref(self.bus)
            self.bus = ctypes.c_void_p()


def _open_host(sd: _LibSystemd, name: bytes) -> ctypes.c_void_p:
    bus = ctypes.c_void_p()
    if sd.lib.sd_bus_open_user(ctypes.byref(bus)) < 0:
        raise RuntimeError("L3 mock host failed to open private session bus")
    if sd.lib.sd_bus_request_name(bus, name, 0) < 0:
        sd.lib.sd_bus_flush_close_unref(bus)
        raise RuntimeError(f"L3 mock host failed to acquire {name!r}")
    return bus


def _close_bus(sd: _LibSystemd, bus: ctypes.c_void_p | None) -> None:
    if bus is not None and bus.value:
        sd.lib.sd_bus_flush_close_unref(bus)
        bus.value = None


def _busctl(env: dict[str, str], *args: str) -> str:
    return subprocess.check_output(
        ["busctl", "--user", *args],
        env=env,
        stderr=subprocess.PIPE,
        timeout=5.0,
        text=True,
    ).strip()


def _wait_for_trace_count(
    out_f,
    marker: bytes,
    target: int,
    proc: subprocess.Popen[bytes],
    deadline: float,
    desc: str,
) -> None:
    while time.monotonic() < deadline:
        if proc.poll() is not None:
            raise RuntimeError(f"L3 panel exited early (rc={proc.returncode}) while waiting for {desc}")
        out_f.seek(0)
        if out_f.read().count(marker) >= target:
            return
        time.sleep(0.025)
    raise RuntimeError(f"L3 timed out waiting for {desc}")


def _wait_window_state(
    present: bool,
    pid: int,
    env: dict[str, str],
    hypr_exists_fn: Callable[[int, dict[str, str]], bool | None],
    deadline: float,
    desc: str,
) -> None:
    while time.monotonic() < deadline:
        state = hypr_exists_fn(pid, env)
        if state is None:
            raise RuntimeError(f"L3 hyprctl clients -j query failed while checking {desc}")
        if state is present:
            return
        time.sleep(0.025)
    raise RuntimeError(f"L3 compositor window state mismatch for {desc} (expected present={present})")


def run_l3_tray_lifecycle(
    binary: Path,
    mock_port: int,
    base_env: dict[str, str],
    hypr_exists_fn: Callable[[int, dict[str, str]], bool | None],
    hypr_close_fn: Callable[[int, dict[str, str]], bool],
    deadline: float,
) -> dict[str, object]:
    if not shutil.which("dbus-daemon") or not shutil.which("busctl"):
        raise RuntimeError("L3 requires dbus-daemon and busctl")

    t0 = time.monotonic()
    repo_root = Path(__file__).resolve().parents[2]
    bus_conf = repo_root / "linux" / "tests" / "contracts" / "portal-bus.conf"
    if not bus_conf.is_file():
        raise RuntimeError(f"L3 missing bus config at {bus_conf}")

    dbus_proc = subprocess.Popen(
        ["dbus-daemon", f"--config-file={bus_conf}", "--nofork", "--print-address=1"],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    old_bus_addr = os.environ.get("DBUS_SESSION_BUS_ADDRESS")
    sd = _LibSystemd()
    watcher = _MockWatcher(sd)
    host_bus: ctypes.c_void_p | None = None
    panel_proc: subprocess.Popen[bytes] | None = None

    try:
        assert dbus_proc.stdout is not None
        bus_addr = dbus_proc.stdout.readline().strip()
        if not bus_addr:
            raise RuntimeError("L3 failed to read private dbus-daemon address")

        os.environ["DBUS_SESSION_BUS_ADDRESS"] = bus_addr
        env = base_env.copy()
        env["DBUS_SESSION_BUS_ADDRESS"] = bus_addr
        env["TAILREMOTE_PANEL_TRACE_MAPPED"] = "1"
        has_hypr = bool(env.get("HYPRLAND_INSTANCE_SIGNATURE"))
        if has_hypr:
            if not shutil.which("hyprctl") or hypr_exists_fn(-1, env) is None:
                raise RuntimeError(
                    "L3 HYPRLAND_INSTANCE_SIGNATURE is set but hyprctl clients -j is unavailable or failed"
                )

        watcher.start()
        host_bus = _open_host(sd, b"org.kde.StatusNotifierHost-1")

        with tempfile.TemporaryFile(mode="w+b") as out_f, tempfile.TemporaryFile(mode="w+b") as err_f:
            panel_proc = subprocess.Popen(
                [str(binary), "panel", "--port", str(mock_port)],
                env=env,
                stdout=out_f,
                stderr=err_f,
                start_new_session=True,
            )

            # 1. Initial map & SNI registration
            _wait_for_trace_count(out_f, b"[panel] mapped\n", 1, panel_proc, min(time.monotonic() + 5.0, deadline), "initial map")
            if has_hypr:
                _wait_window_state(True, panel_proc.pid, env, hypr_exists_fn, min(time.monotonic() + 3.0, deadline), "initial map")
            reg_deadline = min(time.monotonic() + 3.0, deadline)
            while watcher.reg_count < 1 and time.monotonic() < reg_deadline:
                time.sleep(0.02)
            if watcher.reg_count < 1:
                raise RuntimeError("L3 panel did not register StatusNotifierItem")
            if '"Hide"' not in _busctl(env, "call", "com.tailremote.Panel", "/Menu", "com.canonical.dbusmenu", "GetProperty", "is", "1", "label"):
                raise RuntimeError("L3 expected Hide label when visible")

            # 2. Close to tray: require real WM xdg_toplevel::close on Hyprland (no Activate fallback)
            closed_via_wm = False
            if has_hypr:
                if not hypr_close_fn(panel_proc.pid, env):
                    raise RuntimeError("L3 Hyprland WM closewindow failed; refusing Activate fallback")
                closed_via_wm = True
            else:
                _busctl(env, "call", "com.tailremote.Panel", "/StatusNotifierItem", "org.kde.StatusNotifierItem", "Activate", "ii", "0", "0")
            _wait_for_trace_count(out_f, b"[panel] hidden\n", 1, panel_proc, min(time.monotonic() + 4.0, deadline), "close hide")
            if has_hypr:
                _wait_window_state(False, panel_proc.pid, env, hypr_exists_fn, min(time.monotonic() + 3.0, deadline), "close hide")
            if '"Show"' not in _busctl(env, "call", "com.tailremote.Panel", "/Menu", "com.canonical.dbusmenu", "GetProperty", "is", "1", "label"):
                raise RuntimeError("L3 expected Show label when hidden")

            # 3. Activate remaps window
            _busctl(env, "call", "com.tailremote.Panel", "/StatusNotifierItem", "org.kde.StatusNotifierItem", "Activate", "ii", "0", "0")
            _wait_for_trace_count(out_f, b"[panel] mapped\n", 2, panel_proc, min(time.monotonic() + 4.0, deadline), "Activate remap")
            if has_hypr:
                _wait_window_state(True, panel_proc.pid, env, hypr_exists_fn, min(time.monotonic() + 3.0, deadline), "Activate remap")

            # 4. Hide + StatusNotifierHost-* loss -> auto-remaps real window
            _busctl(env, "call", "com.tailremote.Panel", "/StatusNotifierItem", "org.kde.StatusNotifierItem", "Activate", "ii", "0", "0")
            _wait_for_trace_count(out_f, b"[panel] hidden\n", 2, panel_proc, min(time.monotonic() + 4.0, deadline), "hide before host loss")
            if has_hypr:
                _wait_window_state(False, panel_proc.pid, env, hypr_exists_fn, min(time.monotonic() + 3.0, deadline), "hide before host loss")
            _close_bus(sd, host_bus)
            host_bus = None
            _wait_for_trace_count(out_f, b"[panel] mapped\n", 3, panel_proc, min(time.monotonic() + 4.0, deadline), "host-loss auto-remap")
            if has_hypr:
                _wait_window_state(True, panel_proc.pid, env, hypr_exists_fn, min(time.monotonic() + 3.0, deadline), "host-loss auto-remap")

            # 5. Restore host + hide + StatusNotifierWatcher loss -> auto-remaps real window
            host_bus = _open_host(sd, b"org.kde.StatusNotifierHost-2")
            time.sleep(0.15)
            _busctl(env, "call", "com.tailremote.Panel", "/StatusNotifierItem", "org.kde.StatusNotifierItem", "Activate", "ii", "0", "0")
            _wait_for_trace_count(out_f, b"[panel] hidden\n", 3, panel_proc, min(time.monotonic() + 4.0, deadline), "hide before watcher loss")
            if has_hypr:
                _wait_window_state(False, panel_proc.pid, env, hypr_exists_fn, min(time.monotonic() + 3.0, deadline), "hide before watcher loss")
            watcher.stop()
            _wait_for_trace_count(out_f, b"[panel] mapped\n", 4, panel_proc, min(time.monotonic() + 4.0, deadline), "watcher-loss auto-remap")
            if has_hypr:
                _wait_window_state(True, panel_proc.pid, env, hypr_exists_fn, min(time.monotonic() + 3.0, deadline), "watcher-loss auto-remap")

            # 6. DBusMenu Quit exits cleanly
            _busctl(env, "call", "com.tailremote.Panel", "/Menu", "com.canonical.dbusmenu", "Event", "isvu", "2", "clicked", "s", "", "0")
            panel_proc.wait(timeout=min(4.0, max(0.5, deadline - time.monotonic())))
            if panel_proc.returncode != 0:
                err_f.seek(0)
                raise RuntimeError(f"L3 panel exited with rc={panel_proc.returncode}: {err_f.read().decode(errors='replace')}")

        return {
            "elapsed_s": time.monotonic() - t0,
            "closed_via_wm": closed_via_wm,
            "has_hypr": has_hypr,
        }
    finally:
        if panel_proc is not None and panel_proc.poll() is None:
            try:
                os.killpg(panel_proc.pid, signal.SIGKILL)
            except OSError:
                pass
            panel_proc.wait(timeout=2.0)
        _close_bus(sd, host_bus)
        watcher.stop()
        if old_bus_addr is None:
            os.environ.pop("DBUS_SESSION_BUS_ADDRESS", None)
        else:
            os.environ["DBUS_SESSION_BUS_ADDRESS"] = old_bus_addr
        dbus_proc.terminate()
        try:
            dbus_proc.wait(timeout=2.0)
        except subprocess.TimeoutExpired:
            dbus_proc.kill()
            dbus_proc.wait(timeout=2.0)
