#include <pebble.h>

// ---------------------------------------------------------------------------
// Screens
//   Main menu ─┬─ Nearby ──────────────────────────► Departures (stop)
//              ├─ Fav Routes ─► Stops on route ────► Departures (stop, route only)
//              └─ Fav Stops ───────────────────────► Departures (stop)
//
// Protocol (keys are declared in package.json "messageKeys")
//   watch -> phone: Request=REQ_*, Seq=<int>, [StopId=<int>], [Route=<string>]
//   phone -> watch: Type=TYPE_ITEMS|TYPE_ERROR, Seq=<echoed>, Payload=<text>
//                   Type=TYPE_READY when PebbleKit JS starts
//     Items are '\n'-separated records of '\t'-separated fields:
//       key, title, subtitle[, detail[, badge[, color]]]
//     key:    stop id or route id; on departures "<L|S><unix time>:<trip id>", where L marks a
//             live (GPS-tracked) time and S a scheduled one
//     detail: route stops: distance (third line); departures: "5 Min" / "Due" / "12:42"
//     badge:  route label drawn in a colored pill ("Blue", "21")
//     color:  badge color "RRGGBB" + 'k' (dark text) or 'w' (light text)
// ---------------------------------------------------------------------------
enum {
  REQ_NONE = 0,  // main menu: static, no phone request
  REQ_NEARBY = 1,
  REQ_DEPARTURES = 2,
  REQ_FAV_STOPS = 3,
  REQ_FAV_ROUTES = 4,
  REQ_ROUTE_STOPS = 5,
  REQ_ALERT = 6,  // main-menu row for the active leave alert (not sent to the phone)
};
enum { TYPE_ITEMS = 1, TYPE_ERROR = 2, TYPE_READY = 3 };

#define MAX_ITEMS 16
#define KEY_LEN 28
#define ROUTE_LEN 12
#define TRIP_LEN 16
#define TITLE_LEN 40
#define SUBTITLE_LEN 56
#define DETAIL_LEN 32
#define BADGE_LEN 8
#define STATUS_LEN 96
#define INBOX_SIZE 2048
#define OUTBOX_SIZE 128
#define REFRESH_MS (30 * 1000)

#define TITLE_BAR_HEIGHT 24
#define ROW_HEIGHT 48
#define ROW_HEIGHT_MAIN 48
#define ROW_HEIGHT_BADGE 48
#define ROW_HEIGHT_DEPARTURE 50
#define ROW_HEIGHT_3LINE 64
#define BADGE_HEIGHT 22
#define LIVE_ICON_SIZE 16
#define PAD 5

#define PERSIST_ALERT 1
#define PERSIST_WALK_BASE 0x10000000  // + stop id: remembered walk minutes per stop
#define DEFAULT_WALK_MIN 5
#define MAX_WALK_MIN 60

// Palette. Metro Transit blue for selection, a darker navy for the title bar.
#define COLOR_BAR PBL_IF_COLOR_ELSE(GColorOxfordBlue, GColorBlack)
#define COLOR_HIGHLIGHT PBL_IF_COLOR_ELSE(GColorCobaltBlue, GColorBlack)
#define COLOR_SECONDARY PBL_IF_COLOR_ELSE(GColorDarkGray, GColorBlack)
#define COLOR_BADGE_DEFAULT PBL_IF_COLOR_ELSE(GColorDarkGray, GColorBlack)
#define COLOR_SEPARATOR PBL_IF_COLOR_ELSE(GColorLightGray, GColorBlack)
#define COLOR_ALERT PBL_IF_COLOR_ELSE(GColorRed, GColorBlack)

typedef struct {
  char key[KEY_LEN];
  char title[TITLE_LEN];
  char subtitle[SUBTITLE_LEN];
  char detail[DETAIL_LEN];
  char badge[BADGE_LEN];
  GColor badge_color;
  bool badge_dark_text;
} Item;

typedef struct {
  int request;            // REQ_* that fills this list
  char stop_id[KEY_LEN];  // for REQ_DEPARTURES
  char route[KEY_LEN];    // for REQ_ROUTE_STOPS, and filters REQ_DEPARTURES when set
  int32_t seq;            // id of the latest request; older responses are ignored
  Window *window;
  Layer *title_bar;
  MenuLayer *menu;
  AppTimer *timer;
  Item items[MAX_ITEMS];
  int count;
  char header[TITLE_LEN];
  char status[STATUS_LEN];  // shown in place of the list when count == 0
  bool alert_banner;        // opened by a firing leave alert: red "Leave now!" title bar
  bool alert_row_selected;  // the alerted trip's row has been scrolled to
} View;

// A pending (or just-fired) "leave now" buzz for one departure. Persisted so a wakeup can
// show it after the app was closed.
typedef struct {
  bool active;              // a wakeup is scheduled
  int32_t stop_id;
  int32_t depart;           // departure, Unix time
  int16_t walk_min;
  char route[ROUTE_LEN];    // route filter of the departures screen it was set from
  char trip[TRIP_LEN];
  char badge[BADGE_LEN];
  uint8_t badge_color;      // GColor.argb
  bool badge_dark_text;
  char title[TITLE_LEN];    // destination
  char stop_name[TITLE_LEN];
} LeaveAlert;

static int32_t s_next_seq = 1;

// Main-menu icons (nearby, routes, stops, alert bell). 1-bit palettized: recolored to match the
// row's text.
static GBitmap *s_main_icons[4];
static GBitmap *s_action_up, *s_action_check, *s_action_down;
static LeaveAlert s_alert;
// Drawn beside live departure times.
static GBitmap *s_live_icon;

