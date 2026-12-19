"""VRoidBridge MCP server.

Controls VRoid Studio (2.17.1, Unity IL2CPP) in the background:
- starts VRoid Studio
- injects VRoidBridge.dll (IL2CPP bridge, named pipe)
- enables runInBackground so the app keeps rendering without focus
- clicks UI elements through UserInput+PointerEventEmulator.EmitOnClickEvent
- takes screenshots with PrintWindow

Transport: stdio. Run: python server.py
"""
import ctypes
import json
import os
import subprocess
import sys
import time
from ctypes import wintypes
from pathlib import Path

from mcp.server.fastmcp import FastMCP

ROOT = Path(__file__).resolve().parent
SRC = ROOT / "src"
INJECT_EXE = SRC / "inject.exe"
BRIDGE_DLL = SRC / "VRoidBridge.dll"

u32 = ctypes.windll.user32
g32 = ctypes.windll.gdi32
k32 = ctypes.windll.kernel32
u32.SetProcessDPIAware()

PIPE = rb"\\.\pipe\vroidbridge"
k32.CreateFileA.restype = wintypes.HANDLE
k32.CreateFileA.argtypes = [ctypes.c_char_p, wintypes.DWORD, wintypes.DWORD,
                            ctypes.c_void_p, wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
k32.WaitNamedPipeA.argtypes = [ctypes.c_char_p, wintypes.DWORD]

mcp = FastMCP("VRoidBridge")


def find_exe() -> Path | None:
    """Sucht VRoidStudio.exe: Env, Standardpfade, dann .exe neben dem Server."""
    candidates = []
    env_exe = Path(os.environ.get("VROID_EXE", "")) if os.environ.get("VROID_EXE") else None
    if env_exe and env_exe.exists():
        candidates.append(env_exe)
    local_app = Path(os.environ.get("LOCALAPPDATA", ""))
    for c in (
        Path(r"C:\Program Files\VRoidStudio\VRoidStudio.exe"),
        Path(r"C:\Program Files (x86)\VRoidStudio\VRoidStudio.exe"),
        local_app / "Programs" / "VRoidStudio" / "VRoidStudio.exe",
        ROOT / "VRoidStudio" / "VRoidStudio.exe",
        ROOT / "VRoidStudio.exe",
    ):
        if c.exists():
            candidates.append(c)
    for c in candidates:
        if c.exists():
            return c
    return None


def find_window():
    res = []

    @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    def cb(h, _):
        buf = ctypes.create_unicode_buffer(200)
        u32.GetWindowTextW(h, buf, 200)
        cls = ctypes.create_unicode_buffer(100)
        u32.GetClassNameW(h, cls, 100)
        if buf.value.startswith("VRoid Studio") and cls.value == "UnityWndClass":
            res.append(h)
        return True

    u32.EnumWindows(cb, 0)
    return res[0] if res else None


def client_rect():
    h = find_window()
    if not h:
        return None
    r = wintypes.RECT()
    u32.GetClientRect(h, ctypes.byref(r))
    return r.right, r.bottom


def pipe_send(cmd, timeout_ms=5000, retries=6):
    """Send one command; the bridge recreates the pipe after each request."""
    last_err = None
    for _ in range(retries):
        if not k32.WaitNamedPipeA(PIPE, timeout_ms):
            last_err = "pipe not available"
            time.sleep(0.15)
            continue
        h = k32.CreateFileA(PIPE, 0xC0000000, 0, None, 3, 0, None)
        if h == wintypes.HANDLE(-1).value or h is None:
            last_err = "pipe open failed: %d" % ctypes.GetLastError()
            time.sleep(0.15)
            continue
        try:
            data = (cmd + "\n").encode("utf-8")
            written = wintypes.DWORD(0)
            k32.WriteFile(h, data, len(data), ctypes.byref(written), None)
            buf = ctypes.create_string_buffer(65536)
            read = wintypes.DWORD(0)
            k32.ReadFile(h, buf, 65536, ctypes.byref(read), None)
            txt = buf.raw[:read.value].decode("utf-8", "replace").strip()
            try:
                return json.loads(txt)
            except Exception:
                return {"ok": False, "error": "bad reply", "raw": txt}
        finally:
            k32.CloseHandle(h)
    return {"ok": False, "error": last_err}


def find_pid():
    r = subprocess.run(["powershell", "-Command", "(Get-Process VRoidStudio).Id"],
                       capture_output=True, text=True)
    out = r.stdout.strip().splitlines()
    return out[0] if out else ""


def inject(pid):
    r = subprocess.run([str(INJECT_EXE), str(pid), str(BRIDGE_DLL)], capture_output=True, text=True)
    return r.stdout.strip()


def grab(path):
    from PIL import Image
    h = find_window()
    if not h:
        raise RuntimeError("VRoid window not found")
    r = wintypes.RECT()
    u32.GetClientRect(h, ctypes.byref(r))
    w, hh = r.right, r.bottom
    dc = u32.GetDC(h)
    mdc = g32.CreateCompatibleDC(dc)
    bmp = g32.CreateCompatibleBitmap(dc, w, hh)
    g32.SelectObject(mdc, bmp)
    u32.PrintWindow(h, mdc, 3)
    buf = ctypes.create_string_buffer(w * hh * 4)

    class BMI(ctypes.Structure):
        _fields_ = [("s", wintypes.DWORD), ("w", ctypes.c_long), ("h", ctypes.c_long),
                    ("p", wintypes.WORD), ("b", wintypes.WORD), ("c", wintypes.DWORD),
                    ("i", wintypes.DWORD), ("x", ctypes.c_long), ("y", ctypes.c_long),
                    ("u", wintypes.DWORD), ("m", wintypes.DWORD)]

    bi = BMI(40, w, -hh, 1, 32, 0, 0, 0, 0, 0, 0)
    g32.GetDIBits(mdc, bmp, 0, hh, buf, ctypes.byref(bi), 0)
    Image.frombuffer("RGBA", (w, hh), buf, "raw", "BGRA", 0, 1).convert("RGB").save(path)
    g32.DeleteObject(bmp)
    g32.DeleteDC(mdc)
    u32.ReleaseDC(h, dc)
    return w, hh


# ---- MCP tools ----
@mcp.tool()
def vroid_start() -> dict:
    """Start VRoid Studio, inject the bridge DLL and enable background rendering."""
    exe = find_exe()
    if find_window() is None:
        if exe is None:
            return {"ok": False, "error": "VRoidStudio.exe not found; set VRoid_EXE"}
        si = subprocess.STARTUPINFO()
        si.dwFlags = subprocess.STARTF_USESHOWWINDOW
        si.wShowWindow = 4  # visible, no focus
        subprocess.Popen([str(exe)], startupinfo=si, creationflags=0x8 | 0x200)
        for _ in range(120):
            time.sleep(1)
            if find_window():
                break
    h = find_window()
    if not h:
        return {"ok": False, "error": "VRoid window did not appear"}
    # Fenster sichtbar, aber nicht im Vordergrund halten
    u32.ShowWindow(h, 4)
    u32.SetWindowPos(h, 1, 0, 0, 0, 0, 0x0010 | 0x0001 | 0x0002)

    ping = pipe_send("PING", 500)
    if not ping.get("ok"):
        pid = find_pid()
        if not pid:
            return {"ok": False, "error": "VRoid process not found"}
        out = inject(pid)
        time.sleep(0.5)
        ping = pipe_send("PING", 2000)
        if not ping.get("ok"):
            return {"ok": False, "error": "bridge not reachable", "inject": out}
    r = pipe_send("RUNINBG")
    bg = pipe_send("GETRUNINBG")
    return {"ok": True, "hwnd": h, "runInBackground": bg.get("runInBackground"), "setup": r}


@mcp.tool()
def vroid_stop() -> dict:
    """Stop VRoid Studio."""
    subprocess.run(["taskkill", "/IM", "VRoidStudio.exe", "/F"], capture_output=True)
    return {"ok": True}


@mcp.tool()
def vroid_status() -> dict:
    """Show whether VRoid runs, the window exists and the bridge answers."""
    h = find_window()
    ping = pipe_send("PING", 500) if h else {"ok": False}
    bg = pipe_send("GETRUNINBG") if ping.get("ok") else {}
    size = client_rect()
    return {"ok": True, "window": bool(h), "hwnd": h, "bridge": bool(ping.get("ok")),
            "runInBackground": bg.get("runInBackground"), "clientSize": size}


@mcp.tool()
def vroid_ui_click(x: int, y: int, button: int = 0) -> dict:
    """Click a UI element through IL2CPP (UserInput.PointerEventEmulator).

    x/y are client pixels as in the screenshot (0,0 top-left),
    button: 0 = left, 1 = right, 2 = middle.
    """
    size = client_rect()
    if not size:
        return {"ok": False, "error": "VRoid window not found"}
    w, hh = size
    if not (0 <= x < w and 0 <= y < hh):
        return {"ok": False, "error": "coordinates outside client area", "size": [w, hh]}
    # Unity UI origin is bottom-left -> flip Y
    uy = hh - 1 - y
    return pipe_send("UICLICK %d %d %d" % (x, uy, button), 5000)


@mcp.tool()
def vroid_screenshot(path: str = "") -> dict:
    """Save a screenshot of the VRoid window (PNG) and return the path."""
    if not path:
        path = str(ROOT / ("vroid_%s.png" % time.strftime("%Y%m%d_%H%M%S")))
    Path(path).parent.mkdir(parents=True, exist_ok=True)
    w, hh = grab(path)
    return {"ok": True, "path": str(Path(path).resolve()), "size": [w, hh]}


@mcp.tool()
def vroid_bridge_cmd(cmd: str) -> dict:
    """Send a raw command to the injected bridge (PING, RUNINBG, GETRUNINBG, DIAG)."""
    return pipe_send(cmd, 5000)


if __name__ == "__main__":
    mcp.run()
