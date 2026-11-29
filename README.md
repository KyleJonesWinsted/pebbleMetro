![MN Metro Bus](store/banner.png)

# MN Metro Bus

A Pebble watchapp for Metro Transit in Minneapolis–St. Paul. It shows the stops near you and
live departure times, and can buzz you when it's time to leave for your bus.

Works on Pebble Time 2, Pebble Time, Pebble 2, Pebble Round 2 and Pebble Time Round.

This is an unofficial app. It isn't affiliated with or endorsed by Metro Transit.

## Features

- Nearby stops, with distance, direction and the routes that serve them
- Favorite stops and routes, set up from the app's settings page in the Pebble phone app
- Live departures from NexTrip, refreshed every 30 seconds, with an icon on GPS-tracked times
- A countdown screen for a single bus
- Leave alerts: set your walk time and the watch buzzes when it's time to go, even if the app
  is closed
- Touch support on Pebble Time 2 and Pebble Round 2, plus layouts for round screens

## Building

You need [pebble-tool](https://github.com/coredevices/pebble-tool) and the Pebble SDK.

```sh
uv tool install --python 3.13 pebble-tool   # 3.13 so pypkjs can build
pebble sdk install latest                   # needs node/npm
```

Then:

```sh
pebble build
pebble install --emulator emery             # or basalt, diorite, gabbro, chalk
pebble emu-set-location 44.9778 -93.2650    # downtown Minneapolis
pebble emu-app-config                       # open the settings page
pebble install --phone <PHONE_IP>           # install on a real watch
```

## How it's put together

- `src/c/main.c`: the watch app. The comment at the top documents the message protocol between
  the watch and the phone.
- `src/pkjs/index.js`: runs on the phone. It finds nearby stops, keeps favorites and calls
  NexTrip (`https://svc.metrotransit.org/nextrip/{stop_id}`, no API key needed).
- `src/pkjs/stops.js`: every stop and route, generated from Metro Transit's GTFS feed.
- `config/index.html`: the settings page, bundled with the app.
- `tools/`: scripts to rebuild the stop list, icons, store screenshots and banner.

### Updating the stop list

Metro Transit publishes a new schedule a few times a year. To pick it up:

```sh
python3 tools/build_stops.py
```

The settings page shows the date the current data runs through.

### Store assets

`store/` holds the listing text, icons, screenshots and banner. To retake the screenshots, run
this during the day (late at night there aren't enough departures for the countdown shots):

```sh
~/.local/share/uv/tools/pebble-tool/bin/python tools/store_screenshots.py
~/.local/share/uv/tools/pebble-tool/bin/python tools/make_banner.py
```

Heads up: `pebble publish` in pebble-tool 5.3.0 makes a release public immediately, even with
`--is-published` unset.

## Data

Departure times come from Metro Transit's NexTrip API. Stop and route data come from
[Metro Transit's GTFS feed](https://svc.metrotransit.org/mtgtfs/gtfs.zip).

## Contributing

Issues and pull requests are welcome. See [CONTRIBUTING.md](CONTRIBUTING.md).

## License

[MIT](LICENSE)
