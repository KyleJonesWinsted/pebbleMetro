// PebbleKit JS: runs inside the Pebble phone app.
// Serves the watch's lists (nearby stops, favorites, stops on a route, departures) from the
// bundled GTFS data and Metro Transit's NexTrip API, and answers the settings page.

var DATA = require('./stops');

var NEXTRIP_URL = 'https://svc.metrotransit.org/nextrip/';
var MAX_ITEMS = 16;            // watch shows at most this many rows
var MAX_STOPS = 12;            // nearby / route-stop lists
var RADIUS_CHOICES_MI = [1, 2, 5, 10];  // offered on the settings page
var DEFAULT_RADIUS_MI = 10;
var PAYLOAD_BUDGET = 1800;     // bytes; watch inbox is 2048
var FAVORITES_KEY = 'favorites';
var SETTINGS_KEY = 'settings';
var APP_VERSION = '0.1.0';

// Must match src/c/main.c
var REQ_NEARBY = 1;
var REQ_DEPARTURES = 2;
var REQ_FAV_STOPS = 3;
var REQ_FAV_ROUTES = 4;
var REQ_ROUTE_STOPS = 5;
var TYPE_ITEMS = 1;
var TYPE_ERROR = 2;
var TYPE_READY = 3;

// --- Bundled data -----------------------------------------------------------

var routes = null;    // [{id, short, label, desc, color, textColor}] in display order
var routeById = null; // id -> route
var headsigns = null; // [{dir, sign}], e.g. {dir: 'SB', sign: 'Mall of America'}
var stops = null;     // [{id, lat, lon, name, routes: [id], dirs: {routeId: [headsign index]}}]
var stopById = null;  // id -> stop

function loadData() {
  if (stops) {
    return;
  }
  routes = [];
  routeById = {};
  DATA.routes.split('\n').forEach(function (line) {
    var f = line.split('|');
    var r = { id: f[0], short: f[1], label: f[2], desc: f[3] || '', color: f[4] || '', textColor: f[5] || '' };
    routes.push(r);
    routeById[r.id] = r;
  });
  headsigns = DATA.headsigns.split('\n').map(function (line) {
    var f = line.split('|');
    return { dir: f[0], sign: f[1] || '' };
  });
  stops = [];
  stopById = {};
  DATA.stops.split('\n').forEach(function (line) {
    var f = line.split('|');
    var s = {
      id: parseInt(f[0], 10),
      lat: parseInt(f[1], 10) / 1e5,
      lon: parseInt(f[2], 10) / 1e5,
      name: f[3],
      routes: [],
      dirs: {}
    };
    // Entries are route_id.headsign_index, one per direction served, busiest first.
    (f[4] ? f[4].split(',') : []).forEach(function (entry) {
      var dot = entry.indexOf('.');
      var r = entry.slice(0, dot);
      if (!s.dirs[r]) {
        s.dirs[r] = [];
        s.routes.push(r);
      }
      s.dirs[r].push(parseInt(entry.slice(dot + 1), 10));
    });
    stops.push(s);
    stopById[s.id] = s;
  });
}

// Short text for a route's colored badge on the watch: "Blue", "2", "755"; long names -> initials.
function routeBadge(r) {
  if (r.short.length <= 6) {
    return r.short;
  }
  return r.short.split(/\s+/).map(function (w) { return w.charAt(0); }).join('').slice(0, 3).toUpperCase();
}

// Badge color for the watch: "RRGGBB" plus 'k' for dark text or 'w' for light text.
function routeColor(r) {
  if (!r || !/^[0-9a-f]{6}$/i.test(r.color)) {
    return '5A5A5Aw';
  }
  return r.color.toUpperCase() + (/^0{6}$/.test(r.textColor) ? 'k' : 'w');
}

var DIRECTIONS = { NB: 'Northbound', SB: 'Southbound', EB: 'Eastbound', WB: 'Westbound' };

// "SB · Mall of America" for each direction this stop is served in on routeId.
function directionText(stop, routeId) {
  return (stop.dirs[routeId] || []).map(function (i) {
    var h = headsigns[i];
    return h.dir ? h.dir + ' \u00b7 ' + h.sign : h.sign;
  }).join(' / ');
}

function routeShortList(stop, max) {
  var names = stop.routes.map(function (id) {
    return routeById[id] ? routeById[id].short : id;
  });
  if (max && names.length > max) {
    return names.slice(0, max).join(', ') + '…';
  }
  return names.join(', ');
}

// --- Geometry ---------------------------------------------------------------

