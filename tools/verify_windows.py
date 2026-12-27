"""Integration checks for the actual running Win32 tray app; restores both theme values.
Run from this directory's parent using the bundled Python, on an interactive desktop.
Leaves the final tray instance running unless --close is passed.
"""
from pathlib import Path
import ctypes as C
from ctypes import wintypes as W
import json
import os
import subprocess
import sys
import time
import winreg

ROOT = Path(__file__).resolve().parents[1]
EXE = Path(os.environ.get("THEMESWITCH_EXE", str(ROOT / "ThemeSwitch.exe")))
KEY = r"Software\Microsoft\Windows\CurrentVersion\Themes\Personalize"
NAMES = ("SystemUsesLightTheme", "AppsUseLightTheme")
u = C.WinDLL("user32", use_last_error=True)
k = C.WinDLL("kernel32", use_last_error=True)
s = C.WinDLL("shell32", use_last_error=True)
p = C.WinDLL("psapi", use_last_error=True)
LRESULT = C.c_ssize_t
u.FindWindowW.argtypes = [W.LPCWSTR, W.LPCWSTR]
u.FindWindowW.restype = W.HWND
u.SendMessageTimeoutW.argtypes = [W.HWND, W.UINT, W.WPARAM, W.LPARAM, W.UINT, W.UINT, C.POINTER(C.c_size_t)]
u.SendMessageTimeoutW.restype = LRESULT
u.PostMessageW.argtypes = [W.HWND, W.UINT, W.WPARAM, W.LPARAM]
u.PostMessageW.restype = W.BOOL
u.RegisterWindowMessageW.argtypes = [W.LPCWSTR]
u.RegisterWindowMessageW.restype = W.UINT
u.GetGuiResources.argtypes = [W.HANDLE, W.DWORD]
u.GetGuiResources.restype = W.DWORD
k.OpenProcess.argtypes = [W.DWORD, W.BOOL, W.DWORD]
k.OpenProcess.restype = W.HANDLE
k.CloseHandle.argtypes = [W.HANDLE]
k.GetProcessHandleCount.argtypes = [W.HANDLE, C.POINTER(W.DWORD)]
k.GetProcessTimes.argtypes = [W.HANDLE, C.POINTER(W.FILETIME), C.POINTER(W.FILETIME), C.POINTER(W.FILETIME), C.POINTER(W.FILETIME)]

class PMC(C.Structure):
    _fields_ = [("cb", W.DWORD), ("PageFaultCount", W.DWORD)] + [(name, C.c_size_t) for name in (
        "PeakWorkingSetSize", "WorkingSetSize", "QuotaPeakPagedPoolUsage", "QuotaPagedPoolUsage",
        "QuotaPeakNonPagedPoolUsage", "QuotaNonPagedPoolUsage", "PagefileUsage", "PeakPagefileUsage", "PrivateUsage")]
p.GetProcessMemoryInfo.argtypes = [W.HANDLE, C.POINTER(PMC), W.DWORD]

class GUID(C.Structure):
    _fields_ = [("Data1", W.DWORD), ("Data2", W.WORD), ("Data3", W.WORD), ("Data4", W.BYTE * 8)]
class IconId(C.Structure):
    _fields_ = [("cbSize", W.DWORD), ("hWnd", W.HWND), ("uID", W.UINT), ("guidItem", GUID)]
s.Shell_NotifyIconGetRect.argtypes = [C.POINTER(IconId), C.POINTER(W.RECT)]
s.Shell_NotifyIconGetRect.restype = C.c_long

checks = []
report = {"version": "1.0.0", "checks": checks}

def check(name, condition, detail=None):
    entry = {"name": name, "passed": bool(condition)}
    if detail is not None:
        entry["detail"] = detail
    checks.append(entry)
    print(("PASS " if condition else "FAIL ") + name, detail if detail is not None else "", flush=True)
    if not condition:
        raise AssertionError(name)

