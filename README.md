![MN Metro Bus](store/banner.png)

# MN Metro Bus

[![CI](https://github.com/drraccoony/pebbleMetro/actions/workflows/ci.yml/badge.svg)](https://github.com/drraccoony/pebbleMetro/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
![Pebble SDK 4.44](https://img.shields.io/badge/Pebble_SDK-4.44-orange.svg)
![Platforms](https://img.shields.io/badge/platforms-emery_%7C_basalt_%7C_diorite_%7C_gabbro_%7C_chalk_%7C_aplite-lightgrey.svg)

A Pebble watchapp for Metro Transit in Minneapolis–St. Paul. It shows the stops near you and
live departure times, and can buzz you when it's time to leave for your bus.

Works on Pebble Time 2, Pebble Time, Pebble 2, Pebble Round 2, Pebble Time Round and the original Pebble
(Pebble Classic and Pebble Steel).

This is an unofficial app. It isn't affiliated with or endorsed by Metro Transit.

## Features

- Nearby stops, with distance, direction and the routes that serve them
- Favorite stops and routes, set up from the app's settings page in the Pebble phone app
- Live departures from NexTrip, refreshed every 30 seconds, with an icon on GPS-tracked times
- A countdown screen for a single bus
- Leave alerts: set your walk time and the watch buzzes when it's time to go, even if the app
  is closed
- Touch support on Pebble Time 2 and Pebble Round 2, plus layouts for round screens
- On the original Pebble, lists show up to 8 rows and reload when you go back to them, to fit
  its smaller memory

## Installing

Download the `.pbw` from the [latest release](https://github.com/drraccoony/pebbleMetro/releases/latest)
and open it with the Pebble app on your phone.

## Building

You need [pebble-tool](https://github.com/coredevices/pebble-tool) and the Pebble SDK.

```sh
uv tool install --python 3.13 pebble-tool   # 3.13 so pypkjs can build
pebble sdk install latest                   # needs node/npm
```

Then:

```sh
pebble build
pebble install --emulator emery             # or basalt, diorite, gabbro, chalk, aplite
pebble emu-set-location 44.9778 -93.2650    # downtown Minneapolis
pebble emu-app-config                       # open the settings page
pebble install --phone <PHONE_IP>           # install on a real watch
```

## How it's put together

- `src/c/main.c`: the watch app. The comment at the top documents the message protocol between
  the watch and the phone.
- `src/pkjs/index.js`: runs on the phone. It handles messages from the watch and the settings
  page, location, favorites and calls to NexTrip
  (`https://svc.metrotransit.org/nextrip/{stop_id}`, no API key needed).
- `src/pkjs/transit.js`: the phone-side logic that doesn't need the phone: stop search,
  distances, route badges and turning NexTrip responses into rows for the watch.
- `src/pkjs/stops.js`: every stop and route, generated from Metro Transit's GTFS feed.
- `config/index.html`: the settings page, bundled with the app.
- `test/`: unit tests for `transit.js`.
- `tools/`: scripts to rebuild the stop list, icons, store screenshots and banner.

### Tests

```sh
npm test
```

This runs the tests in `test/` with Node's built-in test runner (Node 18 or newer, nothing to
install). GitHub Actions runs them on every push and pull request, along with a full
`pebble build`.

### Updating the stop list

Metro Transit publishes a new schedule a few times a year. To pick it up:

```sh
python3 tools/build_stops.py
npm test
```

The settings page shows the date the current data runs through.

### Store assets

`store/` holds the listing text, icons, screenshots, the App Store banner and the GitHub social
preview (`social-preview.png`). To retake the screenshots, run this during the day (late at
night there aren't enough departures for the countdown shots):

```sh
~/.local/share/uv/tools/pebble-tool/bin/python tools/store_screenshots.py
~/.local/share/uv/tools/pebble-tool/bin/python tools/make_banner.py
```

### Releasing

1. Bump `version` in `package.json` and `APP_VERSION` in `src/pkjs/index.js`.
2. Update `store/release-notes.txt`.
3. Tag and push:

   ```sh
   git tag v0.2.0
   git push origin v0.2.0
   ```

The release workflow checks that the tag matches `package.json`, runs the tests, builds the app
and publishes a GitHub release with the `.pbw` attached.

Heads up: `pebble publish` in pebble-tool 5.3.0 makes a release public immediately, even with
`--is-published` unset.

## Data

Departure times come from Metro Transit's NexTrip API. Stop and route data come from
[Metro Transit's GTFS feed](https://svc.metrotransit.org/mtgtfs/gtfs.zip).

## Contributing

Issues and pull requests are welcome. See [CONTRIBUTING.md](CONTRIBUTING.md).

## License

[MIT](LICENSE)
