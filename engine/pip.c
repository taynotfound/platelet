// Picture-in-picture. WebKitGTK has none, so this is ours: the page stays where it is, in its hidden
// window, and is told to show only the video, as large as the view. The hidden window gets the size of
// the small one, and the small one paints what the hidden one has drawn. The video is not loaded again,
// so position, sign-in and protection stay as they were.
#include "pip.h"
#include <math.h>
#include <string.h>

enum { EDGE = 10, BUTTON = 36 };

static const PipHost *host;
static char *script, *page_script, *world_name;

static struct {
    WebKitWebView *web; // NULL while nothing is open
    int id;
    GtkWidget *source, *window, *canvas;
    gulong damage;
    int vw, vh;
    bool playing, inside;
} pip;
// Asked for by the reader, not yet answered by any frame.
static struct { WebKitWebView *web; int id; GtkWidget *source; gint64 until; } wanted;
// Where the reader left the window, for the next time.
static int last_x = -1, last_y, last_width = 420;

static void tell(const char *format, ...) G_GNUC_PRINTF(1, 2);
static void tell(const char *format, ...) {
    va_list args;
    va_start(args, format);
    char *line = g_strdup_vprintf(format, args);
    va_end(args);
    host->say(line);
    g_free(line);
}

void pip_start(const PipHost *h) { host = h; }

void pip_script(const char *path, bool page) {
    char **to = page ? &page_script : &script;
    g_clear_pointer(to, g_free);
    g_file_get_contents(path, to, NULL, NULL);
}

#define FILL "position:fixed!important;inset:0!important;width:100vw!important;height:100vh!important;" \
    "min-width:0!important;min-height:0!important;max-width:none!important;max-height:none!important;" \
    "margin:0!important;padding:0!important;border:0!important;box-sizing:border-box!important;" \
    "transform:none!important;translate:none!important;scale:none!important;rotate:none!important;" \
    "display:block!important;visibility:visible!important;opacity:1!important;filter:none!important;" \
    "clip-path:none!important;z-index:2147483647!important;background:#000!important;object-fit:contain!important;"

void pip_dress(WebKitUserContentManager *m, const char *world) {
    static WebKitUserStyleSheet *fill;
    if (!fill) fill = webkit_user_style_sheet_new("[data-platelet-pip]{" FILL "}html:has([data-platelet-pip]){overflow:hidden!important}",
        WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES, WEBKIT_USER_STYLE_LEVEL_USER, NULL, NULL);
    webkit_user_content_manager_remove_style_sheet(m, fill);
    if (!script || !page_script) return;
    webkit_user_content_manager_add_style_sheet(m, fill);
    WebKitUserScript *ours = webkit_user_script_new_for_world(script, WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES,
        WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, world, NULL, NULL);
    webkit_user_content_manager_add_script(m, ours);
    webkit_user_script_unref(ours);
    WebKitUserScript *theirs = webkit_user_script_new(page_script, WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES,
        WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, NULL, NULL);
    webkit_user_content_manager_add_script(m, theirs);
    webkit_user_script_unref(theirs);
}

// Calls into our script in the main frame, which passes it on to the frames inside.
static void ask(WebKitWebView *web, const char *call) {
    char *code = g_strdup_printf("globalThis.plateletPip && plateletPip.%s", call);
    webkit_web_view_evaluate_javascript(web, code, -1, world_name, NULL, NULL, NULL, NULL);
    g_free(code);
}

bool pip_holds(GtkWidget *source) { return pip.web && pip.source == source; }
bool pip_open(WebKitWebView *web) { return pip.web == web; }
bool pip_has(WebKitWebView *web) { return g_object_get_data(G_OBJECT(web), "pip-video") != NULL; }

void pip_touched(WebKitWebView *web) {
    gint64 *at = g_object_get_data(G_OBJECT(web), "pip-touched");
    if (!at) g_object_set_data_full(G_OBJECT(web), "pip-touched", at = g_new(gint64, 1), g_free);
    *at = g_get_monotonic_time();
}

static void shut(void) {
    if (!pip.web) return;
    int x, y, w, h;
    gtk_window_get_position(GTK_WINDOW(pip.window), &x, &y);
    gtk_window_get_size(GTK_WINDOW(pip.window), &w, &h);
    last_x = x; last_y = y; last_width = w;
    int id = pip.id;
    if (g_signal_handler_is_connected(pip.source, pip.damage)) g_signal_handler_disconnect(pip.source, pip.damage);
    GtkWidget *window = pip.window;
    g_object_unref(pip.source);
    memset(&pip, 0, sizeof pip);
    gtk_widget_destroy(window);
    host->moved(id);
    tell("pip %d off", id);
}