def read():
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER, KEY) as key:
        result = []
        for name in NAMES:
            try:
                value, kind = winreg.QueryValueEx(key, name)
                result.append((True, value, kind))
            except FileNotFoundError:
                result.append((False, None, None))
        return result

def values():
    return [v[1] if v[0] else None for v in read()]

def set_external(system, apps):
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER, KEY, 0, winreg.KEY_SET_VALUE) as key:
        winreg.SetValueEx(key, NAMES[0], 0, winreg.REG_DWORD, system)
        winreg.SetValueEx(key, NAMES[1], 0, winreg.REG_DWORD, apps)

def send(hwnd, msg, wp=0, lp=0):
    result = C.c_size_t()
    if not u.SendMessageTimeoutW(hwnd, msg, wp, lp, 0x22, 1000, C.byref(result)):
        raise OSError(C.get_last_error(), "Tray window not responding")
    return result.value

def probe(hwnd):
    return send(hwnd, 0x8004)

def wait_for(fn, timeout=12):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        value = fn()
        if value:
            return value
        time.sleep(0.04)
    raise TimeoutError("condition did not become true")

def idle(hwnd):
    wait_for(lambda: not (probe(hwnd) & 16), 20)

def activate(hwnd, keyboard=False):
    # Exercise the same V4 callback as the shell, and wait for the actual worker.
    send(hwnd, 0x8001, 0, (1 << 16) | (0x401 if keyboard else 0x400))

def resources(handle):
    count = W.DWORD()
    k.GetProcessHandleCount(handle, C.byref(count))
    info = PMC(); info.cb = C.sizeof(info)
    if not p.GetProcessMemoryInfo(handle, C.byref(info), info.cb):
        raise OSError(C.get_last_error())
    return {"handles": count.value, "gdi": u.GetGuiResources(handle, 0), "user": u.GetGuiResources(handle, 1),
            "workingSetBytes": info.WorkingSetSize, "privateBytes": info.PrivateUsage}

def cpu_time(handle):
    fields = [W.FILETIME() for _ in range(4)]
    if not k.GetProcessTimes(handle, *(C.byref(item) for item in fields)):
        raise OSError(C.get_last_error())
    return sum((item.dwHighDateTime << 32) + item.dwLowDateTime for item in fields[2:]) / 1e7