static View *push_view(int request, const char *header, const char *stop_id, const char *route);
static void alert_editor_open(View *from, const Item *it);

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
static void copy_field(char *dst, size_t dst_len, const char *src, size_t src_len) {
  if (src_len >= dst_len) {
    src_len = dst_len - 1;
    // Don't cut a UTF-8 sequence in half: back up over continuation bytes.
    while (src_len > 0 && ((uint8_t)src[src_len] & 0xC0) == 0x80) {
      src_len--;
    }
  }
  memcpy(dst, src, src_len);
  dst[src_len] = '\0';
}

static void copy_str(char *dst, size_t dst_len, const char *src) {
  copy_field(dst, dst_len, src, strlen(src));
}

static int hex_digit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// "RRGGBBk" -> color + dark-text flag. Falls back to the default badge color.
static void parse_color(const char *s, size_t len, Item *it) {
  it->badge_color = COLOR_BADGE_DEFAULT;
  it->badge_dark_text = false;
  if (len < 6) {
    return;
  }
  uint32_t hex = 0;
  for (int i = 0; i < 6; i++) {
    int d = hex_digit(s[i]);
    if (d < 0) {
      return;
    }
    hex = (hex << 4) | d;
  }
#if defined(PBL_COLOR)
  it->badge_color = GColorFromHEX(hex);
  it->badge_dark_text = len > 6 && s[6] == 'k';
#endif
}

// Parses '\n'/'\t' records (see protocol above) into items.
static int parse_items(const char *payload, Item *items) {
  int n = 0;
  const char *p = payload;
  while (*p && n < MAX_ITEMS) {
    const char *line_end = strchr(p, '\n');
    if (!line_end) {
      line_end = p + strlen(p);
    }

    const char *fields[6] = {"", "", "", "", "", ""};
    size_t lens[6] = {0, 0, 0, 0, 0, 0};
    int nf = 0;
    const char *f = p;
    while (nf < 6 && f <= line_end) {
      const char *tab = f;
      while (tab < line_end && *tab != '\t') {
        tab++;
      }
      fields[nf] = f;
      lens[nf] = tab - f;
      nf++;
      f = tab + 1;
    }

    Item *it = &items[n++];
    copy_field(it->key, KEY_LEN, fields[0], lens[0]);
    copy_field(it->title, TITLE_LEN, fields[1], lens[1]);
    copy_field(it->subtitle, SUBTITLE_LEN, fields[2], lens[2]);
    copy_field(it->detail, DETAIL_LEN, fields[3], lens[3]);
    copy_field(it->badge, BADGE_LEN, fields[4], lens[4]);
    parse_color(fields[5], lens[5], it);

    p = *line_end ? line_end + 1 : line_end;
  }
  return n;
}

static View *top_view(void) {
  Window *w = window_stack_get_top_window();
  return w ? window_get_user_data(w) : NULL;
}

// Departure keys look like "L1795934760:868413". Returns false for other keys.
static bool parse_departure_key(const char *key, time_t *depart, const char **trip) {
  if (key[0] != 'L' && key[0] != 'S') {
    return false;
  }
  *depart = (time_t)atoi(key + 1);
  const char *colon = strchr(key, ':');
  *trip = colon ? colon + 1 : "";
  return *depart > 0;
}

// "12:53" / "0:53" in the user's 12h/24h style, without a leading zero (like the system clock).
static void format_clock(time_t t, char *buf, size_t len) {
  struct tm *tm = localtime(&t);
  strftime(buf, len, clock_is_24h_style() ? "%H:%M" : "%I:%M", tm);
  if (buf[0] == '0' && buf[1] != ':') {
    memmove(buf, buf + 1, strlen(buf));
  }
}

// ---------------------------------------------------------------------------
// Leave alerts
// ---------------------------------------------------------------------------
static time_t alert_leave_time(void) {
  return (time_t)s_alert.depart - s_alert.walk_min * 60;
}

static void alert_save(void) {
  persist_write_data(PERSIST_ALERT, &s_alert, sizeof(s_alert));
}

static void alert_load(void) {
  if (persist_read_data(PERSIST_ALERT, &s_alert, sizeof(s_alert)) != (int)sizeof(s_alert)) {
    memset(&s_alert, 0, sizeof(s_alert));
  }
  // A wakeup that can no longer happen (missed, or cleared by the system) isn't active.
  if (s_alert.active && alert_leave_time() < time(NULL) - 60) {
    s_alert.active = false;
    alert_save();
  }
}

static bool alert_matches(int32_t stop_id, const char *trip) {
  return s_alert.stop_id == stop_id && trip[0] && strcmp(s_alert.trip, trip) == 0;
}

static void alert_cancel(void) {
  wakeup_cancel_all();
  s_alert.active = false;
  alert_save();
}

static void alert_buzz(void) {
  static const uint32_t segments[] = {400, 200, 400, 200, 800};
  vibes_enqueue_custom_pattern((VibePattern){.durations = segments, .num_segments = ARRAY_LENGTH(segments)});
}

// Show the alert's stop with a red "Leave now!" bar, scrolled to the alerted bus.
static void alert_fire(void) {
  alert_buzz();
  wakeup_cancel_all();
  s_alert.active = false;
  alert_save();
  char stop_id[12];
  snprintf(stop_id, sizeof(stop_id), "%ld", (long)s_alert.stop_id);
  View *v = push_view(REQ_DEPARTURES, "Leave now!", stop_id, s_alert.route);
  if (v) {
    v->alert_banner = true;
  }
}

// Schedules the wakeup for the current s_alert. Returns false if it's already time to go.
static bool alert_schedule(void) {
  wakeup_cancel_all();
  time_t at = alert_leave_time();
  if (at <= time(NULL) + 5) {
    s_alert.active = false;
    alert_save();
    return false;
  }
  WakeupId id = wakeup_schedule(at, 0, true);
  s_alert.active = id >= 0;
  if (id < 0) {
    APP_LOG(APP_LOG_LEVEL_ERROR, "wakeup_schedule failed: %d", (int)id);
  }
  alert_save();
  return true;
}