void pip_drop(WebKitWebView *web) {
    if (wanted.web == web) wanted.web = NULL;
    g_object_set_data(G_OBJECT(web), "pip-video", NULL);
    if (pip.web == web) shut();
}

// Closes the window and tells the page to be itself again.
static void leave(bool pause) {
    if (!pip.web) return;
    ask(pip.web, pause ? "stop(true)" : "stop(false)");
    shut();
}

void pip_close(WebKitWebView *web) { if (pip.web == web) leave(true); }

static void back_to_tab(void) {
    tell("pip-tab %d", pip.id);
    leave(false);
}

// The three buttons: close at the top right, play and pause in the middle, back to the tab top left.
static void spot(int which, int w, int h, double *x, double *y) {
    *x = which == 0 ? w - BUTTON / 2.0 - 8 : which == 1 ? BUTTON / 2.0 + 8 : w / 2.0;
    *y = which == 2 ? h - BUTTON / 2.0 - 10 : BUTTON / 2.0 + 8;
}

static int button_at(double px, double py) {
    int w = gtk_widget_get_allocated_width(pip.canvas), h = gtk_widget_get_allocated_height(pip.canvas);
    for (int i = 0; i < 3; i++) {
        double x, y;
        spot(i, w, h, &x, &y);
        if (hypot(px - x, py - y) <= BUTTON / 2.0) return i;
    }
    return -1;
}

static gboolean on_draw(GtkWidget *canvas, cairo_t *cr, gpointer u) {
    (void)u;
    int w = gtk_widget_get_allocated_width(canvas), h = gtk_widget_get_allocated_height(canvas);
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_paint(cr);
    GdkWindow *g = gtk_widget_get_window(pip.source);
    cairo_surface_t *from = g ? gdk_offscreen_window_get_surface(g) : NULL;
    if (from) { cairo_set_source_surface(cr, from, 0, 0); cairo_paint(cr); }
    if (!pip.inside) return FALSE;
    for (int i = 0; i < 3; i++) {
        double x, y;
        spot(i, w, h, &x, &y);
        cairo_set_source_rgba(cr, 0.08, 0.06, 0.06, 0.7);
        cairo_arc(cr, x, y, BUTTON / 2.0, 0, 2 * G_PI);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, 1, 1, 1);
        cairo_set_line_width(cr, 2);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        if (i == 0) { // a cross
            cairo_move_to(cr, x - 6, y - 6); cairo_line_to(cr, x + 6, y + 6);
            cairo_move_to(cr, x + 6, y - 6); cairo_line_to(cr, x - 6, y + 6);
            cairo_stroke(cr);
        } else if (i == 1) { // an arrow back into a frame
            cairo_rectangle(cr, x - 9, y - 7, 18, 14); cairo_stroke(cr);
            cairo_move_to(cr, x + 5, y - 3); cairo_line_to(cr, x - 2, y + 3); cairo_stroke(cr);
            cairo_move_to(cr, x - 3, y - 2); cairo_line_to(cr, x - 3, y + 4); cairo_line_to(cr, x + 3, y + 4); cairo_stroke(cr);
        } else if (pip.playing) {
            cairo_rectangle(cr, x - 6, y - 7, 4, 14); cairo_rectangle(cr, x + 2, y - 7, 4, 14); cairo_fill(cr);
        } else {
            cairo_move_to(cr, x - 5, y - 8); cairo_line_to(cr, x + 8, y); cairo_line_to(cr, x - 5, y + 8); cairo_close_path(cr); cairo_fill(cr);
        }
    }
    return FALSE;
}

// The edge or corner under the pointer, or -1 away from all of them.
static int edge_at(double x, double y) {
    int w = gtk_widget_get_allocated_width(pip.canvas), h = gtk_widget_get_allocated_height(pip.canvas);
    int across = x < EDGE ? 0 : x > w - EDGE ? 2 : 1, down = y < EDGE ? 0 : y > h - EDGE ? 2 : 1;
    static const int edges[3][3] = {
        { GDK_WINDOW_EDGE_NORTH_WEST, GDK_WINDOW_EDGE_NORTH, GDK_WINDOW_EDGE_NORTH_EAST },
        { GDK_WINDOW_EDGE_WEST, -1, GDK_WINDOW_EDGE_EAST },
        { GDK_WINDOW_EDGE_SOUTH_WEST, GDK_WINDOW_EDGE_SOUTH, GDK_WINDOW_EDGE_SOUTH_EAST },
    };
    return edges[down][across];
}

