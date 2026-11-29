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
//     Items are '\n'-separated records of '\t'-separated fields: key, title, subtitle[, detail].
//     The key is a stop id or route id, depending on the list; for departures it is "L" when the
//     time is a live (GPS-tracked) prediction. A detail adds a third line to the row.
// ---------------------------------------------------------------------------
enum {
  REQ_NONE = 0,  // main menu: static, no phone request
  REQ_NEARBY = 1,
  REQ_DEPARTURES = 2,
  REQ_FAV_STOPS = 3,
  REQ_FAV_ROUTES = 4,
  REQ_ROUTE_STOPS = 5,
};
enum { TYPE_ITEMS = 1, TYPE_ERROR = 2, TYPE_READY = 3 };

#define MAX_ITEMS 16
#define KEY_LEN 12
#define TITLE_LEN 40
#define SUBTITLE_LEN 56
#define DETAIL_LEN 32
#define ROW_HEIGHT 44
#define ROW_HEIGHT_3LINE 64
#define LIVE_ICON_SIZE 16
#define STATUS_LEN 96
#define INBOX_SIZE 2048
#define OUTBOX_SIZE 128
#define REFRESH_MS (30 * 1000)

typedef struct {
  char key[KEY_LEN];
  char title[TITLE_LEN];
  char subtitle[SUBTITLE_LEN];
  char detail[DETAIL_LEN];  // optional third line
} Item;

typedef struct {
  int request;            // REQ_* that fills this list
  char stop_id[KEY_LEN];  // for REQ_DEPARTURES
  char route[KEY_LEN];    // for REQ_ROUTE_STOPS, and filters REQ_DEPARTURES when set
  int32_t seq;            // id of the latest request; older responses are ignored
  Window *window;
  MenuLayer *menu;
  AppTimer *timer;
  Item items[MAX_ITEMS];
  int count;
  char header[TITLE_LEN];
  char status[STATUS_LEN];  // shown in place of the list when count == 0
} View;

static int32_t s_next_seq = 1;

// Main-menu icons, in menu order. 1-bit palettized: recolored to match the row's text.
static GBitmap *s_main_icons[3];
// Drawn at the right of live departure rows.
static GBitmap *s_live_icon;

static void push_view(int request, const char *header, const char *stop_id, const char *route);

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