static void wakeup_handler(WakeupId id, int32_t cookie) {
  alert_fire();
}

// Called with fresh departures: follow the alerted bus if it's running early or late.
static void alert_track(View *v) {
  int32_t stop_id = atoi(v->stop_id);
  for (int i = 0; i < v->count; i++) {
    time_t depart;
    const char *trip;
    if (!parse_departure_key(v->items[i].key, &depart, &trip) || !alert_matches(stop_id, trip)) {
      continue;
    }
    if (v->alert_banner && !v->alert_row_selected && v->menu) {
      v->alert_row_selected = true;
      menu_layer_set_selected_index(v->menu, (MenuIndex){0, i}, MenuRowAlignCenter, false);
    }
    if (s_alert.active && depart != s_alert.depart) {
      s_alert.depart = depart;
      if (!alert_schedule()) {
        alert_fire();  // the bus got earlier: it's time to go now
      }
    }
    return;
  }
}

static const char *loading_text(int request) {
  switch (request) {
    case REQ_NEARBY: return "Finding nearby stops...";
    case REQ_ROUTE_STOPS: return "Finding stops on this route...";
    case REQ_FAV_STOPS:
    case REQ_FAV_ROUTES: return "Loading favorites...";
    default: return "Loading departures...";
  }
}

static void view_reload(View *v) {
  if (v->menu) {
    menu_layer_reload_data(v->menu);
  }
}

// ---------------------------------------------------------------------------
// Phone communication
// ---------------------------------------------------------------------------
static void view_request(View *v) {
  if (v->request == REQ_NONE) {
    return;
  }
  v->seq = s_next_seq++;
  if (v->count == 0) {
    copy_str(v->status, STATUS_LEN, loading_text(v->request));
    view_reload(v);
  }

  DictionaryIterator *iter;
  if (app_message_outbox_begin(&iter) != APP_MSG_OK) {
    return;  // busy or JS not running yet; TYPE_READY / the next refresh will retry
  }
  dict_write_int32(iter, MESSAGE_KEY_Request, v->request);
  dict_write_int32(iter, MESSAGE_KEY_Seq, v->seq);
  if (v->stop_id[0]) {
    dict_write_int32(iter, MESSAGE_KEY_StopId, atoi(v->stop_id));
  }
  if (v->route[0]) {
    dict_write_cstring(iter, MESSAGE_KEY_Route, v->route);
  }
  app_message_outbox_send();
}

static void inbox_received(DictionaryIterator *iter, void *context) {
  Tuple *type_t = dict_find(iter, MESSAGE_KEY_Type);
  if (!type_t) {
    return;
  }
  View *v = top_view();
  if (!v) {
    return;
  }

  if (type_t->value->int32 == TYPE_READY) {
    // The phone script just started: anything still waiting was probably never received.
    if (v->request != REQ_NONE && v->count == 0) {
      view_request(v);
    }
    return;
  }

  Tuple *seq_t = dict_find(iter, MESSAGE_KEY_Seq);
  if (!seq_t || seq_t->value->int32 != v->seq) {
    return;  // response for a screen we already left, or a superseded request
  }
  Tuple *payload_t = dict_find(iter, MESSAGE_KEY_Payload);
  const char *payload = payload_t ? payload_t->value->cstring : "";

  if (type_t->value->int32 == TYPE_ITEMS) {
    v->count = parse_items(payload, v->items);
    if (v->count == 0) {
      copy_str(v->status, STATUS_LEN, "Nothing here");
    }
    if (v->request == REQ_DEPARTURES) {
      view_reload(v);  // so a row scrolled to below exists
      alert_track(v);
    }
  } else {
    v->count = 0;
    copy_str(v->status, STATUS_LEN, payload);
  }
  view_reload(v);
}

static void outbox_failed(DictionaryIterator *iter, AppMessageResult reason, void *context) {
  View *v = top_view();
  if (v && v->request != REQ_NONE && v->count == 0) {
    copy_str(v->status, STATUS_LEN, "Can't reach phone. Long-press Select to retry.");
    view_reload(v);
  }
}

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------

// Paint every opaque palette entry of a 1-bit palettized icon with `color`.
static void tint_icon(GBitmap *icon, GColor color) {
  if (!icon || gbitmap_get_format(icon) != GBitmapFormat1BitPalette) {
    return;
  }
  GColor *palette = gbitmap_get_palette(icon);
  for (int i = 0; palette && i < 2; i++) {
    if (palette[i].a != 0) {
      palette[i] = color;
    }
  }
}

static void draw_text(GContext *ctx, const char *text, const char *font_key, GRect r, GTextAlignment align) {
  graphics_draw_text(ctx, text, fonts_get_system_font(font_key), r, GTextOverflowModeTrailingEllipsis, align, NULL);
}

// Title bar: screen name on the left, the time on the right.
static void title_bar_update(Layer *layer, GContext *ctx) {
  View *v = *(View **)layer_get_data(layer);
  GRect b = layer_get_bounds(layer);
  graphics_context_set_fill_color(ctx, v->alert_banner ? COLOR_ALERT : COLOR_BAR);
  graphics_fill_rect(ctx, b, 0, GCornerNone);

  char time_str[8];
  clock_copy_time_string(time_str, sizeof(time_str));
  GFont font = fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD);
  const int16_t time_w = graphics_text_layout_get_content_size(time_str, font, GRect(0, 0, 80, 22),
                                                               GTextOverflowModeFill, GTextAlignmentRight).w + 2;
  graphics_context_set_text_color(ctx, GColorWhite);
  draw_text(ctx, time_str, FONT_KEY_GOTHIC_18_BOLD, GRect(b.size.w - time_w - PAD, -1, time_w, 22), GTextAlignmentRight);
  draw_text(ctx, v->header, FONT_KEY_GOTHIC_18_BOLD, GRect(PAD, -1, b.size.w - time_w - 3 * PAD, 22), GTextAlignmentLeft);
}