static gboolean on_press(GtkWidget *w, GdkEventButton *e, gpointer u) {
    (void)w; (void)u;
    if (e->button != 1) return TRUE;
    if (e->type == GDK_2BUTTON_PRESS && button_at(e->x, e->y) < 0) { back_to_tab(); return TRUE; }
    if (e->type != GDK_BUTTON_PRESS) return TRUE;
    int b = button_at(e->x, e->y), edge = edge_at(e->x, e->y);
    if (b == 0) leave(true);
    else if (b == 1) back_to_tab();
    else if (b == 2) ask(pip.web, "toggle()");
    else if (edge >= 0) gtk_window_begin_resize_drag(GTK_WINDOW(pip.window), edge, 1, (int)e->x_root, (int)e->y_root, e->time);
    else gtk_window_begin_move_drag(GTK_WINDOW(pip.window), 1, (int)e->x_root, (int)e->y_root, e->time);
    return TRUE;
}

static gboolean on_key(GtkWidget *w, GdkEventKey *e, gpointer u) {
    (void)w; (void)u;
    if (e->keyval == GDK_KEY_Escape) leave(true);
    else if (e->keyval == GDK_KEY_Return) back_to_tab();
    else if (e->keyval == GDK_KEY_space || e->keyval == GDK_KEY_k) ask(pip.web, "toggle()");
    else if (e->keyval == GDK_KEY_Left) ask(pip.web, "seek(-5)");
    else if (e->keyval == GDK_KEY_Right) ask(pip.web, "seek(5)");
    return TRUE;
}

static gboolean on_cross(GtkWidget *w, GdkEventCrossing *e, gpointer u) {
    (void)u;
    pip.inside = e->type == GDK_ENTER_NOTIFY;
    gtk_widget_queue_draw(w);
    return FALSE;
}

static gboolean on_delete(GtkWidget *w, GdkEvent *e, gpointer u) { (void)w; (void)e; (void)u; leave(true); return TRUE; }

// The page takes the size of the small window.
static void on_size(GtkWidget *w, GdkRectangle *a, gpointer u) {
    (void)w; (void)u;
    int sw, sh;
    gtk_window_get_default_size(GTK_WINDOW(pip.source), &sw, &sh);
    if (sw == a->width && sh == a->height) return;
    gtk_window_set_default_size(GTK_WINDOW(pip.source), a->width, a->height);
    gtk_widget_queue_resize(pip.source);
}

static gboolean on_damage(GtkWidget *w, GdkEvent *e, gpointer u) {
    (void)w; (void)e; (void)u;
    gtk_widget_queue_draw(pip.canvas);
    return FALSE;
}

// The window keeps the video's shape.
static void shape(void) {
    GdkGeometry g = { .min_width = 200, .min_height = MAX(200 * pip.vh / pip.vw, 60), .min_aspect = (double)pip.vw / pip.vh, .max_aspect = (double)pip.vw / pip.vh };
    gtk_window_set_geometry_hints(GTK_WINDOW(pip.window), NULL, &g, GDK_HINT_MIN_SIZE | GDK_HINT_ASPECT);
}

static void open_window(void) {
    pip.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    GtkWindow *w = GTK_WINDOW(pip.window);
    // Window rules on Wayland go by this title.
    gtk_window_set_title(w, "Picture-in-Picture");
    gtk_window_set_decorated(w, FALSE);
    gtk_window_set_keep_above(w, TRUE);
    gtk_window_stick(w);
    pip.canvas = gtk_drawing_area_new();
    gtk_container_add(GTK_CONTAINER(pip.window), pip.canvas);
    gtk_widget_add_events(pip.canvas, GDK_BUTTON_PRESS_MASK | GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);
    g_signal_connect(pip.canvas, "draw", G_CALLBACK(on_draw), NULL);
    g_signal_connect(pip.canvas, "button-press-event", G_CALLBACK(on_press), NULL);
    g_signal_connect(pip.canvas, "enter-notify-event", G_CALLBACK(on_cross), NULL);
    g_signal_connect(pip.canvas, "leave-notify-event", G_CALLBACK(on_cross), NULL);
    g_signal_connect(pip.canvas, "size-allocate", G_CALLBACK(on_size), NULL);
    g_signal_connect(pip.window, "key-press-event", G_CALLBACK(on_key), NULL);
    g_signal_connect(pip.window, "delete-event", G_CALLBACK(on_delete), NULL);
    shape();
    GdkRectangle room = { 0, 0, 1280, 720 };
    GdkDisplay *d = gdk_display_get_default();
    GdkMonitor *m = gdk_display_get_primary_monitor(d);
    if (!m) m = gdk_display_get_monitor(d, 0);
    if (m) gdk_monitor_get_workarea(m, &room);
    int width = CLAMP(last_width, 200, room.width / 2), height = width * pip.vh / pip.vw;
    if (height > room.height / 2) { height = room.height / 2; width = height * pip.vw / pip.vh; }
    gtk_window_set_default_size(w, width, height);
    // Wayland ignores a position, and the compositor chooses.
    if (last_x < 0) gtk_window_move(w, room.x + room.width - width - 24, room.y + room.height - height - 24);
    else gtk_window_move(w, last_x, last_y);
    pip.damage = g_signal_connect(pip.source, "damage-event", G_CALLBACK(on_damage), NULL);
    gtk_widget_show_all(pip.window);
}

