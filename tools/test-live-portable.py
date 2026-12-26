"""D28 / black-box smoke of a freshly extracted live build on Windows x64.

Only the test copy receives a disposable local HTTP node. The test sends window
messages only to the executable at that exact path. No global mouse events.
Run from the repo with Python 3, pywin32, Pillow and OpenSSL on PATH.
"""
import ctypes
import http.client
import os
import pathlib
import re
import shutil
import socket
import sqlite3
import subprocess
import sys
import tempfile
import time

import win32api
import win32con
import win32gui
import win32process
import win32ui
from PIL import Image

out = pathlib.Path(__file__).resolve().parents[1] / "out"
name = sys.argv[1]
if not re.fullmatch(r"nuclearboat-[a-zA-Z0-9.-]+", name):
    raise ValueError("Invalid package name")
source = out / (name + "-verify") / name
if (source / "Data").exists() or not (source / "runtime/nuclearboat-desktop.exe").is_file():
    raise ValueError("Use a fresh live archive without Data")
work = pathlib.Path(tempfile.mkdtemp(prefix="live-test-", dir=out)) / name
shutil.copytree(source, work)
launcher = work / "nuclearboat.exe"
app = work / "runtime/nuclearboat-desktop.exe"
core = work / "runtime/mihomo.exe"
database = work / "Data/catalog.sqlite3"
environment = os.environ.copy()
environment.update(PATH=os.path.join(os.environ["SystemRoot"], "System32"),
                   **{key: str(work) for key in ("TEMP", "TMP", "LOCALAPPDATA", "APPDATA", "HOME", "USERPROFILE")})
# MFC may have already set process DPI awareness. Use physical client coordinates.
ctypes.windll.user32.SetThreadDpiAwarenessContext(ctypes.c_void_p(-4))


def image_matches(pid, expected):
    try:
        handle = win32api.OpenProcess(0x1000, False, pid)
        buffer = ctypes.create_unicode_buffer(32768)
        length = ctypes.c_ulong(len(buffer))
        ok = ctypes.windll.kernel32.QueryFullProcessImageNameW(
            ctypes.c_void_p(int(handle)), 0, buffer, ctypes.byref(length))
        return ok and pathlib.Path(buffer.value) == expected
    except OSError:
        return False


def main_window():
    found = []

    def visit(hwnd, unused):
        if win32gui.IsWindowVisible(hwnd) and win32gui.GetWindowText(hwnd).lower() == "nuclearboat":
            if image_matches(win32process.GetWindowThreadProcessId(hwnd)[1], app):
                found.append(hwnd)

    win32gui.EnumWindows(visit, None)
    return found[0] if found else None


def wait_for(predicate, timeout=18):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        value = predicate()
        if value:
            return value
        time.sleep(0.1)
    raise RuntimeError("Timeout waiting for " + predicate.__name__)


def owns_listener():
    # Confirm the PID on our specific port before sending the fixture request.
    result = subprocess.check_output(["netstat.exe", "-ano", "-p", "tcp"], creationflags=subprocess.CREATE_NO_WINDOW)
    for row in result.splitlines():
        columns = row.split()
        if len(columns) == 5 and columns[1] == b"127.0.0.1:7890" and columns[2] == b"0.0.0.0:0":
            return image_matches(int(columns[-1]), core)
    return False


def capture(hwnd, step):
    if hwnd != main_window():
        raise RuntimeError("Lost ownership of fixture window")
    _, _, width, height = win32gui.GetClientRect(hwnd)
    handle = win32gui.GetDC(hwnd)
    dc = win32ui.CreateDCFromHandle(handle)
    mem = dc.CreateCompatibleDC()
    bitmap = win32ui.CreateBitmap()
    bitmap.CreateCompatibleBitmap(dc, width, height)
    mem.SelectObject(bitmap)
    try:
        if ctypes.windll.user32.PrintWindow(hwnd, mem.GetSafeHdc(), 3):
            frame = Image.frombuffer("RGB", (width, height), bitmap.GetBitmapBits(True), "raw", "BGRX", 0, 1)
            frame.save(work.parent / (step + ".png"))
    finally:
        mem.DeleteDC()
        dc.DeleteDC()
        win32gui.ReleaseDC(hwnd, handle)
        win32gui.DeleteObject(bitmap.GetHandle())