// A route label in a rounded pill of the route's color.
static void draw_badge(GContext *ctx, GRect r, const Item *it, bool highlighted) {
#if defined(PBL_COLOR)
  GColor fill = it->badge_color;
  GColor text = it->badge_dark_text ? GColorBlack : GColorWhite;
#else
  GColor fill = highlighted ? GColorWhite : GColorBlack;
  GColor text = highlighted ? GColorBlack : GColorWhite;
#endif
  graphics_context_set_fill_color(ctx, fill);
  graphics_fill_rect(ctx, r, 5, GCornersAll);
#if defined(PBL_COLOR)
  if (highlighted) {
    // Keeps dark badges (e.g. Blue Line) from melting into the blue selection.
    graphics_context_set_stroke_color(ctx, GColorWhite);
    graphics_draw_round_rect(ctx, r, 5);
  }
#endif

  // Fall back to a smaller font when the label doesn't fit ("Orange", "755").
  GFont font = fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD);
  int16_t y = r.origin.y - 2;
  GSize size = graphics_text_layout_get_content_size(it->badge, font, GRect(0, 0, 200, 30),
                                                     GTextOverflowModeFill, GTextAlignmentLeft);
  if (size.w > r.size.w - 4) {
    font = fonts_get_system_font(FONT_KEY_GOTHIC_14_BOLD);
    y = r.origin.y + 1;
  }
  graphics_context_set_text_color(ctx, text);
  graphics_draw_text(ctx, it->badge, font, GRect(r.origin.x, y, r.size.w, r.size.h + 4),
                     GTextOverflowModeFill, GTextAlignmentCenter, NULL);
}

static int16_t badge_width(GRect cell) {
  return cell.size.w < 180 ? 36 : 44;
}

// Badge on the left, title and subtitle beside it (subtitle_override replaces the subtitle).
static void draw_badge_row(GContext *ctx, const Layer *cell, const Item *it, int16_t right_reserved,
                           const char *subtitle_override) {
  GRect b = layer_get_bounds(cell);
  bool hl = menu_cell_layer_is_highlighted(cell);
  int16_t bw = badge_width(b);
  draw_badge(ctx, GRect(PAD, (b.size.h - BADGE_HEIGHT) / 2, bw, BADGE_HEIGHT), it, hl);

  int16_t x = PAD + bw + 7;
  int16_t w = b.size.w - x - right_reserved - PAD - (right_reserved ? 3 : 0);
  graphics_context_set_text_color(ctx, hl ? GColorWhite : GColorBlack);
  draw_text(ctx, it->title, FONT_KEY_GOTHIC_18_BOLD, GRect(x, 2, w, 22), GTextAlignmentLeft);
  if (subtitle_override) {
    graphics_context_set_text_color(ctx, hl ? GColorWhite : COLOR_HIGHLIGHT);
    draw_text(ctx, subtitle_override, FONT_KEY_GOTHIC_14_BOLD, GRect(x, 24, w, 18), GTextAlignmentLeft);
  } else {
    graphics_context_set_text_color(ctx, hl ? GColorWhite : COLOR_SECONDARY);
    draw_text(ctx, it->subtitle, FONT_KEY_GOTHIC_14, GRect(x, 24, w, 18), GTextAlignmentLeft);
  }
}

// [badge] Destination / direction ............ 11 min ((•)
static void draw_departure(GContext *ctx, const Layer *cell, const View *v, const Item *it) {
  GRect b = layer_get_bounds(cell);
  bool hl = menu_cell_layer_is_highlighted(cell);
  bool live = it->key[0] == 'L';
  const int16_t time_w = 40;  // fits "min" plus the live icon beside it

  // The bus a leave alert is set for says when it will buzz.
  char buzz[24];
  const char *override = NULL;
  time_t depart;
  const char *trip;
  if (s_alert.active && parse_departure_key(it->key, &depart, &trip) && alert_matches(atoi(v->stop_id), trip)) {
    char clock[8];
    format_clock(alert_leave_time(), clock, sizeof(clock));
    snprintf(buzz, sizeof(buzz), "Buzz at %s", clock);
    override = buzz;
  }
  draw_badge_row(ctx, cell, it, time_w, override);

  int16_t x = b.size.w - PAD - time_w;
  graphics_context_set_text_color(ctx, hl ? GColorWhite : GColorBlack);

  // "11 Min" -> big "11" over a small "min"; "Due" and clock times ("12:42") as they are.
  const char *suffix = strstr(it->detail, " Min");
  int16_t icon_y;
  if (suffix) {
    char num[8];
    copy_field(num, sizeof(num), it->detail, suffix - it->detail);
    draw_text(ctx, num, FONT_KEY_GOTHIC_28_BOLD, GRect(x, -5, time_w, 32), GTextAlignmentRight);
    graphics_context_set_text_color(ctx, hl ? GColorWhite : COLOR_SECONDARY);
    draw_text(ctx, "min", FONT_KEY_GOTHIC_14, GRect(x, 27, time_w, 18), GTextAlignmentRight);
    icon_y = 30;
  } else {
    draw_text(ctx, it->detail, FONT_KEY_GOTHIC_18_BOLD, GRect(x - 8, 2, time_w + 8, 22), GTextAlignmentRight);
    icon_y = 27;
  }

  if (live && s_live_icon) {
    // Bottom-left of the time column, beside "min".
    tint_icon(s_live_icon, hl ? GColorWhite : COLOR_HIGHLIGHT);
    graphics_context_set_compositing_mode(ctx, GCompOpSet);
    int16_t icon_x = suffix ? b.size.w - PAD - 22 - LIVE_ICON_SIZE : b.size.w - PAD - LIVE_ICON_SIZE;
    graphics_draw_bitmap_in_rect(ctx, s_live_icon, GRect(icon_x, icon_y, LIVE_ICON_SIZE, LIVE_ICON_SIZE));
  }
}