var COMPASS = ['N', 'NE', 'E', 'SE', 'S', 'SW', 'W', 'NW'];

// Equirectangular approximation: plenty accurate within a metro area.
function distanceAndBearing(lat1, lon1, lat2, lon2) {
  var dy = (lat2 - lat1) * 69.05;
  var dx = (lon2 - lon1) * 69.17 * Math.cos(lat1 * Math.PI / 180);
  var bearing = (Math.atan2(dx, dy) * 180 / Math.PI + 360) % 360;
  return {
    miles: Math.sqrt(dx * dx + dy * dy),
    dir: COMPASS[Math.round(bearing / 45) % 8]
  };
}

// --- Settings (from the settings page) ---------------------------------------

function loadSettings() {
  var settings = { radius: DEFAULT_RADIUS_MI };
  try {
    var saved = JSON.parse(localStorage.getItem(SETTINGS_KEY));
    if (saved && RADIUS_CHOICES_MI.indexOf(saved.radius) >= 0) {
      settings.radius = saved.radius;
    }
  } catch (e) { /* defaults */ }
  return settings;
}

function saveSettings(input) {
  var settings = loadSettings();
  var radius = Number(input && input.radius);
  if (RADIUS_CHOICES_MI.indexOf(radius) >= 0) {
    settings.radius = radius;
  }
  localStorage.setItem(SETTINGS_KEY, JSON.stringify(settings));
  return settings;
}

function radiusMiles() {
  return loadSettings().radius;
}

// Stops within the search radius, nearest first; optionally only those served by routeId.
function nearbyStops(lat, lon, routeId, limit) {
  loadData();
  var radius = radiusMiles();
  var maxDLat = radius / 69.05;
  var maxDLon = radius / (69.17 * Math.cos(lat * Math.PI / 180));
  var found = [];
  for (var i = 0; i < stops.length; i++) {
    var s = stops[i];
    if (Math.abs(s.lat - lat) > maxDLat || Math.abs(s.lon - lon) > maxDLon) {
      continue;
    }
    if (routeId && s.routes.indexOf(routeId) < 0) {
      continue;
    }
    var d = distanceAndBearing(lat, lon, s.lat, s.lon);
    if (d.miles <= radius) {
      found.push({ stop: s, miles: d.miles, dir: d.dir });
    }
  }
  found.sort(function (a, b) { return a.miles - b.miles; });
  return found.slice(0, limit || MAX_STOPS);
}

function formatMiles(mi) {
  if (mi < 0.1) {
    return Math.round(mi * 5280 / 10) * 10 + ' ft';
  }
  return mi.toFixed(1) + ' mi';
}

// Calls back with {lat, lon} or null; never fails hard so favorites still work without GPS.
function getLocation(callback, required) {
  navigator.geolocation.getCurrentPosition(function (pos) {
    console.log('Location: ' + pos.coords.latitude + ', ' + pos.coords.longitude +
                ' (accuracy ' + pos.coords.accuracy + ' m)');
    callback({ lat: pos.coords.latitude, lon: pos.coords.longitude });
  }, function (err) {
    console.log('Location error ' + err.code + ': ' + err.message);
    callback(null, err);
  }, { enableHighAccuracy: !!required, timeout: required ? 15000 : 8000, maximumAge: 60000 });
}

// --- Favorites --------------------------------------------------------------

function loadFavorites() {
  try {
    var f = JSON.parse(localStorage.getItem(FAVORITES_KEY));
    if (f && f.stops && f.routes) {
      return f;
    }
  } catch (e) { /* fall through */ }
  return { stops: [], routes: [] };
}

function saveFavorites(f) {
  loadData();
  var clean = {
    stops: (f.stops || []).map(Number).filter(function (id) { return stopById[id]; }),
    routes: (f.routes || []).map(String).filter(function (id) { return routeById[id]; })
  };
  localStorage.setItem(FAVORITES_KEY, JSON.stringify(clean));
  return clean;
}

// --- Watch messaging --------------------------------------------------------

function clean(s) {
  return String(s === undefined || s === null ? '' : s).replace(/[\t\n]/g, ' ');
}

// Records are [key, title, subtitle, detail?, badge?, color?]; stop before overflowing the watch
// inbox. How the watch uses detail/badge/color depends on the screen (see src/c/main.c).
function buildPayload(records) {
  var out = '';
  for (var i = 0; i < records.length && i < MAX_ITEMS; i++) {
    var line = records[i].map(clean).join('\t');
    var next = out ? out + '\n' + line : line;
    if (unescape(encodeURIComponent(next)).length > PAYLOAD_BUDGET) {
      break;
    }
    out = next;
  }
  return out;
}

