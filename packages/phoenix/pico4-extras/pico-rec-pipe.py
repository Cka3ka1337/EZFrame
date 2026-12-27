#!/usr/bin/env python3
# SPDX-License-Identifier: Unlicense
# Вместо gst-launch в pico-record: конвейер из аргументов + настоящий опорный кадр (IDR) каждые 2 с. Venus в HEVC сам ставит I-кадры типа TRAIL, с них не перемотать
import signal, sys
import gi

gi.require_version("Gst", "1.0")
gi.require_version("GstVideo", "1.0")
from gi.repository import GLib, Gst, GstVideo

Gst.init(None)
p = Gst.parse_launchv(sys.argv[1:])
loop = GLib.MainLoop()
code = 0


def on(bus, m):
    global code
    if m.type == Gst.MessageType.ERROR:
        e, d = m.parse_error()
        print("ошибка:", e.message, d, file=sys.stderr, flush=True)
        code = 1
        loop.quit()
    elif m.type == Gst.MessageType.EOS:
        loop.quit()


b = p.get_bus()
b.add_signal_watch()
b.connect("message", on)
enc = p.get_by_name("enc")


def key():
    if enc:
        enc.get_static_pad("src").send_event(
            GstVideo.video_event_new_upstream_force_key_unit(Gst.CLOCK_TIME_NONE, True, 0)
        )
    return True


def stop(*a):
    p.send_event(Gst.Event.new_eos())
    GLib.timeout_add_seconds(6, loop.quit)
    return True


for s in (signal.SIGINT, signal.SIGTERM):
    GLib.unix_signal_add(GLib.PRIORITY_HIGH, s, stop)
GLib.timeout_add(2000, key)
p.set_state(Gst.State.PLAYING)
loop.run()
p.set_state(Gst.State.NULL)
sys.exit(code)
