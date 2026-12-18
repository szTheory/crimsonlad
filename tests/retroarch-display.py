# SPDX-License-Identifier: Apache-2.0
"""Observe a real RetroArch X11 window on a task-owned virtual display."""

import ctypes as c
import os
import subprocess
import time


def xdo(*arguments):
    return subprocess.check_output(["xdotool", *arguments], text=True).strip()


def wait_for(predicate, message):
    until = time.monotonic() + 8
    while time.monotonic() < until:
        result = predicate()
        if result:
            return result
        time.sleep(0.05)
    raise RuntimeError(message)


def locate_window():
    for pattern in ("RetroArch", "CrimsonLad"):
        try:
            return xdo("search", "--onlyvisible", "--name", pattern).splitlines()[-1]
        except (subprocess.CalledProcessError, IndexError):
            pass
    return None


def captured(path, start=0, length=-1):
    try:
        with open(path, "rb") as handle:
            handle.seek(start)
            return handle.read(length)
    except FileNotFoundError:
        return b""


def main():
    capture = os.environ.get("SMOKE_AUDIO_CAPTURE")
    if not capture:
        raise RuntimeError("SMOKE_AUDIO_CAPTURE is not set")
    x11 = c.CDLL("libX11.so.6")
    x11.XOpenDisplay.argtypes = [c.c_char_p]
    x11.XOpenDisplay.restype = c.c_void_p
    x11.XGetImage.argtypes = [
        c.c_void_p, c.c_ulong, c.c_int, c.c_int, c.c_uint, c.c_uint,
        c.c_ulong, c.c_int,
    ]
    x11.XGetImage.restype = c.c_void_p
    x11.XGetPixel.argtypes = [c.c_void_p, c.c_int, c.c_int]
    x11.XGetPixel.restype = c.c_ulong
    x11.XDestroyImage.argtypes = [c.c_void_p]
    x11.XCloseDisplay.argtypes = [c.c_void_p]

    display = x11.XOpenDisplay(None)
    if not display:
        raise RuntimeError("virtual display did not open")
    try:
        window = wait_for(locate_window, "RetroArch window did not open")
        geometry = xdo("getwindowgeometry", "--shell", window)
        sizes = dict(line.split("=", 1) for line in geometry.splitlines() if "=" in line)
        width, height = int(sizes["WIDTH"]), int(sizes["HEIGHT"])
        scale = min(width / 384, height / 224)

        def red(guest_x, guest_y):
            x = int((width - 384 * scale) / 2 + guest_x * scale)
            y = int((height - 224 * scale) / 2 + guest_y * scale)
            image = x11.XGetImage(display, int(window), x, y, 1, 1, c.c_ulong(-1), 2)
            if not image:
                return 0
            try:
                color = x11.XGetPixel(image, 0, 0)
                green, blue = (color >> 8) & 255, color & 255
                return ((color >> 16) & 255) if green < 64 and blue < 64 else 0
            finally:
                x11.XDestroyImage(image)

        wait_for(lambda: red(72, 56) >= 210 and 55 <= red(60, 120) <= 120,
                 "authored locator and idle D-pad up arrow did not render")
        idle_length = wait_for(lambda: len(captured(capture)),
                               "frontend audio capture stayed empty")
        idle = captured(capture, 0, idle_length)
        if any(idle):
            nonzero = [index for index, value in enumerate(idle) if value]
            print(f"Idle audio: {len(nonzero)} of {idle_length} bytes are non-zero, "
                  f"first at {nonzero[0]}")
            raise RuntimeError("idle audio was not silent")
        xdo("windowfocus", window)
        xdo("keydown", "Up")
        try:
            wait_for(lambda: red(60, 120) >= 210, "left D-pad up arrow did not brighten")
            wait_for(lambda: any(captured(capture, idle_length)),
                     "held key produced no audio")
        finally:
            xdo("keyup", "Up")
        wait_for(lambda: 55 <= red(60, 120) <= 120, "left D-pad up arrow did not return to idle")
        # Held, not tapped: a tap can fall between two input polls.
        xdo("keydown", "Escape")
        try:
            wait_for(lambda: locate_window() is None, "RetroArch did not quit")
        finally:
            xdo("keyup", "Escape")
        print("RetroArch rendered the authored locator and the idle, pressed and released D-pad up arrow.")
        print("RetroArch audio capture: idle silent, held key audible")
    finally:
        x11.XCloseDisplay(display)


if __name__ == "__main__":
    main()
