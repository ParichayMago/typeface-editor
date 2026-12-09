#!/usr/bin/env python3
"""Drives the real editor window under Xvfb: drags, inserts and deletes corner
points, makes the apex a curve and bends it by its handles, moves the weight
slider, exports the preview strip's letters and reopens the editor with
xdotool, and checks the screenshots to see the filled glyph follow.

Each scenario works on its own copy of the fixture in a temporary folder, and
saves there."""

import ctypes
import ctypes.util
import os
import shutil
import subprocess
import sys
import tempfile
import time
from xml.etree import ElementTree

import gi

gi.require_version("GdkPixbuf", "2.0")
from gi.repository import GdkPixbuf  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EDITOR = os.path.join(ROOT, "build", "glyph-editor")
FIXTURES = os.path.join(ROOT, "fixtures")

# Mirrors the layout in src/main.c. From the top of the window: the row the
# preview's text is typed in, the preview strip, the canvas, which takes the
# height that is left, and the weight slider's row. The 160x180 viewBox is
# fitted into the canvas with a 48 px margin and centred. With nothing typed
# the preview strip sets the glyph four times, each as wide as the viewBox
# and as tall as the strip less a 10 px margin, centred as a line.
VIEW_W, VIEW_H, MARGIN = 160.0, 180.0, 48.0
PREVIEW_LENGTH, PREVIEW_MARGIN = 4, 10.0
# The notice that says why Delete was refused is a dark strip centred along
# the top of the canvas, from 10 px down. This row crosses it above its text.
NOTICE_ROW = 13

BACKGROUND = (244, 242, 238)
PAPER = (255, 255, 255)  # the preview strip
FILL = (30, 33, 38)
ACCENT = (37, 99, 235)  # a selected handle


class Bells:
    """Listens on a display for the bell, which the editor rings to refuse
    something. Xvfb makes no sound, but tells XKB clients that ask."""

    class Event(ctypes.Union):
        class Xkb(ctypes.Structure):
            _fields_ = [
                ("type", ctypes.c_int),
                ("serial", ctypes.c_ulong),
                ("send_event", ctypes.c_int),
                ("display", ctypes.c_void_p),
                ("time", ctypes.c_ulong),
                ("xkb_type", ctypes.c_int),
            ]

        _fields_ = [("xkb", Xkb), ("pad", ctypes.c_long * 24)]

    USE_CORE_KEYBOARD = 0x100
    BELL_NOTIFY = 8

    def __init__(self, display):
        self.x11 = ctypes.CDLL(ctypes.util.find_library("X11"))
        self.x11.XkbOpenDisplay.restype = ctypes.c_void_p
        self.x11.XkbOpenDisplay.argtypes = [ctypes.c_char_p] + [ctypes.POINTER(ctypes.c_int)] * 5
        self.x11.XkbSelectEvents.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_uint, ctypes.c_uint]
        self.x11.XPending.argtypes = [ctypes.c_void_p]
        self.x11.XNextEvent.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
        self.x11.XSync.argtypes = [ctypes.c_void_p, ctypes.c_int]
        self.x11.XCloseDisplay.argtypes = [ctypes.c_void_p]

        event_base, error_base, reason = ctypes.c_int(), ctypes.c_int(), ctypes.c_int()
        major, minor = ctypes.c_int(1), ctypes.c_int(0)
        self.display = self.x11.XkbOpenDisplay(display.encode(), event_base, error_base, major, minor, reason)
        mask = 1 << self.BELL_NOTIFY
        if not self.display or not self.x11.XkbSelectEvents(self.display, self.USE_CORE_KEYBOARD, mask, mask):
            raise RuntimeError("could not listen for the bell on display %s" % display)
        # Bells are reported from when the display has the request.
        self.x11.XSync(self.display, 0)
        self.event_type = event_base.value

    def count(self):
        """How many times the bell has rung since the last call."""
        rung = 0
        event = self.Event()
        while self.x11.XPending(self.display):
            self.x11.XNextEvent(self.display, ctypes.byref(event))
            if event.xkb.type == self.event_type and event.xkb.xkb_type == self.BELL_NOTIFY:
                rung += 1
        return rung

    def close(self):
        self.x11.XCloseDisplay(self.display)


class Session:
    def __init__(self, tmp, name):
        self.tmp = tmp
        self.name = name
        read_fd, write_fd = os.pipe()
        self.xvfb = subprocess.Popen(
            ["Xvfb", "-displayfd", str(write_fd), "-screen", "0", "1000x1100x24", "-nolisten", "tcp"],
            pass_fds=[write_fd],
            stderr=subprocess.DEVNULL,
        )
        os.close(write_fd)
        with os.fdopen(read_fd) as displayfd:
            number = displayfd.readline().strip()
        if not number:
            raise RuntimeError("Xvfb did not start")
        # The memory backend keeps the file chooser's settings out of dconf.
        self.env = dict(os.environ, DISPLAY=":" + number, GDK_BACKEND="x11", GSETTINGS_BACKEND="memory")
        self.env.pop("WAYLAND_DISPLAY", None)
        self.bells = Bells(self.env["DISPLAY"])

        self.svg = os.path.join(tmp, "glyph-A.svg")
        shutil.copy(os.path.join(FIXTURES, "glyph-A.svg"), self.svg)
        self.shots = 0
        self.editor = None
        self.open()

    def open(self, path=None):
        """Starts the editor on the copied fixture, or on a saved glyph."""
        self.editor = subprocess.Popen([EDITOR, path or self.svg], env=self.env)
        self.window = self.find_window("glyph editor")
        geometry = dict(
            line.split("=") for line in self.xdotool("getwindowgeometry", "--shell", self.window).splitlines()
        )
        self.x, self.y = int(geometry["X"]), int(geometry["Y"])
        self.width, self.height = int(geometry["WIDTH"]), int(geometry["HEIGHT"])
        self.slider_x = None
        self.settle()

        # Down the window's left edge, the row the preview's text is typed
        # in is plain, the preview strip is the run of white under it, the
        # canvas is the run of its background under that, and the slider's
        # row is what is left.
        first = self.shot()

        def run(start, colour):
            end = start
            while end < self.height and first.pixel(self.x + 2, self.y + end) == colour:
                end += 1
            return end

        def find(start, colour):
            while start < self.height and first.pixel(self.x + 2, self.y + start) != colour:
                start += 1
            return start

        preview_top = find(0, PAPER)
        preview_bottom = run(preview_top, PAPER)
        canvas_top = find(preview_bottom, BACKGROUND)
        canvas_bottom = run(canvas_top, BACKGROUND)
        canvas_height = canvas_bottom - canvas_top
        if not 20 < preview_top < preview_bottom <= canvas_top < canvas_top + 200 < canvas_bottom < self.height:
            raise RuntimeError(
                "could not find the preview strip, the canvas and the slider (rows %d, %d, %d, %d of %d)"
                % (preview_top, preview_bottom, canvas_top, canvas_bottom, self.height)
            )
        if canvas_top - preview_bottom > 4:
            raise RuntimeError("the preview strip is not directly above the canvas")
        self.preview_top, self.preview_bottom = preview_top, preview_bottom
        self.scale = min((self.width - 2 * MARGIN) / VIEW_W, (canvas_height - 2 * MARGIN) / VIEW_H)
        self.off_x = (self.width - VIEW_W * self.scale) / 2
        self.off_y = canvas_top + (canvas_height - VIEW_H * self.scale) / 2
        self.canvas_top, self.canvas_height = canvas_top, canvas_height

        # The text's box is the stretch of window rows above the strip that
        # are drawn on; the line over the strip is too thin to count.
        plain = first.pixel(self.x + 2, self.y + self.height - 2)

        def drawn(row):
            return any(first.pixel(self.x + x, self.y + row) != plain for x in range(self.width))

        text_top = 0
        while text_top < preview_top and not all(drawn(row) for row in range(text_top, text_top + 8)):
            text_top += 1
        text_bottom = text_top
        while text_bottom < preview_top and drawn(text_bottom):
            text_bottom += 1
        if not 0 < text_top < text_bottom < preview_top - 1:
            raise RuntimeError(
                "could not find the preview's text above the strip (rows %d, %d of %d)"
                % (text_top, text_bottom, preview_top)
            )
        self.text_x = self.x + self.width // 2
        self.text_y = self.y + (text_top + text_bottom) // 2
        self.slider_y = self.y + (canvas_bottom + self.height) // 2

        # The slider's row ends with "Heavy", the weight's number and the
        # Masters button, each after a gap. The number's part of the row is
        # all that lies between the other two, so that it holds the number
        # however wide it is.
        self.readout_top = canvas_bottom + 4

        def inked(x):
            return any(
                first.pixel(self.x + x, self.y + row) != plain for row in range(self.readout_top, self.height)
            )

        def run_ending_by(x):
            """The last stretch of the row, at or left of x, that is drawn
            on: its first and last columns. Gaps under 8 px are part of it."""
            while x > 0 and not inked(x):
                x -= 1
            first_inked = last_inked = x
            gap = 0
            while x > 0 and gap < 8:
                x -= 1
                if inked(x):
                    first_inked, gap = x, 0
                else:
                    gap += 1
            return first_inked, last_inked

        button = run_ending_by(self.width - 1)
        number = run_ending_by(button[0] - 1)
        heavy = run_ending_by(number[0] - 1)
        if not 0 < heavy[1] < number[0] <= number[1] < button[0] < button[1]:
            raise RuntimeError(
                "could not find the weight's number and the Masters button beside the slider (%s, %s, %s)"
                % (heavy, number, button)
            )
        self.readout_left, self.readout_right = heavy[1] + 3, button[0] - 2
        # The track is the stretch drawn on before "Heavy". The knob stops
        # with its edge at either end of it, so its middle travels between
        # points half a knob in from them.
        track = run_ending_by(heavy[0] - 1)
        white = first.knob_run()
        half_knob = (white[1] - white[0]) / 2 + 1.5  # its white, and its rim
        self.track_left, self.track_right = track[0] + half_knob, track[1] - half_knob
        if not 0 < track[0] < self.track_left < self.track_right < heavy[0]:
            raise RuntimeError("could not find the slider's track (%s before %s)" % (track, heavy))
        self.masters_x = self.x + (button[0] + button[1]) // 2
        self.number_x = self.x + (number[0] + number[1]) // 2

    def quit(self):
        """Stops the editor without giving it a chance to do anything."""
        if self.editor is not None:
            self.editor.kill()
            self.editor.wait()
            self.editor = None

    def find_window(self, name):
        return self.xdotool("search", "--sync", "--onlyvisible", "--name", name).split()[0]

    def title(self):
        return self.xdotool("getwindowname", self.window).strip()

    def dialogs(self):
        """The editor's visible windows other than its main one. Tooltips and
        other pop-ups, which bypass the window manager, are not dialogs."""
        found = subprocess.run(
            ["xdotool", "search", "--onlyvisible", "--class", "glyph-editor"],
            env=self.env, capture_output=True, text=True, timeout=20,
        ).stdout.split()
        dialogs = []
        for window in found:
            info = subprocess.run(
                ["xwininfo", "-id", window], env=self.env, capture_output=True, text=True, timeout=20
            )
            if window != self.window and "Override Redirect State: no" in info.stdout:
                dialogs.append(window)
        return dialogs

    def focus_dialog(self):
        """Waits for a dialog and gives it the keyboard, as a window manager
        would; there is none on this display."""
        deadline = time.time() + 10
        while not self.dialogs():
            if time.time() > deadline:
                raise RuntimeError("no dialog appeared")
            time.sleep(0.05)
        dialog = self.dialogs()[0]
        self.xdotool("windowfocus", "--sync", dialog)
        self.settle()
        return self.xdotool("getwindowname", dialog).strip()

    def answer_dialog(self, key):
        """Presses a key in the dialog that has the keyboard and waits for the
        dialog to go away."""
        self.xdotool("key", key)
        deadline = time.time() + 10
        while self.dialogs() and self.exited(0) is None:
            if time.time() > deadline:
                raise RuntimeError("the dialog did not close")
            time.sleep(0.05)
        self.settle()

    def request_close(self):
        """Asks the editor's window to close, as a window manager's close
        button does."""
        x11 = ctypes.CDLL(ctypes.util.find_library("X11"))
        x11.XOpenDisplay.restype = ctypes.c_void_p
        x11.XInternAtom.restype = ctypes.c_ulong
        x11.XInternAtom.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int]
        x11.XSendEvent.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_long, ctypes.c_void_p]
        x11.XFlush.argtypes = [ctypes.c_void_p]
        x11.XCloseDisplay.argtypes = [ctypes.c_void_p]

        class ClientMessage(ctypes.Structure):
            _fields_ = [
                ("type", ctypes.c_int),
                ("serial", ctypes.c_ulong),
                ("send_event", ctypes.c_int),
                ("display", ctypes.c_void_p),
                ("window", ctypes.c_ulong),
                ("message_type", ctypes.c_ulong),
                ("format", ctypes.c_int),
                ("data", ctypes.c_long * 5),
            ]

        class Event(ctypes.Union):
            _fields_ = [("client", ClientMessage), ("pad", ctypes.c_long * 24)]

        display = x11.XOpenDisplay(self.env["DISPLAY"].encode())
        event = Event()
        event.client.type = 33  # ClientMessage
        event.client.window = int(self.window)
        event.client.message_type = x11.XInternAtom(display, b"WM_PROTOCOLS", 0)
        event.client.format = 32
        event.client.data[0] = x11.XInternAtom(display, b"WM_DELETE_WINDOW", 0)
        x11.XSendEvent(display, int(self.window), 0, 0, ctypes.byref(event))
        x11.XFlush(display)
        x11.XCloseDisplay(display)
        self.settle()

    def exited(self, timeout=5):
        """The editor's exit status once it has gone, or None while it runs."""
        try:
            return self.editor.wait(timeout)
        except subprocess.TimeoutExpired:
            return None

    def close(self):
        self.quit()
        self.bells.close()
        self.xvfb.terminate()
        self.xvfb.wait()

    def xdotool(self, *args):
        result = subprocess.run(["xdotool", *args], env=self.env, capture_output=True, text=True, timeout=20)
        if result.returncode != 0:
            raise RuntimeError(
                "xdotool %s failed on display %s: %s" % (" ".join(args), self.env["DISPLAY"], result.stderr.strip())
            )
        return result.stdout

    def settle(self):
        time.sleep(0.25)

    def screen(self, gx, gy):
        """Screen pixel of a position given in glyph units."""
        return (
            round(self.x + self.off_x + gx * self.scale),
            round(self.y + self.off_y + gy * self.scale),
        )

    def move(self, gx, gy):
        x, y = self.screen(gx, gy)
        self.xdotool("mousemove", str(x), str(y))

    def click(self, gx, gy):
        self.move(gx, gy)
        self.xdotool("click", "1")
        self.settle()

    def ctrl_click(self, gx, gy):
        self.move(gx, gy)
        self.xdotool("keydown", "ctrl")
        self.xdotool("click", "1")
        self.xdotool("keyup", "ctrl")
        self.settle()

    def key(self, name):
        self.xdotool("key", name)
        self.settle()

    def hold(self, name, seconds):
        """Keeps a key down long enough for it to repeat."""
        self.xdotool("keydown", name)
        time.sleep(seconds)
        self.xdotool("keyup", name)
        self.settle()

    def slide(self, fraction, steps=8):
        """Moves the pointer along the slider's row, to a fraction of the way
        along the track: 0 is the middle of the knob at the light end, and 1
        at the heavy end. Fractions outside those are off the track's ends."""
        target = self.x + round(self.track_left + fraction * (self.track_right - self.track_left))
        start = target if self.slider_x is None else self.slider_x
        for i in range(1, steps + 1):
            x = round(start + (target - start) * i / steps)
            self.xdotool("mousemove", str(x), str(self.slider_y))
            time.sleep(0.02)
        # While its knob is held, GtkScale acts on each pointer position only
        # when the next one arrives. A one-pixel nudge makes it catch up.
        nudge = target + 1
        self.xdotool("mousemove", str(nudge), str(self.slider_y))
        self.slider_x = nudge
        self.settle()

    def along(self, x):
        """How far along the track a window x is, as slide() counts it."""
        return (x - self.track_left) / (self.track_right - self.track_left)

    def rest(self):
        """Rests the pointer at the start of the slider's row, off everything."""
        self.slider_x = self.x + 2
        self.xdotool("mousemove", str(self.slider_x), str(self.slider_y))
        self.settle()

    def toggle_masters(self):
        """Clicks the Masters button at the end of the slider's row."""
        self.xdotool("mousemove", str(self.masters_x), str(self.slider_y))
        self.xdotool("click", "1")
        self.rest()

    def type_weight(self, text, then="Return"):
        """Clicks the weight's number, types, and presses a key if one is
        given."""
        self.xdotool("mousemove", str(self.number_x), str(self.slider_y))
        self.xdotool("click", "1")
        self.xdotool("type", "--delay", "20", text)
        if then:
            self.xdotool("key", then)
        self.rest()

    def type_preview(self, text, then=None):
        """Clicks the preview's text, types at the end of what is there, and
        presses a key if one is given."""
        self.xdotool("mousemove", str(self.text_x), str(self.text_y))
        self.xdotool("click", "1")
        if text:
            self.xdotool("type", "--delay", "20", text)
        if then:
            self.xdotool("key", then)
        self.rest()

    def drag(self, start, end, release=True, steps=8):
        self.move(*start)
        self.xdotool("mousedown", "1")
        for i in range(1, steps + 1):
            t = i / steps
            self.move(start[0] + (end[0] - start[0]) * t, start[1] + (end[1] - start[1]) * t)
            time.sleep(0.02)
        if release:
            self.xdotool("mouseup", "1")
        self.settle()

    def shot(self):
        self.shots += 1
        path = os.path.join(self.tmp, "shot%d.png" % self.shots)
        # Silent, because scrot rings the bell as it takes a screenshot.
        subprocess.run(["scrot", "--silent", "--overwrite", path], env=self.env, check=True, timeout=20)
        keep = os.environ.get("INTERACTION_TEST_SHOTS")
        if keep:
            os.makedirs(keep, exist_ok=True)
            subprocess.run(["cp", path, os.path.join(keep, "%s-%d.png" % (self.name, self.shots))], check=True)
        return Shot(self, GdkPixbuf.Pixbuf.new_from_file(path))