// Title over a gray subtitle (stop lists).
static void draw_two_lines(GContext *ctx, const Layer *cell, const Item *it) {
  GRect b = layer_get_bounds(cell);
  bool hl = menu_cell_layer_is_highlighted(cell);
  const int16_t w = b.size.w - 2 * PAD;
  graphics_context_set_text_color(ctx, hl ? GColorWhite : GColorBlack);
  draw_text(ctx, it->title, FONT_KEY_GOTHIC_24_BOLD, GRect(PAD, -3, w, 28), GTextAlignmentLeft);
  graphics_context_set_text_color(ctx, hl ? GColorWhite : COLOR_SECONDARY);
  draw_text(ctx, it->subtitle, FONT_KEY_GOTHIC_18, GRect(PAD, 22, w, 22), GTextAlignmentLeft);
}

// Hairline under each unselected row.
static void draw_separator(GContext *ctx, const Layer *cell) {
  if (menu_cell_layer_is_highlighted(cell)) {
    return;
  }
  GRect b = layer_get_bounds(cell);
  graphics_context_set_stroke_color(ctx, COLOR_SEPARATOR);
  graphics_draw_line(ctx, GPoint(PAD, b.size.h - 1), GPoint(b.size.w - PAD, b.size.h - 1));
}

// Title, subtitle and detail on three lines.
static void draw_three_lines(GContext *ctx, const Layer *cell, const Item *it) {
  GRect b = layer_get_bounds(cell);
  bool hl = menu_cell_layer_is_highlighted(cell);
  const int16_t w = b.size.w - 2 * PAD;
  graphics_context_set_text_color(ctx, hl ? GColorWhite : GColorBlack);
  draw_text(ctx, it->title, FONT_KEY_GOTHIC_24_BOLD, GRect(PAD, -4, w, 28), GTextAlignmentLeft);
  draw_text(ctx, it->subtitle, FONT_KEY_GOTHIC_18, GRect(PAD, 21, w, 22), GTextAlignmentLeft);
  graphics_context_set_text_color(ctx, hl ? GColorWhite : COLOR_SECONDARY);
  draw_text(ctx, it->detail, FONT_KEY_GOTHIC_18, GRect(PAD, 39, w, 22), GTextAlignmentLeft);
}

// Loading / empty / error message: plain text on white, not a selected row.
static void draw_status(GContext *ctx, const Layer *cell, const char *status) {
  GRect b = layer_get_bounds(cell);
  graphics_context_set_fill_color(ctx, GColorWhite);
  graphics_fill_rect(ctx, b, 0, GCornerNone);
  graphics_context_set_text_color(ctx, COLOR_SECONDARY);
  graphics_draw_text(ctx, status, fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD),
                     GRect(3 * PAD, b.size.h / 4, b.size.w - 6 * PAD, b.size.h / 2),
                     GTextOverflowModeWordWrap, GTextAlignmentCenter, NULL);
}

// ---------------------------------------------------------------------------
// Menu callbacks (context is the View)
// ---------------------------------------------------------------------------
static uint16_t get_num_rows(MenuLayer *menu, uint16_t section, void *ctx) {
  View *v = ctx;
  return v->count > 0 ? v->count : 1;
}

static int16_t get_cell_height(MenuLayer *menu, MenuIndex *idx, void *ctx) {
  View *v = ctx;
  if (v->count == 0) {
    return layer_get_bounds(menu_layer_get_layer(menu)).size.h;  // whole screen for the message
  }
  switch (v->request) {
    case REQ_NONE: return ROW_HEIGHT_MAIN;
    case REQ_DEPARTURES: return ROW_HEIGHT_DEPARTURE;
    case REQ_FAV_ROUTES: return ROW_HEIGHT_BADGE;
    case REQ_ROUTE_STOPS: return ROW_HEIGHT_3LINE;
    default: return ROW_HEIGHT;
  }
}

static void draw_row(GContext *ctx, const Layer *cell, MenuIndex *idx, void *data) {
  View *v = data;
  if (v->count == 0) {
    draw_status(ctx, cell, v->status);
    return;
  }
  Item *it = &v->items[idx->row];
  switch (v->request) {
    case REQ_NONE: {
      int req = atoi(it->key);
      GBitmap *icon = req == REQ_ALERT ? s_main_icons[3]
                    : req == REQ_FAV_ROUTES ? s_main_icons[1]
                    : req == REQ_FAV_STOPS ? s_main_icons[2]
                    : s_main_icons[0];
      tint_icon(icon, menu_cell_layer_is_highlighted(cell) ? GColorWhite : GColorBlack);
      menu_cell_basic_draw(ctx, cell, it->title, it->subtitle, icon);
      break;
    }
    case REQ_DEPARTURES:
      draw_departure(ctx, cell, v, it);
      break;
    case REQ_FAV_ROUTES:
      draw_badge_row(ctx, cell, it, 0, NULL);
      break;
    case REQ_ROUTE_STOPS:
      draw_three_lines(ctx, cell, it);
      break;
    default:
      draw_two_lines(ctx, cell, it);
      break;
  }
  if (idx->row + 1 < v->count) {
    draw_separator(ctx, cell);
  }
}