original = read()
handle = None
try:
    running = u.FindWindowW("ThemeSwitch.Tray.Window.v1", None)
    process = None
    if not running:
        process = subprocess.Popen([str(EXE)], cwd=ROOT)
    hwnd = wait_for(lambda: u.FindWindowW("ThemeSwitch.Tray.Window.v1", None))
    wait_for(lambda: (probe(hwnd) & 32))
    check("tray registration", True, {"window": int(hwnd), "stateBits": probe(hwnd)})
    if process:
        pid = process.pid
    else:
        u.GetWindowThreadProcessId.argtypes = [W.HWND, C.POINTER(W.DWORD)]
        temp = W.DWORD(); u.GetWindowThreadProcessId(hwnd, C.byref(temp)); pid = temp.value
    handle = k.OpenProcess(0x410, False, pid)
    check("process metrics available", bool(handle))
    duplicate = subprocess.Popen([str(EXE)], cwd=ROOT)
    check("single instance", duplicate.wait(timeout=5) == 0 and u.FindWindowW("ThemeSwitch.Tray.Window.v1", None) == hwnd)
    # Explicit mode commands, issued to the actual message loop.
    send(hwnd, 0x8003, 1002)
    wait_for(lambda: values() == [1, 1]); idle(hwnd)
    check("light applies to system and applications", values() == [1, 1] and (probe(hwnd) & 15) == 15)
    send(hwnd, 0x8003, 1003)
    wait_for(lambda: values() == [0, 0]); idle(hwnd)
    check("dark applies to system and applications", values() == [0, 0] and (probe(hwnd) & 15) == 3)
    # Unbroadcast external writes isolate the RegNotifyChangeKeyValue watcher.
    set_external(1, 0)
    wait_for(lambda: (probe(hwnd) & 15) == 7)
    check("external mixed mode tracked without broadcast", True, {"bits": probe(hwnd)})
    set_external(0, 0)
    wait_for(lambda: (probe(hwnd) & 15) == 3)
    check("external dark mode tracked without polling", True)
    # Two selection callbacks within a double-click interval must only toggle once.
    activate(hwnd); activate(hwnd)
    wait_for(lambda: values() == [1, 1]); idle(hwnd)
    check("double selection toggles once", values() == [1, 1])
    activate(hwnd, keyboard=True)
    wait_for(lambda: values() == [0, 0]); idle(hwnd)
    check("keyboard activation", values() == [0, 0])
    # Exercise shell recreation branch twice without disrupting Explorer itself.
    taskbar_created = u.RegisterWindowMessageW("TaskbarCreated")
    send(hwnd, taskbar_created); send(hwnd, taskbar_created)
    wait_for(lambda: probe(hwnd) & 32)
    check("repeated TaskbarCreated recovery branch", True)
    # Warm up, then compare resource counts over notifications and icon changes.
    before = resources(handle)
    for _ in range(40):
        set_external(1, 1); wait_for(lambda: (probe(hwnd) & 15) == 15)
        set_external(0, 0); wait_for(lambda: (probe(hwnd) & 15) == 3)
    after = resources(handle)
    check("80 external changes do not leak handles or GDI icons",
          after["handles"] <= before["handles"] + 2 and after["gdi"] <= before["gdi"] + 1 and after["user"] <= before["user"] + 1,
          {"before": before, "after": after})
    start_cpu = cpu_time(handle); start = time.monotonic()
    time.sleep(1.5)
    report["idleCpuPercentOneCore"] = round(100 * (cpu_time(handle) - start_cpu) / (time.monotonic() - start), 3)
    report["process"] = resources(handle)
    report["pid"] = pid
    check("idle CPU below 1 percent of one core", report["idleCpuPercentOneCore"] < 1, report["idleCpuPercentOneCore"])
    icon_id = IconId(); icon_id.cbSize = C.sizeof(icon_id); icon_id.hWnd = hwnd; icon_id.uID = 1
    rect = W.RECT(); hr = s.Shell_NotifyIconGetRect(C.byref(icon_id), C.byref(rect))
    report["trayRect"] = {"hresult": hr, "left": rect.left, "top": rect.top, "right": rect.right, "bottom": rect.bottom}
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER, r"Software\Microsoft\Windows\CurrentVersion\Run") as key:
        try:
            startup = winreg.QueryValueEx(key, "ThemeSwitch")
        except FileNotFoundError:
            startup = None
    check("startup remains off by default", startup is None)
finally:
    # Only restore our two values, including absence and type; never import a whole key.
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER, KEY, 0, winreg.KEY_SET_VALUE) as key:
        for name, (exists, value, kind) in zip(NAMES, original):
            if exists:
                winreg.SetValueEx(key, name, 0, kind, value)
            else:
                try: winreg.DeleteValue(key, name)
                except FileNotFoundError: pass
    text = C.create_unicode_buffer("ImmersiveColorSet")
    result = C.c_size_t()
    u.SendMessageTimeoutW(0xFFFF, 0x1A, 0, C.cast(text, C.c_void_p).value, 0x22, 150, C.byref(result))
    report["restoredOriginalTheme"] = read() == original
    if handle:
        k.CloseHandle(handle)
    if "--close" in sys.argv:
        hwnd = u.FindWindowW("ThemeSwitch.Tray.Window.v1", None)
        if hwnd: send(hwnd, 0x8003, 1007)
    (ROOT / "verification.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
    print("Original theme restored:", report["restoredOriginalTheme"], flush=True)
