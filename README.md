# MN Metro Bus for Pebble

Nearby Metro Transit (Minneapolis–St. Paul) stops and live departures on a Pebble Time 2 (`emery`), with builds for `basalt` and `diorite` too.

## How it works

```
Metro Transit ─┬─ Nearby ──────────────────────────► Departures
               ├─ Fav Routes ─► Stops on route ────► Departures (that route only)
               └─ Fav Stops ───────────────────────► Departures
```

- **Watch (`src/c/main.c`)**: a stack of list screens. Departures refresh every 30 s while open.
  Long-press Select on any list to refresh it now.
- **Departure screen**: selecting a departure shows a big countdown (inside a ring in the route's
  color on Pebble Time 2, with a progress bar on smaller screens). Up/Down step through the
  stop's other buses; the bell (Select) sets a leave alert.
- **Touch (Pebble Time 2, `PBL_TOUCH`)**: lists scroll by touch and opt into the system touch
  navigation bridge. The departure screen takes taps on its action bar icons, swipe up/down for
  next/previous bus and swipe right for back; the leave-alert editor adds dragging up/down to
  change the walk time. Not testable in the emulator, which has no touch input.
- **Leave alerts**: From the departure screen, press the bell, set your walk time (Up/Down, remembered per stop) and
  confirm. A wakeup buzzes the watch at departure minus walk time, even if the app is closed,
  and opens that stop under a red "Leave now!" bar. While the stop's departures are open, the
  alert follows the bus if it runs early or late. Hold Select on the alert screen to cancel.
- **Phone (`src/pkjs/index.js`)**: GPS, nearest-stop search over the bundled list, favorites
  (stored in the phone app's localStorage), and live departures from
  `https://svc.metrotransit.org/nextrip/{stop_id}` (no API key).
- **Settings page (`config/index.html`)**: bundled in the app (`configPage` in package.json) and
  opened from the app's settings in the Pebble phone app. Search stops by street or stop number
  (or "Near me"), check off favorite routes; changes save immediately. It talks to the phone
  script with `Pebble.sendMessage('pkjs', {cmd})` → the script's `configmessage` listener.
- **Stop list (`src/pkjs/stops.js`)**: generated from Metro Transit's GTFS feed: about 126 routes
  and 8.3k stops with the direction and destination each route serves them in, ~510 KB. Route ids match NexTrip's (`901` = Blue Line).

Messages: the watch sends `Request` + `Seq` (+ `StopId`/`Route`); the phone answers with the same
`Seq` and a payload of `\n`-separated records with `\t`-separated fields: key, title, subtitle,
and an optional detail (a third line, used for direction + distance on route stops). On
departures the key is `<L|S><unix time>:<trip id>` (L = live GPS-tracked, shown with a signal
icon); the time and trip let leave alerts follow a specific bus.
Payloads stay under 1800 bytes (watch inbox: 2048).

## Setup

```sh
brew install uv node                         # the SDK install needs npm
uv tool install --python 3.13 pebble-tool    # uv-managed Python ships the headers pypkjs needs to compile
pebble sdk install latest
```

## Build & run

```sh
pebble build
pebble install --emulator emery                       # emulator
pebble emu-set-location 44.9778 -93.2650              # pretend we're downtown
pebble install --phone <PHONE_IP>                     # real watch, via the Pebble app's dev connection
pebble logs                                           # console.log / APP_LOG output
pebble emu-app-config                                 # open the settings page against the emulator
```

## Refreshing the stop list

Metro Transit updates GTFS each service pick (a few times a year):

```sh
python3 tools/build_stops.py   # downloads the feed and rewrites src/pkjs/stops.js
```

## Tuning

Constants at the top of `src/pkjs/index.js`: `MAX_STOPS`, `MAX_RADIUS_MI`.

## App store listing

A sideloaded app shows only its name and version in the Pebble app. The description,
screenshots and icons appear once the app is published to the Pebble App Store with
`pebble publish`. Everything for the listing is in `store/`:

- `description.txt`: listing text. `release-notes.txt`: notes for this version.
- `icon_small.png` (80×80) and `icon_large.png` (144×144): store icons (the original bus
  design; regenerate with `python3 tools/make_icons.py`).
- `screenshots/`: `<platform>_<nn>-<screen>.png`, captured from the emulators by
  `~/.local/share/uv/tools/pebble-tool/bin/python tools/store_screenshots.py`. Run it **during the
  day**: the departures, countdown and leave-alert shots are skipped when buses aren't running.

Before publishing, switch the launcher icon back to the original design: in `package.json`, set
`APP_ICON` to `images/app_icon.png`. The circle-T logo is Metro Transit's trademark, and a public
listing is the use their logo terms rule out.

```sh
pebble login
pebble publish \
  --description "$(cat store/description.txt)" \
  --release-notes "$(cat store/release-notes.txt)" \
  --icon-small store/icon_small.png --icon-large store/icon_large.png \
  --screenshots store/screenshots/*.png
```

It asks for a category and anything else it needs. Note: this pebble-tool version (5.3.0) sends
every upload as visible and published, whatever `--is-published` says, so the app goes public as
soon as the command finishes. Get everything right first.