static void on_select(MenuLayer *menu, MenuIndex *idx, void *ctx) {
  View *v = ctx;
  if (v->count == 0) {
    view_request(v);  // tapping a status message retries
    return;
  }
  Item *it = &v->items[idx->row];
  switch (v->request) {
    case REQ_NONE:
      if (atoi(it->key) == REQ_ALERT) {
        char stop_id[12];
        snprintf(stop_id, sizeof(stop_id), "%ld", (long)s_alert.stop_id);
        push_view(REQ_DEPARTURES, s_alert.stop_name, stop_id, s_alert.route);
      } else {
        push_view(atoi(it->key), it->title, "", "");
      }
      break;
    case REQ_DEPARTURES:
      alert_editor_open(v, it);
      break;
    case REQ_NEARBY:
    case REQ_FAV_STOPS:
      push_view(REQ_DEPARTURES, it->title, it->key, "");
      break;
    case REQ_ROUTE_STOPS:
      push_view(REQ_DEPARTURES, it->title, it->key, v->route);
      break;
    case REQ_FAV_ROUTES:
      push_view(REQ_ROUTE_STOPS, it->title, "", it->key);
      break;
    default:
      break;
  }
}

static void on_select_long(MenuLayer *menu, MenuIndex *idx, void *ctx) {
  View *v = ctx;
  if (v->request != REQ_NONE) {
    vibes_short_pulse();
    view_request(v);
  }
}

// ---------------------------------------------------------------------------
// View lifecycle
// ---------------------------------------------------------------------------
static void refresh_timer(void *data) {
  View *v = data;
  v->timer = app_timer_register(REFRESH_MS, refresh_timer, v);
  if (top_view() == v) {
    view_request(v);  // only refresh what's on screen
  }
}

static void minute_tick(struct tm *tick_time, TimeUnits units_changed) {
  View *v = top_view();
  if (v && v->title_bar) {
    layer_mark_dirty(v->title_bar);
  }
}

static void view_load(Window *window) {
  View *v = window_get_user_data(window);
  Layer *root = window_get_root_layer(window);
  GRect bounds = layer_get_bounds(root);
  window_set_background_color(window, GColorWhite);

  v->title_bar = layer_create_with_data(GRect(0, 0, bounds.size.w, TITLE_BAR_HEIGHT), sizeof(View *));
  *(View **)layer_get_data(v->title_bar) = v;
  layer_set_update_proc(v->title_bar, title_bar_update);
  layer_add_child(root, v->title_bar);

  v->menu = menu_layer_create(GRect(0, TITLE_BAR_HEIGHT, bounds.size.w, bounds.size.h - TITLE_BAR_HEIGHT));
  menu_layer_set_callbacks(v->menu, v, (MenuLayerCallbacks){
    .get_num_rows = get_num_rows,
    .get_cell_height = get_cell_height,
    .draw_row = draw_row,
    .select_click = on_select,
    .select_long_click = on_select_long,
  });
  menu_layer_set_normal_colors(v->menu, GColorWhite, GColorBlack);
  menu_layer_set_highlight_colors(v->menu, COLOR_HIGHLIGHT, GColorWhite);
  menu_layer_set_click_config_onto_window(v->menu, window);
  layer_add_child(root, menu_layer_get_layer(v->menu));

  view_request(v);
  if (v->request == REQ_DEPARTURES) {
    v->timer = app_timer_register(REFRESH_MS, refresh_timer, v);
  }
}

// Main menu rows; a fourth row appears while a leave alert is pending.
static void main_items_build(View *v) {
  static const struct { int req; const char *title; const char *subtitle; } main_items[] = {
    {REQ_NEARBY, "Nearby", "Stops around you"},
    {REQ_FAV_ROUTES, "Fav Routes", "Your saved routes"},
    {REQ_FAV_STOPS, "Fav Stops", "Your saved stops"},
  };
  memset(v->items, 0, sizeof(v->items));
  int n = 0;
  for (unsigned i = 0; i < ARRAY_LENGTH(main_items); i++, n++) {
    snprintf(v->items[n].key, KEY_LEN, "%d", main_items[i].req);
    copy_str(v->items[n].title, TITLE_LEN, main_items[i].title);
    copy_str(v->items[n].subtitle, SUBTITLE_LEN, main_items[i].subtitle);
  }
  if (s_alert.active) {
    char clock[8];
    format_clock(alert_leave_time(), clock, sizeof(clock));
    snprintf(v->items[n].key, KEY_LEN, "%d", REQ_ALERT);
    copy_str(v->items[n].title, TITLE_LEN, "Leave alert");
    snprintf(v->items[n].subtitle, SUBTITLE_LEN, "%s \u00b7 buzz at %s", s_alert.badge, clock);
    n++;
  }
  v->count = n;
}

static void view_appear(Window *window) {
  View *v = window_get_user_data(window);
  if (v->request == REQ_NONE) {
    main_items_build(v);  // the alert row may have come or gone
  }
  view_reload(v);  // also refreshes "Buzz at" on departures
}

static void view_unload(Window *window) {
  View *v = window_get_user_data(window);
  if (v->timer) {
    app_timer_cancel(v->timer);
  }
  menu_layer_destroy(v->menu);
  layer_destroy(v->title_bar);
  window_destroy(window);
  free(v);
}

static View *push_view(int request, const char *header, const char *stop_id, const char *route) {
  View *v = calloc(1, sizeof(View));
  if (!v) {
    APP_LOG(APP_LOG_LEVEL_ERROR, "Out of memory for view");
    return NULL;
  }
  v->request = request;
  copy_str(v->header, TITLE_LEN, header);
  copy_str(v->stop_id, KEY_LEN, stop_id);
  copy_str(v->route, KEY_LEN, route);

  if (request == REQ_NONE) {
    main_items_build(v);
  }

  v->window = window_create();
  window_set_user_data(v->window, v);
  window_set_window_handlers(v->window, (WindowHandlers){
    .load = view_load,
    .appear = view_appear,
    .unload = view_unload,
  });
  window_stack_push(v->window, true);
  return v;
}

