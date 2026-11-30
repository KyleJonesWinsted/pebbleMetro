// Tests for src/pkjs/transit.js. Run with `npm test` (Node 18+, no dependencies).
//
// They run against the real bundled stops.js, so they also catch a bad regeneration of it. Where
// a test needs a specific stop or route it picks one from the data rather than hard-coding ids,
// so the next schedule change doesn't break them.

const test = require('node:test');
const assert = require('node:assert/strict');
const T = require('../src/pkjs/transit');

const d = T.load();
const route = (fields) => Object.assign({ id: 'x', short: '', label: '', desc: '', color: '', textColor: '' }, fields);
const bytes = (s) => Buffer.byteLength(s, 'utf8');

test('bundled data', async (t) => {
  await t.test('has routes, headsigns and stops', () => {
    assert.ok(d.routes.length > 50, 'routes: ' + d.routes.length);
    assert.ok(d.stops.length > 5000, 'stops: ' + d.stops.length);
    assert.ok(d.headsigns.length > 0);
  });

  await t.test('has feed dates', () => {
    assert.match(d.feed.start, /^\d{8}$/);
    assert.match(d.feed.end, /^\d{8}$/);
    assert.ok(d.feed.end >= d.feed.start);
  });

  await t.test('stops are in the Twin Cities and reference known routes and headsigns', () => {
    for (const s of d.stops) {
      assert.ok(Number.isInteger(s.id), 'stop id ' + s.id);
      assert.ok(s.name, 'stop ' + s.id + ' has a name');
      assert.ok(s.lat > 44 && s.lat < 46 && s.lon > -94.5 && s.lon < -92.5, 'stop ' + s.id + ' location');
      for (const r of s.routes) {
        assert.ok(d.routeById[r], 'stop ' + s.id + ' route ' + r);
        for (const i of s.dirs[r]) {
          assert.ok(d.headsigns[i], 'stop ' + s.id + ' headsign ' + i);
        }
      }
    }
  });

  await t.test('includes the light rail lines with NexTrip route ids', () => {
    assert.equal(d.routeById['901'].label, 'Blue Line');
    assert.equal(d.routeById['902'].label, 'Green Line');
  });
});

test('routeBadge', async (t) => {
  await t.test('keeps short names', () => {
    assert.equal(T.routeBadge(route({ short: '2' })), '2');
    assert.equal(T.routeBadge(route({ short: 'Blue' })), 'Blue');
    assert.equal(T.routeBadge(route({ short: 'Orange' })), 'Orange');
  });

  await t.test('turns long names into initials', () => {
    assert.equal(T.routeBadge(route({ short: 'Airport Shuttle' })), 'AS');
    assert.equal(T.routeBadge(route({ short: 'northstar commuter rail line' })), 'NCR');
  });
});

test('routeColor', async (t) => {
  await t.test('uses light text by default', () => {
    assert.equal(T.routeColor(route({ color: '00539f', textColor: 'ffffff' })), '00539Fw');
  });

  await t.test('uses dark text when the route says black', () => {
    assert.equal(T.routeColor(route({ color: '8A8B8A', textColor: '000000' })), '8A8B8Ak');
  });

  await t.test('falls back to gray for a missing or bad color', () => {
    assert.equal(T.routeColor(undefined), '5A5A5Aw');
    assert.equal(T.routeColor(route({ color: '' })), '5A5A5Aw');
    assert.equal(T.routeColor(route({ color: 'blue' })), '5A5A5Aw');
  });
});

test('directionText', () => {
  const s = d.stops.find((x) => x.routes.length > 0);
  const r = s.routes[0];
  const text = T.directionText(s, r);
  for (const i of s.dirs[r]) {
    assert.ok(text.includes(d.headsigns[i].sign), text);
  }
  assert.equal(T.directionText(s, 'no-such-route'), '');
});

test('routeShortList', () => {
  const s = d.stops.find((x) => x.routes.length > 3);
  assert.equal(T.routeShortList(s).split(', ').length, s.routes.length);
  assert.equal(T.routeShortList(s, 2), s.routes.slice(0, 2).map((id) => d.routeById[id].short).join(', ') + '…');
});

