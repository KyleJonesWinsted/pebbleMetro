// Stop/route data and the logic that turns it (and NexTrip responses) into watch records.
// Nothing here touches the Pebble, localStorage, geolocation or network APIs, so the tests in
// test/ can run it under plain Node.

var DATA = require('./stops');

var MAX_ITEMS = 16;            // watch shows at most this many rows
var MAX_STOPS = 12;            // nearby / route-stop lists
var PAYLOAD_BUDGET = 1800;     // bytes; watch inbox is 2048
// The original Pebble (aplite) has far less memory: shorter lists and a smaller inbox.
var APLITE_LIMITS = { maxItems: 8, budget: 1000 };   // its inbox is 1100 bytes
var SEARCH_LIMIT = 30;

// --- Bundled data -----------------------------------------------------------

var data = null;

// Parses stops.js once: {feed, routes, routeById, headsigns, stops, stopById}.
// routes: [{id, short, label, desc, color, textColor}] in display order
// headsigns: [{dir, sign}], e.g. {dir: 'SB', sign: 'Mall of America'}
// stops: [{id, lat, lon, name, routes: [id], dirs: {routeId: [headsign index]}}]
function load() {
  if (data) {
    return data;
  }
  var d = { feed: DATA.feed || {}, routes: [], routeById: {}, headsigns: [], stops: [], stopById: {} };
  DATA.routes.split('\n').forEach(function (line) {
    var f = line.split('|');
    var r = { id: f[0], short: f[1], label: f[2], desc: f[3] || '', color: f[4] || '', textColor: f[5] || '' };
    d.routes.push(r);
    d.routeById[r.id] = r;
  });
  d.headsigns = DATA.headsigns.split('\n').map(function (line) {
    var f = line.split('|');
    return { dir: f[0], sign: f[1] || '' };
  });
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
    d.stops.push(s);
    d.stopById[s.id] = s;
  });
  data = d;
  return d;
}

// --- Routes -----------------------------------------------------------------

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
  var headsigns = load().headsigns;
  return (stop.dirs[routeId] || []).map(function (i) {
    var h = headsigns[i];
    return h.dir ? h.dir + ' · ' + h.sign : h.sign;
  }).join(' / ');
}

function routeShortList(stop, max) {
  var routeById = load().routeById;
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

// Stops within radius miles, nearest first; optionally only those served by routeId.
function nearbyStops(lat, lon, radius, routeId, limit) {
  var stops = load().stops;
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

// --- Watch records ----------------------------------------------------------

function clean(s) {
  return String(s === undefined || s === null ? '' : s).replace(/[\t\n]/g, ' ');
}

// Records are [key, title, subtitle, detail?, badge?, color?]; stop before overflowing the watch
// inbox. How the watch uses detail/badge/color depends on the screen (see src/c/main.c).
// limits: {maxItems, budget} for watches smaller than the default (APLITE_LIMITS).
function buildPayload(records, limits) {
  var maxItems = limits ? limits.maxItems : MAX_ITEMS;
  var budget = limits ? limits.budget : PAYLOAD_BUDGET;
  var out = '';
  for (var i = 0; i < records.length && i < maxItems; i++) {
    var line = records[i].map(clean).join('\t');
    var next = out ? out + '\n' + line : line;
    if (unescape(encodeURIComponent(next)).length > budget) {
      break;
    }
    out = next;
  }
  return out;
}

function stopRecord(s, here, maxRoutes) {
  var sub = routeShortList(s, maxRoutes);
  if (here) {
    var d = distanceAndBearing(here.lat, here.lon, s.lat, s.lon);
    sub = formatMiles(d.miles) + ' ' + d.dir + (sub ? ' · ' + sub : '');
  }
  return [s.id, s.name, sub];
}

// NexTrip departures -> watch records, optionally only routeId's.
function departureRecords(departures, routeId) {
  var routeById = load().routeById;
  var deps = departures || [];
  if (routeId) {
    deps = deps.filter(function (d) { return String(d.route_id) === routeId; });
  }
  return deps.map(function (d) {
    var r = routeById[String(d.route_id)];
    var badge = r ? routeBadge(r) : String(d.route_short_name || d.route_id || '?');
    var direction = DIRECTIONS[d.direction_text] || d.direction_text || '';
    // Key: 'L' (live, GPS-tracked) or 'S' (scheduled), the departure's Unix time, ':', trip id.
    // The watch draws a signal icon for live times and uses time + trip for leave alerts.
    // departure_text is "5 Min" / "Due" for live times, a clock time ("12:42") otherwise.
    var key = (d.actual ? 'L' : 'S') + (d.departure_time || 0) + ':' + (d.trip_id || '');
    return [key, d.description || direction, direction, d.departure_text || '', badge, routeColor(r)];
  });
}

// --- Settings page ----------------------------------------------------------

// A route as the settings page draws its badge.
function routeChip(id) {
  var r = load().routeById[id];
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
  var d = load();
  var q = String(query || '').trim().toLowerCase();
  if (!q) {
    return [];
  }
  if (/^\d+$/.test(q)) {
    var exact = d.stopById[parseInt(q, 10)];
    var prefix = d.stops.filter(function (s) { return s !== exact && String(s.id).indexOf(q) === 0; });
    return (exact ? [exact] : []).concat(prefix).slice(0, SEARCH_LIMIT).map(function (s) { return stopInfo(s); });
  }
  // Every query word must start some word of the stop name ("7th" matches "7th St", not "27th").
  var words = q.split(/[^a-z0-9]+/).filter(Boolean);
  var results = [];
  for (var i = 0; i < d.stops.length && results.length < SEARCH_LIMIT; i++) {
    var nameWords = d.stops[i].name.toLowerCase().split(/[^a-z0-9]+/);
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
      results.push(stopInfo(d.stops[i]));
    }
  }
  return results;
}

// Drops favorites that no longer exist in the bundled data (e.g. after a schedule change).
function cleanFavorites(f) {
  var d = load();
  return {
    stops: (f.stops || []).map(Number).filter(function (id) { return d.stopById[id]; }),
    routes: (f.routes || []).map(String).filter(function (id) { return d.routeById[id]; })
  };
}

module.exports = {
  MAX_ITEMS: MAX_ITEMS,
  PAYLOAD_BUDGET: PAYLOAD_BUDGET,
  APLITE_LIMITS: APLITE_LIMITS,
  load: load,
  routeBadge: routeBadge,
  routeColor: routeColor,
  directionText: directionText,
  routeShortList: routeShortList,
  distanceAndBearing: distanceAndBearing,
  nearbyStops: nearbyStops,
  formatMiles: formatMiles,
  buildPayload: buildPayload,
  stopRecord: stopRecord,
  departureRecords: departureRecords,
  stopInfo: stopInfo,
  searchStops: searchStops,
  cleanFavorites: cleanFavorites
};
