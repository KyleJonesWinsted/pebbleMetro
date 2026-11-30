#!/usr/bin/env python3
"""Capture app store screenshots from the emulators into store/screenshots/.

Run with pebble-tool's Python (it has websocket-client):
    ~/.local/share/uv/tools/pebble-tool/bin/python tools/store_screenshots.py [platform ...]

Default platforms: emery basalt diorite gabbro chalk aplite. For each one it installs the app, puts the emulator in
downtown Minneapolis, loads sample favorites through the settings page's message bridge, walks
the app and saves <platform>_<nn>-<screen>.png (the naming `pebble publish` expects).

Departures are live, so run it during the day: at night stops may show "No upcoming departures"
and the departures, countdown and leave-alert shots are skipped.
"""
import json
import os
import subprocess
import sys
import time
import urllib.request

try:
    import websocket
except ImportError:
    sys.exit("Needs websocket-client: run with ~/.local/share/uv/tools/pebble-tool/bin/python")

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "store", "screenshots")
UUID = json.load(open(os.path.join(ROOT, "package.json")))["pebble"]["uuid"]
LOCATION = ("44.9778", "-93.2650")  # downtown Minneapolis
FIRST_NEARBY_STOP = 19295           # 4th Ave S & 4th St S: what Nearby lists first at LOCATION
SAMPLE_FAVORITES = {
    "stops": [17903, 51424, 19295],      # 7th St & Hennepin, Government Plaza, 4th Ave S & 4th St S
    "routes": ["901", "902", "922", "2"],  # Blue Line, Green Line, B Line, Route 2
}


def pebble(*args, timeout=180):
    return subprocess.run(["pebble", *args], cwd=ROOT, capture_output=True, text=True, timeout=timeout)


def pypkjs_port(platform):
    with open("/tmp/pb-emulator.json") as f:
        info = json.load(f)[platform]
    return next(iter(info.values()))["pypkjs"]["port"]


def seed_favorites(platform):
    """Same channel the settings page uses: Pebble.sendMessage('pkjs', ...)."""
    url = "ws://localhost:{}/config/{}/bridge".format(pypkjs_port(platform), UUID)
    ws = websocket.create_connection(url, timeout=30)
    try:
        for i, msg in enumerate([{"cmd": "save", "favorites": SAMPLE_FAVORITES},
                                 {"cmd": "saveSettings", "settings": {"radius": 10}}], start=1):
            ws.send(json.dumps({"id": i, "method": "sendMessage", "target": "pkjs", "message": msg}))
            while True:
                reply = json.loads(ws.recv())
                if reply.get("kind") == "reply" and reply.get("id") == i:
                    break
    finally:
        ws.close()


def departures_now(stop_id):
    """How many departures NexTrip has for the stop right now (0 late at night)."""
    url = "https://svc.metrotransit.org/nextrip/{}".format(stop_id)
    with urllib.request.urlopen(url, timeout=20) as r:
        return len(json.load(r).get("departures") or [])


def capture(platform):
    emu = ("--emulator", platform)
    print("[{}] installing".format(platform))
    result = pebble("install", *emu)
    if result.returncode != 0:
        sys.exit(result.stdout + result.stderr)
    pebble("emu-set-location", *emu, *LOCATION)
    seed_favorites(platform)
    pebble("install", *emu)  # relaunch on the main menu with favorites in place
    time.sleep(3)

    def button(name, wait=1.5):
        pebble("emu-button", *emu, "click", name)
        time.sleep(wait)

    def shot(name):
        path = os.path.join(OUT, "{}_{}.png".format(platform, name))
        pebble("screenshot", *emu, "--no-open", path, timeout=60)
        print("[{}] {}".format(platform, os.path.relpath(path, ROOT)))

    shot("01-menu")
    button("select", 5)               # Nearby
    shot("06-nearby")
    if departures_now(FIRST_NEARBY_STOP) >= 3:
        button("select", 5)           # first stop's departures
        shot("02-departures")
        button("select", 3)           # countdown screen for the first bus
        shot("05-countdown")
        button("select", 2)           # bell: leave alert editor
        shot("07-leave-alert")
        button("back")                # close the editor without setting an alert
        button("back")                # back to the departures list
        button("back")
    else:
        print("[{}] too few departures right now; skipped departures, countdown and leave-alert shots "
              "(run during the day)".format(platform))
    button("back")
    button("down")                    # Fav Routes
    button("select", 5)
    shot("03-fav-routes")
    button("select", 5)               # Blue Line: nearest stops with directions
    shot("04-route-stops")


def main():
    os.makedirs(OUT, exist_ok=True)
    for platform in sys.argv[1:] or ["emery", "basalt", "diorite", "gabbro", "chalk", "aplite"]:
        capture(platform)


if __name__ == "__main__":
    main()