test('distanceAndBearing', async (t) => {
  await t.test('is zero for the same point', () => {
    assert.equal(T.distanceAndBearing(44.97, -93.26, 44.97, -93.26).miles, 0);
  });

  await t.test('gives compass directions', () => {
    assert.equal(T.distanceAndBearing(44.97, -93.26, 45.0, -93.26).dir, 'N');
    assert.equal(T.distanceAndBearing(44.97, -93.26, 44.94, -93.26).dir, 'S');
    assert.equal(T.distanceAndBearing(44.97, -93.26, 44.97, -93.2).dir, 'E');
    assert.equal(T.distanceAndBearing(44.97, -93.26, 44.97, -93.3).dir, 'W');
    assert.equal(T.distanceAndBearing(44.97, -93.26, 45.0, -93.22).dir, 'NE');
  });

  await t.test('is close to real distances', () => {
    // Downtown Minneapolis to downtown St. Paul is about 8.6 miles.
    const mi = T.distanceAndBearing(44.9778, -93.265, 44.9537, -93.09).miles;
    assert.ok(mi > 8.3 && mi < 8.9, String(mi));
  });
});

test('formatMiles', () => {
  assert.equal(T.formatMiles(0), '0 ft');
  assert.equal(T.formatMiles(0.034), '180 ft');
  assert.equal(T.formatMiles(0.1), '0.1 mi');
  assert.equal(T.formatMiles(2.345), '2.3 mi');
});

test('nearbyStops', async (t) => {
  const here = d.stops[0];

  await t.test('lists the stop you are standing at first', () => {
    const near = T.nearbyStops(here.lat, here.lon, 1);
    assert.equal(near[0].stop.id, here.id);
    assert.ok(near[0].miles < 0.001);
  });

  await t.test('is sorted by distance and stays inside the radius', () => {
    for (const radius of [1, 2, 5, 10]) {
      const near = T.nearbyStops(here.lat, here.lon, radius, null, 500);
      for (let i = 0; i < near.length; i++) {
        assert.ok(near[i].miles <= radius);
        if (i > 0) assert.ok(near[i].miles >= near[i - 1].miles);
      }
    }
  });

  await t.test('larger radius finds at least as many stops', () => {
    const one = T.nearbyStops(44.9778, -93.265, 1, null, 10000).length;
    const ten = T.nearbyStops(44.9778, -93.265, 10, null, 10000).length;
    assert.ok(ten > one, one + ' vs ' + ten);
  });

  await t.test('limits results (12 by default)', () => {
    assert.equal(T.nearbyStops(44.9778, -93.265, 10).length, 12);
    assert.equal(T.nearbyStops(44.9778, -93.265, 10, null, 3).length, 3);
  });

  await t.test('filters by route', () => {
    const near = T.nearbyStops(44.9778, -93.265, 10, '901', 50);
    assert.ok(near.length > 0);
    for (const n of near) assert.ok(n.stop.routes.includes('901'));
  });

  await t.test('finds nothing far from the metro', () => {
    assert.equal(T.nearbyStops(47.0, -91.0, 10).length, 0);
  });
});

test('buildPayload', async (t) => {
  await t.test('joins fields with tabs and records with newlines', () => {
    assert.equal(T.buildPayload([['1', 'A', 'a'], ['2', 'B', 'b', 'x']]), '1\tA\ta\n2\tB\tb\tx');
  });

  await t.test('replaces tabs and newlines inside fields', () => {
    assert.equal(T.buildPayload([['1', 'A\tB', 'c\nd']]), '1\tA B\tc d');
  });

  await t.test('turns null and undefined into empty fields', () => {
    assert.equal(T.buildPayload([['1', null, undefined, 0]]), '1\t\t\t0');
  });

  await t.test('stops at MAX_ITEMS records', () => {
    const records = Array.from({ length: 40 }, (_, i) => [String(i), 'x', 'y']);
    assert.equal(T.buildPayload(records).split('\n').length, T.MAX_ITEMS);
  });

  await t.test('stays under the byte budget, counting multi-byte characters', () => {
    const records = Array.from({ length: T.MAX_ITEMS }, (_, i) => [String(i), 'Stop · ' + 'é'.repeat(80), 'x']);
    const out = T.buildPayload(records);
    assert.ok(bytes(out) <= T.PAYLOAD_BUDGET, String(bytes(out)));
    assert.ok(out.split('\n').length < T.MAX_ITEMS);
    assert.ok(!out.endsWith('\n'));
  });

  await t.test('uses smaller limits for aplite', () => {
    const L = T.APLITE_LIMITS;
    const short = Array.from({ length: 40 }, (_, i) => [String(i), 'x', 'y']);
    assert.equal(T.buildPayload(short, L).split('\n').length, L.maxItems);
    const long = Array.from({ length: L.maxItems }, (_, i) => [String(i), 'Stop · ' + 'é'.repeat(80), 'x']);
    const out = T.buildPayload(long, L);
    assert.ok(bytes(out) <= L.budget, String(bytes(out)));
    assert.ok(out.split('\n').length < L.maxItems);
  });
});