// What a frame's copy of our script says. The page cannot reach this: it lives in another world.
static void on_message(WebKitUserContentManager *m, WebKitJavascriptResult *r, gpointer u) {
    (void)m;
    WebKitWebView *web = u;
    char *line = jsc_value_to_string(webkit_javascript_result_get_js_value(r));
    int vw = 0, vh = 0, playing = 0;
    if (!strcmp(line, "video")) g_object_set_data(G_OBJECT(web), "pip-video", web);
    else if (sscanf(line, "open %d %d %d", &vw, &vh, &playing) == 3 && vw > 0 && vh > 0) {
        gint64 now = g_get_monotonic_time();
        gint64 *touched = g_object_get_data(G_OBJECT(web), "pip-touched");
        bool asked = wanted.web == web && now < wanted.until;
        // A page may ask only right after the reader pressed something in it.
        if (pip.web == web) goto done;
        if (!asked && !(touched && now - *touched < 5 * G_USEC_PER_SEC)) { ask(web, "stop(false)"); goto done; }
        GtkWidget *source = asked ? wanted.source : g_object_get_data(G_OBJECT(web), "pip-source");
        int id = asked ? wanted.id : GPOINTER_TO_INT(g_object_get_data(G_OBJECT(web), "pip-id"));
        wanted.web = NULL;
        if (!source) goto done;
        if (pip.web) leave(true);
        pip.web = web; pip.id = id; pip.source = g_object_ref(source);
        pip.vw = vw; pip.vh = vh; pip.playing = playing;
        webkit_web_view_set_zoom_level(web, 1);
        open_window();
        tell("pip %d on %s", id, GDK_IS_WINDOW(gtk_widget_get_window(pip.window)) && strstr(G_OBJECT_TYPE_NAME(gdk_display_get_default()), "Wayland") ? "wayland" : "x11");
    } else if (pip.web == web && sscanf(line, "play %d", &playing) == 1) {
        pip.playing = playing;
        gtk_widget_queue_draw(pip.canvas);
    } else if (pip.web == web && sscanf(line, "size %d %d", &vw, &vh) == 2 && vw > 0 && vh > 0 && (vw != pip.vw || vh != pip.vh)) {
        pip.vw = vw; pip.vh = vh;
        shape();
        int w = gtk_widget_get_allocated_width(pip.canvas);
        gtk_window_resize(GTK_WINDOW(pip.window), w, w * vh / vw);
    } else if (pip.web == web && !strcmp(line, "close")) leave(false);
done:
    g_free(line);
}

void pip_listen(WebKitWebView *web, const char *world) {
    if (!world_name) world_name = g_strdup(world);
    WebKitUserContentManager *m = webkit_web_view_get_user_content_manager(web);
    g_signal_connect(m, "script-message-received::pip", G_CALLBACK(on_message), web);
    webkit_user_content_manager_register_script_message_handler_in_world(m, "pip", world);
}

static gboolean nothing_came(gpointer u) {
    if (wanted.web && wanted.id == GPOINTER_TO_INT(u)) { wanted.web = NULL; tell("pip %d none", GPOINTER_TO_INT(u)); }
    return G_SOURCE_REMOVE;
}

void pip_toggle(int id, WebKitWebView *web, GtkWidget *source) {
    if (pip.web == web) { leave(false); return; }
    wanted.web = web; wanted.id = id; wanted.source = source;
    wanted.until = g_get_monotonic_time() + 4 * G_USEC_PER_SEC;
    ask(web, "start()");
    g_timeout_add(3500, nothing_came, GINT_TO_POINTER(id));
}