function send(msg) {
  Pebble.sendAppMessage(msg, null, function (e) {
    console.log('sendAppMessage failed: ' + JSON.stringify(e));
  });
}

function sendItems(seq, records) {
  send({ Type: TYPE_ITEMS, Seq: seq, Payload: buildPayload(records) });
}

function sendError(seq, text) {
  send({ Type: TYPE_ERROR, Seq: seq, Payload: text });
}

// --- Watch requests ---------------------------------------------------------

function stopRecord(s, here, maxRoutes) {
  var sub = routeShortList(s, maxRoutes);
  if (here) {
    var d = distanceAndBearing(here.lat, here.lon, s.lat, s.lon);
    sub = formatMiles(d.miles) + ' ' + d.dir + (sub ? ' · ' + sub : '');
  }
  return [s.id, s.name, sub];
}

function handleNearby(seq) {
  getLocation(function (here, err) {
    if (!here) {
      sendError(seq, 'Location unavailable (' + (err ? err.code : '?') + ')');
      return;
    }
    var near = nearbyStops(here.lat, here.lon);
    if (near.length === 0) {
      sendError(seq, 'No stops within ' + radiusMiles() + ' mi');
      return;
    }
    sendItems(seq, near.map(function (n) { return stopRecord(n.stop, here); }));
  }, true);
}

function handleFavStops(seq) {
  loadData();
  var favs = loadFavorites().stops.filter(function (id) { return stopById[id]; });
  if (favs.length === 0) {
    sendError(seq, 'No favorite stops yet. Add some in this app\'s settings on your phone.');
    return;
  }
  getLocation(function (here) {
    sendItems(seq, favs.map(function (id) { return stopRecord(stopById[id], here); }));
  }, false);
}

function handleFavRoutes(seq) {
  loadData();
  var favs = loadFavorites().routes.filter(function (id) { return routeById[id]; });
  if (favs.length === 0) {
    sendError(seq, 'No favorite routes yet. Add some in this app\'s settings on your phone.');
    return;
  }
  getLocation(function (here) {
    sendItems(seq, favs.map(function (id) {
      var r = routeById[id];
      var sub = r.desc;
      if (here) {
        var near = nearbyStops(here.lat, here.lon, id, 1)[0];
        sub = near ? 'Nearest stop ' + formatMiles(near.miles) + ' ' + near.dir : 'No stops nearby';
      }
      return [r.id, r.label, sub, '', routeBadge(r), routeColor(r)];
    }));
  }, false);
}

function handleRouteStops(seq, routeId) {
  loadData();
  if (!routeById[routeId]) {
    sendError(seq, 'Unknown route ' + routeId);
    return;
  }
  getLocation(function (here, err) {
    if (!here) {
      sendError(seq, 'Location unavailable (' + (err ? err.code : '?') + ')');
      return;
    }
    var near = nearbyStops(here.lat, here.lon, routeId);
    if (near.length === 0) {
      sendError(seq, 'No ' + routeById[routeId].label + ' stops within ' + radiusMiles() + ' mi');
      return;
    }
    sendItems(seq, near.map(function (n) {
      return [n.stop.id, n.stop.name, directionText(n.stop, routeId), formatMiles(n.miles) + ' ' + n.dir];
    }));
  }, true);
}

function handleDepartures(seq, stopId, routeId) {
  loadData();  // route colors and badges
  var xhr = new XMLHttpRequest();
  xhr.open('GET', NEXTRIP_URL + stopId, true);
  xhr.timeout = 15000;
  xhr.onload = function () {
    if (xhr.status !== 200) {
      sendError(seq, 'NexTrip error ' + xhr.status);
      return;
    }
    var data;
    try {
      data = JSON.parse(xhr.responseText);
    } catch (e) {
      sendError(seq, 'Bad response from NexTrip');
      return;
    }
    var deps = data.departures || [];
    if (routeId) {
      deps = deps.filter(function (d) { return String(d.route_id) === routeId; });
    }
    if (deps.length === 0) {
      var label = routeId && routeById && routeById[routeId] ? routeById[routeId].label + ' ' : '';
      sendError(seq, 'No upcoming ' + label + 'departures');
      return;
    }
    sendItems(seq, deps.map(function (d) {
      var r = routeById && routeById[String(d.route_id)];
      var badge = r ? routeBadge(r) : String(d.route_short_name || d.route_id || '?');
      var direction = DIRECTIONS[d.direction_text] || d.direction_text || '';
      // Key: 'L' (live, GPS-tracked) or 'S' (scheduled), the departure's Unix time, ':', trip id.
      // The watch draws a signal icon for live times and uses time + trip for leave alerts.
      // departure_text is "5 Min" / "Due" for live times, a clock time ("12:42") otherwise.
      var key = (d.actual ? 'L' : 'S') + (d.departure_time || 0) + ':' + (d.trip_id || '');
      return [key, d.description || direction, direction, d.departure_text || '',
              badge, routeColor(r)];
    }));
  };
  xhr.onerror = xhr.ontimeout = function () {
    sendError(seq, 'No connection');
  };
  xhr.send();
}