test('stopRecord', () => {
  const s = d.stops.find((x) => x.routes.length > 0);
  const [id, name, sub] = T.stopRecord(s);
  assert.equal(id, s.id);
  assert.equal(name, s.name);
  assert.equal(sub, T.routeShortList(s));

  const near = T.stopRecord(s, { lat: s.lat, lon: s.lon });
  assert.match(near[2], /^0 ft [A-Z]+ · /);
});

test('departureRecords', async (t) => {
  // Trimmed from a real NexTrip response.
  const departures = [
    { actual: true, trip_id: '868413', departure_text: '5 Min', departure_time: 1795934760,
      route_id: '901', route_short_name: 'Blue', direction_text: 'SB', description: 'Mall of America' },
    { actual: false, trip_id: '868999', departure_text: '12:42', departure_time: 1795936920,
      route_id: '22', route_short_name: '22', direction_text: 'NB', description: 'Brooklyn Center TC' },
    { actual: false, trip_id: '1', departure_text: '1:05', departure_time: 1795938300,
      route_id: '99999', route_short_name: 'X9', direction_text: 'Loop' }
  ];

  await t.test('builds keys the watch can parse', () => {
    const recs = T.departureRecords(departures);
    assert.equal(recs[0][0], 'L1795934760:868413');
    assert.equal(recs[1][0], 'S1795936920:868999');
  });

  await t.test('fills title, direction, time, badge and color', () => {
    const [blue, bus] = T.departureRecords(departures);
    assert.deepEqual(blue.slice(1), ['Mall of America', 'Southbound', '5 Min', 'Blue', T.routeColor(d.routeById['901'])]);
    assert.deepEqual(bus.slice(1, 5), ['Brooklyn Center TC', 'Northbound', '12:42', '22']);
  });

  await t.test('handles routes missing from the bundled data', () => {
    const rec = T.departureRecords(departures)[2];
    assert.equal(rec[1], 'Loop');  // no description: falls back to the direction
    assert.equal(rec[4], 'X9');
    assert.equal(rec[5], '5A5A5Aw');
  });

  await t.test('filters by route', () => {
    const recs = T.departureRecords(departures, '22');
    assert.equal(recs.length, 1);
    assert.equal(recs[0][4], '22');
  });

  await t.test('handles an empty or missing list', () => {
    assert.deepEqual(T.departureRecords([]), []);
    assert.deepEqual(T.departureRecords(undefined), []);
  });
});

test('searchStops', async (t) => {
  await t.test('returns nothing for an empty query', () => {
    assert.deepEqual(T.searchStops(''), []);
    assert.deepEqual(T.searchStops('   '), []);
  });

  await t.test('puts an exact stop number first', () => {
    const s = d.stops[100];
    const results = T.searchStops(String(s.id));
    assert.equal(results[0].id, s.id);
    assert.equal(results[0].name, s.name);
  });

  await t.test('matches words by prefix, not substring', () => {
    const results = T.searchStops('7th');
    assert.ok(results.length > 0);
    for (const r of results) {
      assert.ok(/\b7th/i.test(r.name), r.name);
    }
  });

  await t.test('needs every word to match', () => {
    const results = T.searchStops('hennepin 7th');
    assert.ok(results.length > 0);
    for (const r of results) {
      assert.match(r.name, /hennepin/i);
      assert.match(r.name, /\b7th/i);
    }
  });

  await t.test('is case-insensitive and caps results at 30', () => {
    assert.deepEqual(T.searchStops('HENNEPIN'), T.searchStops('hennepin'));
    assert.ok(T.searchStops('st').length <= 30);
  });

  await t.test('includes route chips for the settings page', () => {
    const r = T.searchStops('hennepin')[0];
    assert.ok(r.routes.length > 0);
    assert.ok('short' in r.routes[0] && 'color' in r.routes[0]);
  });
});

test('stopInfo adds a distance when a location is given', () => {
  const s = d.stops[0];
  assert.equal(T.stopInfo(s).distance, undefined);
  assert.equal(T.stopInfo(s, { lat: s.lat, lon: s.lon }).distance, '0 ft');
});

test('cleanFavorites drops ids that no longer exist', () => {
  const s = d.stops[0];
  const clean = T.cleanFavorites({ stops: [String(s.id), 999999999], routes: [901, 'nope'] });
  assert.deepEqual(clean, { stops: [s.id], routes: ['901'] });
  assert.deepEqual(T.cleanFavorites({}), { stops: [], routes: [] });
});