// ---------------------------------------------------------------------------
// Leave-alert editor: pick a walk time for one departure
//   Up/Down: walk minutes   Select: set the alert   Hold Select: cancel an existing alert
// ---------------------------------------------------------------------------
typedef struct {
  Window *window;
  Layer *canvas;
  ActionBarLayer *action_bar;
  Item item;  // the departure row
  int32_t stop_id;
  char route[ROUTE_LEN];
  char stop_name[TITLE_LEN];
  time_t depart;
  char trip[TRIP_LEN];
  int walk_min;
  bool existing;  // editing the alert that's already set
} AlertEditor;

static AlertEditor *s_editor;

static void editor_update(Layer *layer, GContext *ctx) {
  AlertEditor *e = s_editor;
  GRect b = layer_get_bounds(layer);
  const int16_t w = b.size.w;
  graphics_context_set_fill_color(ctx, GColorWhite);
  graphics_fill_rect(ctx, b, 0, GCornerNone);

  // Title bar
  graphics_context_set_fill_color(ctx, COLOR_BAR);
  graphics_fill_rect(ctx, GRect(0, 0, w, TITLE_BAR_HEIGHT), 0, GCornerNone);
  graphics_context_set_text_color(ctx, GColorWhite);
  draw_text(ctx, "Leave alert", FONT_KEY_GOTHIC_18_BOLD, GRect(PAD, -1, w - 2 * PAD, 22), GTextAlignmentLeft);

  // Which bus: badge, destination, departure time
  int16_t y = TITLE_BAR_HEIGHT + 5;
  int16_t bw = badge_width(b);
  draw_badge(ctx, GRect(PAD, y + 4, bw, BADGE_HEIGHT), &e->item, false);
  char depart_clock[8], line[32];
  format_clock(e->depart, depart_clock, sizeof(depart_clock));
  int mins_away = (int)((e->depart - time(NULL) + 30) / 60);
  snprintf(line, sizeof(line), "Departs %s · %d min", depart_clock, mins_away < 0 ? 0 : mins_away);
  int16_t tx = PAD + bw + 6;
  graphics_context_set_text_color(ctx, GColorBlack);
  draw_text(ctx, e->item.title, FONT_KEY_GOTHIC_18_BOLD, GRect(tx, y - 2, w - tx - PAD, 22), GTextAlignmentLeft);
  graphics_context_set_text_color(ctx, COLOR_SECONDARY);
  draw_text(ctx, line, FONT_KEY_GOTHIC_14, GRect(tx, y + 18, w - tx - PAD, 18), GTextAlignmentLeft);
  y += 42;

  // Walk time
  graphics_context_set_stroke_color(ctx, COLOR_SEPARATOR);
  graphics_draw_line(ctx, GPoint(PAD, y), GPoint(w - PAD, y));
  draw_text(ctx, "Walk to stop", FONT_KEY_GOTHIC_14, GRect(0, y + 2, w, 18), GTextAlignmentCenter);
  char walk[12];
  snprintf(walk, sizeof(walk), "%d min", e->walk_min);
  graphics_context_set_text_color(ctx, GColorBlack);
  draw_text(ctx, walk, FONT_KEY_GOTHIC_28_BOLD, GRect(0, y + 14, w, 34), GTextAlignmentCenter);
  y += 50;

  // When it will buzz
  time_t leave = e->depart - e->walk_min * 60;
  if (leave <= time(NULL) + 5) {
    graphics_context_set_text_color(ctx, COLOR_ALERT);
    draw_text(ctx, "Leave now!", FONT_KEY_GOTHIC_18_BOLD, GRect(0, y, w, 22), GTextAlignmentCenter);
  } else {
    char clock[8], buzz[24];
    format_clock(leave, clock, sizeof(clock));
    snprintf(buzz, sizeof(buzz), "Buzz at %s", clock);
    graphics_context_set_text_color(ctx, COLOR_HIGHLIGHT);
    draw_text(ctx, buzz, FONT_KEY_GOTHIC_18_BOLD, GRect(0, y, w, 22), GTextAlignmentCenter);
  }
  y += 22;

  if (e->existing) {
    graphics_context_set_text_color(ctx, COLOR_SECONDARY);
    draw_text(ctx, "Hold Select to cancel", FONT_KEY_GOTHIC_14, GRect(0, y, w, 18), GTextAlignmentCenter);
  }
}

static void editor_change(int delta) {
  int m = s_editor->walk_min + delta;
  s_editor->walk_min = m < 0 ? 0 : m > MAX_WALK_MIN ? MAX_WALK_MIN : m;
  layer_mark_dirty(s_editor->canvas);
}

static void editor_up(ClickRecognizerRef r, void *ctx) { editor_change(1); }
static void editor_down(ClickRecognizerRef r, void *ctx) { editor_change(-1); }

static void editor_select(ClickRecognizerRef r, void *ctx) {
  AlertEditor *e = s_editor;
  persist_write_int(PERSIST_WALK_BASE + e->stop_id, e->walk_min);

  memset(&s_alert, 0, sizeof(s_alert));
  s_alert.stop_id = e->stop_id;
  s_alert.depart = (int32_t)e->depart;
  s_alert.walk_min = e->walk_min;
  copy_str(s_alert.route, ROUTE_LEN, e->route);
  copy_str(s_alert.trip, TRIP_LEN, e->trip);
  copy_str(s_alert.badge, BADGE_LEN, e->item.badge);
  s_alert.badge_color = e->item.badge_color.argb;
  s_alert.badge_dark_text = e->item.badge_dark_text;
  copy_str(s_alert.title, TITLE_LEN, e->item.title);
  copy_str(s_alert.stop_name, TITLE_LEN, e->stop_name);

  window_stack_remove(e->window, true);
  if (alert_schedule()) {
    vibes_short_pulse();  // confirmation
  } else {
    alert_fire();         // walk time already covers the wait: go now
  }
}