// Parses '\n'/'\t' records of (key, title, subtitle, detail) into items.
static int parse_items(const char *payload, Item *items) {
  int n = 0;
  const char *p = payload;
  while (*p && n < MAX_ITEMS) {
    const char *line_end = strchr(p, '\n');
    if (!line_end) {
      line_end = p + strlen(p);
    }

    const char *fields[4] = {"", "", "", ""};
    size_t lens[4] = {0, 0, 0, 0};
    int nf = 0;
    const char *f = p;
    while (nf < 4 && f <= line_end) {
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

    p = *line_end ? line_end + 1 : line_end;
  }
  return n;
}

static View *top_view(void) {
  Window *w = window_stack_get_top_window();
  return w ? window_get_user_data(w) : NULL;
}

static const char *loading_text(int request) {
  switch (request) {
    case REQ_NEARBY: return "Finding nearby stops...";
    case REQ_ROUTE_STOPS: return "Finding stops on this route...";
    case REQ_FAV_STOPS:
    case REQ_FAV_ROUTES: return "Loading favorites...";
    default: return "Loading...";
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
// Menu callbacks (context is the View)
// ---------------------------------------------------------------------------
static uint16_t get_num_rows(MenuLayer *menu, uint16_t section, void *ctx) {
  View *v = ctx;
  return v->count > 0 ? v->count : 1;
}

static int16_t get_cell_height(MenuLayer *menu, MenuIndex *idx, void *ctx) {
  View *v = ctx;
  if (v->count == 0) {
    // One tall cell so a longer status message can wrap.
    GRect bounds = layer_get_bounds(menu_layer_get_layer(menu));
    return bounds.size.h - MENU_CELL_BASIC_HEADER_HEIGHT;
  }
  if (v->items[idx->row].detail[0]) {
    return ROW_HEIGHT_3LINE;
  }
  return PBL_IF_ROUND_ELSE(menu_layer_is_index_selected(menu, idx) ? 60 : ROW_HEIGHT, ROW_HEIGHT);
}

static int16_t get_header_height(MenuLayer *menu, uint16_t section, void *ctx) {
  return MENU_CELL_BASIC_HEADER_HEIGHT;
}

static void draw_header(GContext *gctx, const Layer *cell, uint16_t section, void *ctx) {
  View *v = ctx;
  menu_cell_basic_header_draw(gctx, cell, v->header);
}

// Paint every opaque palette entry of a palettized icon with `color`.
static void tint_icon(GBitmap *icon, GColor color) {
  if (!icon) {
    return;
  }
  GColor *palette = gbitmap_get_palette(icon);
  if (!palette) {
    return;
  }
  int entries = gbitmap_get_format(icon) == GBitmapFormat1BitPalette ? 2 : 0;
  for (int i = 0; i < entries; i++) {
    if (palette[i].a != 0) {
      palette[i] = color;
    }
  }
}

// Title, subtitle and detail on three lines (menu_cell_basic_draw only does two).
static void draw_three_lines(GContext *gctx, const Layer *cell, const Item *it) {
  GRect b = layer_get_bounds(cell);
  const int16_t x = 5, w = b.size.w - 10;
  GFont small = fonts_get_system_font(FONT_KEY_GOTHIC_18);
  graphics_draw_text(gctx, it->title, fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD), GRect(x, -4, w, 28),
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);
  graphics_draw_text(gctx, it->subtitle, small, GRect(x, 21, w, 22),
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);
  graphics_draw_text(gctx, it->detail, small, GRect(x, 39, w, 22),
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);
}

static void draw_row(GContext *gctx, const Layer *cell, MenuIndex *idx, void *ctx) {
  View *v = ctx;
  if (v->count == 0) {
    GRect bounds = grect_inset(layer_get_bounds(cell), GEdgeInsets(8));
    graphics_draw_text(gctx, v->status, fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD), bounds,
                       GTextOverflowModeWordWrap, GTextAlignmentCenter, NULL);
    return;
  }
  Item *it = &v->items[idx->row];
  GBitmap *icon = NULL;
  if (v->request == REQ_NONE && idx->row < ARRAY_LENGTH(s_main_icons)) {
    icon = s_main_icons[idx->row];
    tint_icon(icon, menu_cell_layer_is_highlighted(cell) ? GColorWhite : GColorBlack);
  }
  if (it->detail[0]) {
    draw_three_lines(gctx, cell, it);
    return;
  }
  menu_cell_basic_draw(gctx, cell, it->title, it->subtitle[0] ? it->subtitle : NULL, icon);

  if (v->request == REQ_DEPARTURES && it->key[0] == 'L' && s_live_icon) {
    GRect b = layer_get_bounds(cell);
    tint_icon(s_live_icon, menu_cell_layer_is_highlighted(cell) ? GColorWhite : GColorBlack);
    graphics_context_set_compositing_mode(gctx, GCompOpSet);
    graphics_draw_bitmap_in_rect(gctx, s_live_icon,
                                 GRect(b.size.w - LIVE_ICON_SIZE - 6, 7, LIVE_ICON_SIZE, LIVE_ICON_SIZE));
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
      push_view(atoi(it->key), it->title, "", "");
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

static void view_load(Window *window) {
  View *v = window_get_user_data(window);
  Layer *root = window_get_root_layer(window);
  v->menu = menu_layer_create(layer_get_bounds(root));
  menu_layer_set_callbacks(v->menu, v, (MenuLayerCallbacks){
    .get_num_rows = get_num_rows,
    .get_cell_height = get_cell_height,
    .get_header_height = get_header_height,
    .draw_header = draw_header,
    .draw_row = draw_row,
    .select_click = on_select,
    .select_long_click = on_select_long,
  });
#if defined(PBL_COLOR)
  menu_layer_set_highlight_colors(v->menu, GColorCobaltBlue, GColorWhite);
#endif
  menu_layer_set_click_config_onto_window(v->menu, window);
  layer_add_child(root, menu_layer_get_layer(v->menu));

  view_request(v);
  if (v->request == REQ_DEPARTURES) {
    v->timer = app_timer_register(REFRESH_MS, refresh_timer, v);
  }
}

static void view_unload(Window *window) {
  View *v = window_get_user_data(window);
  if (v->timer) {
    app_timer_cancel(v->timer);
  }
  menu_layer_destroy(v->menu);
  window_destroy(window);
  free(v);
}

static void push_view(int request, const char *header, const char *stop_id, const char *route) {
  View *v = calloc(1, sizeof(View));
  if (!v) {
    APP_LOG(APP_LOG_LEVEL_ERROR, "Out of memory for view");
    return;
  }
  v->request = request;
  copy_str(v->header, TITLE_LEN, header);
  copy_str(v->stop_id, KEY_LEN, stop_id);
  copy_str(v->route, KEY_LEN, route);

  if (request == REQ_NONE) {
    static const struct { int req; const char *title; const char *subtitle; } main_items[] = {
      {REQ_NEARBY, "Nearby", "Stops around you"},
      {REQ_FAV_ROUTES, "Fav Routes", "Your saved routes"},
      {REQ_FAV_STOPS, "Fav Stops", "Your saved stops"},
    };
    for (unsigned i = 0; i < ARRAY_LENGTH(main_items); i++) {
      snprintf(v->items[i].key, KEY_LEN, "%d", main_items[i].req);
      copy_str(v->items[i].title, TITLE_LEN, main_items[i].title);
      copy_str(v->items[i].subtitle, SUBTITLE_LEN, main_items[i].subtitle);
    }
    v->count = ARRAY_LENGTH(main_items);
  }

  v->window = window_create();
  window_set_user_data(v->window, v);
  window_set_window_handlers(v->window, (WindowHandlers){
    .load = view_load,
    .unload = view_unload,
  });
  window_stack_push(v->window, true);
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
  s_live_icon = gbitmap_create_with_resource(RESOURCE_ID_ICON_LIVE);

  push_view(REQ_NONE, "Metro Transit", "", "");
  app_event_loop();
  window_stack_pop_all(false);  // unloads (and frees) every remaining view

  for (unsigned i = 0; i < ARRAY_LENGTH(s_main_icons); i++) {
    gbitmap_destroy(s_main_icons[i]);
  }
  gbitmap_destroy(s_live_icon);
}
