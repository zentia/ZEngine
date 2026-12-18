#!/usr/bin/env python3
"""Launch Wandering Blade and make sure the 3D window is actually visible.

ZEngine's WindowsApplication creates the main window hidden, and the pre-fix
ZGame binary never calls WindowSystem::ShowWindow() (only the editor did). The
player therefore booted fine - DX12 swapchain, level, scripts, frames - with an
invisible window, leaving only the parent cmd console on screen. This launcher
reveals the window of *its own* child process and moves it onto the primary
monitor when the OS placed it on a secondary display.

With a rebuilt ZGame (GameEngine::Run now calls ShowWindow) this is harmless:
the window is already visible and the launcher only brings it to the front.
"""
from __future__ import annotations

import ctypes
import ctypes.wintypes as wt
import pathlib
import os
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parents[3]
ZGAME = ROOT / "bin/Debug/ZGame.exe"
PROJECT = ROOT / "projects/WanderingBlade/WanderingBlade.zproject"

user32 = ctypes.windll.user32
ENUM_PROC = ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
SW_SHOWNORMAL = 1
SWP_NOZORDER = 0x0004
SWP_SHOWWINDOW = 0x0040


def top_windows(pid: int) -> list[tuple[int, str]]:
    found: list[tuple[int, str]] = []

    def cb(hwnd: int, _lparam: int) -> bool:
        pid_out = wt.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid_out))
        if pid_out.value == pid:
            cls = ctypes.create_unicode_buffer(256)
            user32.GetClassNameW(hwnd, cls, 256)
            found.append((hwnd, cls.value))
        return True

    user32.EnumWindows(ENUM_PROC(cb), 0)
    return found


def reveal(hwnd: int) -> None:
    user32.ShowWindow(hwnd, SW_SHOWNORMAL)
    rect = wt.RECT()
    user32.GetWindowRect(hwnd, ctypes.byref(rect))
    w, h = rect.right - rect.left, rect.bottom - rect.top
    sw, sh = user32.GetSystemMetrics(0), user32.GetSystemMetrics(1)
    on_primary = rect.left >= 0 and rect.top >= 0 and rect.right <= sw and rect.bottom <= sh
    if not on_primary and w > 0 and h > 0:
        x, y = max(0, (sw - w) // 2), max(0, (sh - h) // 2)
        user32.SetWindowPos(hwnd, 0, x, y, w, h, SWP_NOZORDER | SWP_SHOWWINDOW)
        rect2 = wt.RECT()
        user32.GetWindowRect(hwnd, ctypes.byref(rect2))
        print(f"[WanderingBlade] window moved to primary monitor: "
              f"({rect2.left},{rect2.top}) {rect2.right - rect2.left}x{rect2.bottom - rect2.top}")
    user32.UpdateWindow(hwnd)
    user32.SetForegroundWindow(hwnd)
    title = ctypes.create_unicode_buffer(256)
    user32.GetWindowTextW(hwnd, title, 256)
    print(f"[WanderingBlade] 3D window visible: '{title.value}' (hwnd={hwnd})")


def main() -> int:
    if not ZGAME.is_file() or not PROJECT.is_file():
        print("[WanderingBlade] ZGame.exe or the .zproject is missing", file=sys.stderr)
        return 1
    extra = sys.argv[1:]
    # Vulkan owns the complete render graph (RP2 / CombineUI / DebugDraw);
    # the DX12 minimal path only clears + presents in this build.
    if not any(a in ("--rhi", "-r") for a in extra):
        extra = ["--rhi", "vulkan"] + extra
    if not any("umg.game" in a for a in extra):
        extra = ["--cvar", "umg.game show"] + extra
    args = [str(ZGAME), "-p", str(PROJECT)] + extra
    # ZEngine DX12 defaults to render-graph RP1/RP2; force the hand-written
    # chains for the compose-chain A/B diagnosis (see README).
    env = dict(os.environ)
    env["ZENGINE_RG_RP1"] = "0"
    env["ZENGINE_RG_RP2"] = "0"
    print("[WanderingBlade] launching ZGame (DX12 hand-written RP1/RP2) ...")
    proc = subprocess.Popen(args, cwd=str(ROOT), env=env)
    deadline = time.time() + 25.0
    while time.time() < deadline:
        for hwnd, cls in top_windows(proc.pid):
            if cls.startswith("ZEngineWindow_"):
                reveal(hwnd)
                return proc.wait()
        if proc.poll() is not None:
            print("[WanderingBlade] ZGame exited before its window appeared", file=sys.stderr)
            return proc.returncode
        time.sleep(0.05)
    print("[WanderingBlade] timed out waiting for the game window", file=sys.stderr)
    return proc.wait()


if __name__ == "__main__":
    sys.exit(main())