def measured_traffic():
    # The first cumulative sample is a baseline. Wait for a measured interval,
    # then wait for the transfer to reach the ledger before closing the app.
    path = work / "Data/traffic.sqlite"
    if not path.is_file():
        return None
    db = sqlite3.connect(path.as_uri() + "?mode=ro", uri=True, timeout=1)
    try:
        if not db.execute("SELECT 1 FROM sqlite_master WHERE name='traffic_hours'").fetchone():
            return None
        up, down = db.execute("SELECT sum(upload_lo), sum(download_lo) "
                              "FROM traffic_hours WHERE measured=1").fetchone()
        return None if up is None else (up, down)
    finally:
        db.close()


def launch(exercise):
    proc = subprocess.Popen([launcher], env=environment, cwd=work)
    hwnd = wait_for(main_window)
    try:
        time.sleep(1.1)
        if exercise:
            # Address only the specific test window, in its own DPI-scaled client area.
            scale = ctypes.windll.user32.GetDpiForWindow(hwnd) / 96
            right = win32gui.GetClientRect(hwnd)[2]
            # A QWidget grab omits non-client decorations even when Windows draws a caption.
            # Check actual frame geometry before exercising the custom maximize and restore buttons.
            original = win32gui.GetWindowRect(hwnd)
            assert abs(win32gui.ClientToScreen(hwnd, (0, 0))[1] - original[1]) <= round(scale)
            def click_row(inset, y):
                assert main_window() == hwnd
                center = win32api.MAKELONG(right - round(inset * scale), round(y * scale))
                for message, buttons in ((win32con.WM_MOUSEMOVE, 0),
                                         (win32con.WM_LBUTTONDOWN, 1),
                                         (win32con.WM_LBUTTONUP, 0)):
                    win32gui.PostMessage(hwnd, message, buttons, center)
                    time.sleep(0.06)

            capture(hwnd, "before")
            print(work.parent.name, right, scale, flush=True)
            click_row(55, 28)
            wait_for(lambda: win32gui.GetWindowPlacement(hwnd)[1] == win32con.SW_SHOWMAXIMIZED)
            right = win32gui.GetClientRect(hwnd)[2]
            click_row(55, 28)
            wait_for(lambda: win32gui.GetWindowPlacement(hwnd)[1] == win32con.SW_SHOWNORMAL)
            right = win32gui.GetClientRect(hwnd)[2]
            assert abs((original[2] - original[0]) - right) <= round(2 * scale)
            click_row(45, 88)
            time.sleep(2)
            capture(hwnd, "after")
            wait_for(owns_listener)
            click_row(130, 164)
            time.sleep(2.8)
            capture(hwnd, "measured")
            baseline = wait_for(measured_traffic)
            assert owns_listener()
            for _ in range(4):
                conn = http.client.HTTPConnection("127.0.0.1", 7890, timeout=5)
                conn.request("GET", f"http://127.0.0.1:{origin}/test", headers={"Connection": "close"})
                response = conn.getresponse()
                assert response.status == 200 and response.read().startswith(b"Alpha")
                conn.close()
            def transfer_recorded():
                total = measured_traffic()
                return total and total[0] > baseline[0] and total[1] >= baseline[1] + 65536

            wait_for(transfer_recorded)
    finally:
        if main_window() == hwnd:
            win32gui.PostMessage(hwnd, win32con.WM_CLOSE, 0, 0)
        assert proc.wait(timeout=20) == 0


with socket.socket() as free:
    free.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
    free.bind(("127.0.0.1", 7890))
subprocess.run([launcher, "--verify"], env=environment, cwd=work, check=True, timeout=15)
launch(False)
assert database.is_file()
peers = subprocess.Popen([sys.executable, "tests/support/local-proxy-peers.py"],
                         stdin=subprocess.PIPE, stdout=subprocess.PIPE)
try:
    _, upstream, origin, _ = peers.stdout.readline().decode().strip().split("|")
    with sqlite3.connect(database) as db:
        assert db.execute("SELECT count(*) FROM http_nodes").fetchone() == (0,)
        db.execute("INSERT INTO http_nodes(id,host,port,name,favorite) VALUES(2,'127.0.0.1',?,'Alpha',0)", (int(upstream),))
        db.execute("UPDATE catalog_state SET catalog_revision=2,runtime_revision=2,selected_node_id=2")
    db.close()
    launch(True)
    assert not owns_listener()
    with sqlite3.connect((work / "Data/traffic.sqlite").as_uri() + "?mode=ro", uri=True) as db:
        up, down = db.execute("SELECT sum(upload_lo), sum(download_lo) FROM traffic_hours").fetchone()
        assert up > 0 and down >= 65536
        print("PASS", work.parent.name, "4 requests", up, "up", down, "down, clean shutdown")
finally:
    peers.stdin.close()
    peers.wait(timeout=10)