Pebble.addEventListener('ready', function () {
  console.log('MN Metro Bus JS ready');
  // Lets the watch retry a request it sent before this script was running.
  send({ Type: TYPE_READY });
});

Pebble.addEventListener('appmessage', function (e) {
  var p = e.payload;
  var seq = p.Seq || 0;
  switch (p.Request) {
    case REQ_NEARBY: handleNearby(seq); break;
    case REQ_FAV_STOPS: handleFavStops(seq); break;
    case REQ_FAV_ROUTES: handleFavRoutes(seq); break;
    case REQ_ROUTE_STOPS: handleRouteStops(seq, String(p.Route || '')); break;
    case REQ_DEPARTURES: handleDepartures(seq, p.StopId, p.Route ? String(p.Route) : ''); break;
  }
});

// --- Settings page (config/index.html) --------------------------------------

// A route as the settings page draws its badge.
function routeChip(id) {
  var r = routeById[id];
  return r ? { short: r.short, color: r.color, textColor: r.textColor } : { short: id, color: '', textColor: '' };
}

function stopInfo(s, here) {
  var info = { id: s.id, name: s.name, routes: s.routes.map(routeChip) };
  if (here) {
    info.distance = formatMiles(distanceAndBearing(here.lat, here.lon, s.lat, s.lon).miles);
  }
  return info;
}

function searchStops(query) {
  loadData();
  var q = String(query || '').trim().toLowerCase();
  if (!q) {
    return [];
  }
  if (/^\d+$/.test(q)) {
    var exact = stopById[parseInt(q, 10)];
    var prefix = stops.filter(function (s) { return s !== exact && String(s.id).indexOf(q) === 0; });
    return (exact ? [exact] : []).concat(prefix).slice(0, 30).map(function (s) { return stopInfo(s); });
  }
  // Every query word must start some word of the stop name ("7th" matches "7th St", not "27th").
  var words = q.split(/[^a-z0-9]+/).filter(Boolean);
  var results = [];
  for (var i = 0; i < stops.length && results.length < 30; i++) {
    var nameWords = stops[i].name.toLowerCase().split(/[^a-z0-9]+/);
    var all = true;
    for (var w = 0; w < words.length && all; w++) {
      all = false;
      for (var n = 0; n < nameWords.length; n++) {
        if (nameWords[n].indexOf(words[w]) === 0) {
          all = true;
          break;
        }
      }
    }
    if (all) {
      results.push(stopInfo(stops[i]));
    }
  }
  return results;
}

Pebble.addEventListener('configmessage', function (e) {
  var msg = e.data || {};
  loadData();
  switch (msg.cmd) {
    case 'get':
      var favs = loadFavorites();
      e.respond({
        favorites: favs,
        settings: loadSettings(),
        radiusChoices: RADIUS_CHOICES_MI,
        version: APP_VERSION,
        feed: DATA.feed || {},
        routes: routes,
        favoriteStops: favs.stops.filter(function (id) { return stopById[id]; })
          .map(function (id) { return stopInfo(stopById[id]); })
      });
      break;
    case 'search':
      e.respond({ results: searchStops(msg.query) });
      break;
    case 'nearby':
      getLocation(function (here, err) {
        if (!here) {
          e.respond({ error: 'Location unavailable (' + (err ? err.code : '?') + ')' });
          return;
        }
        e.respond({
          results: nearbyStops(here.lat, here.lon, null, 15).map(function (n) {
            return stopInfo(n.stop, here);
          })
        });
      }, true);
      break;
    case 'save':
      e.respond({ favorites: saveFavorites(msg.favorites || {}) });
      break;
    case 'saveSettings':
      e.respond({ settings: saveSettings(msg.settings) });
      break;
    default:
      e.respond({ error: 'unknown command' });
  }
});