static void editor_cancel(ClickRecognizerRef r, void *ctx) {
  if (!s_editor->existing) {
    return;
  }
  alert_cancel();
  vibes_double_pulse();
  window_stack_remove(s_editor->window, true);
}

static void editor_click_config(void *ctx) {
  window_single_repeating_click_subscribe(BUTTON_ID_UP, 120, editor_up);
  window_single_repeating_click_subscribe(BUTTON_ID_DOWN, 120, editor_down);
  window_single_click_subscribe(BUTTON_ID_SELECT, editor_select);
  window_long_click_subscribe(BUTTON_ID_SELECT, 600, editor_cancel, NULL);
}

static void editor_load(Window *window) {
  AlertEditor *e = s_editor;
  Layer *root = window_get_root_layer(window);
  GRect b = layer_get_bounds(root);

  e->action_bar = action_bar_layer_create();
  action_bar_layer_set_background_color(e->action_bar, COLOR_BAR);
  tint_icon(s_action_up, GColorWhite);
  tint_icon(s_action_check, GColorWhite);
  tint_icon(s_action_down, GColorWhite);
  action_bar_layer_set_icon(e->action_bar, BUTTON_ID_UP, s_action_up);
  action_bar_layer_set_icon(e->action_bar, BUTTON_ID_SELECT, s_action_check);
  action_bar_layer_set_icon(e->action_bar, BUTTON_ID_DOWN, s_action_down);
  action_bar_layer_set_click_config_provider(e->action_bar, editor_click_config);

  e->canvas = layer_create(GRect(0, 0, b.size.w - ACTION_BAR_WIDTH, b.size.h));
  layer_set_update_proc(e->canvas, editor_update);
  layer_add_child(root, e->canvas);
  action_bar_layer_add_to_window(e->action_bar, window);
}

static void editor_unload(Window *window) {
  action_bar_layer_destroy(s_editor->action_bar);
  layer_destroy(s_editor->canvas);
  window_destroy(window);
  free(s_editor);
  s_editor = NULL;
}

static void alert_editor_open(View *from, const Item *it) {
  time_t depart;
  const char *trip;
  if (s_editor || !parse_departure_key(it->key, &depart, &trip)) {
    return;
  }
  AlertEditor *e = calloc(1, sizeof(AlertEditor));
  if (!e) {
    return;
  }
  s_editor = e;
  e->item = *it;
  e->stop_id = atoi(from->stop_id);
  copy_str(e->route, ROUTE_LEN, from->route);
  copy_str(e->stop_name, TITLE_LEN, from->alert_banner ? s_alert.stop_name : from->header);
  e->depart = depart;
  copy_str(e->trip, TRIP_LEN, trip);
  e->existing = s_alert.active && alert_matches(e->stop_id, trip);
  if (e->existing) {
    e->walk_min = s_alert.walk_min;
  } else {
    uint32_t key = PERSIST_WALK_BASE + e->stop_id;
    e->walk_min = persist_exists(key) ? persist_read_int(key) : DEFAULT_WALK_MIN;
  }

  e->window = window_create();
  window_set_window_handlers(e->window, (WindowHandlers){
    .load = editor_load,
    .unload = editor_unload,
  });
  window_stack_push(e->window, true);
}

// ---------------------------------------------------------------------------
// App lifecycle
// ---------------------------------------------------------------------------
int main(void) {
  app_message_register_inbox_received(inbox_received);
  app_message_register_outbox_failed(outbox_failed);
  app_message_open(INBOX_SIZE, OUTBOX_SIZE);

  s_main_icons[0] = gbitmap_create_with_resource(RESOURCE_ID_ICON_NEARBY);
  s_main_icons[1] = gbitmap_create_with_resource(RESOURCE_ID_ICON_ROUTES);
  s_main_icons[2] = gbitmap_create_with_resource(RESOURCE_ID_ICON_STOPS);
  s_main_icons[3] = gbitmap_create_with_resource(RESOURCE_ID_ICON_BELL);
  s_live_icon = gbitmap_create_with_resource(RESOURCE_ID_ICON_LIVE);
  s_action_up = gbitmap_create_with_resource(RESOURCE_ID_ACTION_UP);
  s_action_check = gbitmap_create_with_resource(RESOURCE_ID_ACTION_CHECK);
  s_action_down = gbitmap_create_with_resource(RESOURCE_ID_ACTION_DOWN);
  tick_timer_service_subscribe(MINUTE_UNIT, minute_tick);

  alert_load();
  wakeup_service_subscribe(wakeup_handler);

  push_view(REQ_NONE, "Metro Transit", "", "");
  if (launch_reason() == APP_LAUNCH_WAKEUP) {
    alert_fire();  // launched by the leave alert's wakeup
  }
  app_event_loop();
  window_stack_pop_all(false);  // unloads (and frees) every remaining view

  tick_timer_service_unsubscribe();
  for (unsigned i = 0; i < ARRAY_LENGTH(s_main_icons); i++) {
    gbitmap_destroy(s_main_icons[i]);
  }
  gbitmap_destroy(s_live_icon);
  gbitmap_destroy(s_action_up);
  gbitmap_destroy(s_action_check);
  gbitmap_destroy(s_action_down);
}