class Shot:
    def __init__(self, session, pixbuf):
        self.session = session
        self.pixels = pixbuf.get_pixels()
        self.stride = pixbuf.get_rowstride()
        self.channels = pixbuf.get_n_channels()

    def pixel(self, x, y):
        i = y * self.stride + x * self.channels
        return tuple(self.pixels[i : i + 3])

    def at(self, gx, gy):
        return self.pixel(*self.session.screen(gx, gy))

    def canvas(self):
        """Every pixel of the canvas, for comparing two screenshots."""
        s = self.session
        return [
            bytes(self.pixels[(s.y + row) * self.stride + s.x * self.channels :][: s.width * self.channels])
            for row in range(s.canvas_top, s.canvas_top + s.canvas_height)
        ]

    def preview(self):
        """Every pixel of the preview strip."""
        s = self.session
        return [
            bytes(self.pixels[(s.y + row) * self.stride + s.x * self.channels :][: s.width * self.channels])
            for row in range(s.preview_top, s.preview_bottom)
        ]

    def preview_ink(self):
        """How many dark pixels each glyph of the preview string has, in
        order, followed by how many lie outside all of them."""
        s = self.session
        advance = VIEW_W * (s.preview_bottom - s.preview_top - 2 * PREVIEW_MARGIN) / VIEW_H
        left = (s.width - PREVIEW_LENGTH * advance) / 2
        ink = [0] * (PREVIEW_LENGTH + 1)
        for y in range(s.preview_top, s.preview_bottom):
            for x in range(s.width):
                if self.pixel(s.x + x, s.y + y)[0] < 128:
                    cell = int((x + 0.5 - left) // advance)
                    ink[cell if 0 <= cell < PREVIEW_LENGTH else PREVIEW_LENGTH] += 1
        return ink

    def preview_runs(self):
        """Where along the preview strip the glyphs are: the first and last
        window x of each run of columns with ink in them."""
        s = self.session
        runs = []
        for x in range(s.width):
            if any(self.pixel(s.x + x, s.y + y)[0] < 128 for y in range(s.preview_top, s.preview_bottom)):
                if runs and runs[-1][1] == x - 1:
                    runs[-1][1] = x
                else:
                    runs.append([x, x])
        return runs

    def crossings(self, gy, gx_from, gx_to, ground):
        """Screen x of every pixel along a row, between two positions given in
        glyph units, that is not the colour of the ground there: where lines
        cross the row."""
        s = self.session
        left, y = s.screen(gx_from, gy)
        right, _ = s.screen(gx_to, gy)
        return [
            x for x in range(left, right + 1) if any(abs(a - b) > 6 for a, b in zip(self.pixel(x, y), ground))
        ]

    def readout(self):
        """Every pixel of the weight's number, beside the slider."""
        s = self.session
        left = s.x + s.readout_left
        return [
            bytes(self.pixels[(s.y + row) * self.stride + left * self.channels :][: (s.readout_right - s.readout_left) * self.channels])
            for row in range(s.readout_top, s.height)
        ]

    def notice(self):
        """How many pixels wide the notice at the top of the canvas is, or 0
        when there is none."""
        s = self.session

        def dark(x):
            return all(abs(a - b) <= 6 for a, b in zip(self.pixel(x, s.y + s.canvas_top + NOTICE_ROW), FILL))

        left = right = s.x + s.width // 2
        if not dark(left):
            return 0
        while left > s.x and dark(left - 1):
            left -= 1
        while right < s.x + s.width - 1 and dark(right + 1):
            right += 1
        return right - left + 1

    def knob(self):
        """Window x of the middle of the slider's knob."""
        first, last = self.knob_run()
        return (first + last) / 2

    def knob_run(self):
        """Window x of each end of the white of the slider's knob: the one
        long run of white on the slider's row, before "Heavy"."""
        s = self.session
        white = [x for x in range(s.readout_left) if min(self.pixel(s.x + x, s.slider_y)) >= 250]
        if len(white) < 8 or white[-1] - white[0] > 40:
            raise RuntimeError("could not find the slider's knob")
        return white[0], white[-1]


failures = []


def check(what, colour, expected):
    if all(abs(a - b) <= 6 for a, b in zip(colour, expected)):
        print("ok   %s" % what)
    else:
        failures.append(what)
        print("FAIL %s: pixel is %s, expected %s" % (what, colour, expected))


def check_true(what, condition, detail=""):
    if condition:
        print("ok   %s" % what)
    else:
        failures.append(what)
        print("FAIL %s%s" % (what, ": %s" % detail if detail else ""))


def check_not(what, colour, unexpected):
    if any(abs(a - b) > 6 for a, b in zip(colour, unexpected)):
        print("ok   %s" % what)
    else:
        failures.append(what)
        print("FAIL %s: pixel is still %s" % (what, colour))


# Probes, in glyph units. Each sits well clear of every edge and handle.
stem = (40, 130)         # inside the left leg
counter = (80, 80)       # inside the triangular hole
crossbar = (80, 110)     # inside the bar under the hole
left_of_apex = (50, 30)  # outside the glyph until the apex is widened
below_bar = (80, 140)    # between the legs, under the bar


def test_drag(s):
    before = s.shot()
    ink = before.preview_ink()
    check_true("the preview strip sets the A four times", min(ink[:4]) > 100 and ink[4] == 0, ink)
    check_true("each the same", max(ink[:4]) - min(ink[:4]) < 0.1 * max(ink[:4]), ink)
    check("the A is filled", before.at(*stem), FILL)
    check("the crossbar is filled", before.at(*crossbar), FILL)
    check("the counter is open", before.at(*counter), BACKGROUND)
    check("outside the apex is empty", before.at(*left_of_apex), BACKGROUND)
    check("between the legs is empty", before.at(*below_bar), BACKGROUND)
    check_not("a handle sits on the apex corner", before.at(67, 18), BACKGROUND)

    # Pick the top-left apex corner up slightly off-centre and pull it left.
    s.drag((68, 19), (28, 19))
    after = s.shot()
    check("dragging the apex corner widens the fill", after.at(*left_of_apex), FILL)
    wider = after.preview_ink()
    check_true("and widens every A in the preview", all(wider[i] > 1.05 * ink[i] for i in range(4)), wider)
    check_not("the handle follows to where it was dropped", after.at(27, 18), BACKGROUND)
    check("the rest of the glyph is untouched", after.at(*stem), FILL)
    check("the counter stays open", after.at(*counter), BACKGROUND)

    # The counter is a contour too: lower its two bottom corners into the gap.
    s.drag((61, 99), (61, 150))
    s.drag((99, 99), (99, 150))
    after = s.shot()
    check("dragging counter corners opens up the crossbar", after.at(*crossbar), BACKGROUND)
    check("the counter's fill flips below the old bar", after.at(*below_bar), FILL)

    # The fill tracks the pointer while the button is still held.
    held = s.shot().preview_ink()
    s.drag((27, 18), (67, 18), release=False)
    during = s.shot()
    check("the fill updates before the button is released", during.at(*left_of_apex), BACKGROUND)
    moved = during.preview_ink()
    check_true("the preview follows a point while it is being dragged",
               all(moved[i] < 0.97 * held[i] for i in range(4)), "%s, was %s" % (moved, held))

    # Escape abandons the drag in progress.
    s.key("Escape")
    cancelled = s.shot()
    check("Escape puts the dragged point back", cancelled.at(*left_of_apex), FILL)
    s.xdotool("mouseup", "1")

    # Pressing on empty canvas and dragging moves nothing.
    s.drag((140, 30), (120, 60))
    after = s.shot()
    check("dragging empty canvas changes nothing", after.at(*left_of_apex), FILL)
    check("dragging empty canvas leaves the legs alone", after.at(*stem), FILL)


def test_insert(s):
    # The crossbar's lower edge runs along y=122. This probe is inside the
    # bar, 3 px above that edge: within a handle centred on the edge.
    on_bar_edge = (80, 121.2)
    spike = (80, 135)        # under the bar; filled once the edge is pulled down
    bulge = (25, 89)         # left of the left leg's outer edge
    flare = (135, 89)        # right of the right leg's outer edge
    in_right_leg = (118, 89) # just inside the right leg's outer edge

    before = s.shot()
    check("no handle on the crossbar edge to begin with", before.at(*on_bar_edge), FILL)
    check("nothing under the crossbar to begin with", before.at(*spike), BACKGROUND)

    s.move(80, 122)
    s.settle()
    check_not("hovering an edge previews the new point", s.shot().at(*on_bar_edge), FILL)

    s.click(80, 122)
    after = s.shot()
    check("clicking an edge inserts a selected point", after.at(*on_bar_edge), ACCENT)
    check("inserting leaves the fill as it was", after.at(*crossbar), FILL)
    check("inserting leaves the gap under the bar", after.at(*spike), BACKGROUND)

    s.drag((80, 122), (80, 150))
    after = s.shot()
    check("the inserted point drags like any other", after.at(*spike), FILL)
    check("the shape is still filled", after.at(*stem), FILL)
    check("the crossbar is still filled", after.at(*crossbar), FILL)
    check("the counter is still open", after.at(*counter), BACKGROUND)
    check("the point left the crossbar edge", after.at(*on_bar_edge), FILL)

    # Press on an edge and keep going: insert and drag in one gesture.
    check("left of the leg is empty", after.at(*bulge), BACKGROUND)
    s.drag((40.5, 89), (10.5, 89))
    after = s.shot()
    check("pressing an edge and dragging pulls a new corner out", after.at(*bulge), FILL)
    check("the leg below it is still filled", after.at(*stem), FILL)

    # Escape abandons that gesture, insertion included.
    s.drag((119, 89), (150, 89), release=False)
    check("a corner is being pulled out of the right leg", s.shot().at(*flare), FILL)
    s.key("Escape")
    s.xdotool("mouseup", "1")
    s.move(150, 30)
    s.settle()
    after = s.shot()
    check("Escape undoes the pull", after.at(*flare), BACKGROUND)
    check("Escape takes the inserted point out again", after.at(*in_right_leg), FILL)


def test_delete(s):
    foot = (25, 155)           # in the left foot, by the bottom-left corner
    under_apex = (64, 40)      # in the left leg, under the top-left corner
    top = (91, 30)             # under the top-right corner

    # A click selects without moving anything; an empty click deselects.
    s.click(14, 160)
    check("clicking a point selects it", s.shot().at(14, 160), ACCENT)
    s.click(140, 30)
    s.key("Delete")
    after = s.shot()
    check("Delete with nothing selected removes nothing", after.at(*foot), FILL)
    check_not("the deselected point is still there", after.at(14, 160), BACKGROUND)
    check_not("the deselected point is no longer highlighted", after.at(14, 160), ACCENT)

    check("under the apex is filled", after.at(*under_apex), FILL)
    s.click(67, 18)
    s.key("Delete")
    s.move(150, 30)
    s.settle()
    after = s.shot()
    check("Delete removes the selected corner", after.at(*under_apex), BACKGROUND)
    check("its handle is gone", after.at(67, 18), BACKGROUND)
    check("the neighbours are joined and still filled", after.at(*top), FILL)
    check("the rest of the shape is still filled", after.at(*stem), FILL)
    check("the crossbar is still filled", after.at(*crossbar), FILL)
    check("the counter is still open", after.at(*counter), BACKGROUND)

    s.key("Delete")
    check("Delete does not move on to the next point", s.shot().at(*top), FILL)

    # A point added partway along one of the counter's edges and deleted
    # again leaves the counter as it was: still a hole, with nothing moved.
    on_counter_edge = (93.3, 82.8)  # 30% of the way up its right-hand edge
    s.move(150, 30)
    s.settle()
    before = s.shot()
    s.click(*on_counter_edge)
    added = s.shot()
    check("clicking a counter edge inserts a selected point", added.at(*on_counter_edge), ACCENT)
    check("the counter is still open with the point added", added.at(*counter), BACKGROUND)
    s.key("Delete")
    s.move(150, 30)
    s.settle()
    after = s.shot()
    check("the counter is still open with the point deleted", after.at(*counter), BACKGROUND)
    check("the crossbar under it is still filled", after.at(*crossbar), FILL)
    check_true("adding and deleting a counter point changes nothing", after.canvas() == before.canvas())
    check_true("nor the preview", after.preview() == before.preview())

    # The counter is a triangle: with a corner fewer it would enclose nothing.
    s.click(80, 45)
    rung = s.bells.count()
    check_true("the bell has not rung so far", rung == 0, "it rang %d times" % rung)
    check_true("and there is no notice", s.shot().notice() == 0)
    # The key is held down, so it repeats and is refused over and over. The
    # bell rings as the notice goes up, and not again while it is showing.
    s.hold("Delete", 1.2)
    s.key("Delete")
    after = s.shot()
    rung = s.bells.count()
    check_true("deleting a triangle's corner rings the bell once, however long the key is held",
               rung == 1, "it rang %d times" % rung)
    check("a triangle keeps all three corners", after.at(*counter), BACKGROUND)
    check("the refused point stays selected", after.at(80, 45), ACCENT)
    too_few = after.notice()
    check_true("a notice says why the corner was not deleted", too_few > 100, too_few)

    # The notice goes with the next click, here one on the slider's knob
    # that leaves the slider where it is.
    s.slide(s.along(after.knob()))
    s.xdotool("click", "1")
    s.settle()
    after = s.shot()
    check_true("a click on the slider clears the notice", after.notice() == 0, after.notice())
    check("the click left the weight alone", after.at(*counter), BACKGROUND)

    # A fourth point on its lower edge gives the counter a corner to spare,
    # but not its apex: the three left would lie in a row along y=99 and
    # enclose nothing.
    on_lower_edge = (80, 98.3)  # just above that edge, inside a handle on it
    s.click(80, 99)
    s.click(80, 45)
    s.key("BackSpace")
    s.move(150, 30)
    s.settle()
    after = s.shot()
    rung = s.bells.count()
    check_true("deleting the corner that keeps a contour open rings the bell", rung == 1, "it rang %d times" % rung)
    check("the counter keeps its apex and stays open", after.at(*counter), BACKGROUND)
    check("the refused apex stays selected", after.at(80, 45), ACCENT)
    check_not("the point on the lower edge is still there", after.at(*on_lower_edge), BACKGROUND)
    flat = after.notice()
    check_true("a notice says why the apex was not deleted", flat > 100, flat)
    check_true("and gives a different reason from the triangle's", flat != too_few, "%s and %s" % (flat, too_few))

    # Pulled down into the crossbar, that point keeps the counter open
    # without the apex, in the light master that is on screen.
    old_counter = (80, 80)
    new_counter = (80, 104)  # in the crossbar, above where the point is dropped
    check("the crossbar is filled where the point will open it", after.at(*new_counter), FILL)
    s.drag((80, 99), (80, 110))
    check_true("a click on the canvas clears the notice", s.shot().notice() == 0)
    s.click(80, 45)
    s.key("BackSpace")
    s.move(150, 30)
    s.settle()
    after = s.shot()
    rung = s.bells.count()
    check_true("a deletion that leaves the contour an area rings no bell", rung == 0, "it rang %d times" % rung)
    check_true("and shows no notice", after.notice() == 0, after.notice())
    check("a contour with a point to spare gives one up", after.at(*old_counter), FILL)
    check("the counter's apex handle is gone", after.at(80, 45), FILL)
    check("what is left of the counter is still a hole", after.at(*new_counter), BACKGROUND)
    check("the shape is still filled", after.at(*stem), FILL)

    # Only the outline on screen is asked. The heavy master never had the
    # point pulled down, so there the counter is left flat.
    s.slide(0.5)
    s.xdotool("click", "1")
    s.settle()
    s.key("End")
    s.move(150, 30)
    s.settle()
    heavy = s.shot()
    check("heavy: the counter is left flat", heavy.at(80, 85), FILL)
    check("heavy: the shape is still filled", heavy.at(*stem), FILL)


def handle_is_round(shot, gx, gy):
    """Whether the handle on a level edge at a position is round and not
    square: seen from above the edge, its top is narrower than the rest."""
    x, y = shot.session.screen(gx, gy)
    drawn = [
        (column, row)
        for row in range(y - 9, y - 1)
        for column in range(x - 9, x + 10)
        if any(abs(a - b) > 6 for a, b in zip(shot.pixel(column, row), BACKGROUND))
    ]
    if not drawn:
        return False
    top = min(row for _, row in drawn)
    along_top = [column for column, row in drawn if row == top]
    columns = [column for column, _ in drawn]
    return max(along_top) - min(along_top) + 1 < 0.7 * (max(columns) - min(columns) + 1)


def test_curve(s):
    parked = (5, 5)        # a corner of the canvas, away from every handle and edge
    left, right = (67, 18), (92, 18)  # the apex's corners
    on_apex = (79.5, 18)   # halfway along the edge between them
    # Where a curve made of that edge has its handles: a third of the way in
    # from each end.
    first, second = (67 + 25 / 3, 18), (92 - 25 / 3, 18)
    under_first = (first[0], 18.6)  # in the glyph, and within a handle at first
    saved = os.path.join(s.tmp, "glyph-A.glyph")

    def park():
        s.move(*parked)
        s.settle()

    def stalk(shot):
        """Where a line crosses the row y=10 left of the apex."""
        return shot.crossings(10, 62, 69.3, BACKGROUND)

    # The apex starts out as the SVG has it: a straight edge between two
    # corners, with no handles of its own.
    park()
    before = s.shot()
    ink = before.preview_ink()
    check_true("the apex's corners have square handles", not handle_is_round(before, *left)
               and not handle_is_round(before, *right))
    check("and there is no handle between them", before.at(*under_first), FILL)
    check_true("the glyph has nothing to save", not s.title().startswith("\u2022 "), s.title())

    # Hovering the edge previews the corner a press would insert. With Ctrl
    # held it previews the two handles a press would give the edge instead.
    s.move(*on_apex)
    s.settle()
    check("hovering the edge previews no curve handles", s.shot().at(*under_first), FILL)
    s.xdotool("keydown", "ctrl")
    s.settle()
    check_not("with Ctrl held it previews them", s.shot().at(*under_first), FILL)
    s.xdotool("keyup", "ctrl")
    s.settle()
    check("and not once Ctrl is let go", s.shot().at(*under_first), FILL)

    # Ctrl+click makes the edge a curve: the same line, with two round
    # handles on it. Ctrl+click on the curve makes it a straight edge again.
    s.ctrl_click(*on_apex)
    park()
    curve = s.shot()
    check_true("Ctrl+click on the apex gives it a round handle a third of the way along",
               handle_is_round(curve, *first))
    check_true("and another two thirds of the way along", handle_is_round(curve, *second))
    check_true("its corners' handles are still square", not handle_is_round(curve, *left)
               and not handle_is_round(curve, *right))
    check("the apex is still straight", curve.at(79.5, 10), BACKGROUND)
    check_true("with nothing beside it", stalk(curve) == [])
    check_true("and every A in the preview is as it was", curve.preview() == before.preview())
    check_true("making an edge a curve is a change to save", s.title().startswith("\u2022 "), s.title())
    s.ctrl_click(*on_apex)
    park()
    check_true("Ctrl+click on the curve makes it the straight edge it was", s.shot().canvas() == before.canvas())
    s.ctrl_click(*on_apex)
    park()
    check_true("and Ctrl+click again a curve", s.shot().canvas() == curve.canvas())

    # Pulling the handles up bends it: the curve leaves each corner towards
    # that corner's handle, and rises three quarters of the way to them.
    s.drag(first, (70, 2))
    s.drag(second, (89, 2))
    park()
    pulled = s.shot()
    check("pulling the handles up rounds the apex", pulled.at(79.5, 10), FILL)
    check("the curve stops short of its handles", pulled.at(79.5, 3), BACKGROUND)
    check_not("each handle is where it was dropped", pulled.at(70, 2), BACKGROUND)
    check("and the last one dropped is selected", pulled.at(89, 2), ACCENT)
    check_true("a line ties a handle to its corner", stalk(pulled) != [])
    check("the rest of the glyph is untouched", pulled.at(*stem), FILL)
    check("the counter stays open", pulled.at(*counter), BACKGROUND)
    rounder = pulled.preview_ink()
    check_true("every A in the preview has the rounded apex", all(rounder[i] > ink[i] for i in range(4)),
               "%s, was %s" % (rounder, ink))

    # The fill follows a handle while it is held, and Escape puts it back.
    in_curve = (72, 10.5)  # under the curve, until its left handle is pulled down
    s.click(70, 2)
    park()
    selected = s.shot()
    check("a click selects a handle without moving it", selected.at(70, 2), ACCENT)
    check("under the curve is filled", selected.at(*in_curve), FILL)
    s.drag((70, 2), (60, 16), release=False)
    check("the curve follows a handle while it is being dragged", s.shot().at(*in_curve), BACKGROUND)
    s.key("Escape")
    s.xdotool("mouseup", "1")
    park()
    check_true("Escape puts the handle back", s.shot().canvas() == selected.canvas())

    # A corner takes its handle along, so the curve leaves it the same way,
    # and Escape puts both back.
    s.drag(left, (57, 18), release=False)
    during = s.shot()
    check_not("a dragged corner takes its handle along", during.at(60, 2), BACKGROUND)
    check("the handle is no longer where it was", during.at(70, 2), BACKGROUND)
    s.key("Escape")
    s.xdotool("mouseup", "1")
    s.click(70, 2)
    park()
    check_true("Escape puts the corner and its handle back", s.shot().canvas() == selected.canvas())
    s.drag(left, (57, 18))
    s.click(*parked)
    moved = s.shot()
    check_not("the handle stays with the corner it was dropped with", moved.at(60, 2), BACKGROUND)
    check("and not where it was", moved.at(70, 2), BACKGROUND)

    # The curve is an edge like any other: a press on it adds a corner. The
    # curve now runs from (57, 18) to (92, 18) and is at (74.5, 6) halfway.
    on_curve = (74.5, 6)
    in_handle = (74.5, 6.9)  # inside the curve, and within a handle centred on it
    check("no handle on the curve to begin with", moved.at(*in_handle), FILL)
    check("nor beside it", moved.at(66.5, 6), BACKGROUND)
    s.move(*on_curve)
    s.settle()
    check_not("hovering the curve previews the new corner", s.shot().at(*in_handle), FILL)

    # Press and keep going, then Escape: the corner is taken out again.
    s.drag(on_curve, (74.5, -4), release=False)
    check("a corner is being pulled out of the curve", s.shot().at(74.5, 2), FILL)
    s.key("Escape")
    s.xdotool("mouseup", "1")
    park()
    check_true("Escape takes it out again, and leaves the curve as it was", s.shot().canvas() == moved.canvas())

    # A click adds the corner without changing the shape. The curve is two
    # curves now, and the corner has a handle for each.
    s.click(*on_curve)
    added = s.shot()
    check("clicking the curve inserts a selected corner on it", added.at(*in_handle), ACCENT)
    check("the curve keeps its shape below the corner", added.at(74.5, 10), FILL)
    check("and above it", added.at(74.5, 2), BACKGROUND)
    check_not("the corner has a handle on one side", added.at(66.5, 6), BACKGROUND)
    check_not("and on the other", added.at(82.5, 6), BACKGROUND)
    s.key("Delete")
    park()
    check_true("deleting that corner leaves the one curve as it was", s.shot().canvas() == moved.canvas())

    # A handle is not there to delete: its curve needs both.
    s.bells.count()
    s.click(89, 2)
    s.key("Delete")
    park()
    after = s.shot()
    rung = s.bells.count()
    check_true("deleting a curve's handle rings the bell", rung == 1, "it rang %d times" % rung)
    check_true("a notice says why it was not deleted", after.notice() > 100, after.notice())
    check("the handle stays, and stays selected", after.at(89, 2), ACCENT)
    check("and the curve with it", after.at(74.5, 10), FILL)
    s.click(*parked)
    check_true("a click on the canvas clears the notice", s.shot().notice() == 0)

    # A curve that is all that keeps its contour open stays a curve. The
    # counter's lower edge, made a curve and bent up into the counter,
    # encloses something with the line back along it once the counter's
    # apex has been deleted.
    in_lens = (80, 97)  # between the bent edge and where it was
    s.ctrl_click(80, 99)
    s.drag((61 + 38 / 3, 99), (61 + 38 / 3, 85))
    s.click(80, 45)
    s.key("Delete")
    park()
    lens = s.shot()
    check("a curve and the line between its ends are contour enough", lens.at(*in_lens), BACKGROUND)
    check("the rest of the counter has gone with its apex", lens.at(*counter), FILL)
    check_true("which rang no bell", s.bells.count() == 0)
    s.ctrl_click(80, 93.75)
    park()
    after = s.shot()
    rung = s.bells.count()
    check_true("making that curve straight rings the bell", rung == 1, "it rang %d times" % rung)
    check_true("and a notice says why it stays a curve", after.notice() > 100, after.notice())
    check("the curve stays", after.at(*in_lens), BACKGROUND)
    # Nor can the corner whose handle bends it be made plain.
    s.ctrl_click(61, 99)
    park()
    after = s.shot()
    rung = s.bells.count()
    check_true("dropping the handle that keeps a contour open rings the bell", rung == 1, "it rang %d times" % rung)
    check_true("and a notice says why it stays", after.notice() > 100, after.notice())
    check("the handle stays", after.at(*in_lens), BACKGROUND)
    s.click(*parked)

    # All of this was at the light end. The heavy master has the apex's
    # curve too, still straight, with its handles a third of the way in from
    # that master's corners at about (62.3, 18) and (96.6, 18). Halfway
    # between the masters the apex is half as round.
    s.key("End")
    park()
    heavy = s.shot()
    check("heavy: the apex is still straight", heavy.at(77, 10), BACKGROUND)
    check_true("heavy: with its handles on it",
               handle_is_round(heavy, 62.3 + 34.3 / 3, 18) and handle_is_round(heavy, 96.6 - 34.3 / 3, 18))
    s.type_weight("0.5")
    park()
    half = s.shot()
    check("halfway, the apex is half as round", half.at(77, 15), FILL)
    check("halfway, it does not reach as high", half.at(77, 9), BACKGROUND)

    # Ctrl+click on a corner that has curve handles drops them, which leaves
    # a plain corner. Back at the light end, a corner added to the apex's
    # curve has two: its curves then come to a point at it, and keep the
    # handles at their other ends, at (58.5, 10) and (90.5, 10).
    in_left_curve = (63, 12.3)  # under the curve left of the corner, above the line to it
    s.key("Home")
    s.click(*on_curve)

    # The corner's two handles are in line through it, at (66.5, 6) and
    # (82.5, 6), but each moves by itself: dragging one leaves the other,
    # and the curve on the other's side of the corner, where they were.
    def right_of_corner(shot):
        """The canvas from just right of the added corner's handle."""
        skip = (s.screen(77, 0)[0] - s.x) * shot.channels
        return [row[skip:] for row in shot.canvas()]

    park()
    smooth = s.shot()
    s.drag((66.5, 6), (62, 1))
    park()
    one = s.shot()
    check_not("one of a corner's handles goes where it is dragged", one.at(62, 1), BACKGROUND)
    check("and the curve on its side follows, over where the handle was", one.at(66.5, 6), FILL)
    check_not("the corner's other handle stays where it was", one.at(82.5, 6), BACKGROUND)
    check_true("with everything on its side of the corner",
               right_of_corner(one) == right_of_corner(smooth))

    # Dragged well past the outline, that handle takes its curve up with it
    # and the corner kinks: the outline comes down into the corner from the
    # handle's side, and still leaves it level on the other.
    left_of_corner = (71, 4.6)   # above the level of the corner, on the dragged handle's side
    right_of_it = (78, 4.6)      # and on the other handle's side
    check("the outline is level through the corner to begin with", smooth.at(*left_of_corner), BACKGROUND)
    check("on both sides", smooth.at(*right_of_it), BACKGROUND)
    s.drag((62, 1), (55, -10))
    park()
    kinked = s.shot()
    check_not("the handle is well outside the glyph", kinked.at(55, -10), BACKGROUND)
    check("which kinks the corner: the outline rises steeply from it on that side",
          kinked.at(*left_of_corner), FILL)
    check("and still leaves it level on the other", kinked.at(*right_of_it), BACKGROUND)
    check_not("where the corner's other handle has not moved", kinked.at(82.5, 6), BACKGROUND)
    check_true("nor anything else on its side of the corner",
               right_of_corner(kinked) == right_of_corner(smooth))
    s.bells.count()
    s.ctrl_click(*on_curve)
    park()
    plain = s.shot()
    check("Ctrl+click on a corner drops the handle on one side of it", plain.at(66.5, 6), BACKGROUND)
    check("and the one on the other", plain.at(82.5, 6), BACKGROUND)
    check("the corner is still there, and not selected", plain.at(*in_handle), PAPER)
    check_not("the curve before it keeps the handle at its other end", plain.at(58.5, 10), BACKGROUND)
    check_not("and so does the curve after it", plain.at(90.5, 10), BACKGROUND)
    check("the curve before it is still a curve", plain.at(*in_left_curve), FILL)
    check_true("which rang no bell", s.bells.count() == 0)

    # With the handle at its other end dropped too, a curve is a straight
    # edge again.
    s.ctrl_click(*right)
    s.ctrl_click(57, 18)
    park()
    edited = s.shot()
    check("the apex's right corner drops its handle", edited.at(90.5, 10), BACKGROUND)
    check("and its left corner", edited.at(58.5, 10), BACKGROUND)
    check("which leaves straight edges up to the added corner", edited.at(*in_left_curve), BACKGROUND)
    check("under them the apex is still filled", edited.at(74.5, 10), FILL)

    # Curves are saved with the glyph, in both masters, and come back. The
    # counter's is the one left: the apex's edges have no handles at all.
    s.xdotool("key", "ctrl+s")
    s.focus_dialog()
    s.answer_dialog("Return")
    with open(saved) as document:
        masters = [line for line in document if line.startswith(("light=", "heavy="))]
    check_true("the saved masters both have the one curve",
               len(masters) == 2 and all(line.count(" C") == 1 for line in masters), masters)
    s.request_close()
    check_true("the saved glyph closes without asking", s.exited() == 0)
    s.open(saved)
    park()
    check_true("opening it again brings the glyph back exactly", s.shot().canvas() == edited.canvas())


def test_curve_round_trip(s):
    parked = (5, 5)        # a corner of the canvas, away from every handle and edge
    on_apex = (79.5, 18)   # halfway along the edge between the apex's corners
    # Where a curve made of that edge has its handles: a third of the way in
    # from each end.
    first, second = (67 + 25 / 3, 18), (92 - 25 / 3, 18)
    saved = os.path.join(s.tmp, "glyph-A.glyph")

    def park():
        s.move(*parked)
        s.settle()

    def masters():
        return saved_master(saved, "light"), saved_master(saved, "heavy")

    # Make the apex a curve, and nothing else: its handles stay where the
    # editor put them. The heavy master has them too, further apart.
    s.ctrl_click(*on_apex)
    park()
    light = s.shot()
    check_true("the apex has its two handles", handle_is_round(light, *first) and handle_is_round(light, *second))
    s.key("End")
    park()
    heavy = s.shot()
    s.key("Home")

    # Save the glyph, close the window, and open what was saved.
    s.xdotool("key", "ctrl+s")
    check_true("the first save asks for a file", s.focus_dialog() == "Save Glyph")
    s.answer_dialog("Return")
    written = masters()
    check_true("the saved light master has both handles, a third of the way in from each corner",
               len(written[0]) == 13
               and all(abs(a - b) < 1e-9 for a, b in zip(written[0][2] + written[0][3], first + second)),
               written[0][1:5])
    check_true("and the saved heavy master has both, in the same order along its own edge",
               len(written[1]) == 13
               and written[1][1][0] < written[1][2][0] < written[1][3][0] < written[1][4][0]
               and all(abs(point[1] - 18) < 1e-9 for point in written[1][1:5]),
               written[1][1:5])
    s.request_close()
    check_true("the saved glyph closes without asking", s.exited() == 0)
    s.open(saved)
    park()

    # Both handles are where they were, at each end of the slider.
    reopened = s.shot()
    check_true("reopened, the first handle is where it was", handle_is_round(reopened, *first))
    check_true("and so is the second", handle_is_round(reopened, *second))
    check_true("with the rest of the glyph", reopened.canvas() == light.canvas())
    check_true("and nothing to save", s.title() == "glyph-A.glyph \u2014 glyph editor", s.title())
    s.key("End")
    park()
    check_true("heavy: both handles are where they were", s.shot().canvas() == heavy.canvas())
    s.key("Home")

    # They are handles still: each drags by itself, and the other stays.
    s.drag(first, (70, 2))
    park()
    pulled = s.shot()
    check_not("reopened, the first handle goes where it is dragged", pulled.at(70, 2), BACKGROUND)
    check("and the second stays where it was", pulled.at(*second), PAPER)
    check("which bends the apex", pulled.at(72, 14), FILL)

    # Saving what was opened writes both masters as they were read, apart
    # from the handle that was dragged, which is in the light master alone.
    s.xdotool("key", "ctrl+s")
    s.settle()
    again = masters()
    check_true("saved again, the dragged handle is where it was dropped",
               abs(again[0][2][0] - 70) < 1 and abs(again[0][2][1] - 2) < 1, list(again[0][2]))
    check_true("and every other point of both masters is where it was, to the last digit",
               again[0][:2] + again[0][3:] == written[0][:2] + written[0][3:] and again[1] == written[1],
               list(again))


def test_weight(s):
    # Across the left leg at y=140 the edges are at about x=21.5 and 45.8 in
    # the light master, which is the fixture, and 12.5 and 51.3 in the heavy.
    leg_core = (35.5, 140)
    leg_heavy = (16.5, 140)
    # The counter's apex is at y=45 (light) and about 67.4 (heavy).
    apex_heavy = (80, 60)
    counter = (80, 85)

    def check_weight(shot, name):
        heavy = name.startswith("heavy")
        check("%s: the leg is there" % name, shot.at(*leg_core), FILL)
        check("%s: leg thickness" % name, shot.at(*leg_heavy), FILL if heavy else BACKGROUND)
        check("%s: counter apex" % name, shot.at(*apex_heavy), FILL if heavy else BACKGROUND)
        check("%s: the counter is open" % name, shot.at(*counter), BACKGROUND)

    first = s.shot()
    check_weight(first, "light")
    check_true("the slider starts at the light end", s.along(first.knob()) < 0.1, first.knob())
    light_ink = sum(first.preview_ink()[:4])
    check_true("the weight is shown as a number beside the slider", len(set(first.readout())) > 1)

    # With the Masters button down each master has a ghost outline, where
    # the blend is not that master. Across the left leg at y=140 the heavy
    # master's is in the open, left of the leg, until the blend reaches it,
    # and the light master's is on the fill once the blend is well away.
    def heavy_ghost(shot):
        return shot.crossings(140, 8, 15, BACKGROUND)

    def light_ghost(shot):
        return shot.crossings(140, 19, 30, FILL)

    check_true("light: no ghost shows to begin with", heavy_ghost(first) == [])

    # Hold the slider's knob and pull it to either end. The screenshots are
    # taken with the button still down.
    s.slide(0.0)
    s.xdotool("mousedown", "1")
    s.slide(0.5)
    partway = s.shot()
    check_true("the number changes as the slider is dragged", partway.readout() != first.readout())
    check_true("partway: still no ghost", heavy_ghost(partway) == light_ghost(partway) == [])
    check("the counter shrinks as the slider is dragged", partway.at(80, 52), FILL)
    check("partway to heavy it is not yet the heavy counter", partway.at(80, 62), BACKGROUND)
    partway_ink = sum(partway.preview_ink()[:4])
    s.slide(1.1)
    heavy = s.shot()
    check_weight(heavy, "heavy")
    heavy_ink = heavy.preview_ink()
    check_true("the preview string is set in the heavy blend", sum(heavy_ink[:4]) > 1.3 * light_ink,
               "%s, light was %s" % (heavy_ink, light_ink))
    check_true("and keeps to its line", min(heavy_ink[:4]) > 100 and heavy_ink[4] == 0, heavy_ink)
    check_true("the preview thickens as the slider is dragged",
               1.1 * light_ink < partway_ink < 0.9 * sum(heavy_ink[:4]),
               "%s between %s and %s" % (partway_ink, light_ink, sum(heavy_ink[:4])))
    check_true("the number keeps changing to the heavy end",
               heavy.readout() not in (first.readout(), partway.readout()))
    s.slide(-0.1)
    again = s.shot()
    check_weight(again, "light again")
    check_true("the preview is back to the light blend", again.preview() == first.preview())
    check_true("the number is back to the light end's", again.readout() == first.readout())
    s.xdotool("mouseup", "1")

    # The Masters button turns the ghosts on, and the same drag shows them
    # holding still.
    s.toggle_masters()
    shown = s.shot()
    heavy_master = heavy_ghost(shown)
    check_true("the Masters button shows the heavy master's ghost outside the glyph", heavy_master != [])
    check_true("and no outline well left of the apex", shown.crossings(30, 22, 40, BACKGROUND) == [])
    check_true("the button leaves the weight alone", shown.readout() == first.readout())
    s.slide(0.0)
    s.xdotool("mousedown", "1")
    s.slide(0.5)
    shown = s.shot()
    check_true("the heavy master's ghost stays put as the slider is dragged", heavy_ghost(shown) == heavy_master)
    light_master = light_ghost(shown)
    check_true("partway, the light master's ghost shows on the fill", light_master != [])
    s.slide(1.1)
    check_true("heavy: the light master's ghost is where it was", light_ghost(s.shot()) == light_master)
    s.slide(-0.1)
    s.xdotool("mouseup", "1")
    s.toggle_masters()
    check_true("the button hides the ghosts again", heavy_ghost(s.shot()) == [])

    # Shift is the slider's own: held as the knob is picked up, it makes the
    # drag a finer one, and shows no ghosts.
    s.xdotool("keydown", "shift")
    s.slide(0.0)
    s.xdotool("mousedown", "1")
    s.slide(0.5)
    fine = s.shot()
    check_true("with Shift held the same drag moves the slider less far",
               first.knob() + 10 < fine.knob() < partway.knob() - 50,
               "%s, between %s and %s" % (fine.knob(), first.knob(), partway.knob()))
    check_true("and shows no ghost", heavy_ghost(fine) == [])
    s.slide(-0.1)
    s.xdotool("mouseup", "1")
    s.xdotool("keyup", "shift")
    s.key("Home")
    check_true("the slider is back at the light end", s.shot().readout() == first.readout())

    # At the heavy end, pull the heavy master's top-left corner out to the left.
    spread_heavy = (45, 30)
    s.key("End")
    at_end = s.shot()
    check("heavy: left of the apex is empty", at_end.at(*spread_heavy), BACKGROUND)
    check_true("the End key shows the heavy end's number", at_end.readout() == heavy.readout())
    s.drag((62.3, 18), (32.3, 18))
    check("heavy: the corner drags", s.shot().at(*spread_heavy), FILL)
    s.key("Home")
    after = s.shot()
    check_weight(after, "light")
    check("an edit at the heavy end leaves the light master alone", after.at(55, 30), BACKGROUND)
    check_not("light: its corner handle is where it was", after.at(67, 18), BACKGROUND)
    check_true("the Home key shows the light end's number", after.readout() == first.readout())
    check_true("light: the edit does not show with the button up", after.crossings(30, 22, 40, BACKGROUND) == [])

    # With the button down the heavy master's ghost shows the edit. Clicking
    # the button leaves the keyboard with the slider.
    s.toggle_masters()
    check_true("light: the heavy master's ghost shows the edit made at the heavy end",
               s.shot().crossings(30, 22, 40, BACKGROUND) != [])
    s.key("Right")
    check_true("one step of an arrow key changes the number", s.shot().readout() != first.readout())
    s.toggle_masters()
    s.slide(0.5)
    s.xdotool("click", "1")
    s.settle()
    after = s.shot()
    check("halfway, the corner is halfway between the masters", after.at(53, 30), FILL)
    check("halfway, it has not gone all the way", after.at(40, 30), BACKGROUND)

    # At the light end, add a corner to the crossbar's lower edge and pull it
    # down. The heavy master gains the corner too, still on its own edge.
    spike_light = (80, 135)
    gap_heavy = (80, 140)
    s.key("Home")
    s.drag((80, 122), (80, 150))
    check("light: an inserted corner drags out", s.shot().at(*spike_light), FILL)
    s.key("End")
    after = s.shot()
    check("heavy: the same edge is still straight", after.at(*gap_heavy), BACKGROUND)
    check_not("heavy: the inserted corner sits on that edge", after.at(80, 124.5), FILL)
    check("heavy: still filled", after.at(*leg_core), FILL)
    check("heavy: counter still open", after.at(*counter), BACKGROUND)

    # Deleting it at the heavy end takes it out of the light master as well.
    s.click(80, 125.3)
    s.key("Delete")
    s.move(150, 30)
    s.settle()
    check("heavy: the corner is deleted", s.shot().at(80, 124.5), FILL)
    s.key("Home")
    after = s.shot()
    check("light: the corner is deleted there too", after.at(*spike_light), BACKGROUND)
    check("light: still filled", after.at(*leg_core), FILL)
    check("light: counter still open", after.at(*counter), BACKGROUND)


def test_number(s):
    apex = (67, 18)        # the light master's top-left corner
    parked = (150, 30)     # empty canvas

    first = s.shot()
    s.type_weight("0.35")
    typed = s.shot()
    check_true("typing a weight over the number and pressing Enter moves the slider there",
               0.33 < s.along(typed.knob()) < 0.37, s.along(typed.knob()))
    check_true("and the blend with it", typed.canvas() != first.canvas() and typed.preview() != first.preview())
    check_true("which is a change to save", s.title().startswith("• "), s.title())
    s.xdotool("key", "ctrl+s")
    s.focus_dialog()
    s.answer_dialog("Return")
    saved = os.path.join(s.tmp, "glyph-A.glyph")
    check_true("the weight is exactly the one typed", saved_weight(saved) == 0.35, saved_weight(saved))

    # Closing the window and opening the saved glyph brings the typed weight
    # back: the number, the slider and the outline.
    s.request_close()
    check_true("the saved glyph closes without asking", s.exited() == 0)
    s.open(saved)
    s.rest()
    reopened = s.shot()
    check_true("reopening shows the number that was typed", reopened.readout() == typed.readout())
    check_true("with the slider where it was", abs(reopened.knob() - typed.knob()) <= 1,
               "%s, was %s" % (reopened.knob(), typed.knob()))
    check_true("and exactly the same outline", reopened.canvas() == typed.canvas())
    check_true("and preview string", reopened.preview() == typed.preview())
    check_true("and nothing to save", s.title() == "glyph-A.glyph — glyph editor", s.title())

    # Enter hands the keyboard back to the slider.
    s.key("Home")
    check_true("after Enter the keys are the slider's again", s.shot().readout() == first.readout())

    # A number typed and not entered is given up: by Escape, and by a click
    # on the canvas.
    s.type_weight("0.35")
    s.type_weight("0.9", then="Escape")
    escaped = s.shot()
    check_true("Escape leaves the weight alone", escaped.canvas() == typed.canvas())
    check_true("and puts the number back", escaped.readout() == typed.readout())
    s.type_weight("0.9", then=None)
    s.click(*parked)
    s.rest()
    clicked = s.shot()
    check_true("a click on the canvas leaves the weight alone", clicked.canvas() == typed.canvas())
    check_true("and puts the number back", clicked.readout() == typed.readout())

    # While the number is being typed, Backspace is for its digits, not for
    # the selected corner.
    s.click(*apex)
    s.type_weight("0.99", then=None)
    s.key("BackSpace")
    s.key("BackSpace")
    s.xdotool("type", "5")
    s.key("Return")
    s.click(*parked)
    s.rest()
    half = s.shot()
    check_true("Backspace corrects the number being typed", 0.48 < s.along(half.knob()) < 0.52,
               s.along(half.knob()))
    check_not("and leaves the selected corner alone", half.at(*apex), BACKGROUND)
    s.xdotool("key", "ctrl+s")
    s.settle()
    check_true("the corrected weight is the one entered", saved_weight(saved) == 0.5, saved_weight(saved))

    # Text that is not a number is refused, and can be given up.
    s.bells.count()
    s.type_weight("heavy")
    check_true("text that is not a number rings the bell", s.bells.count() == 1)
    s.key("Escape")
    refused = s.shot()
    check_true("and leaves the weight alone", refused.canvas() == half.canvas() and refused.readout() == half.readout())

    # A weight past an end goes to that end.
    s.type_weight("7")
    s.xdotool("key", "ctrl+s")
    s.settle()
    check_true("a weight past the heavy end goes to the heavy end", saved_weight(saved) == 1.0, saved_weight(saved))
    past = s.shot().readout()
    s.key("End")
    check_true("and the number says so", s.shot().readout() == past)

    # A typed weight is kept exactly as typed, even one whose number reads
    # as an end: only the knob is taken to the ends.
    for text in ("0.997", "0.004", "0.994", "0.3449"):
        s.type_weight(text)
        s.xdotool("key", "ctrl+s")
        s.settle()
        check_true("%s is kept as typed" % text, saved_weight(saved) == float(text), saved_weight(saved))


def saved_weight(path):
    with open(path) as saved:
        for line in saved:
            if line.startswith("weight="):
                return float(line.split("=", 1)[1])
    return None


def saved_preview(path):
    """The preview's word in a saved glyph, or None when it has none."""
    with open(path) as saved:
        for line in saved:
            if line.startswith("preview="):
                return line.split("=", 1)[1].rstrip("\n")
    return None


def path_points(data):
    """The points of path data made only of M, L, C and Z, as (x, y) pairs:
    its corners, and after a corner that a curve leaves, the curve's two
    control points."""
    numbers = [float(word.lstrip("MLC")) for word in data.split() if word != "Z"]
    return list(zip(numbers[::2], numbers[1::2]))


def saved_master(path, name):
    """The points of one master in a saved glyph."""
    with open(path) as saved:
        for line in saved:
            if line.startswith(name + "="):
                return path_points(line.split("=", 1)[1])
    return None


def test_save(s):
    parked = (5, 5)  # a corner of the canvas, away from every handle and edge
    saved = os.path.join(s.tmp, "glyph-A.glyph")

    def files():
        return sorted(name for name in os.listdir(s.tmp) if not name.endswith(".png"))

    def rest():
        """Leaves the window as a fresh one would be: nothing selected or hovered."""
        s.click(*parked)

    def reopen():
        s.quit()
        s.open(saved)
        s.move(*parked)
        s.settle()

    check_true("a glyph started from an SVG has no file yet",
               s.title() == "Untitled, from glyph-A.svg — glyph editor", s.title())
    light_readout = s.shot().readout()

    # Change both masters and their points, away from either end of the slider.
    s.slide(0.0)
    s.xdotool("mousedown", "1")
    s.slide(0.6)
    s.xdotool("mouseup", "1")
    s.drag((64, 18), (40, 30))       # the top-left corner
    s.drag((80, 124.1), (80, 145))   # a new corner on the crossbar's lower edge
    s.click(118, 160)                # the right foot's inner corner
    s.key("BackSpace")
    rest()
    time.sleep(0.6)
    before = s.shot()
    check_not("the glyph was edited", before.at(50, 40), BACKGROUND)
    check_true("the title marks unsaved changes",
               s.title() == "• Untitled, from glyph-A.svg — glyph editor", s.title())
    check_true("nothing is written until asked", files() == ["glyph-A.svg"], files())

    # The first Ctrl+S asks where, offering a name beside the SVG.
    s.xdotool("key", "ctrl+s")
    check_true("the first save asks for a file", s.focus_dialog() == "Save Glyph")
    s.answer_dialog("Return")
    check_true("Ctrl+S writes one file", files() == ["glyph-A.glyph", "glyph-A.svg"], files())
    check_true("the title names the saved file", s.title() == "glyph-A.glyph — glyph editor", s.title())
    with open(s.svg, "rb") as copy, open(os.path.join(FIXTURES, "glyph-A.svg"), "rb") as fixture:
        check_true("the SVG is not written to", copy.read() == fixture.read())
    with open(saved) as document:
        keys = sorted(line.split("=")[0] for line in document if "=" in line)
    check_true("the file holds both masters and the slider position",
               keys == ["fill-rule", "heavy", "light", "viewbox", "weight"], keys)

    # Opening that file brings everything back.
    reopen()
    after = s.shot()
    check_true("reopening restores the blended glyph exactly", after.canvas() == before.canvas())
    check_true("and the preview string", after.preview() == before.preview())
    check_true("reopening restores the slider position", abs(after.knob() - before.knob()) <= 1,
               "%s, was %s" % (after.knob(), before.knob()))
    check_true("the restored slider is where it was put", 0.5 < s.along(after.knob()) < 0.75,
               after.knob())
    check_true("reopening restores the number beside the slider",
               after.readout() == before.readout() != light_readout)
    check_true("a reopened glyph has nothing to save", s.title() == "glyph-A.glyph — glyph editor", s.title())

    # The preview strip of a reopened glyph still follows the slider. The
    # knob is held from where it was restored, out to each end.
    reopened_ink = sum(after.preview_ink()[:4])
    s.slide(s.along(after.knob()))
    s.xdotool("mousedown", "1")
    s.slide(1.1)
    dragged_heavy = s.shot()
    s.slide(-0.1)
    dragged_light = s.shot()
    s.xdotool("mouseup", "1")
    heavy_ink = sum(dragged_heavy.preview_ink()[:4])
    light_ink = sum(dragged_light.preview_ink()[:4])
    check_true("reopened: the preview thickens as the slider is dragged towards heavy",
               heavy_ink > 1.05 * reopened_ink, "%s, was %s" % (heavy_ink, reopened_ink))
    check_true("reopened: and thins as it is dragged towards light",
               light_ink < 0.9 * reopened_ink, "%s, was %s" % (light_ink, reopened_ink))

    # Both masters came back, not just the blend: each end shows what the
    # edits left there.
    s.key("Home")
    light = s.shot()
    s.key("End")
    heavy = s.shot()
    check_not("light: the dragged corner moved it", light.at(50, 40), BACKGROUND)
    check_not("heavy: the dragged corner moved it", heavy.at(50, 40), BACKGROUND)
    check_true("the masters still differ", light.canvas() != heavy.canvas())
    check_true("reopened: dragging the slider to an end previews that master",
               dragged_light.preview() == light.preview() and dragged_heavy.preview() == heavy.preview())
    check_true("moving the slider is a change to save", s.title().startswith("• "), s.title())

    # From now on Ctrl+S writes the same file without asking.
    check_true("the slider position on disk is the old one", 0.5 < saved_weight(saved) < 0.75,
               saved_weight(saved))
    s.xdotool("key", "ctrl+s")
    s.settle()
    check_true("saving again does not ask", s.dialogs() == [], s.dialogs())
    check_true("saving again updates the file", saved_weight(saved) == 1.0, saved_weight(saved))
    check_true("saving clears the mark", s.title() == "glyph-A.glyph — glyph editor", s.title())
    check_true("there is still one file", files() == ["glyph-A.glyph", "glyph-A.svg"], files())

    # Changes that were not saved do not come back.
    s.key("Home")
    s.drag((14, 160), (5, 120))
    time.sleep(0.6)
    reopen()
    after = s.shot()
    check_true("unsaved changes are not kept", after.canvas() == heavy.canvas())
    check_true("the slider is where it was last saved", s.along(after.knob()) > 0.9, after.knob())

    # Closing with unsaved changes asks first. Escape keeps the window.
    s.key("Home")
    s.request_close()
    check_true("closing with unsaved changes asks", len(s.dialogs()) == 1, s.dialogs())
    s.focus_dialog()
    s.answer_dialog("Escape")
    check_true("cancelling keeps the editor open", s.exited(0.5) is None and s.dialogs() == [])
    check_true("and keeps the changes unsaved", s.title().startswith("• ") and saved_weight(saved) == 1.0)

    # Saving from that question writes the file and closes.
    s.request_close()
    s.focus_dialog()
    s.answer_dialog("Return")
    check_true("choosing Save closes the editor", s.exited() == 0)
    check_true("after saving", saved_weight(saved) == 0.0, saved_weight(saved))
    reopen()
    after = s.shot()
    check_true("what was saved on the way out comes back", after.canvas() == light.canvas())
    check_true("with the slider at the light end", s.along(after.knob()) < 0.1, after.knob())

    # Closing without saving leaves the file as it was.
    s.key("End")
    s.request_close()
    s.focus_dialog()
    s.answer_dialog("alt+w")
    check_true("choosing Close without Saving closes the editor", s.exited() == 0)
    check_true("and leaves the file alone", saved_weight(saved) == 0.0, saved_weight(saved))

    # With nothing to save, closing just closes.
    reopen()
    s.request_close()
    check_true("closing an unchanged glyph does not ask", s.exited() == 0)

    # A file that is neither an SVG nor a saved glyph is refused.
    broken = os.path.join(s.tmp, "broken.glyph")
    with open(broken, "w") as document:
        document.write("[glyph]\nviewbox=0 0 160 180\nfill-rule=evenodd\nweight=0.5\nlight=M0 0 L4 0 L4 4 Z\n")
    refused = subprocess.run([EDITOR, broken], env=s.env, capture_output=True, text=True, timeout=20)
    check_true("an unusable file is refused", refused.returncode == 1, refused.returncode)
    check_true("the refusal names the file", "broken.glyph" in refused.stderr, refused.stderr)


def test_heavy_only(s):
    parked = (5, 5)          # a corner of the canvas, away from every handle and edge
    spread_heavy = (45, 30)  # left of the heavy master's apex until its corner is pulled out
    saved = os.path.join(s.tmp, "glyph-A.glyph")

    def park():
        s.move(*parked)
        s.settle()

    park()
    light = s.shot()

    # Take the knob to the heavy end and pull the heavy master's top-left
    # corner out to the left. Nothing else is edited.
    s.slide(0.0)
    s.xdotool("mousedown", "1")
    s.slide(1.1)
    s.xdotool("mouseup", "1")
    park()
    untouched = s.shot()
    check("heavy: left of the apex is empty", untouched.at(*spread_heavy), BACKGROUND)
    s.drag((62.3, 18), (32.3, 18))
    s.click(*parked)
    time.sleep(0.6)
    edited = s.shot()
    check("heavy: the corner is pulled out", edited.at(*spread_heavy), FILL)
    check_true("which is a change to save", s.title().startswith("• "), s.title())

    # Save, and close the window.
    s.xdotool("key", "ctrl+s")
    check_true("the first save asks for a file", s.focus_dialog() == "Save Glyph")
    s.answer_dialog("Return")
    s.request_close()
    check_true("the saved glyph closes without asking", s.exited() == 0)

    # On disk the light master is still the SVG's outline, to the last digit,
    # and the heavy master has the corner where it was dropped.
    with open(s.svg) as svg:
        outline = path_points(svg.read().split(' d="')[1].split('"')[0])
    check_true("the slider is saved at the heavy end", saved_weight(saved) == 1.0, saved_weight(saved))
    check_true("the saved light master is the SVG's outline exactly",
               saved_master(saved, "light") == outline, saved_master(saved, "light"))
    corner = saved_master(saved, "heavy")[1]
    check_true("the saved heavy master has the corner where it was dropped",
               abs(corner[0] - 32.3) < 1 and abs(corner[1] - 18) < 1, corner)

    # Opening the saved glyph shows the heavy end, with the edit.
    s.open(saved)
    park()
    reopened = s.shot()
    check_true("reopening shows the edited heavy master exactly", reopened.canvas() == edited.canvas())
    check_true("and not the heavy master as it was derived", reopened.canvas() != untouched.canvas())
    check_true("with the same preview string", reopened.preview() == edited.preview())
    check_true("the slider is at the heavy end", s.along(reopened.knob()) > 0.9, reopened.knob())
    check_true("and the number is the heavy end's", reopened.readout() == edited.readout())
    check_true("with nothing to save", s.title() == "glyph-A.glyph — glyph editor", s.title())

    # The edit is on the heavy end only: the light end is as the SVG gave it.
    s.key("Home")
    check_true("reopened: the light master is untouched", s.shot().canvas() == light.canvas())
    s.key("End")
    check_true("reopened: the edit is still there back at the heavy end", s.shot().canvas() == edited.canvas())


def test_end_weights(s):
    saved = os.path.join(s.tmp, "glyph-A.glyph")
    track = s.track_right - s.track_left

    def save():
        s.xdotool("key", "ctrl+s")
        if not os.path.exists(saved):
            s.focus_dialog()
            s.answer_dialog("Return")
            s.xdotool("windowfocus", "--sync", s.window)
        s.settle()

    def leave_knob(fraction):
        """Drags the knob from the light end to a fraction of the way along
        the track, lets go there, and returns the weight that is then saved."""
        s.key("Home")
        s.slide(0.0)
        s.xdotool("mousedown", "1")
        s.slide(fraction)
        s.xdotool("mouseup", "1")
        s.settle()
        save()
        return saved_weight(saved)

    def approach(end):
        """Leaves the knob a pixel nearer an end of the track each time, 0 or
        1, from several pixels short of it, until the weight is that end's.
        Returns how far from the end each weight saved on the way was."""
        inward = 1 if end == 0 else -1
        short = []
        for pixels in range(6, -8, -1):
            short.append(abs(end - leave_knob(end + inward * pixels / track)))
            if short[-1] == 0:
                break
        return short

    def check_approach(name, short):
        # Short of the end each pixel is its own weight, a fraction of a
        # hundredth from the last. The pixels within half a hundredth of the
        # end, where the number would read as the end, are the end itself.
        steps = [a - b for a, b in zip(short, short[1:-1])]
        check_true("%s: each pixel short of the end has its own weight" % name,
                   len(steps) >= 2 and 0 < min(steps) and max(steps) < 0.005
                   and max(steps) - min(steps) < 1e-9, short)
        check_true("%s: none of them one that would read as the end" % name,
                   all(distance >= 0.005 for distance in short[:-1]), short)
        check_true("%s: and the next pixel, which would, is the end exactly" % name,
                   short[-1] == 0 and len(steps) >= 2 and short[-2] - max(steps) < 0.005, short)

    save()
    with open(s.svg) as svg:
        outline = path_points(svg.read().split(' d="')[1].split('"')[0])
    derived = saved_master(saved, "heavy")

    # A knob left a pixel short of the heavy end, where the number reads
    # 1.00, is at the heavy end, and a corner dragged there leaves the light
    # master exactly as it was.
    check_approach("heavy", approach(1))
    s.drag((62.3, 18), (32.3, 18))
    save()
    edited = saved_master(saved, "heavy")
    check_true("heavy: a corner dragged there moves in the heavy master", abs(edited[1][0] - 32.3) < 1, edited[1])
    check_true("heavy: and nothing else in it does", edited[:1] + edited[2:] == derived[:1] + derived[2:], edited)
    check_true("heavy: and the light master does not move at all",
               saved_master(saved, "light") == outline, saved_master(saved, "light"))

    # The same at the light end, for the heavy master.
    check_approach("light", approach(0))
    s.drag((67, 18), (47, 18))
    save()
    light = saved_master(saved, "light")
    check_true("light: a corner dragged there moves in the light master", abs(light[1][0] - 47) < 1, light[1])
    check_true("light: and the heavy master does not move at all",
               saved_master(saved, "heavy") == edited, saved_master(saved, "heavy"))

    # Only the knob does this. A glyph saved a little short of the heavy end
    # opens with the weight it was saved with, however its number reads, and
    # is at the heavy end once its knob is dragged there.
    for weight in (0.9975, 0.9925):
        s.quit()
        with open(saved) as document:
            lines = ["weight=%r\n" % weight if line.startswith("weight=") else line for line in document]
        with open(saved, "w") as document:
            document.writelines(lines)
        s.open(saved)
        check_true("opening a glyph saved at %s leaves nothing to save" % weight,
                   s.title() == "glyph-A.glyph — glyph editor", s.title())
        save()
        check_true("it has the weight it was saved with", saved_weight(saved) == weight, saved_weight(saved))
        s.slide(s.along(s.shot().knob()))
        s.xdotool("mousedown", "1")
        s.slide(1.1)
        s.xdotool("mouseup", "1")
        s.settle()
        save()
        check_true("and its knob dragged to the heavy end is exactly there", saved_weight(saved) == 1.0,
                   saved_weight(saved))
    s.drag((96.6, 18), (126.6, 18))
    save()
    check_true("reopened: a corner dragged there moves in the heavy master",
               abs(saved_master(saved, "heavy")[2][0] - 126.6) < 1, saved_master(saved, "heavy")[2])
    check_true("reopened: and the light master does not move at all",
               saved_master(saved, "light") == light, saved_master(saved, "light"))


def test_preview_text(s):
    apex = (67, 18)            # the top-left corner
    under_apex = (64, 40)      # in the left leg, under it

    def widths(runs):
        return [last - first + 1 for first, last in runs]

    def gaps(runs):
        return [b[0] - a[1] - 1 for a, b in zip(runs, runs[1:])]

    first = s.shot()
    four = first.preview_runs()
    check_true("with nothing typed the strip sets the A four times", len(four) == 4, four)

    # A corner is selected throughout, for Delete to remove if the keys typed
    # into the text were taken to be about the canvas.
    s.click(*apex)
    s.rest()
    selected = s.shot()
    s.type_preview("HELLO")
    typed = s.shot()
    runs = typed.preview_runs()
    check_true("typing a word sets the A once for each of its letters", len(runs) == 5, runs)
    check_true("each as wide as before, and as far apart",
               all(abs(w - widths(four)[0]) <= 1 for w in widths(runs))
               and all(abs(g - gaps(four)[0]) <= 1 for g in gaps(runs)),
               [widths(runs), gaps(runs), widths(four), gaps(four)])
    check_true("centred", len(runs) == 5 and abs((runs[0][0] + runs[-1][1]) / 2 - s.width / 2) <= 2, runs)
    check_true("the word is saved with the glyph, so typing one is a change to save",
               s.title() == "\u2022 Untitled, from glyph-A.svg \u2014 glyph editor", s.title())
    check_true("and the canvas is as it was", typed.canvas() == selected.canvas())

    s.type_preview("S")
    longer = s.shot().preview_runs()
    check_true("the strip follows each letter typed", len(longer) == 6, longer)
    s.type_preview("", then="BackSpace")
    shorter = s.shot()
    check_true("Backspace in the text takes back a letter", shorter.preview() == typed.preview())
    check_true("and leaves the selected corner alone", shorter.canvas() == selected.canvas())

    # Enter hands the keyboard back to the slider, and the word stays to be
    # looked at as the weight changes.
    s.type_preview("", then="Return")
    s.key("End")
    heavy = s.shot()
    heavy_runs = heavy.preview_runs()
    check_true("Enter in the text hands the keyboard back to the slider",
               s.along(heavy.knob()) > 0.98, s.along(heavy.knob()))
    check_true("the word is set in the heavy blend, with less space between its letters",
               sum(widths(heavy_runs)) > sum(widths(runs)) + 10
               and heavy_runs[0][0] < runs[0][0] and heavy_runs[-1][1] > runs[-1][1],
               [heavy_runs, runs])
    s.key("Home")
    check_true("and back in the light blend as it was", s.shot().preview() == typed.preview())

    # The word follows a corner while it is dragged, with the button down.
    s.drag(apex, (67, 2), release=False)
    during = s.shot()
    check_true("the word follows a corner while it is being dragged",
               during.preview() != typed.preview() and len(during.preview_runs()) == 5,
               during.preview_runs())
    s.key("Escape")
    s.xdotool("mouseup", "1")
    s.rest()
    check_true("Escape puts the corner back, in the word too", s.shot().preview() == typed.preview())

    # A click on the canvas ends the typing: Delete is about corners again.
    # A space in the text leaves a gap between the words.
    s.type_preview(" ON")
    s.click(*apex)
    s.key("Delete")
    s.rest()
    deleted = s.shot()
    runs = deleted.preview_runs()
    between = gaps(runs)
    check("after a click on the canvas Delete removes the corner", deleted.at(*under_apex), BACKGROUND)
    check_true("and the text is all still there, with the corner gone from each A",
               len(runs) == 7 and deleted.preview() != typed.preview(), runs)
    check_true("with a gap where the space was typed",
               len(between) == 6 and between[4] >= 2 * max(between[:4] + between[5:]), between)

    # Emptying the box leaves the last word typed in the strip, until there
    # is a new one.
    def clear(*keys):
        s.xdotool("mousemove", str(s.text_x), str(s.text_y))
        s.xdotool("click", "1")
        for key in keys:
            s.xdotool("key", key)
        s.rest()

    clear("ctrl+a", "BackSpace")
    check_true("with the box emptied the last word typed stays in the strip",
               s.shot().preview() == deleted.preview())
    s.type_preview(" ")
    check_true("and stays through a space, which has nothing to set", s.shot().preview() == deleted.preview())
    clear("ctrl+a", "BackSpace")

    # A line too long to fit across the strip at full size is set smaller.
    s.type_preview("HAMBURGEFONTS")
    long_word = s.shot()
    runs = long_word.preview_runs()
    check_true("a new word takes the old one's place", len(runs) == 13, runs)
    check_true("one too long for the strip is set smaller, so that all of it shows",
               max(widths(runs)) < min(widths(four))
               and runs[0][0] >= PREVIEW_MARGIN and runs[-1][1] < s.width - PREVIEW_MARGIN,
               [runs, widths(four)])
    check_true("still centred", abs((runs[0][0] + runs[-1][1]) / 2 - s.width / 2) <= 2, runs)

    # Taking the word back a letter at a time shows each letter go, and at
    # the last one the whole word is back.
    clear("BackSpace")
    check_true("Backspace still takes a letter out of the strip", len(s.shot().preview_runs()) == 12,
               s.shot().preview_runs())
    s.xdotool("key", "--repeat", "12", "--delay", "30", "BackSpace")
    s.settle()
    check_true("and with every letter taken back the whole word stays in the strip",
               s.shot().preview() == long_word.preview())
    s.type_preview("ON")
    check_true("until the next one is typed", len(s.shot().preview_runs()) == 2, s.shot().preview_runs())

    # The word is saved with the glyph, and is back when it is opened again:
    # in the strip, and in the box to be typed over or added to.
    s.type_preview(" A")
    before = s.shot()
    s.xdotool("key", "ctrl+s")
    s.focus_dialog()
    s.answer_dialog("Return")
    saved = os.path.join(s.tmp, "glyph-A.glyph")
    check_true("Ctrl+S writes the word in the strip to the glyph's file", saved_preview(saved) == "ON A",
               saved_preview(saved))
    check_true("leaving nothing to save", s.title() == "glyph-A.glyph \u2014 glyph editor", s.title())
    s.request_close()
    check_true("the saved glyph closes without asking", s.exited() == 0)
    s.open(saved)
    s.rest()
    reopened = s.shot()
    check_true("opening the glyph again brings the word back to the strip",
               len(reopened.preview_runs()) == 3 and reopened.preview() == before.preview(),
               reopened.preview_runs())
    check_true("with nothing to save", s.title() == "glyph-A.glyph \u2014 glyph editor", s.title())
    s.type_preview("S")
    check_true("the word is back in the box too, to be added to", len(s.shot().preview_runs()) == 4,
               s.shot().preview_runs())
    check_true("which is a change to save", s.title().startswith("\u2022 "), s.title())

    # A word taken out of the box stays in the strip, and is the one saved.
    clear("ctrl+a", "BackSpace")
    s.xdotool("key", "ctrl+s")
    s.settle()
    check_true("a word cleared from the box is still the one saved", saved_preview(saved) == "ON AS",
               saved_preview(saved))


def exported(path):
    """An exported SVG's view box, as four numbers, and the points of each of
    its paths in turn."""
    root = ElementTree.parse(path).getroot()
    paths = [path_points(path.get("d")) for path in root.iter("{http://www.w3.org/2000/svg}path")]
    return [float(number) for number in root.get("viewBox").split()], paths


def moved_along(points, dx):
    return [(x + dx, y) for x, y in points]


def close_to(points, expected, slack=1e-6):
    return len(points) == len(expected) and all(
        abs(a - b) <= slack for point, other in zip(points, expected) for a, b in zip(point, other)
    )


def test_export(s):
    parked = (5, 5)  # a corner of the canvas, away from every handle and edge
    saved = os.path.join(s.tmp, "glyph-A.glyph")
    space = VIEW_W / 3  # what a space in the preview's text moves along by

    def files():
        return sorted(name for name in os.listdir(s.tmp) if not name.endswith(".png"))

    def contents():
        found = {}
        for name in files():
            with open(os.path.join(s.tmp, name), "rb") as file:
                found[name] = file.read()
        return found

    def type_name(chooser, name):
        """Types a name over whatever the chooser has for one."""
        s.xdotool("windowfocus", "--sync", chooser)
        s.xdotool("key", "ctrl+a")
        s.xdotool("type", "--delay", "20", name)

    def export(ask, name=None):
        """Asks for an export, takes the name the editor offers or types
        another over it, and returns the names of the files that it wrote."""
        before = files()
        ask()
        check_true("an export asks for a file", s.focus_dialog() == "Export SVG")
        if name:
            type_name(s.dialogs()[0], name)
        s.answer_dialog("Return")
        return [name for name in files() if name not in before]

    def asked(chooser):
        """The dialog that comes up over the chooser once a name has been
        accepted in it, or None when there is none."""
        deadline = time.time() + 10
        while len(s.dialogs()) < 2 and time.time() < deadline:
            time.sleep(0.05)
        over = [window for window in s.dialogs() if window != chooser]
        return over[0] if len(over) == 1 else None

    def answer(over, chooser, key):
        """Presses a key in the dialog over the chooser and waits for it to
        go, leaving the chooser or nothing."""
        s.xdotool("windowfocus", "--sync", over)
        s.xdotool("key", key)
        deadline = time.time() + 10
        while over in s.dialogs() and time.time() < deadline:
            time.sleep(0.05)
        s.settle()

    def click_export():
        """Clicks the Export button, at the end of the row the preview's
        text is typed in."""
        s.xdotool("mousemove", str(s.x + s.width - 60), str(s.text_y))
        s.xdotool("click", "1")

    # A glyph just opened: the strip sets it four times at the light master.
    _, (fixture,) = exported(s.svg)
    wrote = export(lambda: s.xdotool("key", "ctrl+e"))
    check_true("Ctrl+E writes one SVG, named for the glyph and its weight", wrote == ["glyph-A-0.00.svg"], wrote)
    view_box, letters = exported(os.path.join(s.tmp, "glyph-A-0.00.svg"))
    check_true("its view box is the line's: four glyphs wide", view_box == [0, 0, 4 * VIEW_W, VIEW_H], view_box)
    check_true("it has a path for each letter in the strip", len(letters) == 4, len(letters))
    check_true("each is the light master, moved along the line",
               all(letter == moved_along(fixture, k * VIEW_W) for k, letter in enumerate(letters)), letters)
    check_true("an export is neither a change nor a save",
               s.title() == "Untitled, from glyph-A.svg — glyph editor", s.title())
    with open(s.svg, "rb") as copy, open(os.path.join(FIXTURES, "glyph-A.svg"), "rb") as fixture_file:
        check_true("the SVG the glyph was started from is not written to", copy.read() == fixture_file.read())

    # A weight in between, an edit there, and a word with a space in it.
    s.slide(0.0)
    s.xdotool("mousedown", "1")
    s.slide(0.6)
    s.xdotool("mouseup", "1")
    s.drag((64, 18), (40, 30))  # the top-left corner
    s.type_preview("TO A", "Return")
    s.click(*parked)

    wrote = export(click_export)
    check_true("the Export button writes one more SVG", len(wrote) == 1 and wrote[0].endswith(".svg"), wrote)
    check_true("the changes are still to be saved",
               s.title() == "• Untitled, from glyph-A.svg — glyph editor", s.title())
    check_true("and the glyph is not saved by it", "glyph-A.glyph" not in files(), files())

    # The saved glyph says what was on screen: the masters and the weight.
    s.xdotool("key", "ctrl+s")
    check_true("the first save asks for a file", s.focus_dialog() == "Save Glyph")
    s.answer_dialog("Return")
    weight = saved_weight(saved)
    light, heavy = saved_master(saved, "light"), saved_master(saved, "heavy")

    def blend(t):
        return [((1 - t) * lx + t * hx, (1 - t) * ly + t * hy) for (lx, ly), (hx, hy) in zip(light, heavy)]

    check_true("the slider was left in between the masters", 0.5 < weight < 0.7, weight)
    check_true("the export is named for the weight on screen", wrote == ["glyph-A-%.2f.svg" % weight], wrote)
    view_box, letters = exported(os.path.join(s.tmp, wrote[0]))
    check_true("it has a path for each letter of the word", len(letters) == 3, len(letters))
    check_true("the first is the blend at that weight", close_to(letters[0], blend(weight)), letters[0])
    check_true("which is neither master",
               not close_to(letters[0], light, 0.5) and not close_to(letters[0], heavy, 0.5))
    check_true("with the corner where it was dragged to", close_to(letters[0][1:2], [(40, 30)], 1.5), letters[0][1])
    check_true("the second letter is a glyph's width along",
               close_to(letters[1], moved_along(blend(weight), VIEW_W)), letters[1])
    check_true("and the third a space further than that",
               close_to(letters[2], moved_along(blend(weight), 2 * VIEW_W + space)), letters[2])
    check_true("the view box is as wide as the word",
               close_to([tuple(view_box)], [(0, 0, 3 * VIEW_W + space, VIEW_H)]), view_box)
    first_export = wrote[0]

    # What is handed on is the letters' outlines and nothing else: nothing
    # of the word, the weight or the masters they were made from.
    with open(os.path.join(s.tmp, first_export)) as export_file:
        text = export_file.read()
    root = ElementTree.fromstring(text)
    svg = "{http://www.w3.org/2000/svg}"
    check_true("the export is an SVG of paths and nothing else",
               root.tag == svg + "svg" and [element.tag for element in root.iter()] == [svg + "svg"] + [svg + "path"] * 3
               and sorted(root.attrib) == ["height", "viewBox", "width"]
               and all(sorted(path.attrib) == ["d", "fill-rule"] for path in root)
               and "".join(root.itertext()).strip() == "" and "<!" not in text and "<?" not in text, text)
    with open(saved) as document:
        kept = dict(line.rstrip("\n").split("=", 1) for line in document if "=" in line)
    check_true("it says nothing of the word, the weight or the masters",
               not any(kept[key] in text for key in ("preview", "weight", "light", "heavy")), text)

    # The SVG the glyph was started from is not for exporting onto, whether
    # its name is typed whole or left for .svg to be added: the chooser says
    # so and stays up for another name.
    before = contents()
    s.xdotool("key", "ctrl+e")
    s.focus_dialog()
    chooser = s.dialogs()[0]
    for name in ("glyph-A.svg", "glyph-A"):
        type_name(chooser, name)
        s.xdotool("key", "Return")
        refusal = asked(chooser)
        check_true("an export named %s is refused with a message" % name, refusal is not None, s.dialogs())
        if refusal:
            # Return, which would go ahead if this were the question whether
            # to replace the file.
            answer(refusal, chooser, "Return")
        check_true("the chooser stays up for another name", s.dialogs() == [chooser], s.dialogs())
        check_true("and nothing is written", contents() == before, files())

    # A name that ends as the saved glyph's does is a name like any other.
    type_name(chooser, "glyph-A.glyph")
    s.answer_dialog("Return")
    wrote = [name for name in files() if name not in before]
    check_true("an export's name always ends in .svg", wrote == ["glyph-A.glyph.svg"], wrote)
    check_true("the saved glyph is not written by an export",
               contents()["glyph-A.glyph"] == before["glyph-A.glyph"])
    check_true("the glyph is still saved", s.title() == "glyph-A.glyph — glyph editor", s.title())

    # Backing out of the chooser exports nothing.
    before = contents()
    s.xdotool("key", "ctrl+e")
    s.focus_dialog()
    s.answer_dialog("Escape")
    check_true("backing out of the chooser exports nothing", s.dialogs() == [] and contents() == before, files())

    # A saved glyph's exports are named for its file, and follow the slider.
    s.type_weight("0.25")
    wrote = export(lambda: s.xdotool("key", "ctrl+e"))
    check_true("an export of a saved glyph is named for it and its weight", wrote == ["glyph-A-0.25.svg"], wrote)
    _, letters = exported(os.path.join(s.tmp, "glyph-A-0.25.svg"))
    check_true("and is the blend at the weight typed",
               len(letters) == 3 and close_to(letters[0], blend(0.25)), letters[:1])
    check_true("the weight typed is still to be saved", s.title() == "• glyph-A.glyph — glyph editor", s.title())

    # The name offered is only offered: another typed over it is the one the
    # export takes, with .svg added if it was left off.
    before = contents()
    wrote = export(lambda: s.xdotool("key", "ctrl+e"), "quarter")
    check_true("a name typed over the one offered is the name the export takes", wrote == ["quarter.svg"], wrote)
    check_true("which is the same export under another name",
               contents()["quarter.svg"] == before["glyph-A-0.25.svg"])
    # The next export is offered the weight's name again, not the one typed.
    before = contents()
    s.xdotool("key", "ctrl+e")
    s.focus_dialog()
    chooser = s.dialogs()[0]
    s.xdotool("key", "Return")
    question = asked(chooser)
    check_true("the next export is offered the weight's name again, and asks before replacing that file",
               question is not None, s.dialogs())
    answer(question, chooser, "Return")
    deadline = time.time() + 10
    while s.dialogs() and time.time() < deadline:
        time.sleep(0.05)
    check_true("which it then writes, and no other", s.dialogs() == [] and contents() == before, files())

    # An export is an SVG like any other to the editor too: opened, its
    # first letter is the outline a new glyph starts from.
    s.quit()
    s.open(os.path.join(s.tmp, first_export))
    check_true("an export opens as a new glyph",
               s.title() == "Untitled, from %s — glyph editor" % first_export, s.title())
    check_true("which starts at the light end", s.along(s.shot().knob()) < 0.02)
    os.remove(os.path.join(s.tmp, "glyph-A-0.00.svg"))
    wrote = export(lambda: s.xdotool("key", "ctrl+e"))
    check_true("the weight in its name makes way for the weight on screen", wrote == ["glyph-A-0.00.svg"], wrote)

    # A saved glyph can be kept under a name that ends in .svg, and that
    # file is not for exporting onto either.
    kept = os.path.join(s.tmp, "kept.svg")
    shutil.copy(saved, kept)
    s.quit()
    s.open(kept)
    check_true("a saved glyph opens as itself under any name", s.title() == "kept.svg — glyph editor", s.title())
    before = contents()
    s.xdotool("key", "ctrl+e")
    s.focus_dialog()
    chooser = s.dialogs()[0]
    type_name(chooser, "kept")
    s.xdotool("key", "Return")
    refusal = asked(chooser)
    check_true("an export onto the saved glyph is refused with a message", refusal is not None, s.dialogs())
    if refusal:
        answer(refusal, chooser, "Return")
    check_true("the chooser stays up for another name", s.dialogs() == [chooser], s.dialogs())
    s.xdotool("windowfocus", "--sync", chooser)
    s.answer_dialog("Escape")
    check_true("and the saved glyph is as it was", contents() == before, files())


def main():
    if not os.path.exists(EDITOR):
        sys.exit("build/glyph-editor is missing; run `make` first")
    fixtures = sorted(os.listdir(FIXTURES))
    scenarios = (test_drag, test_insert, test_delete, test_curve, test_curve_round_trip, test_weight,
                 test_number, test_save, test_heavy_only, test_end_weights, test_preview_text, test_export)
    # Naming scenarios on the command line runs just those.
    for scenario in [s for s in scenarios if s.__name__ in sys.argv[1:]] or scenarios:
        print("# %s" % scenario.__name__, flush=True)
        with tempfile.TemporaryDirectory() as tmp:
            session = Session(tmp, scenario.__name__)
            try:
                scenario(session)
            finally:
                session.close()
    check_true("the tests left fixtures/ alone", sorted(os.listdir(FIXTURES)) == fixtures)
    if failures:
        sys.exit("%d check(s) failed" % len(failures))
    print("all interaction checks passed")


if __name__ == "__main__":
    main()
