# Metro Stops for Pebble

Nearby Metro Transit (Minneapolis–St. Paul) stops and live departures on a Pebble Time 2 (`emery`), with builds for `basalt` and `diorite` too.

## How it works

```
Metro Transit ─┬─ Nearby ──────────────────────────► Departures
               ├─ Fav Routes ─► Stops on route ────► Departures (that route only)
               └─ Fav Stops ───────────────────────► Departures
```

- **Watch (`src/c/main.c`)**: a stack of list screens. Departures refresh every 30 s while open.
  Long-press Select on any list to refresh it now.
- **Leave alerts**: Select a departure, set your walk time (Up/Down, remembered per stop) and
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
