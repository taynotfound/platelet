// platelet-webkit: runs WebKitGTK offscreen for the browser, which draws the result as a texture.
//
// Started with a private folder: it connects to the socket `s` in there, where commands arrive and
// events leave, one per line. Pixels go through a shared file, `frames`, two buffers deep: `frame` names the buffer just filled, and that buffer is not touched
// again until `ack`. Only the selected view is drawn.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <math.h>
#include <errno.h>
#include <fcntl.h>
#include "names.h"
#include "keys.h"
#include "shelf.h"
#include "signins.h"
#include "ext.h"
#include "guard.h"
#include "ime.h"
#include "pip.h"
#include "direct.h"
#include "resume.h"
#include "song.h"
#include "way.h"
#include <gtk/gtk.h>
#include <malloc.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <webkit2/webkit2.h>

#define MAX_W 4096
#define MAX_H 2304
#define BUFFER_BYTES ((size_t)MAX_W * MAX_H * 4)
#define MAX_VIEWS 64

typedef struct {
    int id; // 0 when free
    GtkWidget *window;
    WebKitWebView *web;
    WebKitOptionMenu *menu;
    struct Spot *spot; // the page's own menu, while it is open
    bool own;  // shows an extension's page, not the web
    bool muted, quiet; // the tab, and the site, are to be silent
    bool typed; // keys were pressed since the page came
    gint64 chose; // when it was last given files to send, or 0
    int sending; // requests under way that may carry them
    bool must; // told to sleep even with files picked in it
    bool alone; // a private tab: nothing of it is kept, and extensions do not see it
    int jar;    // the container it belongs to, or 0
    char *posted; // where the page last sent a form
    bool hushed; // the reader wants no more questions from this page
    char *sought; // what is searched for in the page
    char *vouched; // the certificate that was let through last, as it is named in `decided`
    bool filtered; // the ad filter is on
    bool gpu; // the page has asked for WebGPU
    bool brisk; // the graphics card draws it
    int pointer; // the kind of pointer the page wants, see pointer_kind
    char *over;  // the link under it
    gint64 beat, first_beat; // when it last drew, and when it began to draw without a pause
    int beats; // how often it has drawn since then
    gint64 effort, effort_at; // the processor time its process had used, and when that was asked
    gint64 came; // when the page came
    bool told_slow; // it was found too slow already
    char *at;      // its last address, as WebKit forgets it when the process of the page ends
    gint64 fell;   // when that last happened
    int bared;     // how often it was loaded again because WebGL had nothing to draw with
    bool renewed; // its process was ended on purpose
    bool kin; // shares its process with the page that opened it, or that it opened
} View;

// An entry of the page's menu: what it does, and for an extension's entry whose it is.
typedef struct { char *label, *act, *ext; } Entry;
typedef struct Spot { int id, x, y; char *link, *image, *selection, *page; bool editable, selected; GPtrArray *entries; } Spot;

// The browser's tabs in order, as it last listed them. It has tabs that no view here belongs to.
typedef struct { int id; char *url, *title; } Tab;
static GPtrArray *tab_list;
static int front, last_web;
static int menu_x, menu_y;

static View views[MAX_VIEWS];
// What one window of the browser shows: the page in front, the one beside it when two are shown at once and whether
// that is the left one, its size, and which of its two pictures is next. `screen N` says whose the next lines are.
enum { SCREENS = 4 };
typedef struct {
    View *active, *beside;
    bool beside_left, waiting, dirty, paint_queued;
    int width, height, buffer;
} Screen;
static Screen screens[SCREENS] = { { .width = 800, .height = 600 }, { .width = 800, .height = 600 }, { .width = 800, .height = 600 }, { .width = 800, .height = 600 } };
static Screen *scr = screens;
// The one that shows `v`, or the one spoken to.
static Screen *screen_of(const View *v) {
    for (int i = 0; i < SCREENS; i++) if (v && (screens[i].active == v || screens[i].beside == v)) return &screens[i];
    return scr;
}
// Pictures 2 and 3 are the side panel's.
static int picture(void) { int n = (int)(scr - screens); return (n ? 2 + 2 * n : 0) + scr->buffer; }
static View *held_by; // the page the mouse was pressed in, until it is let go
enum { GAP = 4 };
static uint8_t *pixels;
static guint32 buttons;
static double zoom = 1;
// On a screen of more dots each view is this many times smaller than its part of the frame and WebKit draws
// it with as many dots to a point, so pictures and canvases are sharp. GTK 3 knows whole numbers only: at 150 %
// it is 2, with a smaller zoom to make up for it. devicePixelRatio counts the zoom and is right either way,
// but which picture of a `srcset` a page loads, and its media queries, go by this number alone.
static int dense = 1;
static double level(double z) { return CLAMP(z / dense, 0.1, 8); }
static int points(int dots) { return (dots + dense - 1) / dense; }
static WebKitWebContext *context, *lone; // `lone` serves private tabs and lives only in memory
static int popup_id;
static WebKitUserContentFilterStore *filter_store;
static WebKitUserContentFilter *filter;
static bool block_on = true, dark_on = true;
static char **undark;  // patterns of the sites that stay as they are
static char *dark_script;
static bool sponsor_on = true;
static char *sponsor_script;
static bool tube_on = true;
static char *store_script;
static char *tube_script;
static char *ads_script, *typed_script, *gpu_script;
static bool vault_open;
static char *tube_parts; // which parts of it are on, as words
// Sites the browser shows in its own engine, each between spaces.
static char *light_sites, **media_sites;
// Scripts of ours run in their own world, out of reach of the page's.
#define WORLD "platelet"

static FILE *events;

// One event line. Line breaks inside values would split it, so they become spaces.
static void say(const char *format, ...) {
    va_list args;
    va_start(args, format);
    char *line = g_strdup_vprintf(format, args);
    va_end(args);
    for (char *c = line; *c; c++) if (*c == '\n' || *c == '\r') *c = ' ';
    if (events) { fputs(line, events); fputc('\n', events); fflush(events); }
    g_free(line);
}

// Text that may span lines travels with `\n` and `\\` written out.
static char *unescape(const char *s) {
    GString *out = g_string_new(NULL);
    for (; *s; s++) {
        if (*s == '\\' && s[1]) { s++; g_string_append_c(out, *s == 'n' ? '\n' : *s == 't' ? '\t' : *s); }
        else g_string_append_c(out, *s);
    }
    return g_string_free(out, FALSE);
}

static char *escape(const char *s) {
    GString *out = g_string_new(NULL);
    for (; *s; s++) {
        if (*s == '\\') g_string_append(out, "\\\\");
        else if (*s == '\n') g_string_append(out, "\\n");
        else g_string_append_c(out, *s);
    }
    return g_string_free(out, FALSE);
}

static bool on_web(const char *url) { return url && (g_str_has_prefix(url, "https://") || g_str_has_prefix(url, "http://")); }

static View *find(int id) {
    for (int i = 0; i < MAX_VIEWS; i++) if (views[i].id == id && id != 0) return &views[i];
    return NULL;
}

static View *view_of(WebKitWebView *web) {
    for (int i = 0; i < MAX_VIEWS; i++) if (views[i].id && views[i].web == web) return &views[i];
    return NULL;
}

// A window that is drawn in memory. GtkOffscreenWindow does the same, but WebKit takes a page in one
// for a page without a window, and never loads its videos.
typedef struct { GtkWindow parent; } Hidden;
typedef struct { GtkWindowClass parent; } HiddenClass;
G_DEFINE_TYPE(Hidden, hidden, GTK_TYPE_WINDOW)

// WebKit asks GTK for the scale of its widget, and GTK has none for a window in memory. This one is found
// first, answers for those, and passes every other question on.
G_MODULE_EXPORT gint gtk_widget_get_scale_factor(GtkWidget *w) {
    static gint (*real)(GtkWidget *);
    if (!real) real = (gint (*)(GtkWidget *))dlsym(RTLD_NEXT, "gtk_widget_get_scale_factor");
    return G_TYPE_CHECK_INSTANCE_TYPE(gtk_widget_get_toplevel(w), hidden_get_type()) ? dense : real(w);
}

static void stale(GdkWindow *g, cairo_region_t *part);

static void hidden_realize(GtkWidget *w) {
    gtk_widget_set_realized(w, TRUE);
    int cw, ch;
    gtk_window_get_default_size(GTK_WINDOW(w), &cw, &ch);
    gtk_widget_set_allocation(w, &(GtkAllocation){ 0, 0, MAX(cw, 1), MAX(ch, 1) });
    GdkWindowAttr a = { .width = MAX(cw, 1), .height = MAX(ch, 1), .window_type = GDK_WINDOW_OFFSCREEN, .wclass = GDK_INPUT_OUTPUT,
        .visual = gtk_widget_get_visual(w), .event_mask = gtk_widget_get_events(w) | GDK_EXPOSURE_MASK };
    GdkWindow *g = gdk_window_new(gtk_widget_get_parent_window(w), &a, GDK_WA_VISUAL);
    gtk_widget_set_window(w, g);
    gtk_widget_register_window(w, g);
    gdk_window_set_invalidate_handler(g, stale);
    GtkWidget *child = gtk_bin_get_child(GTK_BIN(w));
    if (child) gtk_widget_set_parent_window(child, g);
}

static void hidden_allocate(GtkWidget *w, GtkAllocation *a) {
    gtk_widget_set_allocation(w, a);
    if (gtk_widget_get_realized(w)) gdk_window_move_resize(gtk_widget_get_window(w), a->x, a->y, a->width, a->height);
    GtkWidget *child = gtk_bin_get_child(GTK_BIN(w));
    if (child && gtk_widget_get_visible(child)) gtk_widget_size_allocate(child, &(GtkAllocation){ 0, 0, a->width, a->height });
}

static void hidden_fit(GtkContainer *c) {
    int w, h;
    gtk_window_get_default_size(GTK_WINDOW(c), &w, &h);
    // GTK wants a widget measured before it is given a size.
    GtkRequisition r;
    gtk_widget_get_preferred_size(GTK_WIDGET(c), &r, NULL);
    gtk_widget_size_allocate(GTK_WIDGET(c), &(GtkAllocation){ 0, 0, MAX(w, 1), MAX(h, 1) });
}

static void hidden_show(GtkWidget *w) {
    GTK_WIDGET_CLASS(g_type_class_peek(GTK_TYPE_WIDGET))->show(w);
    gtk_widget_realize(w);
    hidden_fit(GTK_CONTAINER(w));
    gtk_widget_map(w);
}

static void hidden_map(GtkWidget *w) {
    gtk_widget_set_mapped(w, TRUE);
    GtkWidget *child = gtk_bin_get_child(GTK_BIN(w));
    if (child && gtk_widget_get_visible(child)) gtk_widget_map(child);
    gdk_window_show(gtk_widget_get_window(w));
}

static void hidden_unmap(GtkWidget *w) {
    gtk_widget_set_mapped(w, FALSE);
    GtkWidget *child = gtk_bin_get_child(GTK_BIN(w));
    if (child) gtk_widget_unmap(child);
    gdk_window_hide(gtk_widget_get_window(w));
}

static void hidden_hide(GtkWidget *w) {
    GTK_WIDGET_CLASS(g_type_class_peek(GTK_TYPE_WIDGET))->hide(w);
    if (gtk_widget_get_mapped(w)) gtk_widget_unmap(w);
}

static void hidden_class_init(HiddenClass *c) {
    GtkWidgetClass *w = GTK_WIDGET_CLASS(c);
    w->realize = hidden_realize;
    w->show = hidden_show;
    w->hide = hidden_hide;
    w->map = hidden_map;
    w->unmap = hidden_unmap;
    w->size_allocate = hidden_allocate;
    GTK_CONTAINER_CLASS(c)->check_resize = hidden_fit;
}
static void hidden_init(Hidden *h) { (void)h; }

static void focus(View *v, bool in);
static void in_sight(void);

// The side panel's page. It has a size of its own and is painted into two buffers of its own, as
// it shows beside whatever is in front, which may not be drawn by this engine at all.
static View *aside;
static int aside_w = 1, aside_h = 1;
static bool aside_dirty, aside_waiting, aside_queued;
static int aside_buffer;

// The part of the frame a page has.
static void area(const View *v, int *x, int *w) {
    const Screen *scr = screen_of(v);
    *x = 0;
    *w = scr->width;
    if (v == aside) { *w = aside_w; return; }
    if (!scr->beside || !scr->active || (v != scr->active && v != scr->beside)) return;
    int left = MAX((scr->width - GAP) / 2, 1);
    bool first = v == scr->beside ? scr->beside_left : !scr->beside_left;
    *x = first ? 0 : left + GAP;
    *w = first ? left : MAX(scr->width - GAP - left, 1);
}

static int left_of(const View *v) { int x, w; area(v, &x, &w); return x; }

// WebKit draws straight into the frame. The window's own picture lies with the X server, and fetching a large one
// from there takes longer than a screen shows it.
static void draw_view(cairo_t *cr, View *v, int x) {
    cairo_translate(cr, x, 0);
    cairo_scale(cr, dense, dense);
    gtk_widget_draw(GTK_WIDGET(v->web), cr);
    if (pip_holds(v->window)) return;
    // GTK need not draw it once more on its own clock.
    GdkWindow *drawn[] = { gtk_widget_get_window(GTK_WIDGET(v->web)), gtk_widget_get_window(v->window) };
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    for (size_t i = 0; i < G_N_ELEMENTS(drawn); i++) {
        cairo_region_t *had = drawn[i] ? gdk_window_get_update_area(drawn[i]) : NULL;
        if (had) cairo_region_destroy(had);
    }
    G_GNUC_END_IGNORE_DEPRECATIONS
}

static void draw_page(cairo_t *cr, View *v) {
    int x, w;
    area(v, &x, &w);
    if (!gtk_widget_get_mapped(v->window) || pip_holds(v->window)) return;
    cairo_save(cr);
    cairo_rectangle(cr, x, 0, w, scr->height);
    cairo_clip(cr);
    draw_view(cr, v, x);
    cairo_restore(cr);
}

static void want_paint(void);

// The window has taken a picture that stayed on the graphics card.
static int direct_id; // whose picture that was
static void after_direct(void) {
    Screen *had = scr;
    scr = &screens[0];
    scr->waiting = false;
    if (scr->dirty) want_paint();
    scr = had;
}

// For a page alone in full screen: its picture stays on the card. False if there is no new one, or no way for it.
static bool paint_direct(int w, int h) {
    if (scr != &screens[0] || scr->beside || !direct_on() || pip_holds(scr->active->window)) return false;
    // Only the card makes pictures that can stay on it. Trying with others drew the page once more each time, without end.
    if (webkit_settings_get_hardware_acceleration_policy(webkit_web_view_get_settings(scr->active->web)) == WEBKIT_HARDWARE_ACCELERATION_POLICY_NEVER) return false;
    static uint32_t dot;
    cairo_surface_t *surface = cairo_image_surface_create_for_data((uint8_t *)&dot, CAIRO_FORMAT_ARGB32, 1, 1, 4);
    cairo_t *cr = cairo_create(surface);
    direct_begin(w, h);
    draw_page(cr, scr->active);
    int which = direct_end();
    cairo_destroy(cr);
    cairo_surface_finish(surface);
    cairo_surface_destroy(surface);
    if (which < 0) return false;
    direct_id = scr->active->id;
    scr->waiting = true;
    say("direct %d %d %d %d", direct_id, which, w, h);
    return true;
}

static gboolean paint_now(void) {
    scr->paint_queued = false;
    if (!scr->active || scr->waiting || !scr->dirty) return G_SOURCE_REMOVE;
    if (!gtk_widget_get_mapped(scr->active->window)) return G_SOURCE_REMOVE;
    scr->dirty = false;
    int w = MIN(scr->width, MAX_W), h = MIN(scr->height, MAX_H);
    if (paint_direct(w, h)) return G_SOURCE_REMOVE;
    uint8_t *to = pixels + (size_t)picture() * BUFFER_BYTES;
    cairo_surface_t *surface = cairo_image_surface_create_for_data(to, CAIRO_FORMAT_ARGB32, w, h, w * 4);
    cairo_t *cr = cairo_create(surface);
    // The page covers all of it. Only a part it may not have drawn yet needs a ground, so the same page at the same
    // size goes over its own last picture: at full screen, white alone takes a tenth of the time there is for one.
    static struct { int id, w, h; } had[2 + 2 * SCREENS];
    int id = scr->beside || pip_holds(scr->active->window) ? 0 : scr->active->id, at = picture();
    if (!id || had[at].id != id || had[at].w != w || had[at].h != h) {
        if (scr->beside) cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); else cairo_set_source_rgb(cr, 1, 1, 1);
        cairo_paint(cr);
    }
    had[at].id = id;
    had[at].w = w;
    had[at].h = h;
    direct_plain(scr->active->id == direct_id);
    draw_page(cr, scr->active);
    direct_plain(false);
    if (scr->beside) draw_page(cr, scr->beside);
    cairo_destroy(cr);
    cairo_surface_finish(surface);
    // Its last picture never came into memory, and there was no new one.
    if (scr->active->id == direct_id && !scr->beside) direct_read(to, w, h);
    cairo_surface_destroy(surface);
    scr->waiting = true;
    say("frame %d %d %d %d", scr->active->id, picture(), w, h);
    scr->buffer ^= 1;
    return G_SOURCE_REMOVE;
}

static gboolean paint(gpointer which) {
    Screen *had = scr;
    scr = which;
    gboolean more = paint_now();
    scr = had;
    return more;
}

static gboolean paint_aside(gpointer unused) {
    (void)unused;
    aside_queued = false;
    if (!aside || aside_waiting || !aside_dirty) return G_SOURCE_REMOVE;
    if (!gtk_widget_get_mapped(aside->window)) return G_SOURCE_REMOVE;
    aside_dirty = false;
    uint8_t *to = pixels + (size_t)(2 + aside_buffer) * BUFFER_BYTES;
    cairo_surface_t *surface = cairo_image_surface_create_for_data(to, CAIRO_FORMAT_ARGB32, aside_w, aside_h, aside_w * 4);
    cairo_t *cr = cairo_create(surface);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_paint(cr);
    draw_view(cr, aside, 0);
    cairo_destroy(cr);
    cairo_surface_finish(surface);
    cairo_surface_destroy(surface);
    aside_waiting = true;
    say("aside-frame %d %d %d %d", aside->id, aside_buffer, aside_w, aside_h);
    aside_buffer ^= 1;
    return G_SOURCE_REMOVE;
}

static void want_aside(void) {
    aside_dirty = true;
    if (!aside_queued && !aside_waiting) {
        aside_queued = true;
        g_idle_add_full(GDK_PRIORITY_REDRAW + 10, paint_aside, NULL, NULL);
    }
}

// `aside ID W H ZOOM` puts page ID in the side panel at that size; `aside 0` puts it away.
static void set_aside(View *v, const char *arg) {
    int w = 0, h = 0;
    double z = 1;
    char *end = NULL;
    if (v && sscanf(arg, "%d %d", &w, &h) == 2) {
        const char *at = strchr(arg, ' ');
        at = at ? strchr(at + 1, ' ') : NULL;
        if (at) z = g_ascii_strtod(at + 1, &end);
    }
    View *had = aside;
    aside = w > 0 && h > 0 ? v : NULL;
    if (had && had != aside) focus(had, false);
    if (!aside) return;
    aside_w = CLAMP(w, 1, MAX_W);
    aside_h = CLAMP(h, 1, MAX_H);
    gtk_window_set_default_size(GTK_WINDOW(v->window), points(aside_w), points(aside_h));
    gtk_widget_queue_resize(v->window);
    webkit_web_view_set_zoom_level(v->web, level(z));
    gtk_widget_queue_draw(GTK_WIDGET(v->web));
    want_aside();
}

static void want_paint(void) {
    scr->dirty = true;
    if (!scr->paint_queued && !scr->waiting) {
        scr->paint_queued = true;
        g_idle_add_full(GDK_PRIORITY_REDRAW + 10, paint, scr, NULL);
    }
}

// A page the graphics card draws takes up to 90 MB more, for the driver alone, and most pages are as quick
// without. So each starts without, and gets the card when it keeps drawing, cannot keep up and is busy with it.
// WebKit's page process ends if a page in it is given the card later, so that needs a new process, and the page is
// loaded anew: by itself only while it is fresh and nothing was done in it. Its site has the card from then on.
#define PAUSE (G_USEC_PER_SEC / 4)
#define TRIAL (G_USEC_PER_SEC * 3 / 2)
#define FRESH (G_USEC_PER_SEC * 10)
#define SMOOTH 22
static GHashTable *brisk_sites, *frail_sites; // `frail`: the page process ended while it had the card
static const char *const brisk_known[] = { "youtube.com", "youtube-nocookie.com", "twitch.tv", "vimeo.com", "figma.com", "shadertoy.com", NULL };

static void set_card(View *v, bool on) {
    v->brisk = on;
    webkit_settings_set_hardware_acceleration_policy(webkit_web_view_get_settings(v->web),
        on ? WEBKIT_HARDWARE_ACCELERATION_POLICY_ALWAYS : WEBKIT_HARDWARE_ACCELERATION_POLICY_NEVER);
}

static char *brisk_name(const char *url) {
    GUri *at = url ? g_uri_parse(url, G_URI_FLAGS_PARSE_RELAXED, NULL) : NULL;
    char *host = at && g_uri_get_host(at) && *g_uri_get_host(at) ? g_ascii_strdown(g_uri_get_host(at), -1) : NULL;
    if (at) g_uri_unref(at);
    return host;
}

static bool brisk_site(const char *url) {
    char *host = brisk_name(url);
    bool frail = host && frail_sites && g_hash_table_contains(frail_sites, host);
    bool is = host && !frail && brisk_sites && g_hash_table_contains(brisk_sites, host);
    for (int i = 0; host && !frail && brisk_known[i] && !is; i++) {
        size_t n = strlen(brisk_known[i]), h = strlen(host);
        is = h >= n && !strcmp(host + h - n, brisk_known[i]) && (h == n || host[h - n - 1] == '.');
    }
    g_free(host);
    return is;
}

// The pages of `host` get the card from the start: the app saw a film there.
static void card_site(const char *host) {
    if (!*host || (frail_sites && g_hash_table_contains(frail_sites, host))) return;
    if (!brisk_sites) brisk_sites = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    if (g_hash_table_size(brisk_sites) < 1000) g_hash_table_add(brisk_sites, g_ascii_strdown(host, -1));
}

// Loads `url` in a new page process that has the card.
static void renew(View *v, const char *url, bool card) {
    char *to = g_strdup(url);
    webkit_web_view_stop_loading(v->web);
    v->renewed = true;
    webkit_web_view_terminate_web_process(v->web);
    set_card(v, card);
    webkit_web_view_load_uri(v->web, to);
    g_free(to);
}

static void need_card(View *v) {
    const char *url = webkit_web_view_get_uri(v->web);
    char *host = brisk_name(url);
    if (!host || v->told_slow || (frail_sites && g_hash_table_contains(frail_sites, host))) { g_free(host); return; }
    if (!brisk_sites) brisk_sites = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    if (!v->alone && g_hash_table_size(brisk_sites) < 1000) g_hash_table_add(brisk_sites, host); else g_free(host);
    v->told_slow = true;
    if (g_get_monotonic_time() - v->came < FRESH && !v->typed && !v->posted && !v->chose && !v->sending) renew(v, url, true);
    else if (!v->alone) say("slow %d", v->id);
}

// How pages get at WebGL: with the graphics drivers as the system has them, with Mesa's alone, or not at all. The
// next one is taken when a page finds no drawing context, see page.c. Laptops and computers with two cards have
// two drivers, and the first may be one that cannot draw here.
#define VENDORS "__EGL_VENDOR_LIBRARY_FILENAMES"
static enum { AS_IS, MESA, NO_WEBGL } webgl_way;

static char *mesa_driver(void) {
    static const char *const folders[] = { "/etc/glvnd/egl_vendor.d", "/usr/share/glvnd/egl_vendor.d", "/usr/local/share/glvnd/egl_vendor.d" };
    char *found = NULL;
    for (size_t i = 0; i < G_N_ELEMENTS(folders) && !found; i++) {
        GDir *d = g_dir_open(folders[i], 0, NULL);
        for (const char *n; d && !found && (n = g_dir_read_name(d));) if (strstr(n, "mesa") && g_str_has_suffix(n, ".json")) found = g_build_filename(folders[i], n, NULL);
        if (d) g_dir_close(d);
    }
    return found;
}

// With two cards, GL takes NVIDIA's driver by itself. When all screens hang on the other card, each picture would
// have to cross over, which costs more than that card saves.
static bool screens_elsewhere(void) {
    bool nvidia = false, other = false;
    GDir *d = g_dir_open("/sys/class/drm", 0, NULL);
    for (const char *n; d && (n = g_dir_read_name(d));) {
        // card1-eDP-1
        if (!g_str_has_prefix(n, "card") || !strchr(n, '-')) continue;
        char *state = NULL, *maker = NULL, *at = g_strdup_printf("/sys/class/drm/%s/status", n), *card = g_strdup_printf("/sys/class/drm/%.*s/device/vendor", (int)(strchr(n, '-') - n), n);
        if (g_file_get_contents(at, &state, NULL, NULL) && g_str_has_prefix(state, "connected") && g_file_get_contents(card, &maker, NULL, NULL)) *(g_str_has_prefix(maker, "0x10de") ? &nvidia : &other) = true;
        g_free(at); g_free(card); g_free(state); g_free(maker);
    }
    if (d) g_dir_close(d);
    return other && !nvidia;
}

static gboolean on_page_word(WebKitWebView *web, WebKitUserMessage *m, gpointer u) {
    (void)u;
    if (g_strcmp0(webkit_user_message_get_name(m), "bare")) return FALSE;
    View *v = view_of(web);
    GVariant *p = webkit_user_message_get_parameters(m);
    const char *had = p && g_variant_is_of_type(p, G_VARIANT_TYPE_STRING) ? g_variant_get_string(p, NULL) : "";
    // A process from before the change says nothing about the way that is taken now.
    if (g_strcmp0(had, g_getenv(VENDORS) ? g_getenv(VENDORS) : "") == 0 && webgl_way != NO_WEBGL) {
        char *mesa = webgl_way == AS_IS && !g_getenv(VENDORS) ? mesa_driver() : NULL;
        if (mesa) { g_setenv(VENDORS, mesa, TRUE); webgl_way = MESA; }
        else {
            webgl_way = NO_WEBGL;
            for (int i = 0; i < MAX_VIEWS; i++) if (views[i].id) webkit_settings_set_enable_webgl(webkit_web_view_get_settings(views[i].web), FALSE);
        }
        say("log WebGL found no drawing context, now %s", mesa ? "with the Mesa driver alone" : "off");
        g_free(mesa);
    }
    const char *url = webkit_web_view_get_uri(web);
    if (v && !v->own && !v->kin && on_web(url) && v->bared < 3 && g_get_monotonic_time() - v->came < FRESH && !v->typed && !v->posted && !v->chose && !v->sending) {
        v->bared++;
        renew(v, url, v->brisk);
    }
    return TRUE;
}

// The page process says how much processor time it has used, in microseconds.
static void on_effort(GObject *o, GAsyncResult *r, gpointer id) {
    WebKitUserMessage *m = webkit_web_view_send_message_to_page_finish(WEBKIT_WEB_VIEW(o), r, NULL);
    View *v = find(GPOINTER_TO_INT(id));
    GVariant *p = m ? webkit_user_message_get_parameters(m) : NULL;
    if (v && v->web == WEBKIT_WEB_VIEW(o) && !v->brisk && p && g_variant_is_of_type(p, G_VARIANT_TYPE_INT64)) {
        gint64 now = g_get_monotonic_time(), used = g_variant_get_int64(p), time = now - v->effort_at;
        bool busy = v->effort_at && time < 3 * TRIAL && (used - v->effort) * 10 > time * 6;
        v->effort = used;
        v->effort_at = now;
        if (busy) need_card(v);
    }
    if (m) g_object_unref(m);
}

static void drew(View *v) {
    if (v->brisk || v->own || v->kin) return;
    gint64 now = g_get_monotonic_time();
    if (now - v->beat < 4000) return; // the same picture, in parts
    if (now - v->beat > PAUSE) { v->first_beat = now; v->beats = 0; v->effort_at = 0; }
    v->beat = now;
    v->beats++;
    if (now - v->first_beat < TRIAL) return;
    bool slow = v->beats * G_USEC_PER_SEC < SMOOTH * (now - v->first_beat);
    v->first_beat = now;
    v->beats = 0;
    if (slow) webkit_web_view_send_message_to_page(v->web, webkit_user_message_new("effort", NULL), NULL, on_effort, GINT_TO_POINTER(v->id));
    else v->effort_at = 0;
}

static gboolean on_damage(GtkWidget *w, GdkEventExpose *e, gpointer u) {
    (void)e; (void)u;
    for (int i = 0; i < MAX_VIEWS; i++) if (views[i].id && views[i].window == w) { drew(&views[i]); break; }
    if (pip_holds(w)) return FALSE; // the small window paints it
    Screen *had = scr;
    for (int i = 0; i < SCREENS; i++) {
        scr = &screens[i];
        if ((scr->active && scr->active->window == w) || (scr->beside && scr->beside->window == w)) want_paint();
    }
    scr = had;
    if (aside && aside->window == w) want_aside();
    return FALSE;
}

static bool shown_here(gpointer w) {
    for (int i = 0; i < SCREENS; i++) if ((screens[i].active && (gpointer)screens[i].active->window == w) || (screens[i].beside && (gpointer)screens[i].beside->window == w)) return true;
    return aside && (gpointer)aside->window == w;
}

// The page has something new. It is fetched at once, as GTK's own clock would let it lie for up to a picture's time.
static void stale(GdkWindow *g, cairo_region_t *part) {
    (void)part;
    gpointer w = NULL;
    gdk_window_get_user_data(g, &w);
    if (!w) return;
    // Left to itself, GTK would paint the window as well, before us: two pictures of its size made, filled and thrown
    // away with the X server for each one of the page. For one that nobody fetches, GTK's painting keeps the page going.
    bool ours = !pip_holds(w) && shown_here(w);
    if (ours != !!g_object_get_data(G_OBJECT(g), "frozen")) {
        g_object_set_data(G_OBJECT(g), "frozen", ours ? g : NULL);
        if (ours) gdk_window_freeze_updates(g); else gdk_window_thaw_updates(g);
    }
    if (!pip_holds(w)) on_damage(w, NULL, NULL);
}

static void on_title(WebKitWebView *web, GParamSpec *p, gpointer u) {
    (void)p; (void)u;
    View *v = view_of(web);
    const char *t = webkit_web_view_get_title(web);
    if (v && t) say("title %d %s", v->id, t);
}

// Where the page can go to. Pages such as YouTube change their address without loading anything, so a load is not
// enough to tell it.
// The addresses on either side follow, nearest first, so that a tab that leaves this engine keeps its steps.
static void say_history(WebKitWebView *web) {
    View *v = view_of(web);
    if (!v) return;
    WebKitBackForwardList *l = webkit_web_view_get_back_forward_list(web);
    GString *steps = g_string_new(NULL);
    for (int way = -1; way <= 1; way += 2) {
        GString *side = g_string_new(NULL);
        int n = 0;
        for (int i = 1; i <= 30; i++) {
            WebKitBackForwardListItem *item = webkit_back_forward_list_get_nth_item(l, way * i);
            if (!item) break;
            const char *u = webkit_back_forward_list_item_get_uri(item);
            // An address with a space, or a long one such as a picture in data:, cannot be sent in a line.
            if (!u || !*u || strpbrk(u, " \t\n") || strlen(u) > 4096) break;
            g_string_append_printf(side, " %s", u);
            n++;
        }
        g_string_append_printf(steps, " %d%s", n, side->str);
        g_string_free(side, TRUE);
    }
    say("history %d %d %d%s", v->id, webkit_web_view_can_go_back(web), webkit_web_view_can_go_forward(web), steps->str);
    g_string_free(steps, TRUE);
}

static void on_steps(WebKitBackForwardList *l, WebKitBackForwardListItem *added, gpointer removed, WebKitWebView *web) {
    (void)l; (void)added; (void)removed;
    say_history(web);
}

static void on_uri(WebKitWebView *web, GParamSpec *p, gpointer u) {
    (void)p; (void)u;
    View *v = view_of(web);
    const char *t = webkit_web_view_get_uri(web);
    if (!v || !t || !*t) return;
    if (g_strcmp0(v->at, t)) { g_free(v->at); v->at = g_strdup(t); }
    say("url %d %s", v->id, t);
}

static void on_progress(WebKitWebView *web, GParamSpec *p, gpointer u) {
    (void)p; (void)u;
    View *v = view_of(web);
    if (v) say("progress %d %d", v->id, (int)(webkit_web_view_get_estimated_load_progress(web) * 100));
}

static void set_filter(View *v);
static void note_place(View *v);
static void obey_site(View *v, const char *url);

static View *open_view(int id, const char *url, View *from, bool alone, int jar);
static bool to_jar(View *v, const char *url);
static void on_load(WebKitWebView *web, WebKitLoadEvent event, gpointer u) {
    if (event == WEBKIT_LOAD_COMMITTED) ext_tab_changed(web, "loading");
    if (event == WEBKIT_LOAD_FINISHED) ext_tab_changed(web, "complete");
    (void)u;
    View *v = view_of(web);
    if (!v) return;
    // Here only the page itself is meant, not one inside it. A form that was sent cannot be sent anew elsewhere.
    if ((event == WEBKIT_LOAD_STARTED || event == WEBKIT_LOAD_REDIRECTED) && g_strcmp0(v->posted, webkit_web_view_get_uri(web)) && to_jar(v, webkit_web_view_get_uri(web))) {
        webkit_web_view_stop_loading(web);
        return;
    }
    if (event == WEBKIT_LOAD_FINISHED) { say("done %d", v->id); note_place(v); }
    if (event == WEBKIT_LOAD_STARTED) say("start %d", v->id);
    if (event == WEBKIT_LOAD_STARTED && !v->brisk && !v->own && !v->kin && !v->posted && brisk_site(webkit_web_view_get_uri(web))) { renew(v, webkit_web_view_get_uri(web), true); return; }
    if (event == WEBKIT_LOAD_STARTED || event == WEBKIT_LOAD_COMMITTED) pip_drop(web);
    if (event == WEBKIT_LOAD_STARTED || event == WEBKIT_LOAD_REDIRECTED || event == WEBKIT_LOAD_COMMITTED) { set_filter(v); if (!v->own) obey_site(v, webkit_web_view_get_uri(web)); }
    if (!v->own) guard_moved(web, event);
    if (event == WEBKIT_LOAD_COMMITTED) {
        v->hushed = v->typed = v->gpu = v->told_slow = false;
        v->came = g_get_monotonic_time();
        v->effort_at = 0;
        v->chose = v->sending = 0;
        keys_came(web, v->id);
        say_history(web);
    }
}

static gboolean on_fail(WebKitWebView *web, WebKitLoadEvent event, char *uri, GError *error, gpointer u) {
    (void)event; (void)u;
    View *v = view_of(web);
    // A film or a sound opened by its own address: its player loads it from here on, and nothing went wrong.
    if (g_error_matches(error, WEBKIT_PLUGIN_ERROR, WEBKIT_PLUGIN_ERROR_WILL_HANDLE_LOAD)) return FALSE;
    bool gone = g_error_matches(error, WEBKIT_NETWORK_ERROR, WEBKIT_NETWORK_ERROR_CANCELLED);
    // Where the way itself is broken, going on without encryption would not help.
    if (v && !gone && !g_error_matches(error, G_IO_ERROR, G_IO_ERROR_PROXY_FAILED) && error->domain != G_RESOLVER_ERROR && guard_failed(web, uri)) return TRUE;
    // A cancelled load is the user moving on; a policy change is a download starting.
    if (v && !gone
        && !g_error_matches(error, WEBKIT_POLICY_ERROR, WEBKIT_POLICY_ERROR_FRAME_LOAD_INTERRUPTED_BY_POLICY_CHANGE)) {
        // By now the view is back at the page before.
        say("failed-at %d %s", v->id, uri);
        // The relay's refusals reach WebKit in words about protocols, or as a wait that it gave up.
        char *why = g_error_matches(error, G_IO_ERROR, G_IO_ERROR_PROXY_FAILED) || g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED) || g_error_matches(error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT) || strstr(error->message, "SOCKS") ? ext_steer_why() : NULL;
        // Here it is the site that could not be reached, on a way that led to it directly.
        if (ext_steers() && g_error_matches(error, G_IO_ERROR, G_IO_ERROR_HOST_UNREACHABLE)) { g_free(why); why = g_strdup("The site was not found, or did not answer."); }
        say("fail %d %s", v->id, why ? why : error->message);
        g_free(why);
    }
    return TRUE;
}

// A certificate that nobody known vouches for, such as a router's own. The reader may take this very one
// for this site: `decided cert:SUM HOST 1`. A site that once asked for safe connections only (HSTS) is out
// of the question, and only WebKit's store knows that, so the answer comes a little later.
typedef struct { int id; char *uri, *host, *kind; GTlsCertificate *cert; WebKitWebContext *context; } Doubt;
static bool may(const char *kind, const char *url, bool usual);

static void on_strict(GObject *o, GAsyncResult *r, gpointer u) {
    Doubt *d = u;
    GError *error = NULL;
    GList *all = webkit_website_data_manager_fetch_finish(WEBKIT_WEBSITE_DATA_MANAGER(o), r, &error);
    // Where that cannot be told, the careful answer counts.
    bool strict = error != NULL;
    for (GList *l = all; l; l = l->next) {
        const char *name = webkit_website_data_get_name(l->data);
        size_t n = strlen(name), h = strlen(d->host);
        if (h >= n && !strcmp(d->host + h - n, name) && (h == n || d->host[h - n - 1] == '.')) strict = true;
    }
    if (g_hostname_is_ip_address(d->host)) strict = false;
    View *v = find(d->id);
    if (!v || !v->web) { }
    else if (strict) {
        say("failed-at %d %s", v->id, d->uri);
        say("fail %d The site's certificate is not valid. The site asked for safe connections only, so there is no way around that.", v->id);
    }
    // Once in a page is enough: if WebKit refuses it all the same, the reader hears of it.
    else if (may(d->kind, d->uri, false) && g_strcmp0(v->vouched, d->kind)) {
        g_free(v->vouched);
        v->vouched = g_strdup(d->kind);
        webkit_web_context_allow_tls_certificate_for_host(d->context, d->cert, d->host);
        webkit_web_view_load_uri(v->web, d->uri);
    }
    else say("stopped %d %s %s", v->id, d->kind, d->uri);
    g_clear_error(&error);
    g_list_free_full(all, (GDestroyNotify)webkit_website_data_unref);
    g_object_unref(d->cert); g_object_unref(d->context);
    g_free(d->uri); g_free(d->host); g_free(d->kind); g_free(d);
}

static gboolean on_tls(WebKitWebView *web, char *uri, GTlsCertificate *c, GTlsCertificateFlags flags, gpointer u) {
    (void)flags; (void)u;
    View *v = view_of(web);
    if (!v || guard_failed(web, uri)) return TRUE;
    GUri *at = g_uri_parse(uri, G_URI_FLAGS_NONE, NULL);
    GByteArray *raw = NULL;
    g_object_get(c, "certificate", &raw, NULL);
    if (at && g_uri_get_host(at) && raw) {
        char *sum = g_compute_checksum_for_data(G_CHECKSUM_SHA256, raw->data, raw->len);
        WebKitWebContext *context = webkit_web_view_get_context(web);
        Doubt *d = g_new(Doubt, 1);
        *d = (Doubt){ v->id, g_strdup(uri), g_strdup(g_uri_get_host(at)), g_strconcat("cert:", sum, NULL), g_object_ref(c), g_object_ref(context) };
        g_free(sum);
        webkit_website_data_manager_fetch(webkit_web_context_get_website_data_manager(context), WEBKIT_WEBSITE_DATA_HSTS_CACHE, NULL, on_strict, d);
    } else {
        say("failed-at %d %s", v->id, uri);
        say("fail %d The site's certificate is not valid, so the connection is not safe.", v->id);
    }
    if (raw) g_byte_array_unref(raw);
    if (at) g_uri_unref(at);
    return TRUE;
}

static void drop_questions(View *v);
static gboolean load_again(gpointer id) {
    View *v = find(GPOINTER_TO_INT(id));
    if (v && v->at) webkit_web_view_load_uri(v->web, v->at);
    return G_SOURCE_REMOVE;
}
static void on_crash(WebKitWebView *web, WebKitWebProcessTerminationReason reason, gpointer u) {
    (void)u;
    View *v = view_of(web);
    if (v) drop_questions(v);
    if (v) pip_drop(web);
    if (v && v->renewed && reason == WEBKIT_WEB_PROCESS_TERMINATED_BY_API) { v->renewed = false; return; }
    // Loaded once more by itself. If it ends again within a minute, the reader is told.
    gint64 now = g_get_monotonic_time();
    if (v && reason == WEBKIT_WEB_PROCESS_CRASHED && v->at && on_web(v->at) && (!v->fell || now - v->fell > 60 * G_USEC_PER_SEC)) {
        v->fell = now;
        say("log The page crashed%s and is loaded again.", v->brisk ? " with the graphics card" : "");
        if (v->brisk) {
            char *host = brisk_name(v->at);
            if (!frail_sites) frail_sites = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
            if (host) g_hash_table_add(frail_sites, host);
            set_card(v, false);
        }
        g_idle_add(load_again, GINT_TO_POINTER(v->id));
        return;
    }
    if (v) say("fail %d %s", v->id, reason == WEBKIT_WEB_PROCESS_EXCEEDED_MEMORY_LIMIT
        ? "The page used too much memory and was stopped." : "The page crashed.");
}


static void on_caret(WebKitWebView *web, bool on, int x, int y, int w, int h) {
    View *v = view_of(web);
    if (v) say("caret %d %d %d %d %d %d", v->id, on, x * dense + left_of(v), y * dense, w * dense, h * dense);
}


static GtkWidget *on_create(WebKitWebView *web, WebKitNavigationAction *action, gpointer u) {
    (void)u;
    View *v = view_of(web);
    // Pop-ups open as tabs, and only when a click asked for them.
    const char *url = webkit_uri_request_get_uri(webkit_navigation_action_get_request(action));
    if (!v || !webkit_navigation_action_is_user_gesture(action)) return NULL;
    if (v->own) { say("open %d %s", v->id, url); return NULL; }
    if (to_jar(v, url)) return NULL;
    // It stays tied to the page that opened it: sign-in windows report back that way.
    View *made = open_view(++popup_id, url && *url ? url : "about:blank", v, v->alone, v->jar);
    if (!made) return NULL;
    say("popup %d %d %s", v->id, made->id, url && *url ? url : "about:blank");
    return GTK_WIDGET(made->web);
}

// Sites that always open in one container, as "HOST=NUMBER". When a page of another container, or of
// none, goes to one, the browser opens it in the right place instead.
static char **jar_sites;
static bool to_jar(View *v, const char *url) {
    if (!v || v->alone || v->own || !jar_sites || !on_web(url)) return false;
    GUri *u = g_uri_parse(url, G_URI_FLAGS_NONE, NULL);
    const char *host = u ? g_uri_get_host(u) : NULL;
    int jar = v->jar;
    for (int i = 0; host && jar_sites[i]; i++) {
        const char *eq = strchr(jar_sites[i], '=');
        size_t n = eq ? (size_t)(eq - jar_sites[i]) : 0, h = strlen(host);
        if (n && h >= n && !strncmp(host + h - n, jar_sites[i], n) && (h == n || host[h - n - 1] == '.')) { jar = atoi(eq + 1); break; }
    }
    if (u) g_uri_unref(u);
    if (jar == v->jar) return false;
    // Whether the tab has shown anything yet. One that was opened just for this is of no more use.
    WebKitBackForwardListItem *item = webkit_back_forward_list_get_current_item(webkit_web_view_get_back_forward_list(v->web));
    const char *had = item ? webkit_back_forward_list_item_get_uri(item) : NULL;
    say("jar %d %d %s", v->id, had && strcmp(had, "about:blank") != 0, url);
    return true;
}

// Whether a site belongs to the engine for calls and protected video. One with a "-" before it does not, by choice.
static bool for_calls(const char *url) {
    GUri *u = g_uri_parse(url, G_URI_FLAGS_NONE, NULL);
    const char *host = u ? g_uri_get_host(u) : NULL;
    bool is = false;
    for (int i = 0; host && media_sites[i]; i++) {
        if (media_sites[i][0] == '-') { if (!g_ascii_strcasecmp(media_sites[i] + 1, host)) { is = false; break; } continue; }
        if (is) continue;
        size_t n = strlen(media_sites[i]), h = strlen(host);
        is = n && h >= n && !strcmp(host + h - n, media_sites[i]) && (h == n || host[h - n - 1] == '.');
    }
    if (u) g_uri_unref(u);
    return is;
}

// Whether an address is meant for another program.
// The folder of this profile among the reader's data: "platelet", or "platelet-NAME".
const char *place_name(void) {
    static char *name;
    const char *profile = g_getenv("PLATELET_PROFILE");
    if (!name) name = profile && *profile ? g_strdup_printf("platelet-%s", profile) : g_strdup("platelet");
    return name;
}

// What the reader decided for a site about KIND, or `usual`.
static GHashTable *decided;
static bool may(const char *kind, const char *url, bool usual) {
    GUri *u = url ? g_uri_parse(url, G_URI_FLAGS_NONE, NULL) : NULL;
    gpointer said = NULL;
    if (u && g_uri_get_host(u) && decided) {
        char *key = g_strdup_printf("%s %s", kind, g_uri_get_host(u));
        if (g_hash_table_lookup_extended(decided, key, NULL, &said)) usual = GPOINTER_TO_INT(said);
        g_free(key);
    }
    if (u) g_uri_unref(u);
    return usual;
}

// Scripts and sound can be off for a site. Our own scripts go on working, only the page's stop.
static void obey_site(View *v, const char *url) {
    webkit_settings_set_enable_javascript_markup(webkit_web_view_get_settings(v->web), may("scripts", url, true));
    guard_site(v->web, url);
    v->quiet = !may("sound", url, true);
    webkit_web_view_set_is_muted(v->web, v->quiet || v->muted || g_getenv("PLATELET_MUTE"));
}

static bool for_others(const char *url) {
    char *scheme = g_uri_parse_scheme(url);
    const char *ours[] = { "http", "https", "about", "data", "blob", "file", "javascript", "blood", "platelet", "platelet-ext", "view-source", "ws", "wss", "webkit", "resource", NULL };
    bool other = scheme && !g_strv_contains(ours, scheme);
    g_free(scheme);
    return other;
}

static gboolean on_policy(WebKitWebView *web, WebKitPolicyDecision *d, WebKitPolicyDecisionType type, gpointer u) {
    (void)u;
    if (type == WEBKIT_POLICY_DECISION_TYPE_RESPONSE) keys_saw(web, webkit_response_policy_decision_get_response(WEBKIT_RESPONSE_POLICY_DECISION(d)));
    if (type == WEBKIT_POLICY_DECISION_TYPE_RESPONSE
        && !webkit_response_policy_decision_is_mime_type_supported(WEBKIT_RESPONSE_POLICY_DECISION(d))) {
        webkit_policy_decision_download(d);
        return TRUE;
    }
    if (type == WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION) {
        WebKitNavigationAction *a = webkit_navigation_policy_decision_get_navigation_action(WEBKIT_NAVIGATION_POLICY_DECISION(d));
        View *v = view_of(web);
        // Middle click and Ctrl+click open a tab behind this one, Shift+click a small window, and both one in front.
        guint held = webkit_navigation_action_get_modifiers(a);
        if (v && webkit_navigation_action_get_navigation_type(a) == WEBKIT_NAVIGATION_TYPE_LINK_CLICKED && on_web(webkit_uri_request_get_uri(webkit_navigation_action_get_request(a)))
            && (webkit_navigation_action_get_mouse_button(a) == 2 || (held & (GDK_CONTROL_MASK | GDK_SHIFT_MASK)))) {
            bool shift = (held & GDK_SHIFT_MASK) != 0, tab = webkit_navigation_action_get_mouse_button(a) == 2 || (held & GDK_CONTROL_MASK);
            say("%s %d %s", !shift ? "open-behind" : tab ? "open" : "peek", v->id, webkit_uri_request_get_uri(webkit_navigation_action_get_request(a)));
            webkit_policy_decision_ignore(d);
            return TRUE;
        }
        // A followed link to a site the browser shows itself goes back to the browser.
        const char *to = webkit_uri_request_get_uri(webkit_navigation_action_get_request(a));
        if (ext_is_url(to)) { webkit_policy_decision_ignore(d); return TRUE; }
        if (v && guard_stops(web, to)) { webkit_policy_decision_ignore(d); return TRUE; }
        guard_asked(web, to);
        if (on_web(to) && !webkit_navigation_action_get_frame_name(a) && ext_offer_script(web, d, to)) return TRUE;
        if (v && to && for_others(to)) {
            // Mail and phone links, meeting invitations and the like. Only a click may ask for another program.
            if (webkit_navigation_action_is_user_gesture(a)) say("external %d %s", v->id, to);
            webkit_policy_decision_ignore(d);
            return TRUE;
        }
        if (v && !v->alone && media_sites && on_web(to) && !g_strcmp0(webkit_uri_request_get_http_method(webkit_navigation_action_get_request(a)), "GET") && for_calls(to)) {
            say("hop %d %s", v->id, to);
            webkit_policy_decision_ignore(d);
            return TRUE;
        }
        if (v && to && jar_sites) {
            g_free(v->posted);
            v->posted = g_strcmp0(webkit_uri_request_get_http_method(webkit_navigation_action_get_request(a)), "GET") ? g_strdup(to) : NULL;
            // A followed link is stopped before anything of it is sent. The rest is caught as it starts to load,
            // since here a page and a frame in it look the same.
            if (!v->posted && webkit_navigation_action_get_navigation_type(a) == WEBKIT_NAVIGATION_TYPE_LINK_CLICKED && !webkit_navigation_action_get_frame_name(a) && to_jar(v, to)) {
                webkit_policy_decision_ignore(d);
                return TRUE;
            }
        }
        if (v && g_str_has_prefix(to, "blood://")) {
            // Only a click may leave for a Blood site, as for any other program.
            if (webkit_navigation_action_is_user_gesture(a)) say("open %d %s", v->id, to);
            webkit_policy_decision_ignore(d);
            return TRUE;
        }
        if (v && !v->jar && light_sites && webkit_navigation_action_get_navigation_type(a) == WEBKIT_NAVIGATION_TYPE_LINK_CLICKED
            && !webkit_navigation_action_is_redirect(a) && !webkit_navigation_action_get_frame_name(a)) {
            GUri *there = g_uri_parse(to, G_URI_FLAGS_NONE, NULL);
            const char *now_at = webkit_web_view_get_uri(web);
            GUri *here = now_at ? g_uri_parse(now_at, G_URI_FLAGS_NONE, NULL) : NULL;
            bool hop = false;
            if (there && here && g_uri_get_host(there) && g_strcmp0(g_uri_get_host(there), g_uri_get_host(here))) {
                char *key = g_strdup_printf(" %s ", g_uri_get_host(there));
                hop = strstr(light_sites, key) != NULL;
                g_free(key);
            }
            if (there) g_uri_unref(there);
            if (here) g_uri_unref(here);
            if (hop) {
                say("hop %d %s", v->id, to);
                webkit_policy_decision_ignore(d);
                return TRUE;
            }
        }
        // Whoever opens a video wants it to play. Refused, YouTube's player starts over without sound.
        if (g_str_has_prefix(to, "https://www.youtube.com/") && !webkit_navigation_action_get_frame_name(a) && may("autoplay", to, true)) {
            WebKitWebsitePolicies *free = webkit_website_policies_new_with_policies("autoplay", WEBKIT_AUTOPLAY_ALLOW, NULL);
            webkit_policy_decision_use_with_policies(d, free);
            g_object_unref(free);
            return TRUE;
        }
    }
    return FALSE;
}

// Something a page wants to know from the reader. The browser draws the question; until `answer`
// comes back, the page waits.
typedef struct { int seq, view; WebKitScriptDialog *dialog; WebKitAuthenticationRequest *login; WebKitPermissionRequest *wish; } Question;
static GPtrArray *questions;

static void put_question(View *v, Question q, const char *kind, const char *host, const char *text, const char *preset) {
    static int last;
    q.seq = ++last;
    q.view = v->id;
    if (!questions) questions = g_ptr_array_new_with_free_func(g_free);
    g_ptr_array_add(questions, g_memdup2(&q, sizeof q));
    char *t = escape(text ? text : ""), *p = escape(preset ? preset : "");
    g_strdelimit(t, "\t", ' ');
    g_strdelimit(p, "\t", ' ');
    if (strlen(t) > 4000) { char *end = g_utf8_find_prev_char(t, t + 4000); if (end) *end = 0; }
    say("ask %d %d %s %s\t%s\t%s", v->id, q.seq, kind, host && *host ? host : "-", t, p);
    g_free(t); g_free(p);
}

static void settle(guint at, bool yes, const char *one, const char *two) {
    Question q = *(Question *)questions->pdata[at];
    g_ptr_array_remove_index(questions, at);
    if (q.dialog) {
        WebKitScriptDialogType t = webkit_script_dialog_get_dialog_type(q.dialog);
        if (t == WEBKIT_SCRIPT_DIALOG_CONFIRM || t == WEBKIT_SCRIPT_DIALOG_BEFORE_UNLOAD_CONFIRM) webkit_script_dialog_confirm_set_confirmed(q.dialog, yes);
        if (t == WEBKIT_SCRIPT_DIALOG_PROMPT && yes) webkit_script_dialog_prompt_set_text(q.dialog, one);
        webkit_script_dialog_close(q.dialog);
        webkit_script_dialog_unref(q.dialog);
    }
    if (q.login) {
        WebKitCredential *c = yes ? webkit_credential_new(one, two, WEBKIT_CREDENTIAL_PERSISTENCE_FOR_SESSION) : NULL;
        webkit_authentication_request_authenticate(q.login, c);
        if (c) webkit_credential_free(c);
        g_object_unref(q.login);
    }
    if (q.wish) {
        if (yes) webkit_permission_request_allow(q.wish); else webkit_permission_request_deny(q.wish);
        g_object_unref(q.wish);
    }
}

// Lets go of whatever a view still asks, when it closes or its page is gone.
static void drop_questions(View *v) {
    for (guint i = questions ? questions->len : 0; i-- > 0;) if (((Question *)questions->pdata[i])->view == v->id) settle(i, false, "", "");
}

// `answer SEQ`, then yes, no or hush, then up to two texts, all parted by tabs.
static void take_answer(const char *rest) {
    char **part = g_strsplit(rest, "\t", 4);
    int n = (int)g_strv_length(part), seq = n ? atoi(part[0]) : 0;
    for (guint i = 0; n > 1 && questions && i < questions->len; i++) {
        Question *q = questions->pdata[i];
        if (q->seq != seq) continue;
        View *v = find(q->view);
        if (v && !strcmp(part[1], "hush")) v->hushed = true;
        char *one = unescape(n > 2 ? part[2] : ""), *two = unescape(n > 3 ? part[3] : "");
        settle(i, !strcmp(part[1], "yes"), one, two);
        memset(two, 0, strlen(two));
        g_free(one); g_free(two);
        break;
    }
    g_strfreev(part);
}

static char *host_of(const char *url) {
    GUri *u = url ? g_uri_parse(url, G_URI_FLAGS_NONE, NULL) : NULL;
    char *h = g_strdup(u && g_uri_get_host(u) ? g_uri_get_host(u) : "");
    if (u) g_uri_unref(u);
    return h;
}

// The page wants WebGPU or a call and cannot go on without. Which site that is, the view knows; the
// page's own word is not taken for it.
static void need(View *v, const char *what) {
    const char *url = webkit_web_view_get_uri(v->web);
    if (v->alone || v->own || !on_web(url)) return;
    char *host = host_of(url);
    if (*host) say("%s %d %s", what, v->id, host);
    g_free(host);
}

static void need_gpu(View *v) { v->gpu = false; need(v, "webgpu"); }

static void on_gpu(WebKitUserContentManager *m, WebKitJavascriptResult *result, gpointer u) {
    (void)m;
    View *v = view_of(u);
    if (!v) return;
    char *word = jsc_value_to_string(webkit_javascript_result_get_js_value(result));
    if (!g_strcmp0(word, "asked")) v->gpu = true;
    else if (v->gpu && !g_strcmp0(word, "needs")) need_gpu(v);
    else if (!g_strcmp0(word, "calls")) need(v, "calls");
    g_free(word);
}

static gboolean on_dialog(WebKitWebView *web, WebKitScriptDialog *d, gpointer u) {
    (void)u;
    View *v = view_of(web);
    WebKitScriptDialogType t = webkit_script_dialog_get_dialog_type(d);
    // Without a view to ask in, a page may still be left.
    if (!v || v->hushed) { if (t == WEBKIT_SCRIPT_DIALOG_BEFORE_UNLOAD_CONFIRM) webkit_script_dialog_confirm_set_confirmed(d, TRUE); return TRUE; }
    const char *message = webkit_script_dialog_get_message(d);
    if (v->gpu && message && strcasestr(message, "webgpu")) need_gpu(v);
    char *host = host_of(webkit_web_view_get_uri(web));
    put_question(v, (Question){ .dialog = webkit_script_dialog_ref(d) }, t == WEBKIT_SCRIPT_DIALOG_ALERT ? "alert" : t == WEBKIT_SCRIPT_DIALOG_CONFIRM ? "confirm" : t == WEBKIT_SCRIPT_DIALOG_PROMPT ? "prompt" : "leave",
        host, webkit_script_dialog_get_message(d), t == WEBKIT_SCRIPT_DIALOG_PROMPT ? webkit_script_dialog_prompt_get_default_text(d) : "");
    g_free(host);
    return TRUE;
}

static gboolean on_login(WebKitWebView *web, WebKitAuthenticationRequest *r, gpointer u) {
    (void)u;
    View *v = view_of(web);
    WebKitAuthenticationScheme s = webkit_authentication_request_get_scheme(r);
    bool words = s == WEBKIT_AUTHENTICATION_SCHEME_DEFAULT || s == WEBKIT_AUTHENTICATION_SCHEME_HTTP_BASIC || s == WEBKIT_AUTHENTICATION_SCHEME_HTTP_DIGEST || s == WEBKIT_AUTHENTICATION_SCHEME_NTLM;
    if (!v || !words) { webkit_authentication_request_cancel(r); return TRUE; }
    char *place = g_strdup_printf("%s:%u", webkit_authentication_request_get_host(r), webkit_authentication_request_get_port(r));
    WebKitSecurityOrigin *o = webkit_authentication_request_get_security_origin(r);
    bool safe = o && !g_strcmp0(webkit_security_origin_get_protocol(o), "https");
    if (o) webkit_security_origin_unref(o);
    put_question(v, (Question){ .login = g_object_ref(r) }, webkit_authentication_request_is_retry(r) ? "signin-again" : "signin", place, webkit_authentication_request_get_realm(r), safe ? "safe" : "open");
    g_free(place);
    return TRUE;
}

// What the reader decided for sites before: "KIND HOST", and a one or nothing.

static const char *wish_name(WebKitPermissionRequest *r) {
    if (WEBKIT_IS_USER_MEDIA_PERMISSION_REQUEST(r)) {
        WebKitUserMediaPermissionRequest *m = WEBKIT_USER_MEDIA_PERMISSION_REQUEST(r);
        if (webkit_user_media_permission_is_for_display_device(m)) return "screen";
        bool a = webkit_user_media_permission_is_for_audio_device(m), c = webkit_user_media_permission_is_for_video_device(m);
        return a && c ? "camera-microphone" : c ? "camera" : "microphone";
    }
    if (WEBKIT_IS_GEOLOCATION_PERMISSION_REQUEST(r)) return "location";
    if (WEBKIT_IS_NOTIFICATION_PERMISSION_REQUEST(r)) return "notifications";
    if (WEBKIT_IS_CLIPBOARD_PERMISSION_REQUEST(r)) return "clipboard";
    if (WEBKIT_IS_WEBSITE_DATA_ACCESS_PERMISSION_REQUEST(r)) return "cookies";
    return NULL;
}

static gboolean on_permission(WebKitWebView *web, WebKitPermissionRequest *r, gpointer u) {
    (void)u;
    View *v = view_of(web);
    const char *kind = wish_name(r);
    if (!v || v->own || !kind) { webkit_permission_request_deny(r); return TRUE; }
    char *host = host_of(webkit_web_view_get_uri(web)), *key = g_strdup_printf("%s %s", kind, host);
    gpointer known = NULL;
    if (decided && g_hash_table_lookup_extended(decided, key, NULL, &known)) {
        if (known) webkit_permission_request_allow(r); else webkit_permission_request_deny(r);
    } else {
        const char *text = WEBKIT_IS_WEBSITE_DATA_ACCESS_PERMISSION_REQUEST(r) ? webkit_website_data_access_permission_request_get_requesting_domain(WEBKIT_WEBSITE_DATA_ACCESS_PERMISSION_REQUEST(r)) : "";
        put_question(v, (Question){ .wish = g_object_ref(r) }, kind, host, text, "");
    }
    g_free(host); g_free(key);
    return TRUE;
}

// A page looks up whether it may do something, without asking for it.
static gboolean on_state_query(WebKitWebView *web, WebKitPermissionStateQuery *q, gpointer u) {
    (void)u; (void)web;
    const char *name = webkit_permission_state_query_get_name(q);
    WebKitSecurityOrigin *o = webkit_permission_state_query_get_security_origin(q);
    char *key = g_strdup_printf("%s %s", !strcmp(name, "geolocation") ? "location" : name, o && webkit_security_origin_get_host(o) ? webkit_security_origin_get_host(o) : "");
    gpointer known = NULL;
    bool there = decided && g_hash_table_lookup_extended(decided, key, NULL, &known);
    webkit_permission_state_query_finish(q, there ? known ? WEBKIT_PERMISSION_STATE_GRANTED : WEBKIT_PERMISSION_STATE_DENIED : WEBKIT_PERMISSION_STATE_PROMPT);
    g_free(key);
    return TRUE;
}

static void on_files(GtkNativeDialog *d, int response, gpointer u) {
    WebKitFileChooserRequest *r = u;
    GSList *names = response == GTK_RESPONSE_ACCEPT ? gtk_file_chooser_get_filenames(GTK_FILE_CHOOSER(d)) : NULL;
    if (names) {
        GPtrArray *a = g_ptr_array_new();
        for (GSList *n = names; n; n = n->next) g_ptr_array_add(a, n->data);
        g_ptr_array_add(a, NULL);
        webkit_file_chooser_request_select_files(r, (const char *const *)a->pdata);
        View *v = find(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(d), "view")));
        if (v) v->chose = g_get_monotonic_time();
        g_ptr_array_unref(a);
        g_slist_free_full(names, g_free);
    } else webkit_file_chooser_request_cancel(r);
    g_object_unref(r);
    g_object_unref(d);
}

// Counts what a page sends once it was given files, so that it does not sleep in the middle.
static void on_sent(WebKitWebResource *r, gpointer u) { (void)r; View *v = view_of(u); if (v && v->sending > 0) v->sending--; }
static void on_request(WebKitWebView *web, WebKitWebResource *r, WebKitURIRequest *q, gpointer u) {
    (void)u;
    View *v = view_of(web);
    const char *how = webkit_uri_request_get_http_method(q);
    if (!v || !v->chose || !how || (strcmp(how, "POST") && strcmp(how, "PUT") && strcmp(how, "PATCH"))) return;
    v->sending++;
    // Only `finished` comes in every case, also after `failed`.
    g_signal_connect_object(r, "finished", G_CALLBACK(on_sent), web, 0);
}

// The page's view is in a window nobody sees, so the desktop's dialog opens by itself.
// Files dropped onto a page. WebKitGTK takes them from a real drag of GTK's only, which a window in memory
// cannot have (https://bugs.webkit.org/show_bug.cgi?id=320301). So the page's process asks for files the way
// an upload field does, is given these without a dialog, and tools.js drops them. Their names go no other way,
// and like any upload they are read by WebKit's network process, never by the page's.
static GPtrArray *dropped;
static int dropped_on;

static gboolean on_choose(WebKitWebView *web, WebKitFileChooserRequest *r, gpointer u) {
    (void)u;
    View *v = view_of(web);
    if (v && dropped_on == v->id && dropped) {
        g_ptr_array_add(dropped, NULL);
        webkit_file_chooser_request_select_files(r, (const char *const *)dropped->pdata);
        g_clear_pointer(&dropped, g_ptr_array_unref);
        dropped_on = 0;
        return TRUE;
    }
    GtkFileChooserNative *d = gtk_file_chooser_native_new("Choose a file", NULL, GTK_FILE_CHOOSER_ACTION_OPEN, "Open", "Cancel");
    if (v) g_object_set_data(G_OBJECT(d), "view", GINT_TO_POINTER(v->id));
    gtk_file_chooser_set_select_multiple(GTK_FILE_CHOOSER(d), webkit_file_chooser_request_get_select_multiple(r));
    GtkFileFilter *f = webkit_file_chooser_request_get_mime_types_filter(r);
    if (f) {
        gtk_file_filter_set_name(f, "Files the page takes");
        GtkFileFilter *any = gtk_file_filter_new();
        gtk_file_filter_set_name(any, "All files");
        gtk_file_filter_add_pattern(any, "*");
        gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(d), g_object_ref(f));
        gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(d), any);
        gtk_file_chooser_set_filter(GTK_FILE_CHOOSER(d), f);
    }
    g_signal_connect(d, "response", G_CALLBACK(on_files), g_object_ref(r));
    gtk_native_dialog_show(GTK_NATIVE_DIALOG(d));
    return TRUE;
}

// GDK gives a window in memory no news of its state, which WebKit waits for.
static char *film_script, *sharp_script, *glow_script;
static gboolean tell_state(gpointer u) {
    View *v = find(GPOINTER_TO_INT(u) >> 1);
    if (!v) return G_SOURCE_REMOVE;
    GdkEvent *e = gdk_event_new(GDK_WINDOW_STATE);
    e->window_state.window = g_object_ref(gtk_widget_get_window(v->window));
    e->window_state.changed_mask = GDK_WINDOW_STATE_FULLSCREEN;
    e->window_state.new_window_state = GPOINTER_TO_INT(u) & 1 ? GDK_WINDOW_STATE_FULLSCREEN : 0;
    gtk_widget_event(v->window, e);
    gdk_event_free(e);
    return G_SOURCE_REMOVE;
}
// For film.js, which may be waiting to ask for full screen again. The page has to have left it by then.
static gboolean push_film(gpointer u) {
    View *v = find(GPOINTER_TO_INT(u));
    if (v) webkit_web_view_evaluate_javascript(v->web, "dispatchEvent(new Event('platelet-film'))", -1, NULL, NULL, NULL, NULL, NULL);
    return G_SOURCE_REMOVE;
}
static gboolean on_full(WebKitWebView *web, gpointer u) {
    View *v = view_of(web);
    if (!v) return TRUE;
    int on = GPOINTER_TO_INT(u);
    if (pip_open(web)) return FALSE;
    say("full %d %d", v->id, on);
    g_idle_add(tell_state, GINT_TO_POINTER(v->id << 1 | on));
    if (!on && film_script) g_timeout_add(250, push_film, GINT_TO_POINTER(v->id));
    return FALSE;
}

// Notifications go to the desktop, which draws them.
// The notifications that can still be clicked, by the number the desktop gave them.
typedef struct { WebKitNotification *note; int view; } Note;
static GHashTable *notes;

static void drop_note(gpointer p) {
    Note *n = p;
    g_object_unref(n->note);
    g_free(n);
}

static void on_note(GDBusConnection *bus, const char *from, const char *path, const char *face, const char *what, GVariant *p, gpointer u) {
    (void)bus; (void)from; (void)path; (void)face; (void)u;
    if (!g_variant_n_children(p)) return;
    GVariant *first = g_variant_get_child_value(p, 0);
    guint32 id = g_variant_is_of_type(first, G_VARIANT_TYPE_UINT32) ? g_variant_get_uint32(first) : 0;
    g_variant_unref(first);
    Note *n = notes ? g_hash_table_lookup(notes, GUINT_TO_POINTER(id)) : NULL;
    if (!n) return;
    if (!strcmp(what, "ActionInvoked")) {
        webkit_notification_clicked(n->note);
        if (find(n->view)) say("front %d", n->view);
    } else if (!strcmp(what, "NotificationClosed")) {
        g_object_ref(n->note);
        WebKitNotification *gone = n->note;
        g_hash_table_remove(notes, GUINT_TO_POINTER(id));
        webkit_notification_close(gone);
        g_object_unref(gone);
    }
}

static void on_noted(GObject *bus, GAsyncResult *r, gpointer p) {
    Note *n = p;
    GVariant *got = g_dbus_connection_call_finish(G_DBUS_CONNECTION(bus), r, NULL);
    guint32 id = 0;
    if (got && g_variant_is_of_type(got, G_VARIANT_TYPE("(u)"))) g_variant_get(got, "(u)", &id);
    if (got) g_variant_unref(got);
    if (id && notes) g_hash_table_replace(notes, GUINT_TO_POINTER(id), n); else drop_note(n);
}

static gboolean on_notify(WebKitWebView *web, WebKitNotification *n, gpointer u) {
    (void)u;
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (!bus) return TRUE;
    char *host = host_of(webkit_web_view_get_uri(web)), *body = g_markup_escape_text(webkit_notification_get_body(n) ? webkit_notification_get_body(n) : "", -1);
    char *text = g_strdup_printf("%s\n%s", host, body);
    GVariantBuilder hints;
    g_variant_builder_init(&hints, G_VARIANT_TYPE("a{sv}"));
    if (!notes) {
        notes = g_hash_table_new_full(NULL, NULL, NULL, drop_note);
        g_dbus_connection_signal_subscribe(g_object_ref(bus), "org.freedesktop.Notifications", "org.freedesktop.Notifications", NULL, "/org/freedesktop/Notifications", NULL, G_DBUS_SIGNAL_FLAGS_NONE, on_note, NULL, NULL);
    }
    View *v = view_of(web);
    Note *note = g_new0(Note, 1);
    note->note = g_object_ref(n);
    note->view = v ? v->id : 0;
    // A click on the notification itself is the action called `default`.
    GVariantBuilder acts;
    g_variant_builder_init(&acts, G_VARIANT_TYPE("as"));
    g_variant_builder_add(&acts, "s", "default");
    g_variant_builder_add(&acts, "s", "Open");
    g_dbus_connection_call(bus, "org.freedesktop.Notifications", "/org/freedesktop/Notifications", "org.freedesktop.Notifications", "Notify",
        g_variant_new("(susssasa{sv}i)", "Platelet", 0u, "", webkit_notification_get_title(n) ? webkit_notification_get_title(n) : host, text, &acts, &hints, -1), G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NONE, -1, NULL, on_noted, note);
    g_free(host); g_free(body); g_free(text);
    g_object_unref(bus);
    return TRUE;
}

static void on_sound(WebKitWebView *web, GParamSpec *p, gpointer u) {
    (void)p; (void)u;
    View *v = view_of(web);
    if (v) say("sound %d %d", v->id, webkit_web_view_is_playing_audio(web));
}

static void on_mixed(WebKitWebView *web, WebKitInsecureContentEvent e, gpointer u) {
    (void)e; (void)u;
    View *v = view_of(web);
    if (v) say("mixed %d", v->id);
}

// The site's picture, 32 pixels square, as base64 of red, green, blue and alpha.
// The icon of a page as a file, for the menu entry of a site's app.
static void save_icon(View *v, const char *path) {
    cairo_surface_t *from = webkit_web_view_get_favicon(v->web);
    char *folder = g_path_get_dirname(path);
    g_mkdir_with_parents(folder, 0700);
    g_free(folder);
    if (from) cairo_surface_write_to_png(from, path);
}

static void on_icon(WebKitWebView *web, GParamSpec *p, gpointer u) {
    (void)p; (void)u;
    View *v = view_of(web);
    cairo_surface_t *from = webkit_web_view_get_favicon(web);
    if (!v || !from || cairo_surface_get_type(from) != CAIRO_SURFACE_TYPE_IMAGE) return;
    int w = cairo_image_surface_get_width(from), h = cairo_image_surface_get_height(from);
    if (w < 1 || h < 1) return;
    cairo_surface_t *to = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 32, 32);
    cairo_t *cr = cairo_create(to);
    double k = 32.0 / MAX(w, h);
    cairo_translate(cr, (32 - w * k) / 2, (32 - h * k) / 2);
    cairo_scale(cr, k, k);
    cairo_set_source_surface(cr, from, 0, 0);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_flush(to);
    guchar out[32 * 32 * 4];
    const guchar *data = cairo_image_surface_get_data(to);
    int stride = cairo_image_surface_get_stride(to);
    for (int y = 0; y < 32; y++) for (int x = 0; x < 32; x++) {
        guint32 c = *(const guint32 *)(const void *)(data + y * stride + x * 4), a = c >> 24;
        guchar *o = out + (y * 32 + x) * 4;
        for (int i = 0; i < 3; i++) { guint32 one = c >> (16 - 8 * i) & 255; o[i] = (guchar)(a ? MIN(one * 255 / a, 255) : 0); }
        o[3] = (guchar)a;
    }
    cairo_surface_destroy(to);
    char *text = g_base64_encode(out, sizeof out);
    say("icon %d %s", v->id, text);
    g_free(text);
}

static void on_found(WebKitFindController *f, guint n, gpointer u) { (void)u; View *v = view_of(webkit_find_controller_get_web_view(f)); if (v) say("found %d %u", v->id, n == G_MAXUINT ? 1000 : n); }
static void on_lost(WebKitFindController *f, gpointer u) { on_found(f, 0, u); }

// Ends the engine. An open dialog, such as the one for printing, runs a loop of its own inside the
// main one, which would go on without a browser.
static gboolean leave_again(gpointer u) { (void)u; if (gtk_main_level() > 0) gtk_main_quit(); return G_SOURCE_CONTINUE; }
static void leave(void) {
    GList *all = gtk_window_list_toplevels();
    for (GList *l = all; l; l = l->next) if (GTK_IS_DIALOG(l->data)) gtk_dialog_response(l->data, GTK_RESPONSE_CANCEL);
    g_list_free(all);
    gtk_main_quit();
    g_timeout_add(100, leave_again, NULL);
}

// WebKit's inspector would dock into the window nobody sees, and closes when its view finds no place.
// So docked or not, it gets a window of its own.
static gboolean shut_inspector(GtkWidget *w, GdkEvent *e, gpointer u) { (void)w; (void)e; webkit_web_inspector_close(u); return TRUE; }
static gboolean on_inspector(WebKitWebInspector *i, gpointer u) {
    (void)u;
    GtkWidget *view = GTK_WIDGET(webkit_web_inspector_get_web_view(i));
    if (!view) return FALSE;
    GtkWidget *w = g_object_get_data(G_OBJECT(i), "window");
    if (!w) {
        w = gtk_window_new(GTK_WINDOW_TOPLEVEL);
        gtk_window_set_title(GTK_WINDOW(w), "Inspector");
        gtk_window_set_default_size(GTK_WINDOW(w), 1000, 640);
        g_signal_connect(w, "delete-event", G_CALLBACK(shut_inspector), i);
        g_object_set_data(G_OBJECT(i), "window", w);
    }
    if (!gtk_widget_get_parent(view)) gtk_container_add(GTK_CONTAINER(w), view);
    gtk_widget_show(view);
    gtk_window_present(GTK_WINDOW(w));
    return TRUE;
}
static gboolean on_inspector_loose(WebKitWebInspector *i, gpointer u) { (void)i; (void)u; return TRUE; }
static void on_inspector_closed(WebKitWebInspector *i, gpointer u) {
    (void)u;
    GtkWidget *w = g_object_get_data(G_OBJECT(i), "window");
    if (!w) return;
    g_object_set_data(G_OBJECT(i), "window", NULL);
    GtkWidget *view = gtk_bin_get_child(GTK_BIN(w));
    if (view) gtk_container_remove(GTK_CONTAINER(w), view);
    gtk_widget_destroy(w);
}

static void free_entry(gpointer p) { Entry *e = p; g_free(e->label); g_free(e->act); g_free(e->ext); g_free(e); }
static void free_spot(Spot *s) {
    if (!s) return;
    g_free(s->link); g_free(s->image); g_free(s->selection); g_free(s->page);
    g_ptr_array_unref(s->entries);
    g_free(s);
}

static Spot *filling;
static void add_entry(const char *ext, const char *act, const char *label) {
    Entry *e = g_new(Entry, 1);
    *e = (Entry){ g_strdup(label), g_strdup(act), g_strdup(ext) };
    g_ptr_array_add(filling->entries, e);
}

// The page has said what is selected, so the menu can open.
static void on_selection(GObject *o, GAsyncResult *r, gpointer u) {
    Spot *s = u;
    JSCValue *value = webkit_web_view_evaluate_javascript_finish(WEBKIT_WEB_VIEW(o), r, NULL);
    s->selection = value && jsc_value_is_string(value) ? jsc_value_to_string(value) : g_strdup("");
    g_clear_object(&value);
    View *v = find(s->id);
    if (!v || v->web != WEBKIT_WEB_VIEW(o)) { free_spot(s); return; }
    filling = s;
    if (s->link) { add_entry(NULL, "open-link", "Open link in new tab"); add_entry(NULL, "peek-link", "Peek in a small window"); add_entry(NULL, "later-link", "Read later"); add_entry(NULL, "copy-link", "Copy link"); add_entry(NULL, "save-link", "Save link"); }
    if (s->image) { add_entry(NULL, "open-image", "Open image in new tab"); add_entry(NULL, "copy-image", "Copy image address"); add_entry(NULL, "save-image", "Save image"); }
    if (s->editable && s->selected) add_entry(NULL, "Cut", "Cut");
    if (s->selected) add_entry(NULL, "Copy", "Copy");
    if (s->editable) { add_entry(NULL, "paste", "Paste"); add_entry(NULL, "SelectAll", "Select all"); }
    if (!s->entries->len) {
        if (webkit_web_view_can_go_back(v->web)) add_entry(NULL, "back", "Back");
        if (webkit_web_view_can_go_forward(v->web)) add_entry(NULL, "forward", "Forward");
        add_entry(NULL, "reload", "Reload");
        add_entry(NULL, "SelectAll", "Select all");
        add_entry(NULL, "print", "Print");
        add_entry(NULL, "inspect", "Inspect");
    }
    if (pip_open(v->web)) add_entry(NULL, "pip", "Video back to the tab");
    else if (pip_has(v->web)) add_entry(NULL, "pip", "Picture in picture");
    if (s->selected && !s->editable && s->selection[0]) add_entry(NULL, "search", "Search the web for this");
    if (v != aside && !v->own && on_web(s->page)) {
        if (s->selected && !s->editable && s->selection[0]) add_entry(NULL, "ask-picked", "Ask the side panel about this text");
        add_entry(NULL, "ask-page", "Ask the side panel about this page");
    }
    if (!v->own && !v->alone) ext_menu(&(ExtSpot){ s->link, s->image, s->selection, s->page, s->editable }, add_entry);
    filling = NULL;
    free_spot(v->spot);
    v->spot = s;
    say("menu %d %d %d %d %u", v->id, s->x + left_of(v), s->y, (int)(260 * zoom), s->entries->len);
    for (guint i = 0; i < s->entries->len; i++) say("item %d %u 1 0 %s", v->id, i, ((Entry *)s->entries->pdata[i])->label);
    say("menu-end %d", v->id);
}

// What WebKit's own menu offers for a misspelled word comes first in ours.
static void add_spelling(Spot *s, WebKitContextMenu *m) {
    filling = s;
    for (GList *i = webkit_context_menu_get_items(m); i; i = i->next) {
        WebKitContextMenuAction kind = webkit_context_menu_item_get_stock_action(i->data);
        if (kind == WEBKIT_CONTEXT_MENU_ACTION_SPELLING_GUESS) add_entry(NULL, "respell", webkit_context_menu_item_get_title(i->data));
        if (kind == WEBKIT_CONTEXT_MENU_ACTION_LEARN_SPELLING) add_entry(NULL, "learn-word", "Add to dictionary");
    }
    filling = NULL;
}

static gboolean on_context_menu(WebKitWebView *web, WebKitContextMenu *m, GdkEvent *e, WebKitHitTestResult *h, gpointer u) {
    (void)e; (void)u;
    View *v = view_of(web);
    if (!v) return TRUE;
    Spot *s = g_new0(Spot, 1);
    s->id = v->id; s->x = menu_x; s->y = menu_y;
    if (webkit_hit_test_result_context_is_link(h)) s->link = g_strdup(webkit_hit_test_result_get_link_uri(h));
    if (webkit_hit_test_result_context_is_image(h)) s->image = g_strdup(webkit_hit_test_result_get_image_uri(h));
    s->editable = webkit_hit_test_result_context_is_editable(h);
    s->selected = webkit_hit_test_result_context_is_selection(h);
    s->page = g_strdup(webkit_web_view_get_uri(web) ? webkit_web_view_get_uri(web) : "");
    s->entries = g_ptr_array_new_with_free_func(free_entry);
    if (s->editable) add_spelling(s, m);
    webkit_web_view_evaluate_javascript(web, "String(getSelection()).slice(0, 5000)", -1, WORLD, NULL, NULL, on_selection, s);
    return TRUE;
}

typedef struct { int id; char *path; bool failed; } Pdf;
static void on_pdf_failed(WebKitPrintOperation *op, GError *e, gpointer u) { (void)op; ((Pdf *)u)->failed = true; say("log pdf: %s", e->message); }
static void on_pdf(WebKitPrintOperation *op, gpointer u) {
    Pdf *p = u;
    char *flat = escape(p->path);
    say("pdf %d %s", p->id, p->failed ? "" : flat);
    g_free(flat); g_free(p->path); g_free(p);
    g_object_unref(op);
}

// The reader's downloads folder: the one the desktop names, or ~/Downloads, as the engine for ordinary pages has it.
static const char *downloads_folder(void) {
    static char *own;
    const char *dir = g_get_user_special_dir(G_USER_DIRECTORY_DOWNLOAD);
    if (dir && g_strcmp0(dir, g_get_home_dir())) return dir;
    if (!own) own = g_build_filename(g_get_home_dir(), "Downloads", NULL);
    g_mkdir_with_parents(own, 0700);
    return own;
}

// A file in the downloads folder that is not there yet, named after the page.
static char *new_file(View *v, const char *kind) {
    const char *folder = downloads_folder(), *title = webkit_web_view_get_title(v->web);
    char *cut = g_strndup(title && *title ? title : "Page", 120), *name = g_utf8_make_valid(cut, -1);
    g_free(cut);
    for (char *c = name; *c; c++) if (*c == '/' || (unsigned char)*c < 32) *c = ' ';
    if (*name == '.') *name = ' ';
    char *path = g_strdup_printf("%s/%s.%s", folder, g_strstrip(name), kind);
    for (int n = 1; g_file_test(path, G_FILE_TEST_EXISTS); n++) { g_free(path); path = g_strdup_printf("%s/%s (%d).%s", folder, name, n, kind); }
    g_free(name);
    return path;
}

// A picture of the page, or of what is to be seen of it. A long one takes seconds to pack, so not on the main thread.
typedef struct { int id; char *path; cairo_surface_t *picture; } Shot;
static void free_shot(gpointer u) { Shot *s = u; if (s->picture) cairo_surface_destroy(s->picture); g_free(s->path); g_free(s); }
static void pack_shot(GTask *t, gpointer from, gpointer u, GCancellable *stop) {
    (void)from; (void)stop;
    Shot *s = u;
    g_task_return_boolean(t, cairo_surface_write_to_png(s->picture, s->path) == CAIRO_STATUS_SUCCESS);
}
static void on_packed(GObject *o, GAsyncResult *r, gpointer u) {
    (void)o; (void)u;
    Shot *s = g_task_get_task_data(G_TASK(r));
    bool good = g_task_propagate_boolean(G_TASK(r), NULL);
    if (!good) unlink(s->path);
    char *flat = escape(s->path);
    say("shot %d %s", s->id, good ? flat : "");
    g_free(flat);
}
static void on_page_shot(GObject *o, GAsyncResult *r, gpointer u) {
    View *v = view_of(WEBKIT_WEB_VIEW(o));
    GError *error = NULL;
    cairo_surface_t *picture = webkit_web_view_get_snapshot_finish(WEBKIT_WEB_VIEW(o), r, &error);
    if (error) { say("log picture of the page: %s", error->message); g_error_free(error); }
    if (!v || !picture || cairo_surface_status(picture) != CAIRO_STATUS_SUCCESS) {
        if (picture) cairo_surface_destroy(picture);
        say("shot %d ", GPOINTER_TO_INT(u));
        return;
    }
    Shot *s = g_new0(Shot, 1);
    s->id = v->id; s->path = new_file(v, "png"); s->picture = picture;
    GTask *t = g_task_new(NULL, NULL, on_packed, NULL);
    g_task_set_task_data(t, s, free_shot);
    g_task_run_in_thread(t, pack_shot);
    g_object_unref(t);
}
static void save_shot(View *v, bool whole) {
    webkit_web_view_get_snapshot(v->web, whole ? WEBKIT_SNAPSHOT_REGION_FULL_DOCUMENT : WEBKIT_SNAPSHOT_REGION_VISIBLE, WEBKIT_SNAPSHOT_OPTIONS_NONE, NULL, on_page_shot, GINT_TO_POINTER(v->id));
}

// Settings for printing into a file in the downloads folder, named after the page. `path` is to be freed.
static GtkPrintSettings *into_file(View *v, char **path) {
    *path = new_file(v, "pdf");
    char *uri = g_filename_to_uri(*path, NULL, NULL);
    GtkPrintSettings *how = gtk_print_settings_new();
    gtk_print_settings_set_printer(how, g_dgettext("gtk30", "Print to File"));
    gtk_print_settings_set(how, GTK_PRINT_SETTINGS_OUTPUT_URI, uri);
    gtk_print_settings_set(how, GTK_PRINT_SETTINGS_OUTPUT_FILE_FORMAT, "pdf");
    g_free(uri);
    return how;
}

// Prints the page there, with no questions.
static void save_pdf(View *v) {
    char *path;
    GtkPrintSettings *how = into_file(v, &path);
    WebKitPrintOperation *op = webkit_print_operation_new(v->web);
    webkit_print_operation_set_print_settings(op, how);
    Pdf *p = g_new0(Pdf, 1);
    p->id = v->id; p->path = path;
    g_signal_connect(op, "failed", G_CALLBACK(on_pdf_failed), p);
    g_signal_connect(op, "finished", G_CALLBACK(on_pdf), p);
    webkit_print_operation_print(op);
    g_object_unref(how);
}

// The window for printing runs a loop until it is answered. Started from the command reader, that loop
// would leave every later command unread, and all pages still.
static gboolean ask_printer(gpointer u) {
    webkit_print_operation_run_dialog(u, NULL);
    g_object_unref(u);
    return G_SOURCE_REMOVE;
}

static void on_print_failed(WebKitPrintOperation *op, GError *e, gpointer id) {
    g_object_set_data(G_OBJECT(op), "failed", op);
    say("log print: %s", e->message);
    say("pdf %d ", GPOINTER_TO_INT(id));
}

static void on_printed(WebKitPrintOperation *op, gpointer id) {
    GtkPrintSettings *how = webkit_print_operation_get_print_settings(op);
    const char *printer = how ? gtk_print_settings_get_printer(how) : NULL, *uri = how ? gtk_print_settings_get(how, GTK_PRINT_SETTINGS_OUTPUT_URI) : NULL;
    char *path = uri && !g_strcmp0(printer, g_dgettext("gtk30", "Print to File")) ? g_filename_from_uri(uri, NULL, NULL) : NULL;
    if (path && !g_object_get_data(G_OBJECT(op), "failed")) {
        char *flat = escape(path);
        say("pdf %d %s", GPOINTER_TO_INT(id), flat);
        g_free(flat);
    }
    g_free(path);
}

// GTK would suggest the folder the engine was started in, which is a part of Platelet and cannot be written to.
static void print_page(View *v) {
    char *path;
    GtkPrintSettings *how = into_file(v, &path);
    WebKitPrintOperation *op = webkit_print_operation_new(v->web);
    webkit_print_operation_set_print_settings(op, how);
    g_signal_connect(op, "failed", G_CALLBACK(on_print_failed), GINT_TO_POINTER(v->id));
    g_signal_connect(op, "finished", G_CALLBACK(on_printed), GINT_TO_POINTER(v->id));
    g_object_unref(how); g_free(path);
    g_idle_add(ask_printer, op);
}

static void inspect(View *v) {
    webkit_settings_set_enable_developer_extras(webkit_web_view_get_settings(v->web), TRUE);
    webkit_web_inspector_show(webkit_web_view_get_inspector(v->web));
}

static void set_spelling(WebKitWebContext *c);

// Puts a word into the reader's own list, which all programs with this checker share, and reads the lists anew.
static void on_new_word(GObject *o, GAsyncResult *r, gpointer u) {
    (void)u;
    GError *why = NULL;
    JSCValue *x = webkit_web_view_evaluate_javascript_finish(WEBKIT_WEB_VIEW(o), r, &why);
    if (why) { say("log dictionary: %s", why->message); g_error_free(why); }
    char *word = x && jsc_value_is_string(x) ? g_strstrip(jsc_value_to_string(x)) : NULL;
    const char *const *langs = webkit_web_context_get_spell_checking_languages(context);
    if (word && *word && strlen(word) < 100 && !strpbrk(word, " \t\r\n") && *word != '#') for (; langs && *langs; langs++) {
        char *folder = g_build_filename(g_get_user_config_dir(), "enchant", NULL), *name = g_strdup_printf("%s/%s.dic", folder, *langs);
        g_mkdir_with_parents(folder, 0700);
        FILE *f = fopen(name, "a");
        if (f) { fprintf(f, "%s\n", word); fclose(f); }
        g_free(name); g_free(folder);
    }
    g_free(word);
    g_clear_object(&x);
    set_spelling(context);
    if (lone) set_spelling(lone);
}

static void pick_entry(View *v, int ix) {
    Spot *s = v->spot;
    v->spot = NULL;
    if (s && ix >= 0 && ix < (int)s->entries->len) {
        Entry *e = s->entries->pdata[ix];
        const char *to = strstr(e->act, "-image") ? s->image : s->link;
        if (e->ext) ext_menu_pick(e->ext, e->act, &(ExtSpot){ s->link, s->image, s->selection, s->page, s->editable });
        else if (!strcmp(e->act, "respell")) {
            // WebKit's own menu action works only while its own menu is up, so this does the same by hand.
            webkit_web_view_execute_editing_command(v->web, "SelectWord");
            webkit_web_view_execute_editing_command_with_argument(v->web, "InsertText", e->label);
        }
        else if (!strcmp(e->act, "learn-word")) {
            webkit_web_view_execute_editing_command(v->web, "SelectWord");
            webkit_web_view_evaluate_javascript(v->web, "(e => 'selectionStart' in e ? e.value.slice(e.selectionStart, e.selectionEnd) : String(getSelection()))(document.activeElement)", -1, WORLD, NULL, NULL, on_new_word, NULL);
        }
        else if (!strcmp(e->act, "peek-link")) { if (on_web(to)) say("peek %d %s", v->id, to); }
        else if (!strcmp(e->act, "later-link")) { if (on_web(to)) say("later %d %s", v->id, to); }
        else if (g_str_has_prefix(e->act, "open-")) { if (on_web(to)) say("open-behind %d %s", v->id, to); }
        else if (g_str_has_prefix(e->act, "ask-")) say("ask-aside %d %s", v->id, e->act + 4);
        else if (!strcmp(e->act, "search")) { char *t = escape(s->selection); say("search %d %.500s", v->id, t); g_free(t); }
        else if (!strcmp(e->act, "print")) print_page(v);
        else if (!strcmp(e->act, "pip")) pip_toggle(v->id, v->web, v->window);
        else if (!strcmp(e->act, "inspect")) inspect(v);
        else if (g_str_has_prefix(e->act, "copy-")) gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), to, -1);
        else if (g_str_has_prefix(e->act, "save-")) { if (on_web(to) || g_str_has_prefix(to, "data:") || g_str_has_prefix(to, "blob:")) webkit_web_view_download_uri(v->web, to); }
        else if (!strcmp(e->act, "back")) webkit_web_view_go_back(v->web);
        else if (!strcmp(e->act, "forward")) webkit_web_view_go_forward(v->web);
        else if (!strcmp(e->act, "reload")) webkit_web_view_reload(v->web);
        else if (!strcmp(e->act, "paste")) say("want-paste %d", v->id);
        else webkit_web_view_execute_editing_command(v->web, e->act);
    }
    free_spot(s);
}

// A page closing itself, as extensions' popups and sign-in windows do.
static void on_close(WebKitWebView *web, gpointer u) {
    (void)u;
    View *v = view_of(web);
    if (v) say("ext-close %d", v->id);
}

static void on_menu_closed(WebKitOptionMenu *menu, gpointer u) {
    (void)u;
    for (int i = 0; i < MAX_VIEWS; i++) if (views[i].menu == menu) {
        g_clear_object(&views[i].menu);
        say("menu-close %d", views[i].id);
    }
}

// `<select>` lists would open as real windows; the browser draws them instead.
static gboolean on_option_menu(WebKitWebView *web, WebKitOptionMenu *menu, GdkEvent *e, GdkRectangle *r, gpointer u) {
    (void)e; (void)u;
    View *v = view_of(web);
    if (!v) return FALSE;
    if (v->menu) webkit_option_menu_close(v->menu);
    v->menu = g_object_ref(menu);
    g_signal_connect(menu, "close", G_CALLBACK(on_menu_closed), NULL);
    guint n = webkit_option_menu_get_n_items(menu);
    say("menu %d %d %d %d %u", v->id, r->x * dense + left_of(v), (r->y + r->height) * dense, r->width * dense, n);
    for (guint i = 0; i < n; i++) {
        WebKitOptionMenuItem *it = webkit_option_menu_get_item(menu, i);
        say("item %d %u %d %d %s", v->id, i, webkit_option_menu_item_is_enabled(it) && !webkit_option_menu_item_is_group_label(it),
            webkit_option_menu_item_is_selected(it), webkit_option_menu_item_get_label(it));
    }
    say("menu-end %d", v->id);
    return TRUE;
}

// GDK keeps no name of a pointer, so what WebKit asks for is noted as it passes through here. The numbers are
// those of PointerCursor in pkg/ui/host/abi.blood.
static int pointer_kind(const char *name) {
    static const struct { const char *name; int kind; } known[] = {
        { "pointer", 1 }, { "text", 2 }, { "vertical-text", 2 }, { "none", 5 }, { "grab", 6 }, { "grabbing", 7 }, { "move", 8 }, { "all-scroll", 8 },
        { "not-allowed", 9 }, { "no-drop", 9 }, { "wait", 10 }, { "crosshair", 11 }, { "cell", 11 }, { "zoom-in", 12 }, { "zoom-out", 12 },
        { "ew-resize", 3 }, { "e-resize", 3 }, { "w-resize", 3 }, { "col-resize", 3 }, { "ns-resize", 4 }, { "n-resize", 4 }, { "s-resize", 4 }, { "row-resize", 4 },
    };
    for (size_t i = 0; name && i < G_N_ELEMENTS(known); i++) if (!strcmp(name, known[i].name)) return known[i].kind;
    return 0;
}

G_MODULE_EXPORT GdkCursor *gdk_cursor_new_from_name(GdkDisplay *d, const gchar *name) {
    static GdkCursor *(*real)(GdkDisplay *, const gchar *);
    if (!real) real = (GdkCursor *(*)(GdkDisplay *, const gchar *))dlsym(RTLD_NEXT, "gdk_cursor_new_from_name");
    GdkCursor *c = real(d, name);
    if (c) g_object_set_data(G_OBJECT(c), "platelet-kind", GINT_TO_POINTER(pointer_kind(name)));
    return c;
}

static void say_hover(View *v) { say("hover %d %d %s", v->id, v->pointer, v->over ? v->over : ""); }

G_MODULE_EXPORT void gdk_window_set_cursor(GdkWindow *g, GdkCursor *c) {
    static void (*real)(GdkWindow *, GdkCursor *);
    if (!real) real = (void (*)(GdkWindow *, GdkCursor *))dlsym(RTLD_NEXT, "gdk_window_set_cursor");
    real(g, c);
    gpointer w = NULL;
    if (g) gdk_window_get_user_data(g, &w);
    View *v = w && WEBKIT_IS_WEB_VIEW(w) ? view_of(w) : NULL;
    int kind = c ? GPOINTER_TO_INT(g_object_get_data(G_OBJECT(c), "platelet-kind")) : 0;
    if (!v || v->pointer == kind) return;
    v->pointer = kind;
    say_hover(v);
}

static void on_hover(WebKitWebView *web, WebKitHitTestResult *hit, guint mods, gpointer u) {
    (void)mods; (void)u;
    View *v = view_of(web);
    if (!v) return;
    g_free(v->over);
    v->over = webkit_hit_test_result_context_is_link(hit) ? g_strdup(webkit_hit_test_result_get_link_uri(hit)) : NULL;
    say_hover(v);
}

// A free path among the reader's downloads for a file called `name`: report.pdf, then report (1).pdf.
static char *place_for(const char *name) {
    const char *dir = downloads_folder();
    char *clean = g_path_get_basename(name && *name ? name : "download");
    // No hidden files, and no name that is a folder.
    for (char *c = clean; *c == '.' || *c == '/'; c++) *c = '_';
    const char *dot = strrchr(clean, '.');
    int stem = dot && dot != clean ? (int)(dot - clean) : (int)strlen(clean);
    char *path = g_build_filename(dir, clean, NULL);
    for (int i = 1; g_file_test(path, G_FILE_TEST_EXISTS) && i < 1000; i++) {
        g_free(path);
        char *numbered = g_strdup_printf("%.*s (%d)%s", stem, clean, i, clean + stem);
        path = g_build_filename(dir, numbered, NULL);
        g_free(numbered);
    }
    g_free(clean);
    return path;
}

static gboolean on_destination(WebKitDownload *d, char *name, gpointer u) {
    (void)u;
    const char *asked = g_object_get_data(G_OBJECT(d), "name");
    char *path = place_for(asked ? asked : name);
    webkit_download_set_destination(d, path);
    int seq = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(d), "seq"));
    say("dl %d start %s", seq, path);
    // What a form was sent for, or what a page made itself, does not come again by its address.
    WebKitURIRequest *q = webkit_download_get_request(d);
    const char *how = q ? webkit_uri_request_get_http_method(q) : NULL, *from = q ? webkit_uri_request_get_uri(q) : NULL;
    if (from && on_web(from) && (!how || !strcmp(how, "GET"))) say("dl %d from %s %s", seq, g_object_get_data(G_OBJECT(d), "alone") ? "alone" : "kept", from);
    g_free(path);
    return TRUE;
}

static WebKitDownload *fetching[64];

static void on_received(WebKitDownload *d, guint64 n, gpointer u) {
    (void)n;
    // A few reports a second are enough.
    gint64 *last = g_object_get_data(G_OBJECT(d), "told"), at = g_get_monotonic_time();
    if (at - *last < 300000) return;
    *last = at;
    WebKitURIResponse *r = webkit_download_get_response(d);
    say("dl %d got %" G_GUINT64_FORMAT " %" G_GUINT64_FORMAT, GPOINTER_TO_INT(u), webkit_download_get_received_data_length(d), r ? webkit_uri_response_get_content_length(r) : 0);
}
static void on_fetch_failed(WebKitDownload *d, GError *e, gpointer u) {
    g_object_set_data(G_OBJECT(d), "failed", d);
    say("dl %d fail %s", GPOINTER_TO_INT(u), g_error_matches(e, WEBKIT_DOWNLOAD_ERROR, WEBKIT_DOWNLOAD_ERROR_CANCELLED_BY_USER) ? "Stopped." : e->message);
}
static void on_fetched(WebKitDownload *d, gpointer u) {
    if (!g_object_get_data(G_OBJECT(d), "failed")) say("dl %d done %" G_GUINT64_FORMAT, GPOINTER_TO_INT(u), webkit_download_get_received_data_length(d));
    for (int i = 0; i < 64; i++) if (fetching[i] == d) g_clear_object(&fetching[i]);
}

static void on_download(WebKitWebContext *c, WebKitDownload *d, gpointer u) {
    (void)u;
    static int last;
    int seq = ++last;
    if (c == lone) g_object_set_data(G_OBJECT(d), "alone", d);
    g_object_set_data(G_OBJECT(d), "seq", GINT_TO_POINTER(seq));
    g_object_set_data_full(G_OBJECT(d), "told", g_new0(gint64, 1), g_free);
    for (int i = 0; i < 64; i++) if (!fetching[i]) { fetching[i] = g_object_ref(d); break; }
    g_signal_connect(d, "decide-destination", G_CALLBACK(on_destination), NULL);
    g_signal_connect(d, "received-data", G_CALLBACK(on_received), GINT_TO_POINTER(seq));
    g_signal_connect(d, "failed", G_CALLBACK(on_fetch_failed), GINT_TO_POINTER(seq));
    g_signal_connect(d, "finished", G_CALLBACK(on_fetched), GINT_TO_POINTER(seq));
}

// A frame's answer to whether a sideways swipe would find anything to scroll.
static char *motion_script, *resume_script, *song_script, *song_page_script;
static void on_swipe(WebKitUserContentManager *m, WebKitJavascriptResult *r, gpointer u) {
    (void)m;
    View *v = view_of(u);
    char *free_ = v ? jsc_value_to_string(webkit_javascript_result_get_js_value(r)) : NULL;
    if (free_) say("swipe %d %d", v->id, *free_ == '1');
    g_free(free_);
}

// The banner on an extension store was clicked. Only Platelet's own scripts can send this.
// A sign-in was sent. The line is made in our own world, so the page has no hand in it.
static void on_typed(WebKitUserContentManager *m, WebKitJavascriptResult *result, gpointer u) {
    (void)m;
    View *v = view_of(u);
    if (!v || v->alone || !vault_open) return;
    char *line = jsc_value_to_string(webkit_javascript_result_get_js_value(result));
    double x, y, w, h;
    // Where the field with the key is, in dots of the picture.
    if (line && sscanf(line, "?key %lf %lf %lf %lf", &x, &y, &w, &h) == 4) {
        double by = dense * webkit_web_view_get_zoom_level(v->web);
        say("typed %d ?key %d %d %d %d", v->id, (int)(x * by) + left_of(v), (int)(y * by), (int)(w * by), (int)(h * by));
    } else if (line && !strpbrk(line, "\r\n")) say("typed %d %s", v->id, line);
    if (line) memset(line, 0, strlen(line));
    g_free(line);
}

static void on_store(WebKitUserContentManager *m, WebKitJavascriptResult *r, gpointer u) {
    (void)m;
    View *v = view_of(WEBKIT_WEB_VIEW(u));
    const char *at = v ? webkit_web_view_get_uri(v->web) : NULL;
    if (!at || !(g_str_has_prefix(at, "https://addons.mozilla.org/") || g_str_has_prefix(at, "https://chromewebstore.google.com/"))) return;
    JSCValue *w = webkit_javascript_result_get_js_value(r);
    char *what = jsc_value_is_string(w) ? jsc_value_to_string(w) : g_strdup("");
    if (strlen(what) < 100 && !strpbrk(what, " \t\r\n")) say("store %s", what);
    g_free(what);
}

// Sites that follow the desktop into dark by themselves, but only once their scripts have run. Taking
// them for light ones would start all of Dark Reader for nothing.
static const char *const OWN_DARK[] = {
    "https://*.youtube.com/*", "https://*.reddit.com/*", "https://*.twitch.tv/*", "https://*.discord.com/*", "https://discord.com/*",
    "https://*.spotify.com/*", "https://*.netflix.com/*", "https://x.com/*", "https://*.whatsapp.com/*", NULL
};

// Ads are let through on the sites in `free_sites`, each between spaces.
static char *free_sites;
static bool gpc;
static bool glides; // a notch of the wheel moves a page over a few frames, and not at once
static void set_filter(View *v) {
    const char *url = webkit_web_view_get_uri(v->web);
    GUri *u = url ? g_uri_parse(url, G_URI_FLAGS_NONE, NULL) : NULL;
    char *name = u && g_uri_get_host(u) ? g_strdup_printf(" %s ", g_uri_get_host(u)) : NULL;
    bool want = block_on && filter && !v->own && !(name && free_sites && strstr(free_sites, name));
    if (u) g_uri_unref(u);
    g_free(name);
    if (want == v->filtered) return;
    v->filtered = want;
    WebKitUserContentManager *m = webkit_web_view_get_user_content_manager(v->web);
    if (want) webkit_user_content_manager_add_filter(m, filter); else webkit_user_content_manager_remove_filter(m, filter);
}

// The reader's own styles: a folder with one HOST.css for each site. What was hidden by pointing at it
// is in the same files, marked so that it can be taken back.
static char *styles_folder;
static GPtrArray *styles;
#define ZAPPED " { display: none !important } /* hidden by hand */"

static void put_styles(View *v, bool on) {
    if (v->own || !styles) return;
    WebKitUserContentManager *m = webkit_web_view_get_user_content_manager(v->web);
    for (guint i = 0; i < styles->len; i++) {
        if (on) webkit_user_content_manager_add_style_sheet(m, styles->pdata[i]);
        else webkit_user_content_manager_remove_style_sheet(m, styles->pdata[i]);
    }
}

static void read_styles(void) {
    for (int i = 0; i < MAX_VIEWS; i++) if (views[i].id) put_styles(&views[i], false);
    if (styles) g_ptr_array_free(styles, TRUE);
    styles = g_ptr_array_new_with_free_func((GDestroyNotify)webkit_user_style_sheet_unref);
    GDir *d = styles_folder ? g_dir_open(styles_folder, 0, NULL) : NULL;
    for (const char *name; d && (name = g_dir_read_name(d));) {
        if (!g_str_has_suffix(name, ".css")) continue;
        char *path = g_build_filename(styles_folder, name, NULL), *css = NULL;
        char *site = g_strdup_printf("*://%.*s/*", (int)strlen(name) - 4, name);
        const char *where[] = { site, NULL };
        if (g_file_get_contents(path, &css, NULL, NULL)) g_ptr_array_add(styles, webkit_user_style_sheet_new(css, WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES, WEBKIT_USER_STYLE_LEVEL_USER, where, NULL));
        g_free(css); g_free(site); g_free(path);
    }
    if (d) g_dir_close(d);
    for (int i = 0; i < MAX_VIEWS; i++) if (views[i].id) put_styles(&views[i], true);
}

// The file for the site a page is from, or NULL.
static char *style_file(View *v) {
    const char *url = webkit_web_view_get_uri(v->web);
    GUri *u = url ? g_uri_parse(url, G_URI_FLAGS_NONE, NULL) : NULL;
    const char *host = u ? g_uri_get_host(u) : NULL;
    char *path = NULL;
    if (host && *host && *host != '.' && !strchr(host, '/') && styles_folder) { char *name = g_strconcat(host, ".css", NULL); path = g_build_filename(styles_folder, name, NULL); g_free(name); }
    if (u) g_uri_unref(u);
    return path;
}

static void zap(View *v, const char *selector) {
    char *path = style_file(v), *old = NULL;
    if (!path || !*selector || strpbrk(selector, "{}\n")) { say("zapped %d 0", v->id); g_free(path); return; }
    g_file_get_contents(path, &old, NULL, NULL);
    char *text = g_strconcat(old ? old : "", old && *old && !g_str_has_suffix(old, "\n") ? "\n" : "", selector, ZAPPED "\n", NULL);
    g_mkdir_with_parents(styles_folder, 0700);
    bool ok = g_file_set_contents(path, text, -1, NULL);
    read_styles();
    say("zapped %d %d", v->id, ok);
    g_free(text); g_free(old); g_free(path);
}

// Brings back what was hidden last on this site.
static void unzap(View *v) {
    char *path = style_file(v), *old = NULL;
    if (path && g_file_get_contents(path, &old, NULL, NULL)) {
        char **lines = g_strsplit(old, "\n", -1);
        int last = -1;
        for (int i = 0; lines[i]; i++) if (g_str_has_suffix(lines[i], ZAPPED)) last = i;
        if (last >= 0) {
            GString *text = g_string_new(NULL);
            for (int i = 0; lines[i]; i++) if (i != last && (lines[i][0] || lines[i + 1])) g_string_append_printf(text, "%s\n", lines[i]);
            g_file_set_contents(path, text->str, -1, NULL);
            g_string_free(text, TRUE);
            read_styles();
        }
        g_strfreev(lines);
    }
    g_free(old); g_free(path);
}

// A page or a frame wants to make or use a passkey. Sent by our own relay.
static gboolean on_passkey(WebKitUserContentManager *m, JSCValue *said, WebKitScriptMessageReply *reply, gpointer u) {
    (void)m;
    View *v = view_of(u);
    if (!v || v->own) return FALSE;
    char *text = jsc_value_to_string(said);
    keys_ask(v->web, v->id, v == scr->active || v == scr->beside, text ? text : "", reply);
    g_free(text);
    return TRUE;
}

// resume.js notes where a film is, or asks.
static gboolean on_resume(WebKitUserContentManager *m, JSCValue *said, WebKitScriptMessageReply *reply, gpointer u) {
    (void)m;
    View *v = view_of(u);
    if (!v || v->own) return FALSE;
    char *text = jsc_value_to_string(said), *answer = resume_say(text ? text : "", v->alone);
    JSCValue *back = jsc_value_new_string(jsc_value_get_context(said), answer);
    webkit_script_message_reply_return_value(reply, back);
    g_object_unref(back);
    g_free(answer);
    g_free(text);
    return TRUE;
}

// See song.c.
static gboolean on_song(WebKitUserContentManager *m, JSCValue *said, WebKitScriptMessageReply *reply, gpointer u) {
    (void)m;
    View *v = view_of(u);
    if (!v || v->own) return FALSE;
    char *text = jsc_value_to_string(said);
    if (!song_say(v->id, v->alone, text ? text : "", reply)) {
        JSCValue *back = jsc_value_new_string(jsc_value_get_context(said), "");
        webkit_script_message_reply_return_value(reply, back);
        g_object_unref(back);
    }
    g_free(text);
    return TRUE;
}

// A slim bar of our own for every page, below what the page asks for itself.
static void slim_bars(WebKitUserContentManager *m) {
    static WebKitUserStyleSheet *slim;
    if (!slim) slim = webkit_user_style_sheet_new(
        // A colour for the bar, which dark mode gives, would bring back the wide one.
        "* { scrollbar-color: auto !important }"
        "::-webkit-scrollbar { width: 11px; height: 11px; background: transparent }"
        "::-webkit-scrollbar-corner { background: transparent }"
        "::-webkit-scrollbar-thumb { background: rgba(128, 128, 128, .55); background-clip: padding-box; border: 2px solid transparent; border-radius: 6px; min-height: 32px; min-width: 32px }"
        "::-webkit-scrollbar-thumb:hover, ::-webkit-scrollbar-thumb:active { background-color: rgba(128, 128, 128, .85) }", WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES, WEBKIT_USER_STYLE_LEVEL_USER, NULL, NULL);
    webkit_user_content_manager_add_style_sheet(m, slim);
}

// Applies ad blocking and dark mode to one view, as they stand now.
static void dress(View *v) {
    if (v->own) return;
    WebKitUserContentManager *m = webkit_web_view_get_user_content_manager(v->web);
    webkit_user_content_manager_remove_all_filters(m);
    webkit_user_content_manager_remove_all_scripts(m);
    v->filtered = false;
    set_filter(v);
    if (dark_on && dark_script) {
        GStrvBuilder *all = g_strv_builder_new();
        for (guint i = 0; OWN_DARK[i]; i++) g_strv_builder_add(all, OWN_DARK[i]);
        for (char **u = undark; u && *u; u++) g_strv_builder_add(all, *u);
        char **deny = g_strv_builder_end(all);
        g_strv_builder_unref(all);
        WebKitUserScript *s = webkit_user_script_new_for_world(dark_script, WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES,
            WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, WORLD, NULL, (const char *const *)deny);
        g_strfreev(deny);
        webkit_user_content_manager_add_script(m, s);
        webkit_user_script_unref(s);
    }
    const char *youtube[] = { "https://*.youtube.com/*", "https://*.youtube-nocookie.com/*", NULL };
    if (ads_script && block_on && !(free_sites && strstr(free_sites, "youtube.com"))) {
        WebKitUserScript *s = webkit_user_script_new(ads_script, WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES, WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, youtube, NULL);
        webkit_user_content_manager_add_script(m, s);
        webkit_user_script_unref(s);
    }
    const char *tube[] = { sponsor_on ? sponsor_script : NULL, tube_on ? tube_script : NULL };
    for (int i = 0; i < 2; i++) if (tube[i]) {
        char *source = i ? g_strdup_printf("globalThis.plateletTube = \"%s\";\n%s", tube_parts ? tube_parts : "shorts promos ends", tube[i]) : g_strdup(tube[i]);
        WebKitUserScript *s = webkit_user_script_new_for_world(source, WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES,
            WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, WORLD, youtube, NULL);
        g_free(source);
        webkit_user_content_manager_add_script(m, s);
        webkit_user_script_unref(s);
    }
    // These need YouTube's player and its page's own functions, which only the page's own world has.
    const char *inside[] = { tube_on ? glow_script : NULL, tube_on && tube_parts && strstr(tube_parts, "sharp") ? sharp_script : NULL };
    for (int i = 0; i < 2; i++) if (inside[i]) {
        WebKitUserScript *s = webkit_user_script_new(inside[i], WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES, WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, youtube, NULL);
        webkit_user_content_manager_add_script(m, s);
        webkit_user_script_unref(s);
    }
    if (typed_script && vault_open && !v->alone) {
        WebKitUserScript *s = webkit_user_script_new_for_world(typed_script, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME, WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, WORLD, NULL, NULL);
        webkit_user_content_manager_add_script(m, s);
        webkit_user_script_unref(s);
    }
    keys_dress(m, WORLD);
    for (int i = 0; gpu_script && !v->alone && i < 2; i++) {
        WebKitUserScript *s = i ? webkit_user_script_new(gpu_script, WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES, WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, NULL, NULL)
            : webkit_user_script_new_for_world(gpu_script, WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES, WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, WORLD, NULL, NULL);
        webkit_user_content_manager_add_script(m, s);
        webkit_user_script_unref(s);
    }
    if (store_script) {
        const char *stores[] = { "https://addons.mozilla.org/*", "https://chromewebstore.google.com/*", NULL };
        WebKitUserScript *s = webkit_user_script_new_for_world(store_script, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME, WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, WORLD, stores, NULL);
        webkit_user_content_manager_add_script(m, s);
        webkit_user_script_unref(s);
    }
    guard_dress(v->web, m, gpc);
    // Takes all styles away first, so ours come after it.
    if (!v->alone) ext_dress(m); else webkit_user_content_manager_remove_all_style_sheets(m);
    slim_bars(m);
    put_styles(v, true);
    pip_dress(m, WORLD);
    // In the page's own world: it changes what the page is told of full screen.
    if (film_script) {
        WebKitUserScript *s = webkit_user_script_new(film_script, WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES, WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, NULL, NULL);
        webkit_user_content_manager_add_script(m, s);
        webkit_user_script_unref(s);
    }
    if (resume_script) {
        // Tests set this, to not wait ten minutes until a stopped film may go.
        const char *rest = g_getenv("PLATELET_REST");
        char *source = rest ? g_strdup_printf("globalThis.plateletRest = %d;\n%s", atoi(rest), resume_script) : g_strdup(resume_script);
        WebKitUserScript *s = webkit_user_script_new_for_world(source, WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES, WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, WORLD, NULL, NULL);
        g_free(source);
        webkit_user_content_manager_add_script(m, s);
        webkit_user_script_unref(s);
    }
    if (song_page_script) {
        WebKitUserScript *s = webkit_user_script_new(song_page_script, WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES, WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, NULL, NULL);
        webkit_user_content_manager_add_script(m, s);
        webkit_user_script_unref(s);
    }
    if (song_script) {
        WebKitUserScript *s = webkit_user_script_new_for_world(song_script, WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES, WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, WORLD, NULL, NULL);
        webkit_user_content_manager_add_script(m, s);
        webkit_user_script_unref(s);
    }
    if (motion_script) {
        WebKitUserScript *s = webkit_user_script_new_for_world(motion_script, WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES, WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, WORLD, NULL, NULL);
        webkit_user_content_manager_add_script(m, s);
        webkit_user_script_unref(s);
    }
    GdkRGBA back = { 1, 1, 1, 1 };
    if (dark_on) back = (GdkRGBA){ 0.102, 0.067, 0.063, 1 };
    webkit_web_view_set_background_color(v->web, &back);
}

static char *proxy, *names;
static bool spelling;

static void set_spelling(WebKitWebContext *c) {
    // Without a region a language has no dictionary of its own: "de" is found as de_DE, "C" not at all.
    GPtrArray *l = g_ptr_array_new_with_free_func(g_free);
    for (const char *const *n = g_get_language_names(); *n; n++)
        if (strchr(*n, '_') && !strpbrk(*n, ".@")) g_ptr_array_add(l, g_strdup(*n));
    if (!l->len) g_ptr_array_add(l, g_strdup("en_US"));
    g_ptr_array_add(l, NULL);
    webkit_web_context_set_spell_checking_languages(c, (const char *const *)l->pdata);
    webkit_web_context_set_spell_checking_enabled(c, spelling);
    g_ptr_array_free(l, TRUE);
}
static WebKitWebContext *apart;

// The reader's own proxy comes first, then an extension that steers, then encrypted DNS. The first two look
// names up themselves; the last two have a relay of ours in the proxy's place.
static void set_way(WebKitWebContext *c) {
    WebKitNetworkProxySettings *way = NULL;
    if (proxy && *proxy) way = webkit_network_proxy_settings_new(proxy, NULL);
    else if (ext_steers()) way = webkit_network_proxy_settings_new(steer_way(c == lone ? STEER_ALONE : c == apart ? STEER_OWN : STEER_WEB), NULL);
    else if (names && *names) {
        const char *relay = names_way(names);
        // Without the relay nothing loads: asking in the open would break what was promised.
        way = webkit_network_proxy_settings_new(relay ? relay : "socks5://127.0.0.1:9", names_home);
    }
    webkit_website_data_manager_set_network_proxy_settings(webkit_web_context_get_website_data_manager(c), way ? WEBKIT_NETWORK_PROXY_MODE_CUSTOM : WEBKIT_NETWORK_PROXY_MODE_DEFAULT, way);
    if (way) webkit_network_proxy_settings_free(way);
}
// Containers that were opened in this run. Each is a context of its own, so that its cookies, storage and
// cache lie in a folder of their own.
#define MAX_JARS 64
static struct { int id; WebKitWebContext *c; } jars[MAX_JARS];
static bool ext_ready;

static void set_ways(void) {
    for (int i = 0; i < MAX_JARS; i++) if (jars[i].c) set_way(jars[i].c);
    set_way(context);
    if (lone) set_way(lone);
    if (apart) set_way(apart);
}

// Page processes started from here on count what is blocked, and add the signal to their requests if it is on.
static void on_new_process(WebKitWebContext *c, gpointer u) {
    (void)u;
    const char *root = g_getenv("WEBKIT_ROOT");
    if (!root) return;
    char *folder = g_build_filename(root, "lib", "x86_64-linux-gnu", "webkit2gtk-4.1", "platelet", NULL);
    webkit_web_context_set_web_extensions_directory(c, folder);
    webkit_web_context_set_web_extensions_initialization_user_data(c, g_variant_new_boolean(gpc));
    g_free(folder);
}

static WebKitWebContext *private_context(void) {
    if (!lone) {
        lone = webkit_web_context_new_ephemeral();
        webkit_website_data_manager_set_itp_enabled(webkit_web_context_get_website_data_manager(lone), TRUE);
        g_signal_connect(lone, "download-started", G_CALLBACK(on_download), NULL);
        g_signal_connect(lone, "initialize-web-extensions", G_CALLBACK(on_new_process), NULL);
        set_way(lone);
        set_spelling(lone);
    }
    return lone;
}

// A context that keeps what it holds in `folder`. The usual one and the containers are all made here, so that
// they cannot differ.
static WebKitWebContext *kept_context(const char *folder) {
    char *data = g_build_filename(g_get_user_data_dir(), place_name(), folder, NULL), *cache = g_build_filename(g_get_user_cache_dir(), place_name(), folder, NULL);
    char *cookies = g_build_filename(data, "cookies.sqlite", NULL), *icons = g_build_filename(cache, "icons", NULL);
    g_mkdir_with_parents(data, 0700);
    WebKitWebsiteDataManager *store = webkit_website_data_manager_new("base-data-directory", data, "base-cache-directory", cache, NULL);
    webkit_website_data_manager_set_itp_enabled(store, TRUE);
    // Under memory pressure WebKit frees caches early, and a page past the limit is stopped, not swapped.
    WebKitMemoryPressureSettings *memory = webkit_memory_pressure_settings_new();
    webkit_memory_pressure_settings_set_memory_limit(memory, 2048);
    webkit_memory_pressure_settings_set_conservative_threshold(memory, 0.25);
    // A YouTube page grows to 800 MB in half a minute, half of it left over. Above 600 MB everything unused goes.
    // Cleaning up all the time in place of that (JSC_smallHeapGrowthFactor) makes scripts take twice as long.
    // Looked at every 15 seconds, it cost 7 percent in Speedometer; once a minute it costs nothing.
    webkit_memory_pressure_settings_set_strict_threshold(memory, 0.3);
    webkit_memory_pressure_settings_set_poll_interval(memory, 60);
    WebKitWebContext *c = g_object_new(WEBKIT_TYPE_WEB_CONTEXT, "website-data-manager", store, "memory-pressure-settings", memory, NULL);
    webkit_memory_pressure_settings_free(memory);
    webkit_web_context_set_cache_model(c, WEBKIT_CACHE_MODEL_DOCUMENT_BROWSER);
    webkit_cookie_manager_set_persistent_storage(webkit_web_context_get_cookie_manager(c), cookies, WEBKIT_COOKIE_PERSISTENT_STORAGE_SQLITE);
    g_signal_connect(c, "download-started", G_CALLBACK(on_download), NULL);
    g_signal_connect(c, "initialize-web-extensions", G_CALLBACK(on_new_process), NULL);
    webkit_web_context_set_favicon_database_directory(c, icons);
    guard_folder(data, icons);
    g_object_unref(store);
    g_free(data); g_free(cache); g_free(cookies); g_free(icons);
    return c;
}

// Container `id`, or NULL if too many are open: then nothing loads, rather than in the wrong place.
#define JAR_FOLDER "webkit-jar-"
static WebKitWebContext *jar_context(int id) {
    int room = -1;
    for (int i = 0; i < MAX_JARS; i++) {
        if (jars[i].c && jars[i].id == id) return jars[i].c;
        if (!jars[i].c && room < 0) room = i;
    }
    if (room < 0 || id <= 0) return NULL;
    char *folder = g_strdup_printf(JAR_FOLDER "%d", id);
    WebKitWebContext *c = kept_context(folder);
    g_free(folder);
    jars[room].id = id;
    jars[room].c = c;
    set_way(c);
    set_spelling(c);
    if (ext_ready) ext_prepare(c);
    return c;
}

// Opens every container that has a folder, for what is to be done to all of them.
static void open_jars(void) {
    char *base = g_build_filename(g_get_user_data_dir(), place_name(), NULL);
    GDir *d = g_dir_open(base, 0, NULL);
    for (const char *n; d && (n = g_dir_read_name(d));) if (g_str_has_prefix(n, JAR_FOLDER)) jar_context(atoi(n + strlen(JAR_FOLDER)));
    if (d) g_dir_close(d);
    g_free(base);
}

// Deletes a folder and all in it, without following links out of it.
static void delete_tree(const char *path) {
    if (!g_file_test(path, G_FILE_TEST_IS_SYMLINK) && g_file_test(path, G_FILE_TEST_IS_DIR)) {
        GDir *d = g_dir_open(path, 0, NULL);
        for (const char *n; d && (n = g_dir_read_name(d));) { char *one = g_build_filename(path, n, NULL); delete_tree(one); g_free(one); }
        if (d) g_dir_close(d);
    }
    remove(path);
}
static void delete_jar(int id) {
    char *folder = g_strdup_printf(JAR_FOLDER "%d", id);
    char *data = g_build_filename(g_get_user_data_dir(), place_name(), folder, NULL), *cache = g_build_filename(g_get_user_cache_dir(), place_name(), folder, NULL);
    delete_tree(data);
    delete_tree(cache);
    g_free(folder); g_free(data); g_free(cache);
}
static void on_jar_empty(GObject *o, GAsyncResult *r, gpointer u) {
    webkit_website_data_manager_clear_finish(WEBKIT_WEBSITE_DATA_MANAGER(o), r, NULL);
    int id = GPOINTER_TO_INT(u);
    for (int i = 0; i < MAX_JARS; i++) if (jars[i].c && jars[i].id == id) { g_clear_object(&jars[i].c); jars[i].id = 0; }
    delete_jar(id);
}

// The home of extensions that steer the connection, made for the first of them.
static WebKitWebContext *apart_context(void) {
    if (apart) return apart;
    char *data = g_build_filename(g_get_user_data_dir(), place_name(), "webkit-apart", NULL), *cache = g_build_filename(g_get_user_cache_dir(), place_name(), "webkit-apart", NULL), *cookies = g_build_filename(data, "cookies.sqlite", NULL);
    g_mkdir_with_parents(data, 0700);
    WebKitWebsiteDataManager *store = webkit_website_data_manager_new("base-data-directory", data, "base-cache-directory", cache, NULL);
    webkit_website_data_manager_set_itp_enabled(store, TRUE);
    apart = webkit_web_context_new_with_website_data_manager(store);
    webkit_web_context_set_cache_model(apart, WEBKIT_CACHE_MODEL_DOCUMENT_VIEWER);
    webkit_cookie_manager_set_persistent_storage(webkit_web_context_get_cookie_manager(apart), cookies, WEBKIT_COOKIE_PERSISTENT_STORAGE_SQLITE);
    g_signal_connect(apart, "download-started", G_CALLBACK(on_download), NULL);
    set_way(apart);
    g_object_unref(store);
    g_free(data); g_free(cache); g_free(cookies);
    return apart;
}

// `from` is the view whose page opened this one, if a page did.
static View *open_view(int id, const char *url, View *from, bool alone, int jar) {
    View *v = NULL;
    for (int i = 0; i < MAX_VIEWS && !v; i++) if (!views[i].id) v = &views[i];
    if (!v || id == 0) return NULL;
    memset(v, 0, sizeof *v);
    v->id = id;
    v->own = ext_is_url(url);
    v->alone = alone && !v->own;
    v->jar = v->own || v->alone ? 0 : jar;
    WebKitWebContext *home = v->own || from ? NULL : v->alone ? private_context() : v->jar ? jar_context(v->jar) : context;
    if (!v->own && !from && !home) { v->id = 0; return NULL; }
    v->web = v->own ? ext_view(url) : from ? g_object_new(WEBKIT_TYPE_WEB_VIEW, "related-view", from->web, "user-content-manager", webkit_user_content_manager_new(), NULL)
        : g_object_new(WEBKIT_TYPE_WEB_VIEW, "web-context", home, "user-content-manager", webkit_user_content_manager_new(), NULL);
    if (!v->web) { v->id = 0; return NULL; }
    WebKitSettings *s = webkit_web_view_get_settings(v->web);
    webkit_settings_set_enable_smooth_scrolling(s, glides);
    // A window opened by a page shares its process, and so has the card if that has it.
    if (from) from->kin = v->kin = true;
    set_card(v, from ? from->brisk : !v->own && brisk_site(url));
    if (webgl_way == NO_WEBGL) webkit_settings_set_enable_webgl(s, FALSE);
    g_signal_connect(v->web, "user-message-received", G_CALLBACK(on_page_word), NULL);
    // Tests set this so that they stay silent.
    if (g_getenv("PLATELET_MUTE")) webkit_web_view_set_is_muted(v->web, TRUE);
    webkit_settings_set_enable_write_console_messages_to_stdout(s, g_getenv("PLATELET_DEBUG") != NULL);
    webkit_settings_set_enable_media_stream(s, TRUE);
    webkit_settings_set_enable_webrtc(s, TRUE);
    webkit_settings_set_enable_encrypted_media(s, TRUE);
    webkit_settings_set_enable_back_forward_navigation_gestures(s, FALSE);
    webkit_settings_set_javascript_can_open_windows_automatically(s, FALSE);
    if (!v->own) guard_view(v->web, id, v->alone);
    ime_dress(v->web, on_caret);
    dress(v);
    webkit_web_view_set_zoom_level(v->web, level(zoom));
    v->window = g_object_new(hidden_get_type(), "type", GTK_WINDOW_TOPLEVEL, "decorated", FALSE, NULL);
    gtk_window_set_default_size(GTK_WINDOW(v->window), points(scr->width), points(scr->height));
    gtk_container_add(GTK_CONTAINER(v->window), GTK_WIDGET(v->web));
    if (dense > 1) g_object_notify(G_OBJECT(v->web), "scale-factor");
    g_signal_connect(v->window, "damage-event", G_CALLBACK(on_damage), NULL);
    g_signal_connect(v->web, "notify::title", G_CALLBACK(on_title), NULL);
    g_signal_connect(v->web, "notify::uri", G_CALLBACK(on_uri), NULL);
    g_signal_connect_object(webkit_web_view_get_back_forward_list(v->web), "changed", G_CALLBACK(on_steps), v->web, 0);
    g_signal_connect(v->web, "notify::estimated-load-progress", G_CALLBACK(on_progress), NULL);
    g_signal_connect(v->web, "load-changed", G_CALLBACK(on_load), NULL);
    g_signal_connect(v->web, "load-failed", G_CALLBACK(on_fail), NULL);
    g_signal_connect(v->web, "resource-load-started", G_CALLBACK(on_request), NULL);
    g_signal_connect(v->web, "load-failed-with-tls-errors", G_CALLBACK(on_tls), NULL);
    g_signal_connect(v->web, "web-process-terminated", G_CALLBACK(on_crash), NULL);
    g_signal_connect(v->web, "create", G_CALLBACK(on_create), NULL);
    if (!v->own) g_signal_connect(v->web, "decide-policy", G_CALLBACK(on_policy), NULL);
    g_signal_connect(v->web, "close", G_CALLBACK(on_close), NULL);
    g_signal_connect(v->web, "script-dialog", G_CALLBACK(on_dialog), NULL);
    g_signal_connect(v->web, "authenticate", G_CALLBACK(on_login), NULL);
    g_signal_connect(v->web, "run-file-chooser", G_CALLBACK(on_choose), NULL);
    g_signal_connect(v->web, "enter-fullscreen", G_CALLBACK(on_full), GINT_TO_POINTER(1));
    g_signal_connect(v->web, "leave-fullscreen", G_CALLBACK(on_full), GINT_TO_POINTER(0));
    g_signal_connect(v->web, "show-notification", G_CALLBACK(on_notify), NULL);
    g_signal_connect(v->web, "query-permission-state", G_CALLBACK(on_state_query), NULL);
    g_signal_connect(v->web, "insecure-content-detected", G_CALLBACK(on_mixed), NULL);
    g_signal_connect(v->web, "notify::is-playing-audio", G_CALLBACK(on_sound), NULL);
    if (!v->own && !v->alone) g_signal_connect(v->web, "notify::favicon", G_CALLBACK(on_icon), NULL);
    WebKitFindController *f = webkit_web_view_get_find_controller(v->web);
    g_signal_connect(f, "counted-matches", G_CALLBACK(on_found), NULL);
    g_signal_connect(f, "failed-to-find-text", G_CALLBACK(on_lost), NULL);
    WebKitWebInspector *looks = webkit_web_view_get_inspector(v->web);
    g_signal_connect(looks, "attach", G_CALLBACK(on_inspector), NULL);
    g_signal_connect(looks, "open-window", G_CALLBACK(on_inspector), NULL);
    g_signal_connect(looks, "bring-to-front", G_CALLBACK(on_inspector), NULL);
    g_signal_connect(looks, "detach", G_CALLBACK(on_inspector_loose), NULL);
    g_signal_connect(looks, "closed", G_CALLBACK(on_inspector_closed), NULL);
    WebKitUserContentManager *mail = webkit_web_view_get_user_content_manager(v->web);
    g_signal_connect(mail, "script-message-received::store", G_CALLBACK(on_store), v->web);
    webkit_user_content_manager_register_script_message_handler_in_world(mail, "store", WORLD);
    g_signal_connect(mail, "script-message-received::typed", G_CALLBACK(on_typed), v->web);
    webkit_user_content_manager_register_script_message_handler_in_world(mail, "typed", WORLD);
    g_signal_connect(mail, "script-message-with-reply-received::passkey", G_CALLBACK(on_passkey), v->web);
    webkit_user_content_manager_register_script_message_handler_with_reply(mail, "passkey", WORLD);
    g_signal_connect(mail, "script-message-with-reply-received::resume", G_CALLBACK(on_resume), v->web);
    webkit_user_content_manager_register_script_message_handler_with_reply(mail, "resume", WORLD);
    g_signal_connect(mail, "script-message-with-reply-received::song", G_CALLBACK(on_song), v->web);
    webkit_user_content_manager_register_script_message_handler_with_reply(mail, "song", WORLD);
    g_signal_connect(mail, "script-message-received::gpu", G_CALLBACK(on_gpu), v->web);
    webkit_user_content_manager_register_script_message_handler_in_world(mail, "gpu", WORLD);
    if (!v->own) {
        pip_listen(v->web, WORLD);
        g_signal_connect(mail, "script-message-received::swipe", G_CALLBACK(on_swipe), v->web);
        webkit_user_content_manager_register_script_message_handler_in_world(mail, "swipe", WORLD);
        g_object_set_data(G_OBJECT(v->web), "pip-id", GINT_TO_POINTER(v->id));
        g_object_set_data(G_OBJECT(v->web), "pip-source", v->window);
    }
    g_signal_connect(v->web, "permission-request", G_CALLBACK(on_permission), NULL);
    g_signal_connect(v->web, "context-menu", G_CALLBACK(on_context_menu), NULL);
    g_signal_connect(v->web, "show-option-menu", G_CALLBACK(on_option_menu), NULL);
    g_signal_connect(v->web, "mouse-target-changed", G_CALLBACK(on_hover), NULL);
    gtk_widget_show_all(v->window);
    return v;
}

static void close_view(View *v) {
    song_gone(v->id);
    for (int i = 0; i < SCREENS; i++) {
        if (screens[i].active == v) screens[i].active = NULL;
        if (screens[i].beside == v) screens[i].beside = NULL;
    }
    if (aside == v) aside = NULL;
    if (held_by == v) held_by = NULL;
    g_clear_object(&v->menu);
    free_spot(v->spot);
    drop_questions(v);
    keys_left(v->id);
    pip_drop(v->web);
    g_free(v->sought);
    g_free(v->at);
    g_free(v->over);
    g_free(v->posted);
    g_free(v->vouched);
    gtk_widget_destroy(v->window);
    memset(v, 0, sizeof *v);
}

static void focus(View *v, bool in) {
    GdkWindow *w = gtk_widget_get_window(GTK_WIDGET(v->web));
    if (!w) return;
    if (in) gtk_widget_grab_focus(GTK_WIDGET(v->web));
    GdkEvent *e = gdk_event_new(GDK_FOCUS_CHANGE);
    e->focus_change.window = g_object_ref(w);
    e->focus_change.in = in;
    gtk_widget_send_focus_change(GTK_WIDGET(v->web), e);
    gdk_event_free(e);
}

// Any mouse GDK knows. The browser's window has the real one, and WebKit only looks at the kind.
static GdkDevice *a_mouse(void) {
    static GdkDevice *found;
    if (found) return found;
    GList *all = gdk_seat_get_slaves(gdk_display_get_default_seat(gdk_display_get_default()), GDK_SEAT_CAPABILITY_POINTER);
    for (GList *l = all; l && !found; l = l->next) if (gdk_device_get_source(l->data) == GDK_SOURCE_MOUSE) found = g_object_ref(l->data);
    g_list_free(all);
    return found;
}

static void deliver(View *v, GdkEvent *e) {
    GdkSeat *seat = gdk_display_get_default_seat(gdk_display_get_default());
    bool key = e->type == GDK_KEY_PRESS || e->type == GDK_KEY_RELEASE;
    gdk_event_set_device(e, key ? gdk_seat_get_keyboard(seat) : gdk_seat_get_pointer(seat));
    e->any.window = g_object_ref(gtk_widget_get_window(GTK_WIDGET(v->web)));
    e->any.send_event = TRUE;
    gtk_widget_event(GTK_WIDGET(v->web), e);
    gdk_event_free(e);
}

static guint32 now(void) { return (guint32)(g_get_monotonic_time() / 1000); }

static void mouse(View *v, const char *kind, double x, double y, int button, int mods) {
    if (button == 3 && !strcmp(kind, "down")) { menu_x = (int)x; menu_y = (int)y; }
    x /= dense; y /= dense;
    if (!strcmp(kind, "move")) {
        GdkEvent *e = gdk_event_new(GDK_MOTION_NOTIFY);
        e->motion.time = now(); e->motion.x = e->motion.x_root = x; e->motion.y = e->motion.y_root = y;
        e->motion.state = mods | buttons;
        deliver(v, e);
        return;
    }
    bool down = !strcmp(kind, "down");
    if (down) { pip_touched(v->web); guard_touched(v->web); }
    // GDK would report a double click with an extra event after the second press. WebKit drops the plain one then,
    // but only if both wait in GDK's own line, and otherwise counts three. It counts plain presses well by itself.
    GdkEvent *e = gdk_event_new(down ? GDK_BUTTON_PRESS : GDK_BUTTON_RELEASE);
    e->button.time = now(); e->button.x = e->button.x_root = x; e->button.y = e->button.y_root = y;
    e->button.button = button; e->button.state = mods | buttons;
    deliver(v, e);
    guint32 mask = GDK_BUTTON1_MASK << (button - 1);
    if (down) buttons |= mask; else buttons &= ~mask;
}

// Two fingers, told as a touchpad's, which WebKit makes the picture of the page larger for. `by` is a
// thousandth of the logarithm of how much, and 0 the end.
static struct { double scale; bool on; } pinched;

static void pinch(View *v, double x, double y, int by) {
    for (int phase = pinched.on ? 1 : 0; phase < 3; phase++) {
        if (phase == 2 && by) break;
        if (phase < 2 && !by) continue;
        if (phase == 0) { pinched.scale = 1; pinched.on = true; }
        if (phase == 1) pinched.scale *= exp(by / 1000.0);
        if (phase == 2 && !pinched.on) break;
        GdkEvent *e = gdk_event_new(GDK_TOUCHPAD_PINCH);
        e->touchpad_pinch.phase = phase == 0 ? GDK_TOUCHPAD_GESTURE_PHASE_BEGIN : phase == 1 ? GDK_TOUCHPAD_GESTURE_PHASE_UPDATE : GDK_TOUCHPAD_GESTURE_PHASE_END;
        e->touchpad_pinch.n_fingers = 2;
        e->touchpad_pinch.time = now();
        e->touchpad_pinch.x = e->touchpad_pinch.x_root = x / dense; e->touchpad_pinch.y = e->touchpad_pinch.y_root = y / dense;
        e->touchpad_pinch.scale = pinched.scale;
        deliver(v, e);
        if (phase == 2) pinched.on = false;
    }
}

static void key(View *v, guint keyval, int mods, bool down) {
    if (down) { pip_touched(v->web); guard_touched(v->web); }
    GdkEvent *e = gdk_event_new(down ? GDK_KEY_PRESS : GDK_KEY_RELEASE);
    e->key.time = now(); e->key.keyval = keyval; e->key.state = mods;
    GdkKeymapKey *keys = NULL;
    gint n = 0;
    if (gdk_keymap_get_entries_for_keyval(gdk_keymap_get_for_display(gdk_display_get_default()), keyval, &keys, &n) && n > 0) {
        e->key.hardware_keycode = keys[0].keycode;
        e->key.group = keys[0].group;
    }
    g_free(keys);
    gunichar c = gdk_keyval_to_unicode(keyval);
    char text[7] = { 0 };
    if (c) g_unichar_to_utf8(c, text);
    e->key.string = g_strdup(text);
    e->key.length = strlen(text);
    deliver(v, e);
}

// The keys that are down in a page, so that one pressed again is a repeat and none stays down for ever.
static struct { int id; guint sym; } pressed[16];
static int held_mods;

static void press(View *v, guint sym, int mods) {
    int spare = -1;
    bool on = false;
    for (int i = 0; i < 16; i++) {
        if (!pressed[i].sym) spare = i;
        else if (pressed[i].id == v->id && pressed[i].sym == sym) on = true;
    }
    if (!on && spare >= 0) { pressed[spare].id = v->id; pressed[spare].sym = sym; }
    key(v, sym, mods, true);
    if (!on && spare < 0) key(v, sym, mods, false);
}

static void let_go(View *v, guint sym, int mods) {
    for (int i = 0; i < 16; i++) if (pressed[i].sym == sym && pressed[i].id == v->id) { pressed[i].sym = 0; key(v, sym, mods, false); }
}

// Shift, Control and Alt are keys to a page too. They come as the set of those that are down now.
static void hold_mods(View *v, int mods) {
    static const struct { int bit; guint sym; } each[] = { { GDK_SHIFT_MASK, GDK_KEY_Shift_L }, { GDK_CONTROL_MASK, GDK_KEY_Control_L }, { GDK_MOD1_MASK, GDK_KEY_Alt_L } };
    for (int i = 0; i < 3; i++) if ((mods ^ held_mods) & each[i].bit) {
        key(v, each[i].sym, held_mods, mods & each[i].bit);
        held_mods ^= each[i].bit;
    }
}

static void let_all_go(void) {
    for (int i = 0; i < 16; i++) if (pressed[i].sym) {
        View *v = find(pressed[i].id);
        guint sym = pressed[i].sym;
        pressed[i].sym = 0;
        if (v) key(v, sym, 0, false);
    }
}

static void resize(int w, int h) {
    scr->width = CLAMP(w, 1, MAX_W);
    scr->height = CLAMP(h, 1, MAX_H);
    for (int i = 0; i < MAX_VIEWS; i++) if (views[i].id && &views[i] != aside && screen_of(&views[i]) == scr && !pip_holds(views[i].window)) {
        // An offscreen window takes its size from the default one, not from resize requests.
        int x, w;
        area(&views[i], &x, &w);
        gtk_window_set_default_size(GTK_WINDOW(views[i].window), points(w), points(scr->height));
        gtk_widget_queue_resize(views[i].window);
    }
    want_paint();
}

static bool fits(View *v) {
    int w, h, x, want;
    gtk_window_get_default_size(GTK_WINDOW(v->window), &w, &h);
    area(v, &x, &want);
    return w == points(want) && h == points(screen_of(v)->height);
}

static void pip_said(const char *line) { say("%s", line); }
// Back from the small window: the page takes its old place, size and zoom.
static void pip_moved(int id) {
    View *v = find(id);
    if (!v) return;
    in_sight();
    webkit_web_view_set_zoom_level(v->web, level(zoom));
    Screen *had = scr;
    scr = screen_of(v);
    resize(scr->width, scr->height);
    scr = had;
    gtk_widget_queue_draw(GTK_WIDGET(v->web));
}

static void dress_all(void) { for (int i = 0; i < MAX_VIEWS; i++) if (views[i].id) dress(&views[i]); }

static void on_filter(GObject *o, GAsyncResult *r, gpointer u) {
    (void)o; (void)u;
    GError *error = NULL;
    WebKitUserContentFilter *f = webkit_user_content_filter_store_save_from_file_finish(filter_store, r, &error);
    if (!f) { say("filter-fail %s", error->message); g_error_free(error); return; }
    if (filter) webkit_user_content_filter_unref(filter);
    filter = f;
    dress_all();
    // Compiling the rules needs a few hundred megabytes for a moment; hand them back.
    malloc_trim(0);
    say("filter-ready");
}

// Compiling takes half a minute of a processor. Nobody waits for it, so it only gets what nothing else wants.
static gboolean compile_calmly(gpointer u) {
    (void)u;
    GDir *all = g_dir_open("/proc/self/task", 0, NULL);
    const char *id;
    while (all && (id = g_dir_read_name(all))) {
        char path[64], *name = NULL;
        g_snprintf(path, sizeof path, "/proc/self/task/%s/comm", id);
        if (g_file_get_contents(path, &name, NULL, NULL) && g_str_has_prefix(name, "ListStore")) setpriority(PRIO_PROCESS, (id_t)atoi(id), 19);
        g_free(name);
    }
    if (all) g_dir_close(all);
    return G_SOURCE_REMOVE;
}

// A list whose compiling was cut short leaves tens of megabytes under a name of six random letters.
static void sweep_filters(const char *dir) {
    GDir *all = g_dir_open(dir, 0, NULL);
    const char *name;
    while (all && (name = g_dir_read_name(all))) {
        if (!g_str_has_prefix(name, "ContentRuleList-") || strlen(name) != 22 || g_str_has_suffix(name, "-secure")) continue;
        char *path = g_build_filename(dir, name, NULL);
        struct stat is;
        if (!lstat(path, &is) && S_ISREG(is.st_mode) && time(NULL) - is.st_mtime > 3600) unlink(path);
        g_free(path);
    }
    if (all) g_dir_close(all);
}

static void on_filter_loaded(GObject *o, GAsyncResult *r, gpointer u) {
    (void)o; (void)u;
    WebKitUserContentFilter *f = webkit_user_content_filter_store_load_finish(filter_store, r, NULL);
    if (!f) { say("filter-missing"); return; }
    if (filter) { webkit_user_content_filter_unref(f); return; }
    filter = f;
    dress_all();
    say("filter-ready");
}

static void on_clip(GtkClipboard *c, const char *text, gpointer u) {
    (void)c; (void)u;
    if (!text || strlen(text) > 1000000) return;
    char *flat = escape(text);
    say("clip %s", flat);
    g_free(flat);
}

static void on_clip_owner(GtkClipboard *c, GdkEvent *e, gpointer u) {
    (void)u;
    // Only what a page copied. What other programs copy is none of the browser's business.
    GdkWindow *owner = e->owner_change.owner;
    if (!owner || gdk_window_get_window_type(owner) == GDK_WINDOW_FOREIGN) return;
    gtk_clipboard_request_text(c, on_clip, NULL);
}

// Pages that were there before the vault opened get their script now, and lose the key when it closes.
static void keys_all(void) {
    const char *with = vault_open ? typed_script : "globalThis.plateletKey?.(false)";
    for (int i = 0; i < MAX_VIEWS && with; i++) {
        View *v = &views[i];
        if (v->id && !v->alone && v->web) webkit_web_view_evaluate_javascript(v->web, with, -1, WORLD, NULL, NULL, NULL, NULL);
    }
}

// Whether the browser's vault has a login for the page: "HOST 1". The page itself is told nothing else.
static void show_key(View *v, const char *rest) {
    char host[256];
    int yes = 0;
    const char *uri = webkit_web_view_get_uri(v->web);
    GUri *at = uri ? g_uri_parse(uri, G_URI_FLAGS_NONE, NULL) : NULL;
    if (at && vault_open && !v->alone && sscanf(rest, "%255s %d", host, &yes) == 2 && !g_strcmp0(g_uri_get_host(at), host))
        webkit_web_view_evaluate_javascript(v->web, yes ? "globalThis.plateletKey?.(true)" : "globalThis.plateletKey?.(false)", -1, WORLD, NULL, NULL, NULL, NULL);
    if (at) g_uri_unref(at);
}

// Puts a login into the page's form. Runs only while the page is still on the host it is for.
static void fill(View *v, char *rest) {
    char **part = g_strsplit(rest, "\t", 3);
    GUri *at = NULL;
    const char *uri = webkit_web_view_get_uri(v->web);
    if (uri) at = g_uri_parse(uri, G_URI_FLAGS_NONE, NULL);
    if (g_strv_length(part) == 3 && at && !g_strcmp0(g_uri_get_scheme(at), "https") && !g_strcmp0(g_uri_get_host(at), part[0])) {
        char *user = unescape(part[1]), *pass = unescape(part[2]);
        GVariantDict args;
        g_variant_dict_init(&args, NULL);
        g_variant_dict_insert(&args, "user", "s", user);
        g_variant_dict_insert(&args, "pass", "s", pass);
        webkit_web_view_call_async_javascript_function(v->web,
            "const seen = e => e && e.offsetParent !== null && !e.disabled && !e.readOnly;"
            "const put = (e, t) => { e.focus(); Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, 'value').set.call(e, t);"
            "  e.dispatchEvent(new Event('input', { bubbles: true })); e.dispatchEvent(new Event('change', { bubbles: true })); };"
            "const all = [...document.querySelectorAll('input')].filter(seen);"
            "const p = all.find(e => e.type === 'password');"
            "const names = all.filter(e => ['text', 'email', 'tel', ''].includes(e.type));"
            "let u = names.find(e => /user|email|login/i.test(e.autocomplete + e.name + e.id));"
            "if (p) { const before = all.slice(0, all.indexOf(p)).filter(e => names.includes(e)); u = before.pop() || u; }"
            "if (u && user) put(u, user);"
            "if (p && pass) put(p, pass);"
            "return (u ? 1 : 0) + (p ? 2 : 0);",
            -1, g_variant_dict_end(&args), WORLD, NULL, NULL, NULL, NULL);
        memset(pass, 0, strlen(pass));
        g_free(user);
        g_free(pass);
    } else say("log fill refused: the page changed or is not https");
    if (at) g_uri_unref(at);
    g_strfreev(part);
}

// Puts quoted text into the writing field of the page in the side panel, and sends nothing. The page
// must still be on the host the browser means, and only a field made for writing is used: never a
// line for names or passwords. Sites build their fields late, so it looks for a while.
static const char *HAND =
    "const open = e => { const r = e.getBoundingClientRect(), s = getComputedStyle(e);"
    "  return r.width > 40 && r.height > 8 && s.visibility !== 'hidden' && s.display !== 'none' && !e.disabled && !e.readOnly; };"
    "const fields = () => { const found = [], walk = root => { for (const e of root.querySelectorAll('*')) {"
    "  if (e.shadowRoot) walk(e.shadowRoot);"
    "  if (e.tagName === 'TEXTAREA' || (e.isContentEditable && !e.parentElement?.isContentEditable)) { if (open(e)) found.push(e); } } };"
    "  walk(document); return found; };"
    "const size = e => { const r = e.getBoundingClientRect(); return r.width * r.height; };"
    "let e = null;"
    "for (let n = 0; n < 40 && !e; n++) {"
    "  const all = fields(); let at = document.activeElement; while (at?.shadowRoot?.activeElement) at = at.shadowRoot.activeElement;"
    "  e = all.includes(at) ? at : all.sort((a, b) => size(b) - size(a))[0] || null;"
    "  if (!e) await new Promise(r => setTimeout(r, 200));"
    "}"
    "if (!e) return 'no';"
    "e.focus();"
    "const had = () => (e.isContentEditable ? e.innerText : e.value);"
    "const before = had().trim(), add = (before ? '\\n\\n' : '') + text;"
    "if (e.isContentEditable) {"
    "  const s = getSelection(); s.selectAllChildren(e); s.collapseToEnd();"
    "  document.execCommand('insertText', false, add);"
    "} else {"
    "  Object.getOwnPropertyDescriptor(HTMLTextAreaElement.prototype, 'value').set.call(e, e.value + add);"
    "  e.dispatchEvent(new Event('input', { bubbles: true }));"
    "  e.selectionStart = e.selectionEnd = e.value.length;"
    "}"
    "const last = text.trimEnd().split('\\n').pop();"
    "return had().includes(last) ? 'ok' : 'no';";

static void on_hand(GObject *o, GAsyncResult *r, gpointer u) {
    JSCValue *value = webkit_web_view_call_async_javascript_function_finish(WEBKIT_WEB_VIEW(o), r, NULL);
    char *s = value ? jsc_value_to_string(value) : g_strdup("no");
    say("handed %d %s", GPOINTER_TO_INT(u), s);
    g_free(s);
    g_clear_object(&value);
}

// `hand ID HOST\tTEXT`, the text escaped.
static void hand(View *v, const char *arg) {
    const char *tab = strchr(arg, '\t'), *uri = webkit_web_view_get_uri(v->web);
    GUri *at = uri ? g_uri_parse(uri, G_URI_FLAGS_NONE, NULL) : NULL;
    const char *host = at ? g_uri_get_host(at) : NULL;
    if (tab && v == aside && host && strlen(host) == (size_t)(tab - arg) && !strncmp(host, arg, (size_t)(tab - arg))) {
        char *text = unescape(tab + 1);
        GVariantDict args;
        g_variant_dict_init(&args, NULL);
        g_variant_dict_insert(&args, "text", "s", text);
        webkit_web_view_call_async_javascript_function(v->web, HAND, -1, g_variant_dict_end(&args), WORLD, NULL, NULL, on_hand, GINT_TO_POINTER(v->id));
        v->typed = true;
        g_free(text);
    } else say("handed %d no", v->id);
    if (at) g_uri_unref(at);
}

static void on_picked(GObject *o, GAsyncResult *r, gpointer u) {
    JSCValue *value = webkit_web_view_evaluate_javascript_finish(WEBKIT_WEB_VIEW(o), r, NULL);
    char *s = value ? jsc_value_to_string(value) : g_strdup(""), *flat = escape(s);
    say("picked %d %s", GPOINTER_TO_INT(u), flat);
    g_free(s);
    g_free(flat);
    g_clear_object(&value);
}

static void on_js(GObject *o, GAsyncResult *r, gpointer u) {
    GError *error = NULL;
    JSCValue *value = webkit_web_view_evaluate_javascript_finish(WEBKIT_WEB_VIEW(o), r, &error);
    if (!value) { say("js %d error %s", GPOINTER_TO_INT(u), error->message); g_error_free(error); return; }
    char *s = jsc_value_to_string(value);
    say("js %d ok %s", GPOINTER_TO_INT(u), s);
    g_free(s);
    g_object_unref(value);
}

// Where a sleeping page leaves its history, scroll position and forms. Other starts of this engine
// find it there, and Platelet clears it when it ends.
static char *naps;
static char *nap_file(int id) { return g_strdup_printf("%s/%d", naps, id); }

// Private pages leave nothing on the disk, not even there.
static GHashTable *lone_naps;

static void keep_nap(View *v) {
    WebKitWebViewSessionState *state = webkit_web_view_get_session_state(v->web);
    GBytes *bytes = webkit_web_view_session_state_serialize(state);
    if (v->alone) {
        if (!lone_naps) lone_naps = g_hash_table_new_full(NULL, NULL, NULL, (GDestroyNotify)g_bytes_unref);
        g_hash_table_insert(lone_naps, GINT_TO_POINTER(v->id), bytes);
        webkit_web_view_session_state_unref(state);
        return;
    }
    char *file = nap_file(v->id);
    gsize n = 0;
    const char *data = g_bytes_get_data(bytes, &n);
    if (g_mkdir_with_parents(naps, 0700) == 0) g_file_set_contents_full(file, data, (gssize)n, G_FILE_SET_CONTENTS_NONE, 0600, NULL);
    g_free(file);
    g_bytes_unref(bytes);
    webkit_web_view_session_state_unref(state);
}

// Notes where a page is while it runs, so that it comes back there if this engine stops.
static void note_place(View *v) { if (v && v->web && !v->own && !v->alone && v != aside && v->id) keep_nap(v); }
static void forget_place(View *v) { char *file = nap_file(v->id); unlink(file); g_free(file); if (lone_naps) g_hash_table_remove(lone_naps, GINT_TO_POINTER(v->id)); }
static gboolean note_places(gpointer u) { (void)u; for (int i = 0; i < SCREENS; i++) { note_place(screens[i].active); note_place(screens[i].beside); } return G_SOURCE_CONTINUE; }

// Wakes page `v` where it was. False when it never slept, or was elsewhere than `url`.
static bool wake(View *v, const char *url) {
    char *file = nap_file(v->id), *data = NULL;
    gsize n = 0;
    bool woken = false;
    GBytes *lone = lone_naps ? g_hash_table_lookup(lone_naps, GINT_TO_POINTER(v->id)) : NULL;
    if (lone) { g_bytes_ref(lone); g_hash_table_remove(lone_naps, GINT_TO_POINTER(v->id)); }
    if (lone || g_file_get_contents(file, &data, &n, NULL)) {
        if (!lone) unlink(file);
        GBytes *bytes = lone ? lone : g_bytes_new_take(data, n);
        WebKitWebViewSessionState *state = webkit_web_view_session_state_new(bytes);
        if (state) {
            webkit_web_view_restore_session_state(v->web, state);
            webkit_web_view_session_state_unref(state);
            WebKitBackForwardListItem *item = webkit_back_forward_list_get_current_item(webkit_web_view_get_back_forward_list(v->web));
            woken = item && !g_strcmp0(webkit_back_forward_list_item_get_uri(item), url);
            if (woken) webkit_web_view_go_to_back_forward_list_item(v->web, item);
        }
        g_bytes_unref(bytes);
    }
    g_free(file);
    return woken;
}

// Whether files someone picked may still be on their way from page `v`. It has a minute to begin.
static bool uploads(View *v) { return v->chose && (v->sending > 0 || g_get_monotonic_time() - v->chose < 60 * G_USEC_PER_SEC); }

// Closes a page to save memory, unless someone has begun to write something in it, or is in the middle of a film.
// One that was stopped ten minutes ago may go, as resume.js brings the film back to its place. One that must go does
// so with files picked but not sent.
static void on_nap(GObject *o, GAsyncResult *r, gpointer u) {
    JSCValue *value = webkit_web_view_evaluate_javascript_finish(WEBKIT_WEB_VIEW(o), r, NULL);
    View *v = find(GPOINTER_TO_INT(u));
    int wrote = value ? jsc_value_to_int32(value) : 0;
    bool go = v && v != scr->active && value && !uploads(v) && wrote != 3 && (wrote == 1 ? v->must : !(v->typed && wrote));
    if (go) { keep_nap(v); close_view(v); }
    say("napped %d %d", GPOINTER_TO_INT(u), go);
    g_clear_object(&value);
}
// 0 for nothing, 1 for files picked, 2 for something written, 3 for a film or song somebody is in the middle of. Pages often hide the field for files
// behind a button of their own.
static const char *WRITING = "Math.max([...document.querySelectorAll('video,audio')].some(e => isFinite(e.duration) && e.duration > 60 && e.currentTime > 5 && !e.ended && e.checkVisibility()) && !(globalThis.plateletStopped && Date.now() - plateletStopped > (globalThis.plateletRest ?? 600000)) ? 3 : 0, ...[...document.querySelectorAll('input,textarea,[contenteditable]')].map(e => e.type === 'file' ? +(e.files.length > 0)"
    " : !e.checkVisibility() || e.offsetWidth <= 1 ? 0 : e.isContentEditable ? (e.innerText.trim() ? 2 : 0)"
    " : e.value !== e.defaultValue && !/^(hidden|button|submit|checkbox|radio|range|color)$/.test(e.type) ? 2 : 0))";

static void on_text(GObject *o, GAsyncResult *r, gpointer u) {
    JSCValue *value = webkit_web_view_evaluate_javascript_finish(WEBKIT_WEB_VIEW(o), r, NULL);
    char *s = value ? jsc_value_to_string(value) : g_strdup(""), *flat = escape(s);
    say("text %d %s", GPOINTER_TO_INT(u), flat);
    g_free(s);
    g_free(flat);
    g_clear_object(&value);
}

// Asks tools.js for something. `a` and `b` are words of ours.
static char *tools_script;
static void use_tools(View *v, const char *what, const char *a, const char *b, GAsyncReadyCallback done, gpointer u) {
    if (!tools_script) return;
    GString *x = g_string_new(NULL);
    for (const char *c = a; *c; c++) {
        if (*c == '"' || *c == '\\') g_string_append_c(x, '\\');
        if ((unsigned char)*c < 32) g_string_append_printf(x, "\\x%02x", *c); else g_string_append_c(x, *c);
    }
    char *call = g_strdup_printf("(%s)(\"%s\", \"%s\", \"%s\")", tools_script, what, x->str, b);
    webkit_web_view_evaluate_javascript(v->web, call, -1, WORLD, NULL, NULL, done, u);
    g_string_free(x, TRUE); g_free(call);
}

static char *told(GObject *o, GAsyncResult *r) {
    JSCValue *value = webkit_web_view_evaluate_javascript_finish(WEBKIT_WEB_VIEW(o), r, NULL);
    char *s = value ? jsc_value_to_string(value) : g_strdup("");
    g_clear_object(&value);
    return s;
}

// Files an AI tool gives to a field wait only a moment, so that a later upload of the person's own does not get them.
static int dropped_turn;
static gboolean let_files_go(gpointer u) {
    if (dropped_turn == GPOINTER_TO_INT(u) && dropped_on) { g_clear_pointer(&dropped, g_ptr_array_unref); dropped_on = 0; }
    return G_SOURCE_REMOVE;
}
static void on_upload(GObject *o, GAsyncResult *r, gpointer u) {
    char *s = told(o, r), *flat = escape(s);
    if (*s == '!') let_files_go(GINT_TO_POINTER(dropped_turn));
    say("text %d %s", GPOINTER_TO_INT(u), flat);
    g_free(s); g_free(flat);
}

// A picture of what is to be seen of the page, for an AI tool: a private file it reads once and removes.
static void on_look(GObject *o, GAsyncResult *r, gpointer u) {
    cairo_surface_t *picture = webkit_web_view_get_snapshot_finish(WEBKIT_WEB_VIEW(o), r, NULL);
    char *path = g_build_filename(g_get_tmp_dir(), "platelet-look-XXXXXX.png", NULL);
    int fd = picture && cairo_surface_status(picture) == CAIRO_STATUS_SUCCESS ? g_mkstemp_full(path, O_RDWR, 0600) : -1;
    if (fd >= 0) close(fd);
    bool good = fd >= 0 && cairo_surface_write_to_png(picture, path) == CAIRO_STATUS_SUCCESS;
    if (fd >= 0 && !good) unlink(path);
    char *flat = escape(path);
    say("pictured %d %s", GPOINTER_TO_INT(u), good ? flat : "");
    g_free(flat); g_free(path);
    if (picture) cairo_surface_destroy(picture);
}

static void on_hint(GObject *o, GAsyncResult *r, gpointer u) { char *s = told(o, r); say("hinted %d %s", GPOINTER_TO_INT(u), *s ? s : "none"); g_free(s); }
static void on_article(GObject *o, GAsyncResult *r, gpointer u) { char *s = told(o, r), *flat = escape(s); say("article %d %s", GPOINTER_TO_INT(u), flat); g_free(s); g_free(flat); }
static void on_own_search(GObject *o, GAsyncResult *r, gpointer u) { char *s = told(o, r), *flat = escape(s); say("own-search %d %s", GPOINTER_TO_INT(u), flat); g_free(flat); g_free(s); }
// A page as it was sent, dressed as an article so that the browser can show it.
static void on_source(GObject *o, GAsyncResult *r, gpointer u) {
    gsize n = 0;
    guchar *data = webkit_web_resource_get_data_finish(WEBKIT_WEB_RESOURCE(o), r, &n, NULL);
    if (!data) { say("article %d ", GPOINTER_TO_INT(u)); return; }
    char *text = g_utf8_make_valid((char *)data, (gssize)MIN(n, 2000000)), *safe = g_markup_escape_text(text, -1), *name = g_markup_escape_text(webkit_web_resource_get_uri(WEBKIT_WEB_RESOURCE(o)), -1);
    char *html = g_strdup_printf("<title>Source of %s</title><pre>%s</pre>", name, safe), *flat = escape(html);
    say("article %d %s", GPOINTER_TO_INT(u), flat);
    g_free(flat); g_free(html); g_free(name); g_free(safe); g_free(text); g_free(data);
}
static void on_pick(GObject *o, GAsyncResult *r, gpointer u) { char *s = told(o, r), *flat = escape(s); say("part %d %s", GPOINTER_TO_INT(u), flat); g_free(s); g_free(flat); }
static void on_zap(GObject *o, GAsyncResult *r, gpointer u) { char *s = told(o, r); View *v = find(GPOINTER_TO_INT(u)); if (v) zap(v, s); g_free(s); }

// With `vim` on, letters are commands unless something in the page is being written in. Only the page
// knows that, so each key waits for its answer, and all of them stay in order.
static bool vim, passing, asking;
static GQueue held = G_QUEUE_INIT;
static void run(char *line);
static void next_key(void);

static void on_typing(GObject *o, GAsyncResult *r, gpointer u) {
    char *s = told(o, r), *line = g_queue_pop_head(&held);
    bool writing = *s == '1';
    asking = false;
    int id = GPOINTER_TO_INT(u);
    if (line) {
        if (!writing && g_str_has_prefix(line, "text ")) { char *what = strchr(line + 5, ' '); say("press %d %s", id, what ? what + 1 : ""); }
        else {
            bool leave = writing && strstr(line, " 65307 0") && g_str_has_prefix(line, "key ");
            passing = true;
            run(line);
            passing = false;
            View *v = find(id);
            if (leave && v) use_tools(v, "blur", "", "", NULL, NULL);
        }
    }
    g_free(s); g_free(line);
    next_key();
}

static void next_key(void) {
    while (!asking && !g_queue_is_empty(&held)) {
        const char *line = g_queue_peek_head(&held);
        int id = atoi(strchr(line, ' ') + 1);
        View *v = find(id);
        if (!v || !tools_script) { g_free(g_queue_pop_head(&held)); continue; }
        asking = true;
        use_tools(v, "typing", "", "", on_typing, GINT_TO_POINTER(id));
    }
}

// Which of two pages side by side the mouse is over. A page keeps the mouse while a button is down.
static View *under(View *v, int x) {
    if (held_by) return held_by;
    if (!scr->beside || !scr->active || v == aside) return v;
    int from, w;
    area(scr->beside, &from, &w);
    return x >= from && x < from + w ? scr->beside : scr->active;
}

// Tells each page whether anybody sees it. One out of sight draws nothing and its clocks slow down, while its sound
// goes on, as in other browsers.
static void in_sight(void) {
    for (int i = 0; i < MAX_VIEWS; i++) {
        View *v = &views[i];
        if (!v->id || !v->window) continue;
        const Screen *s = screen_of(v);
        bool seen = v == s->active || v == s->beside || v == aside || pip_holds(v->window);
        if (seen != (bool)gtk_widget_get_visible(v->window)) { if (seen) gtk_widget_show(v->window); else gtk_widget_hide(v->window); }
    }
}

static void step_forward(View *v) {
    if (v != scr->beside || !scr->active) return;
    scr->beside = scr->active;
    scr->beside_left = !scr->beside_left;
    focus(scr->active, false);
    scr->active = v;
    focus(v, true);
    say("front %d", v->id);
}

// Hands the cookies of a site to the engine for calls, so that nobody has to sign in twice.
typedef struct { char *url, *base; int jar; } Moving;
static void on_cookies(GObject *o, GAsyncResult *r, gpointer u) {
    Moving *m = u;
    GList *all = webkit_cookie_manager_get_all_cookies_finish(WEBKIT_COOKIE_MANAGER(o), r, NULL);
    GString *out = g_string_new(NULL);
    for (GList *l = all; l; l = l->next) {
        SoupCookie *c = l->data;
        const char *domain = soup_cookie_get_domain(c);
        const char *host = *domain == '.' ? domain + 1 : domain, *base = soup_tld_get_base_domain(host, NULL);
        if (g_strcmp0(base ? base : host, m->base)) continue;
        GDateTime *end = soup_cookie_get_expires(c);
        SoupSameSitePolicy same = soup_cookie_get_same_site_policy(c);
        const char *name = soup_cookie_get_name(c), *value = soup_cookie_get_value(c), *path = soup_cookie_get_path(c);
        if (strpbrk(name, "\t\n") || strpbrk(value, "\t\n") || strpbrk(path, "\t\n")) continue;
        g_string_append_printf(out, "%s%s\t%s\t%s\t%s\t%" G_GINT64_FORMAT "\t%d\t%d\t%d", out->len ? "\n" : "", domain, path, name, value,
            end ? g_date_time_to_unix(end) : 0, soup_cookie_get_secure(c), soup_cookie_get_http_only(c), same == SOUP_SAME_SITE_POLICY_NONE ? 0 : same == SOUP_SAME_SITE_POLICY_LAX ? 1 : 2);
    }
    char *flat = escape(out->str);
    say("cookies %d %s", m->jar, flat);
    g_free(flat);
    g_string_free(out, TRUE);
    g_list_free_full(all, (GDestroyNotify)soup_cookie_free);
    g_free(m->url); g_free(m->base); g_free(m);
}

// `rest` is the container, 0 for none, and the address.
static void move_cookies(const char *rest) {
    char *url = NULL;
    int jar = (int)strtol(rest, &url, 10);
    while (*url == ' ') url++;
    WebKitWebContext *from = jar ? jar_context(jar) : context;
    if (!from) { say("cookies %d ", jar); return; }
    GUri *u = g_uri_parse(url, G_URI_FLAGS_NONE, NULL);
    const char *host = u ? g_uri_get_host(u) : NULL;
    if (host) {
        const char *base = soup_tld_get_base_domain(host, NULL);
        Moving *m = g_new0(Moving, 1);
        m->url = g_strdup(url); m->base = g_strdup(base ? base : host); m->jar = jar;
        webkit_cookie_manager_get_all_cookies(webkit_web_context_get_cookie_manager(from), NULL, on_cookies, m);
    }
    if (u) g_uri_unref(u);
}

// Takes cookies as on_cookies tells them. Those that are to replace a site's own take the place of all of them. The others
// come in beside what is here: one with the name of a cookie that is here comes in only if it lasts longer, as it was
// set later then.
typedef struct { char *text; bool over; } Taking;
static char *owner_of(const char *domain) {
    const char *host = *domain == '.' ? domain + 1 : domain, *base = soup_tld_get_base_domain(host, NULL);
    return g_strdup(base ? base : host);
}
static gint64 end_of(SoupCookie *c) {
    GDateTime *end = soup_cookie_get_expires(c);
    return end ? g_date_time_to_unix(end) : 0;
}
static void on_had(GObject *o, GAsyncResult *r, gpointer u) {
    Taking *t = u;
    WebKitCookieManager *m = WEBKIT_COOKIE_MANAGER(o);
    GList *all = webkit_cookie_manager_get_all_cookies_finish(m, r, NULL);
    GHashTable *had = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL), *come = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    char **lines = g_strsplit(t->text, "\n", -1);
    for (char **l = lines; *l; l++) { char *end = strchr(*l, '\t'); if (end) { char *d = g_strndup(*l, end - *l); g_hash_table_add(come, owner_of(d)); g_free(d); } }
    for (GList *l = all; l; l = l->next) {
        SoupCookie *c = l->data;
        char *owner = owner_of(soup_cookie_get_domain(c));
        bool gone = t->over && g_hash_table_contains(come, owner);
        if (gone) webkit_cookie_manager_delete_cookie(m, c, NULL, NULL, NULL);
        else g_hash_table_insert(had, g_strdup_printf("%s\t%s\t%s", soup_cookie_get_domain(c), soup_cookie_get_path(c), soup_cookie_get_name(c)), c);
        g_free(owner);
    }
    for (char **l = lines; *l; l++) {
        char **p = g_strsplit(*l, "\t", -1);
        if (g_strv_length(p) == 8) {
            gint64 end = g_ascii_strtoll(p[4], NULL, 10);
            char *key = g_strdup_printf("%s\t%s\t%s", p[0], p[1], p[2]);
            SoupCookie *here = g_hash_table_lookup(had, key);
            g_free(key);
            if (!here || (strcmp(soup_cookie_get_value(here), p[3]) && end > end_of(here))) {
                SoupCookie *k = soup_cookie_new(p[2], p[3], p[0], p[1], -1);
                if (end) { GDateTime *d = g_date_time_new_from_unix_utc(end); if (d) { soup_cookie_set_expires(k, d); g_date_time_unref(d); } }
                soup_cookie_set_secure(k, *p[5] == '1');
                soup_cookie_set_http_only(k, *p[6] == '1');
                soup_cookie_set_same_site_policy(k, *p[7] == '2' ? SOUP_SAME_SITE_POLICY_STRICT : *p[7] == '0' && *p[5] == '1' ? SOUP_SAME_SITE_POLICY_NONE : SOUP_SAME_SITE_POLICY_LAX);
                webkit_cookie_manager_add_cookie(m, k, NULL, NULL, NULL);
                soup_cookie_free(k);
            }
        }
        g_strfreev(p);
    }
    g_strfreev(lines);
    g_hash_table_unref(had); g_hash_table_unref(come);
    g_list_free_full(all, (GDestroyNotify)soup_cookie_free);
    g_free(t->text); g_free(t);
    say("cookies-in 0");
}

// Some sites keep the sign-in in the storage of their pages. That goes first, and the cookies after it.
static void on_shelf(const char *flat, gpointer u) {
    char *rest = u, *url = strchr(rest, ' ');
    GUri *at = url ? g_uri_parse(url + 1, G_URI_FLAGS_NONE, NULL) : NULL;
    if (flat && *flat && at) {
        char *origin = g_uri_to_string_partial(at, G_URI_HIDE_USERINFO | G_URI_HIDE_QUERY | G_URI_HIDE_FRAGMENT);
        origin[strlen(origin) - strlen(g_uri_get_path(at))] = 0;
        say("shelf 0 %s\t%s", origin, flat);
        g_free(origin);
    }
    if (at) g_uri_unref(at);
    move_cookies(rest);
    g_free(rest);
}
static void on_shelved(gpointer u) { (void)u; say("shelf-in 0"); }
static void move_all(const char *rest) {
    const char *url = strchr(rest, ' '), *host = url ? strstr(url, "://") : NULL, *end = host ? host + 3 + strcspn(host + 3, "/?#") : NULL;
    if (*rest != '0' || !end) { move_cookies(rest); return; }
    char *origin = g_strndup(url + 1, end - url - 1);
    shelf_get(context, origin, on_shelf, g_strdup(rest));
    g_free(origin);
}
static void take_shelf(const char *rest) {
    char **p = g_strsplit(rest, "\t", -1);
    guint n = g_strv_length(p);
    if (n < 3 || !g_str_has_prefix(p[0], "http")) { g_strfreev(p); say("shelf-in 0"); return; }
    Shelf s = { .origin = p[0], .pairs = g_ptr_array_new_with_free_func(g_free), .over = true };
    for (guint i = 1; i + 1 < n; i++) g_ptr_array_add(s.pairs, unescape(p[i]));
    if ((n - 1) % 2 == 0) g_ptr_array_add(s.pairs, unescape(p[n - 1])); else if (s.pairs->len % 2) g_ptr_array_set_size(s.pairs, s.pairs->len - 1);
    shelf_put(context, &s, on_shelved, NULL);
    g_ptr_array_unref(s.pairs);
    g_strfreev(p);
}

// Ctrl and the wheel make a page larger or smaller, unless it wants them for itself, as maps do. So it is asked first,
// with an event of the same kind. Listening for the real one would slow down all scrolling.
typedef struct { int id, dy; } Turn;
static void on_turned(GObject *o, GAsyncResult *r, gpointer u) {
    Turn *t = u;
    JSCValue *free_to = webkit_web_view_evaluate_javascript_finish(WEBKIT_WEB_VIEW(o), r, NULL);
    if (free_to && jsc_value_is_boolean(free_to) && jsc_value_to_boolean(free_to)) say("zoom-wheel %d %d", t->id, t->dy);
    g_clear_object(&free_to);
    g_free(t);
}
static void turn_wheel(View *v, int x, int y, int dy) {
    Turn *t = g_new(Turn, 1);
    *t = (Turn){ v->id, dy };
    char *js = g_strdup_printf("((x, y, d) => (document.elementFromPoint(x, y) ?? document).dispatchEvent(new WheelEvent('wheel', { bubbles: true, cancelable: true, composed: true,"
        " ctrlKey: true, deltaY: d, clientX: x, clientY: y })))(%d, %d, %d)", (int)(x / zoom), (int)(y / zoom), dy / 10);
    webkit_web_view_evaluate_javascript(v->web, js, -1, WORLD, NULL, NULL, on_turned, t);
    g_free(js);
}

static int list_tabs(ExtTab *out, int max) {
    int n = 0;
    // An extension's own page in front is mostly its popup, and "the active tab" the one it was opened over.
    int shown = tab_list ? front : scr->active ? scr->active->id : 0;
    View *top = find(shown);
    if (top && top->own && last_web) shown = last_web;
    for (guint i = 0; tab_list && i < tab_list->len && n < max; i++) {
        Tab *t = tab_list->pdata[i];
        View *v = find(t->id);
        out[n] = (ExtTab){ t->id, n, v ? v->web : NULL, t->id == shown, t->url, t->title };
        n++;
    }
    // The side panel's page is no tab.
    for (int i = 0; i < MAX_VIEWS && n < max; i++) if (views[i].id && !views[i].alone && &views[i] != aside) {
        bool listed = false;
        for (int j = 0; j < n; j++) listed |= out[j].id == views[i].id;
        if (!listed) { out[n] = (ExtTab){ views[i].id, n, views[i].web, views[i].id == shown, NULL, NULL }; n++; }
    }
    return n;
}

static void free_tab(gpointer p) { Tab *t = p; g_free(t->url); g_free(t->title); g_free(t); }

// `tabs FRONT` and then an id, an address and a title for each tab, all parted by tabs.
static void take_tabs(const char *rest) {
    char **part = g_strsplit(rest, "\t", -1);
    int n = (int)g_strv_length(part), n_made = 0, n_gone = 0, before = front;
    GPtrArray *old = tab_list;
    int *made = g_new0(int, (gsize)n + 1), *gone = g_new0(int, old ? old->len + 1 : 1);
    tab_list = g_ptr_array_new_with_free_func(free_tab);
    front = n ? atoi(part[0]) : 0;
    for (int i = 1; i + 2 < n; i += 3) {
        Tab *t = g_new(Tab, 1);
        *t = (Tab){ atoi(part[i]), g_strdup(part[i + 1]), g_strdup(part[i + 2]) };
        g_ptr_array_add(tab_list, t);
        bool known = false;
        for (guint j = 0; old && j < old->len; j++) known |= ((Tab *)old->pdata[j])->id == t->id;
        if (!known) made[n_made++] = t->id;
        if (t->id == front && !ext_is_url(t->url)) last_web = front;
    }
    for (guint j = 0; old && j < old->len; j++) {
        bool still = false;
        for (guint i = 0; i < tab_list->len; i++) still |= ((Tab *)tab_list->pdata[i])->id == ((Tab *)old->pdata[j])->id;
        if (!still) gone[n_gone++] = ((Tab *)old->pdata[j])->id;
    }
    // The first list is no news.
    if (old && (n_made || n_gone || before != front)) ext_tabs_differ(made, n_made, gone, n_gone, before != front ? front : 0);
    if (old) g_ptr_array_unref(old);
    g_free(made); g_free(gone);
    g_strfreev(part);
}

// Pages extensions open. Kept apart from `open`, which web pages can cause.
static void open_own(const char *url) { say("ext-open %s", url); }
static void say_line(const char *line) { say("%s", line); }

// Runs `each` for the usual data and that of every container.
static int for_all_data(void (*each)(WebKitWebsiteDataManager *, const char *), const char *word) {
    int n = 1;
    open_jars();
    for (int i = 0; i < MAX_JARS; i++) if (jars[i].c) n++;
    each(webkit_web_context_get_website_data_manager(context), word);
    for (int i = 0; i < MAX_JARS; i++) if (jars[i].c) each(webkit_web_context_get_website_data_manager(jars[i].c), word);
    return n;
}

// The browser hears once, when all of them are done.
static int clearing;
static bool all_clear = true;
static void one_clear(bool ok) {
    all_clear &= ok;
    if (--clearing > 0) return;
    say("cleared %d", all_clear);
    all_clear = true;
}
static void on_cleared(GObject *o, GAsyncResult *r, gpointer u) {
    (void)u;
    one_clear(webkit_website_data_manager_clear_finish(WEBKIT_WEBSITE_DATA_MANAGER(o), r, NULL));
}
static void on_removed(GObject *o, GAsyncResult *r, gpointer u) {
    (void)u;
    one_clear(webkit_website_data_manager_remove_finish(WEBKIT_WEBSITE_DATA_MANAGER(o), r, NULL));
}
// The signs of all sites are in one file that cannot be asked for those of one, so they are fetched again.
static void forget_icons(void) {
    for (int i = -1; i < MAX_JARS; i++) {
        WebKitWebContext *c = i < 0 ? context : jars[i].c;
        WebKitFaviconDatabase *icons = c ? webkit_web_context_get_favicon_database(c) : NULL;
        if (icons) webkit_favicon_database_clear(icons);
    }
}

// Data is kept by registered domain, so `www.example.com` finds `example.com`.
static void on_site_data(GObject *o, GAsyncResult *r, gpointer u) {
    char *host = u;
    GList *all = webkit_website_data_manager_fetch_finish(WEBKIT_WEBSITE_DATA_MANAGER(o), r, NULL), *mine = NULL;
    for (GList *l = all; l; l = l->next) {
        const char *name = webkit_website_data_get_name(l->data);
        size_t n = strlen(name), h = strlen(host);
        if (h >= n && !strcmp(host + h - n, name) && (h == n || host[h - n - 1] == '.')) mine = g_list_prepend(mine, l->data);
    }
    if (mine) webkit_website_data_manager_remove(WEBKIT_WEBSITE_DATA_MANAGER(o), WEBKIT_WEBSITE_DATA_ALL, mine, NULL, on_removed, NULL);
    else one_clear(true);
    g_list_free(mine);
    g_list_free_full(all, (GDestroyNotify)webkit_website_data_unref);
    g_free(host);
}
static void clear_one(WebKitWebsiteDataManager *m, const char *word) { (void)word; webkit_website_data_manager_clear(m, WEBKIT_WEBSITE_DATA_ALL, 0, NULL, on_cleared, NULL); }
static void forget_one(WebKitWebsiteDataManager *m, const char *host) {
    // The stored files of a site are found by its name, but not the notes on which files it needs.
    webkit_website_data_manager_clear(m, WEBKIT_WEBSITE_DATA_DISK_CACHE | WEBKIT_WEBSITE_DATA_MEMORY_CACHE, 0, NULL, NULL, NULL);
    webkit_website_data_manager_fetch(m, WEBKIT_WEBSITE_DATA_ALL, NULL, on_site_data, g_strdup(host));
}

static bool within(const char *host, const char *name) {
    size_t n = strlen(name), h = strlen(host);
    return h >= n && !strcmp(host + h - n, name) && (h == n || host[h - n - 1] == '.');
}

// Forgets every site but those named, as a run of the browser begins. Nothing may load before it is done.
static int sweeping; // how many are not done yet
static bool swept_late;
static void on_swept(GObject *o, GAsyncResult *r, gpointer u) {
    (void)u;
    webkit_website_data_manager_remove_finish(WEBKIT_WEBSITE_DATA_MANAGER(o), r, NULL);
    sweeping--;
}
static void on_sweep(GObject *o, GAsyncResult *r, gpointer u) {
    char **keep = u;
    GList *all = webkit_website_data_manager_fetch_finish(WEBKIT_WEBSITE_DATA_MANAGER(o), r, NULL), *gone = NULL;
    for (GList *l = all; l; l = l->next) {
        bool stays = false;
        for (char **k = keep; *k && !stays; k++) stays = **k && within(*k, webkit_website_data_get_name(l->data));
        if (!stays) gone = g_list_prepend(gone, l->data);
    }
    if (gone) webkit_website_data_manager_remove(WEBKIT_WEBSITE_DATA_MANAGER(o), WEBKIT_WEBSITE_DATA_ALL, gone, NULL, on_swept, NULL);
    else sweeping--;
    g_list_free(gone);
    g_list_free_full(all, (GDestroyNotify)webkit_website_data_unref);
    g_strfreev(keep);
}
// A page kept for going back can write once more after its site was forgotten. So when the engine ends, with
// no page left, the site is forgotten again.
static GPtrArray *forgotten;
static void on_again(GObject *o, GAsyncResult *r, gpointer u) {
    (void)u;
    GList *all = webkit_website_data_manager_fetch_finish(WEBKIT_WEBSITE_DATA_MANAGER(o), r, NULL), *gone = NULL;
    for (GList *l = all; l; l = l->next)
        for (guint i = 0; i < forgotten->len; i++) if (within(forgotten->pdata[i], webkit_website_data_get_name(l->data))) { gone = g_list_prepend(gone, l->data); break; }
    if (gone) webkit_website_data_manager_remove(WEBKIT_WEBSITE_DATA_MANAGER(o), WEBKIT_WEBSITE_DATA_ALL, gone, NULL, on_swept, NULL);
    else sweeping--;
    g_list_free(gone);
    g_list_free_full(all, (GDestroyNotify)webkit_website_data_unref);
}
static void again_one(WebKitWebsiteDataManager *m, const char *word) { (void)word; webkit_website_data_manager_fetch(m, WEBKIT_WEBSITE_DATA_ALL, NULL, on_again, NULL); }
static gboolean sweep_late(gpointer u) { (void)u; swept_late = true; return G_SOURCE_REMOVE; }
static void on_emptied(GObject *o, GAsyncResult *r, gpointer u) { (void)u; webkit_website_data_manager_clear_finish(WEBKIT_WEBSITE_DATA_MANAGER(o), r, NULL); sweeping--; }
static void sweep_one(WebKitWebsiteDataManager *m, const char *keep) {
    webkit_website_data_manager_clear(m, WEBKIT_WEBSITE_DATA_DISK_CACHE | WEBKIT_WEBSITE_DATA_MEMORY_CACHE, 0, NULL, on_emptied, NULL);
    webkit_website_data_manager_fetch(m, WEBKIT_WEBSITE_DATA_ALL, NULL, on_sweep, g_strsplit(keep, " ", -1));
}
static void sweep(const char *keep) {
    swept_late = false;
    guard_keep(keep);
    guint late = g_timeout_add_seconds(5, sweep_late, NULL);
    // Two things are to be done for each.
    sweeping = 2 * for_all_data(sweep_one, keep);
    forget_icons();
    while (sweeping > 0 && !swept_late) g_main_context_iteration(NULL, TRUE);
    if (swept_late) say("log The sites of the last run could not be forgotten in time."); else g_source_remove(late);
}

static void forget_again(void) {
    if (!forgotten) return;
    for (int i = 0; i < MAX_VIEWS; i++) if (views[i].web) close_view(&views[i]);
    swept_late = false;
    g_timeout_add_seconds(3, sweep_late, NULL);
    sweeping = for_all_data(again_one, "");
    while (sweeping > 0 && !swept_late) g_main_context_iteration(NULL, TRUE);
}

static void run(char *line) {
    char *rest = strchr(line, ' ');
    if (rest) *rest++ = 0; else rest = line + strlen(line);
    const char *c = line;
    if (!strcmp(c, "ack")) {
        Screen *had = scr;
        scr = &screens[CLAMP(atoi(rest), 0, SCREENS - 1)];
        scr->waiting = false;
        if (scr->dirty) want_paint();
        scr = had;
        return;
    }
    if (!strcmp(c, "screen")) {
        Screen *next = &screens[CLAMP(atoi(rest), 0, SCREENS - 1)];
        if (next == scr) return;
        // The keys and buttons that are down belong to the window that is left.
        let_all_go();
        if (scr->active) { hold_mods(scr->active, 0); focus(scr->active, false); }
        buttons = 0;
        held_by = NULL;
        scr = next;
        if (scr->active) focus(scr->active, true);
        return;
    }
    if (!strcmp(c, "direct")) { direct_set(atoi(rest) == 1, after_direct); scr->dirty = true; want_paint(); return; }
    if (!strcmp(c, "aside-ack")) { aside_waiting = false; if (aside_dirty) want_aside(); return; }
    if (!strcmp(c, "size")) { int w, h; if (sscanf(rest, "%d %d", &w, &h) == 2) resize(w, h); return; }
    // How many dots the screen has to a point. The sizes that follow are in dots.
    if (!strcmp(c, "dense")) {
        int n = CLAMP((int)ceil(g_ascii_strtod(rest, NULL) - 0.1), 1, 4);
        if (n == dense) return;
        dense = n;
        for (int i = 0; i < MAX_VIEWS; i++) if (views[i].id) g_object_notify(G_OBJECT(views[i].web), "scale-factor");
        resize(scr->width, scr->height);
        return;
    }
    if (!strcmp(c, "zoom")) {
        zoom = CLAMP(g_ascii_strtod(rest, NULL), 0.25, 8);
        if (scr->active) webkit_web_view_set_zoom_level(scr->active->web, level(zoom));
        if (scr->beside) webkit_web_view_set_zoom_level(scr->beside->web, level(zoom));
        return;
    }
    if (!strcmp(c, "block")) { block_on = *rest == '1'; dress_all(); return; }
    if (!strcmp(c, "undark")) {
        GStrvBuilder *all = g_strv_builder_new();
        char **hosts = g_strsplit(rest, " ", -1);
        for (char **h = hosts; *h; h++) if (**h) {
            char *below = g_strdup_printf("*://*.%s/*", *h), *itself = g_strdup_printf("*://%s/*", *h);
            g_strv_builder_add_many(all, below, itself, NULL);
            g_free(below); g_free(itself);
        }
        g_strfreev(hosts); g_strfreev(undark);
        undark = g_strv_builder_end(all);
        g_strv_builder_unref(all);
        dress_all();
        return;
    }
    if (!strcmp(c, "dark")) {
        dark_on = *rest == '1';
        // Pages that have a dark style of their own ask for it through this.
        g_object_set(gtk_settings_get_default(), "gtk-application-prefer-dark-theme", dark_on, NULL);
        dress_all();
        return;
    }
    if (!strcmp(c, "card-site")) { card_site(rest); return; }
    if (!strcmp(c, "media-sites")) { g_strfreev(media_sites); media_sites = *rest ? g_strsplit(rest, " ", -1) : NULL; return; }
    if (!strcmp(c, "jar-sites")) { g_strfreev(jar_sites); jar_sites = *rest ? g_strsplit(rest, " ", -1) : NULL; return; }
    if (!strcmp(c, "drop-jar")) {
        int id = atoi(rest);
        if (id <= 0) return;
        for (int i = 0; i < MAX_VIEWS; i++) if (views[i].id && views[i].jar == id) close_view(&views[i]);
        for (int i = 0; i < MAX_JARS; i++) if (jars[i].c && jars[i].id == id) {
            webkit_website_data_manager_clear(webkit_web_context_get_website_data_manager(jars[i].c), WEBKIT_WEBSITE_DATA_ALL, 0, NULL, on_jar_empty, GINT_TO_POINTER(id));
            return;
        }
        delete_jar(id);
        return;
    }
    if (!strcmp(c, "light-sites")) { g_free(light_sites); light_sites = g_strdup_printf(" %s ", rest); return; }
    if (!strcmp(c, "sponsor")) { sponsor_on = *rest == '1'; dress_all(); return; }
    if (!strcmp(c, "tube")) {
        // `tube 1 WORD...`; without words, the usual parts.
        tube_on = *rest == '1';
        g_free(tube_parts);
        tube_parts = rest[0] && rest[1] == ' ' ? g_strcanon(g_strdup(rest + 2), "abcdefghijklmnopqrstuvwxyz", ' ') : NULL;
        dress_all();
        return;
    }
    if (!strcmp(c, "gpu-script")) {
        g_clear_pointer(&gpu_script, g_free);
        if (!g_file_get_contents(rest, &gpu_script, NULL, NULL)) say("log cannot read %s", rest);
        dress_all();
        return;
    }
    if (!strcmp(c, "dark-script") || !strcmp(c, "sponsor-script") || !strcmp(c, "tube-script") || !strcmp(c, "store-script") || !strcmp(c, "ads-script") || !strcmp(c, "typed-script")) {
        char **script = !strcmp(c, "typed-script") ? &typed_script : *c == 'a' ? &ads_script : *c == 'd' ? &dark_script : *c == 't' ? &tube_script : c[1] == 't' ? &store_script : &sponsor_script;
        g_clear_pointer(script, g_free);
        if (!g_file_get_contents(rest, script, NULL, NULL)) say("log cannot read %s", rest);
        dress_all();
        return;
    }
    if (!strcmp(c, "passkey-script") || !strcmp(c, "passkey-relay")) {
        keys_start(say_line);
        keys_script(!strcmp(c, "passkey-relay"), rest);
        dress_all();
        return;
    }
    if (!strcmp(c, "passkeys")) {
        if (keys_allow(*rest != '0', *rest == '2')) dress_all();
        return;
    }
    if (!strcmp(c, "passkey-done")) { keys_done(rest); return; }
    if (!strcmp(c, "passkey-lend")) { keys_lend(rest); return; }
    if (!strcmp(c, "passkey-way")) { keys_way(rest); return; }
    if (!strcmp(c, "passkey-key")) { keys_say(rest); return; }
    if (!strcmp(c, "ext-shim")) {
        char *shim = NULL, *folder = g_path_get_dirname(rest), *modules = g_build_filename(folder, "modules-all.js", NULL);
        ext_modules(modules);
        g_free(folder); g_free(modules);
        if (g_file_get_contents(rest, &shim, NULL, NULL)) ext_start(context, shim, &(ExtHost){ list_tabs, dress_all, open_own, say_line, place_for, set_ways, apart_context });
        if (shim && !ext_ready) { ext_ready = true; for (int i = 0; i < MAX_JARS; i++) if (jars[i].c) ext_prepare(jars[i].c); }
        g_free(shim);
        return;
    }
    if (!strcmp(c, "ext-add")) { char *path = strchr(rest, ' '); if (path) { *path++ = 0; ext_add(rest, path); } return; }
    if (!strcmp(c, "ext-off")) { ext_remove(rest, false); return; }
    if (!strcmp(c, "ext-forget")) { ext_remove(rest, true); return; }
    if (!strcmp(c, "ext-page") || !strcmp(c, "ext-options")) {
        ext_lend(rest);
        char *url = ext_page(rest, c[4] == 'o');
        if (!url && c[4] == 'p') { if (ext_click(rest)) return; url = ext_page(rest, true); }
        if (url) open_own(url);
        g_free(url);
        return;
    }
    if (!strcmp(c, "ext-answer")) { char *yes = strchr(rest, ' '); if (yes) { *yes++ = 0; ext_answer(rest, *yes == '1'); } return; }
    if (!strcmp(c, "answer")) { take_answer(rest); return; }
    if (!strcmp(c, "decided")) {
        // `decided KIND HOST 1`, 0, or - to ask again.
        char **part = g_strsplit(rest, " ", 3);
        if (g_strv_length(part) == 3) {
            if (!decided) decided = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
            char *key = g_strdup_printf("%s %s", part[0], part[1]);
            if (*part[2] == '-') { g_hash_table_remove(decided, key); g_free(key); }
            else g_hash_table_insert(decided, key, GINT_TO_POINTER(*part[2] == '1'));
            guard_decided(part[0]);
        }
        g_strfreev(part);
        return;
    }
    if (!strcmp(c, "dl-again")) {
        const char *url = strchr(rest, ' ');
        if (!url || !on_web(url + 1)) return;
        guard_settle();
        WebKitDownload *d = webkit_web_context_download_uri(*rest == 'a' ? private_context() : context, url + 1);
        g_object_unref(d);
        return;
    }
    if (!strcmp(c, "dl-stop")) {
        for (int i = 0; i < 64; i++) if (fetching[i] && GPOINTER_TO_INT(g_object_get_data(G_OBJECT(fetching[i]), "seq")) == atoi(rest)) { webkit_download_cancel(fetching[i]); break; }
        return;
    }
    if (guard_run(c, rest)) return;
    if (!strcmp(c, "tracker-hosts")) { names_block(rest); return; }
    if (!strcmp(c, "clear-data")) {
        guard_forget(NULL);
        clearing += for_all_data(clear_one, "");
        resume_forget(NULL);
        forget_icons();
        return;
    }
    if (!strcmp(c, "forget-site")) {
        guard_forget(rest);
        if (!forgotten) forgotten = g_ptr_array_new();
        g_ptr_array_add(forgotten, g_strdup(rest));
        clearing += for_all_data(forget_one, rest);
        resume_forget(rest);
        forget_icons();
        return;
    }
    if (!strcmp(c, "sweep")) { sweep(rest); return; }
    if (!strcmp(c, "tabs")) { take_tabs(rest); return; }
    if (!strcmp(c, "filter")) {
        GFile *f = g_file_new_for_path(rest);
        webkit_user_content_filter_store_save_from_file(filter_store, "ads", f, NULL, on_filter, NULL);
        g_timeout_add(100, compile_calmly, NULL);
        g_object_unref(f);
        return;
    }
    if (!strcmp(c, "films-stay")) { resume_stays(atoi(rest)); return; }
    if (!strcmp(c, "films-forget")) { if (*rest) resume_forget_page(rest); else resume_forget(NULL); return; }
    if (!strcmp(c, "quit")) { leave(); return; }
    if (!strcmp(c, "quit-sweep")) {
        // The browser has hung up by now, and a word to it must not end the engine before its work is done.
        signal(SIGPIPE, SIG_IGN);
        // A page that is still open would write its data anew.
        for (int i = 0; i < MAX_VIEWS; i++) if (views[i].web) close_view(&views[i]);
        sweep(rest);
        if (forgotten) g_clear_pointer(&forgotten, g_ptr_array_unref);
        leave();
        return;
    }
    if (!strcmp(c, "pip-script") || !strcmp(c, "pip-page-script")) { pip_script(rest, c[4] == 'p'); dress_all(); return; }
    if (!strcmp(c, "film-script") || !strcmp(c, "sharp-script") || !strcmp(c, "glow-script") || !strcmp(c, "resume-script") || !strcmp(c, "song-script") || !strcmp(c, "song-page-script")) {
        char **script = *c == 'f' ? &film_script : *c == 'g' ? &glow_script : !strcmp(c, "song-script") ? &song_script : !strcmp(c, "song-page-script") ? &song_page_script : *c == 's' ? &sharp_script : &resume_script;
        g_clear_pointer(script, g_free);
        if (!g_file_get_contents(rest, script, NULL, NULL)) say("log cannot read %s", rest);
        dress_all();
        return;
    }
    if (!strcmp(c, "motion-script")) {
        g_clear_pointer(&motion_script, g_free);
        if (!g_file_get_contents(rest, &motion_script, NULL, NULL)) say("log cannot read %s", rest);
        dress_all();
        return;
    }
    if (!strcmp(c, "tools")) { g_file_get_contents(rest, &tools_script, NULL, NULL); return; }
    if (!strcmp(c, "proxy")) {
        g_free(proxy); proxy = g_strdup(rest);
        ext_steer_barred(*rest);
        set_ways();
        return;
    }
    if (!strcmp(c, "spell")) {
        // "off", or the languages the reader's system speaks. Without a dictionary for one, nothing is marked.
        bool on = strcmp(rest, "off") != 0;
        spelling = on;
        set_spelling(context);
        if (lone) set_spelling(lone);
        for (int i = 0; i < MAX_JARS; i++) if (jars[i].c) set_spelling(jars[i].c);
        return;
    }
    if (!strcmp(c, "dns")) {
        g_free(names); names = g_strdup(rest);
        names_ask(names);
        set_ways();
        return;
    }
    if (!strcmp(c, "steer")) { ext_steer(rest); set_ways(); return; }
    if (!strcmp(c, "steer-not")) { ext_steer_not(); return; }
    if (!strcmp(c, "vault-open")) {
        if (vault_open != (*rest == '1')) { vault_open = *rest == '1'; dress_all(); keys_all(); }
        return;
    }
    if (!strcmp(c, "glides")) {
        glides = *rest == '1';
        for (int i = 0; i < MAX_VIEWS; i++) if (views[i].id) webkit_settings_set_enable_smooth_scrolling(webkit_web_view_get_settings(views[i].web), glides);
        return;
    }
    if (!strcmp(c, "signal")) {
        if (gpc == (*rest == '1')) return;
        gpc = *rest == '1';
        dress_all();
        return;
    }
    if (!strcmp(c, "vim")) { vim = *rest == '1'; return; }
    if (!strcmp(c, "free")) { g_free(free_sites); free_sites = g_strdup_printf(" %s ", rest); dress_all(); return; }
    if (!strcmp(c, "styles")) { if (*rest) { g_free(styles_folder); styles_folder = g_strdup(rest); } read_styles(); return; }
    if (!strcmp(c, "move-cookies")) { move_cookies(rest); return; }
    if (!strcmp(c, "move-all")) { move_all(rest); return; }
    if (!strcmp(c, "shelf")) { const char *t = strchr(rest, ' '); take_shelf(t ? t + 1 : ""); return; }
    if (!strcmp(c, "cookies") || !strcmp(c, "cookies-over")) {
        // Containers keep to themselves, so these are always for the usual store.
        const char *text = strchr(rest, ' ');
        Taking *t = g_new0(Taking, 1);
        t->text = unescape(text ? text + 1 : ""); t->over = !strcmp(c, "cookies-over");
        webkit_cookie_manager_get_all_cookies(webkit_web_context_get_cookie_manager(context), NULL, on_had, t);
        return;
    }
    if (signins_line(c, rest, context, say_line)) return;

    // The rest name a view first.
    char *arg = NULL;
    int id = (int)strtol(rest, &arg, 10);
    while (*arg == ' ') arg++;
    View *v = find(id);
    // `load`, `load-private`, or `load-c3` for the third container.
    if (!strcmp(c, "load") || g_str_has_prefix(c, "load-")) {
        int jar = c[4] == '-' && c[5] == 'c' ? atoi(c + 6) : 0;
        if (c[4] == '-' && !jar && strcmp(c, "load-private")) return;
        guard_settle();
        if (v && !v->own && !v->alone && v->jar != jar) { close_view(v); v = NULL; }
        // An extension's page and the web never share a view.
        if (v && (v->own || ext_is_url(arg))) { close_view(v); v = NULL; }
        bool fresh = !v;
        if (!v) v = open_view(id, arg, NULL, c[4] == '-' && !jar, jar);
        // WebKit connects to a site before it asks whether the page may be opened.
        if (v && guard_stops(v->web, arg)) return;
        if (v) { guard_fresh(v->web); if (!fresh || !wake(v, arg)) webkit_web_view_load_uri(v->web, arg); ext_opened(id, arg); }
        return;
    }
    if (!strcmp(c, "show")) {
        if (scr->active && scr->active != v) { focus(scr->active, false); note_place(scr->active); }
        let_all_go();
        if (scr->active && scr->active != v) { hold_mods(scr->active, 0); focus(scr->active, false); }
        // A page is in one window only.
        for (int i = 0; v && i < SCREENS; i++) if (&screens[i] != scr) {
            if (screens[i].active == v) { screens[i].active = screens[i].beside; screens[i].beside = NULL; }
            if (screens[i].beside == v) screens[i].beside = NULL;
        }
        int other = 0, left = 0;
        sscanf(arg, "%d %d", &other, &left);
        View *had = scr->beside;
        scr->active = v;
        scr->beside = v && other != id ? find(other) : NULL;
        scr->beside_left = left;
        in_sight();
        // A page that had half the room gets all of it back, and the other way round.
        if (scr->beside || had || (v && !fits(v))) resize(scr->width, scr->height);
        if (v) webkit_web_view_set_zoom_level(v->web, level(zoom));
        if (scr->beside) { webkit_web_view_set_zoom_level(scr->beside->web, level(zoom)); gtk_widget_queue_draw(GTK_WIDGET(scr->beside->web)); }
        if (!tab_list && !(v && v->own)) last_web = v ? v->id : 0;
        buttons = 0;
        if (v) {
            focus(v, true);
            gtk_widget_queue_draw(GTK_WIDGET(v->web));
            want_paint();
        }
        return;
    }
    if (!strcmp(c, "aside")) { set_aside(v, arg); in_sight(); return; }
    if (!v) return;
    if (!strcmp(c, "save-icon")) {
        const char *path = strchr(rest, ' ');
        if (path) save_icon(v, path + 1);
        return;
    }
    if (!strcmp(c, "close")) { forget_place(v); close_view(v); }
    else if (!strcmp(c, "shield")) guard_tell(v->web, id);
    else if (!strcmp(c, "hand")) hand(v, arg);
    else if (!strcmp(c, "picked")) webkit_web_view_evaluate_javascript(v->web, "String(getSelection()).slice(0, 100000)", -1, WORLD, NULL, NULL, on_picked, GINT_TO_POINTER(id));
    else if (!strcmp(c, "nap")) v->must = !strcmp(arg, "must"), webkit_web_view_evaluate_javascript(v->web, WRITING, -1, WORLD, NULL, NULL, on_nap, GINT_TO_POINTER(id));
    else if (!strcmp(c, "back")) webkit_web_view_go_back(v->web);
    else if (!strcmp(c, "forward")) webkit_web_view_go_forward(v->web);
    else if (!strcmp(c, "reload")) {
        // After a crash WebKit has no address left to load again.
        const char *at = webkit_web_view_get_uri(v->web);
        if ((!at || !*at) && v->at) webkit_web_view_load_uri(v->web, v->at); else webkit_web_view_reload(v->web);
    }
    else if (!strcmp(c, "print")) print_page(v);
    else if (!strcmp(c, "pip")) pip_toggle(id, v->web, v->window);
    else if (!strcmp(c, "pip-close")) pip_close(v->web);
    else if (!strcmp(c, "pdf")) save_pdf(v);
    else if (!strcmp(c, "shot")) save_shot(v, !strcmp(arg, "whole"));
    else if (!strcmp(c, "inspect")) inspect(v);
    else if (!strcmp(c, "hint")) { char **w = g_strsplit(arg, " ", 2); use_tools(v, "hint", w[0] ? w[0] : "off", w[0] && w[1] ? w[1] : "", on_hint, GINT_TO_POINTER(id)); g_strfreev(w); }
    else if (!strcmp(c, "source")) {
        WebKitWebResource *main = webkit_web_view_get_main_resource(v->web);
        if (main) webkit_web_resource_get_data(main, NULL, on_source, GINT_TO_POINTER(id));
    }
    else if (!strcmp(c, "own-search")) use_tools(v, "search", "", "", on_own_search, GINT_TO_POINTER(id));
    else if (!strcmp(c, "article")) use_tools(v, "article", "", "", on_article, GINT_TO_POINTER(id));
    else if (!strcmp(c, "act")) {
        char *plain = unescape(arg);
        if (!g_str_has_prefix(plain, "upload\t")) use_tools(v, "act", plain, "", on_text, GINT_TO_POINTER(id));
        else if (!dropped || dropped_on) say("text %d !No files came with it.", id);
        else {
            dropped_on = v->id;
            g_timeout_add_seconds(5, let_files_go, GINT_TO_POINTER(++dropped_turn));
            use_tools(v, "act", plain, "", on_upload, GINT_TO_POINTER(id));
        }
        g_free(plain);
    }
    else if (!strcmp(c, "look")) webkit_web_view_get_snapshot(v->web, WEBKIT_SNAPSHOT_REGION_VISIBLE, WEBKIT_SNAPSHOT_OPTIONS_NONE, NULL, on_look, GINT_TO_POINTER(id));
    else if (!strcmp(c, "unzap")) unzap(v);
    else if (!strcmp(c, "pick-show")) { char *plain = unescape(arg); use_tools(v, "pick-show", plain, "", NULL, NULL); g_free(plain); }
    else if (g_str_has_prefix(c, "zap") || !strcmp(c, "pick") || !strcmp(c, "pick-over") || !strcmp(c, "pick-off")) {
        int x = 0, y = 0;
        char at[64];
        if (sscanf(arg, "%d %d", &x, &y) < 2 && strcmp(c, "zap-off") && strcmp(c, "pick-off")) return;
        g_snprintf(at, sizeof at, "%d %d", (int)((x - left_of(v)) / zoom), (int)(y / zoom));
        use_tools(v, c, at, "", !strcmp(c, "zap") ? on_zap : !strcmp(c, "pick") ? on_pick : NULL, GINT_TO_POINTER(id));
    }
    else if (!strcmp(c, "mute")) { v->muted = *arg == '1'; webkit_web_view_set_is_muted(v->web, v->quiet || v->muted || g_getenv("PLATELET_MUTE")); }
    else if (!strcmp(c, "unfull")) webkit_web_view_evaluate_javascript(v->web, "document.exitFullscreen()", -1, WORLD, NULL, NULL, NULL, NULL);
    else if (!strcmp(c, "find")) {
        WebKitFindController *f = webkit_web_view_get_find_controller(v->web);
        guint how = WEBKIT_FIND_OPTIONS_CASE_INSENSITIVE | WEBKIT_FIND_OPTIONS_WRAP_AROUND;
        g_free(v->sought);
        v->sought = g_strdup(arg);
        // The marks of the last search go first: one typed a letter later otherwise leaves them on the page.
        webkit_find_controller_search_finish(f);
        if (*arg) { webkit_find_controller_count_matches(f, arg, how, 1000); webkit_find_controller_search(f, arg, how, 1000); }
    }
    else if (!strcmp(c, "find-next")) webkit_find_controller_search_next(webkit_web_view_get_find_controller(v->web));
    else if (!strcmp(c, "find-prev")) webkit_find_controller_search_previous(webkit_web_view_get_find_controller(v->web));
    else if (!strcmp(c, "stop")) webkit_web_view_stop_loading(v->web);
    else if (!strcmp(c, "focus")) { if (*arg != '1') { let_all_go(); hold_mods(v, 0); } focus(v, *arg == '1'); }
    else if (!strcmp(c, "edit")) webkit_web_view_execute_editing_command(v->web, arg);
    else if (!strcmp(c, "read")) webkit_web_view_evaluate_javascript(v->web, "document.body ? document.body.innerText.slice(0, 100000) : ''", -1, WORLD, NULL, NULL, on_text, GINT_TO_POINTER(id));
    else if (!strcmp(c, "js")) webkit_web_view_evaluate_javascript(v->web, arg, -1, NULL, NULL, NULL, on_js, GINT_TO_POINTER(id));
    else if (!strcmp(c, "fill")) fill(v, arg);
    else if (!strcmp(c, "login-key")) show_key(v, arg);
    else if (!strcmp(c, "paste")) {
        v->typed = true;
        char *text = unescape(arg);
        GtkClipboard *board = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
        g_signal_handlers_block_by_func(board, on_clip_owner, NULL);
        gtk_clipboard_set_text(board, text, -1);
        g_signal_handlers_unblock_by_func(board, on_clip_owner, NULL);
        webkit_web_view_execute_editing_command(v->web, WEBKIT_EDITING_COMMAND_PASTE);
        g_free(text);
    }
    else if (!strcmp(c, "option")) {
        if (v->spot) pick_entry(v, atoi(arg));
        else if (v->menu) {
            int i = atoi(arg);
            if (i >= 0) webkit_option_menu_activate_item(v->menu, i);
            if (v->menu) webkit_option_menu_close(v->menu);
        }
    }
    else if (vim && !passing && !v->own && v != aside && (!strcmp(c, "key") || !strcmp(c, "text") || (!g_queue_is_empty(&held) && (!strcmp(c, "key-up") || !strcmp(c, "mods"))))) {
        g_queue_push_tail(&held, g_strdup_printf("%s %d %s", c, id, arg));
        next_key();
    }
    else if (!strcmp(c, "move") || !strcmp(c, "down") || !strcmp(c, "up")) {
        int x, y, button = 1, clicks = 1, mods = 0;
        if (sscanf(arg, "%d %d %d %d %d", &x, &y, &mods, &button, &clicks) >= 2 && button >= 1 && button <= 3) {
            View *to = under(v, x);
            if (*c == 'd') { held_by = to; step_forward(to); }
            mouse(to, c, x - left_of(to), y, button, mods);
            if (*c == 'u') held_by = NULL;
        }
    }
    else if (!strcmp(c, "drop-file")) {
        if (!dropped || dropped_on) { if (dropped) g_ptr_array_unref(dropped); dropped = g_ptr_array_new_with_free_func(g_free); dropped_on = 0; }
        g_ptr_array_add(dropped, g_strdup(arg));
    }
    else if (!strcmp(c, "drop")) {
        int x, y;
        if (dropped && !dropped_on && sscanf(arg, "%d %d", &x, &y) == 2) {
            View *to = under(v, x);
            char at[32];
            g_snprintf(at, sizeof at, "%d %d", (int)((x - left_of(to)) / zoom), (int)(y / zoom));
            dropped_on = to->id;
            use_tools(to, "drop", "", at, NULL, NULL);
        }
    }
    else if (!strcmp(c, "pinch")) { int x, y, by; if (sscanf(arg, "%d %d %d", &x, &y, &by) == 3) { v = under(v, x); pinch(v, x - left_of(v), y, by); } }
    else if (!strcmp(c, "wheel")) {
        // Thousandths of a wheel notch, and whether a real wheel turned: WebKit glides then, and follows a finger closely.
        int x, y, dx, dy, mods = 0, notched = 0;
        if (sscanf(arg, "%d %d %d %d %d %d", &x, &y, &dx, &dy, &mods, &notched) >= 4) {
            GdkEvent *e = gdk_event_new(GDK_SCROLL);
            if (notched && !(mods & 16) && a_mouse()) gdk_event_set_source_device(e, a_mouse());
            v = under(v, x);
            x -= left_of(v);
            if ((mods & 4) && !(mods & 16)) { gdk_event_free(e); turn_wheel(v, x, y, dy); return; }
            e->scroll.time = now(); e->scroll.x = e->scroll.x_root = (double)x / dense; e->scroll.y = e->scroll.y_root = (double)y / dense;
            e->scroll.direction = GDK_SCROLL_SMOOTH; e->scroll.state = mods;
            // Fingers on the screen say how far in tenths of dots, and WebKit goes further for a notch the taller
            // a page is.
            double per = mods & 16 ? 10.0 * dense * pow(MAX(gtk_widget_get_allocated_height(GTK_WIDGET(v->web)), 1), 2.0 / 3) : 1000.0;
            e->scroll.state = mods & ~16;
            e->scroll.delta_x = dx / per; e->scroll.delta_y = dy / per;
            deliver(v, e);
        }
    }
    else if (!strcmp(c, "key")) {
        v->typed = true;
        unsigned k; int mods;
        if (sscanf(arg, "%u %d", &k, &mods) == 2) press(v, k, mods);
    }
    else if (!strcmp(c, "key-up")) { unsigned k; int mods; if (sscanf(arg, "%u %d", &k, &mods) == 2) let_go(v, k, mods); }
    else if (!strcmp(c, "mods")) hold_mods(v, atoi(arg));
    else if (!strcmp(c, "tap")) { guint k = (guint)atoi(arg); key(v, k, 0, true); key(v, k, 0, false); }
    else if (!strcmp(c, "preedit")) {
        char *text = NULL;
        int caret = (int)strtol(arg, &text, 10);
        if (*text == ' ') text++;
        if (g_utf8_validate(text, -1, NULL)) { v->typed = true; ime_preedit(v->web, text, caret); }
    }
    else if (!strcmp(c, "text") || !strcmp(c, "raw")) {
        if (!g_utf8_validate(arg, -1, NULL)) return;
        v->typed = true;
        if (*c == 't' && ime_commit(v->web, arg)) return;
        // One letter is a key that was pressed and will be let go.
        if (*c == 't' && *arg && !*g_utf8_next_char(arg)) { press(v, gdk_unicode_to_keyval(g_utf8_get_char(arg)), held_mods & GDK_SHIFT_MASK); return; }
        for (const char *p = arg; *p; p = g_utf8_next_char(p)) {
            guint k = gdk_unicode_to_keyval(g_utf8_get_char(p));
            key(v, k, 0, true);
            key(v, k, 0, false);
        }
    }
}

static gboolean on_input(GIOChannel *in, GIOCondition cond, gpointer u) {
    (void)u;
    do {
        char *line = NULL;
        gsize end = 0;
        GIOStatus s = g_io_channel_read_line(in, &line, NULL, &end, NULL);
        if (s == G_IO_STATUS_NORMAL) { line[end] = 0; run(line); g_free(line); }
        else if (s == G_IO_STATUS_AGAIN) return G_SOURCE_CONTINUE;
        else { leave(); return G_SOURCE_REMOVE; }
    } while (g_io_channel_get_buffer_condition(in) & G_IO_IN);
    if (cond & G_IO_HUP) { leave(); return G_SOURCE_REMOVE; }
    return G_SOURCE_CONTINUE;
}

int move_main(int argc, char **argv);
static void every_decided(const char *kind, bool on, void (*each)(const char *host, void *u), void *u) {
    if (!decided) return;
    size_t n = strlen(kind);
    GHashTableIter i;
    gpointer k, said;
    g_hash_table_iter_init(&i, decided);
    while (g_hash_table_iter_next(&i, &k, &said)) if (g_str_has_prefix(k, kind) && ((char *)k)[n] == ' ' && (GPOINTER_TO_INT(said) != 0) == on) each((char *)k + n + 1, u);
}

int get_main(const char *url, const char *to);
int fetch_main(const char *url, const char *sum, const char *folder);
int update_main(const char *url, const char *sum, const char *file);

int main(int argc, char **argv) {
    // WebKit stops the clock of a silenced film nobody sees. It would never end, and YouTube never start the next one.
    g_setenv("WEBKIT_GST_ALLOW_PLAYBACK_OF_INVISIBLE_VIDEOS", "1", FALSE);
    if (argc == 5 && !strcmp(argv[1], "get")) { use_door(argv[4]); return get_main(argv[2], argv[3]); }
    if (argc == 6 && !strcmp(argv[1], "fetch")) { use_door(argv[5]); return fetch_main(argv[2], argv[3], argv[4]); }
    if (argc == 6 && !strcmp(argv[1], "update")) { use_door(argv[5]); return update_main(argv[2], argv[3], argv[4]); }
    if (argc == 5 && !strcmp(argv[1], "update")) return update_main(argv[2], argv[3], argv[4]);
    if (argc > 2 && !strcmp(argv[1], "move")) return move_main(argc, argv);
    if (argc == 4 && !strcmp(argv[1], "get")) return get_main(argv[2], argv[3]);
    if (argc == 5 && !strcmp(argv[1], "fetch")) return fetch_main(argv[2], argv[3], argv[4]);
    if (argc != 2) { fprintf(stderr, "usage: platelet-webkit FOLDER\n"); return 2; }
    signal(SIGPIPE, SIG_IGN);
    // Many systems store a crashed program's memory, whatever the usual limit says. With pages in it that
    // takes ten seconds and more, in which the browser waits, and puts what was on them on the disk. A
    // limit of one byte is the kernel's word for none. The page processes inherit it.
    if (!g_getenv("PLATELET_CORE")) setrlimit(RLIMIT_CORE, &(struct rlimit){ 1, 1 });
    struct sockaddr_un to = { .sun_family = AF_UNIX };
    direct_listen(argv[1]);
    char *frames = g_build_filename(argv[1], "frames", NULL);
    if (snprintf(to.sun_path, sizeof to.sun_path, "%s/s", argv[1]) >= (int)sizeof to.sun_path) { fprintf(stderr, "platelet-webkit: path too long\n"); return 1; }
    int link = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (link < 0 || connect(link, (struct sockaddr *)&to, sizeof to) != 0) { perror("platelet-webkit: connect"); return 1; }
    int fd = open(frames, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0 || ftruncate(fd, (2 + 2 * SCREENS) * BUFFER_BYTES) != 0) { perror("platelet-webkit: frame file"); return 1; }
    pixels = mmap(NULL, (2 + 2 * SCREENS) * BUFFER_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (pixels == MAP_FAILED) { perror("platelet-webkit: mmap"); return 1; }
    if (!g_getenv(VENDORS) && screens_elsewhere()) {
        char *mesa = mesa_driver();
        if (mesa) { g_setenv(VENDORS, mesa, TRUE); webgl_way = MESA; }
        g_free(mesa);
    }
    gtk_init(NULL, NULL);
    // The scrollbar that lies over the page fades in and out for four seconds after each move of the pointer, and has the
    // page painted sixty times a second for it. One with its own place stands still.
    g_object_set(gtk_settings_get_default(), "gtk-overlay-scrolling", FALSE, NULL);
    static const PipHost pips = { pip_said, pip_moved };
    pip_start(&pips);
    steer_start(&(SteerHost){ ext_steer_ask, ext_steer_told }, argv[1]);
    char *beside = g_path_get_dirname(argv[1]);
    naps = g_strdup_printf("%s/platelet-%d-naps", beside, (int)getppid());
    g_free(beside);

    char *filters = g_build_filename(g_get_user_data_dir(), place_name(), "webkit", "filters", NULL);
    g_mkdir_with_parents(filters, 0700);
    // Ids of windows that pages open, apart from the browser's own and from those of an earlier run.
    popup_id = 1000000 + (int)(g_get_real_time() / 1000000 % 900000) * 1000;
    context = kept_context("webkit");
    g_signal_connect(webkit_web_context_get_cookie_manager(context), "changed", G_CALLBACK(ext_cookies_differ), NULL);

    sweep_filters(filters);
    filter_store = webkit_user_content_filter_store_new(filters);
    char *data = g_build_filename(g_get_user_data_dir(), place_name(), "webkit", NULL);
    guard_start(&(GuardHost){ say_line, may, every_decided, dress_all }, filter_store, data, webkit_web_context_get_website_data_manager(context));
    g_free(data);
    webkit_user_content_filter_store_load(filter_store, "ads", NULL, on_filter_loaded, NULL);
    char *films = g_build_filename(g_get_user_data_dir(), place_name(), "films", NULL);
    resume_start(films);
    g_free(films);

    GtkClipboard *board = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    g_signal_connect(board, "owner-change", G_CALLBACK(on_clip_owner), NULL);

    events = fdopen(dup(link), "w");
    GIOChannel *in = g_io_channel_unix_new(link);
    g_io_channel_set_encoding(in, NULL, NULL);
    g_io_channel_set_flags(in, G_IO_FLAG_NONBLOCK, NULL);
    g_io_add_watch(in, G_IO_IN | G_IO_HUP, on_input, NULL);
    g_timeout_add_seconds(20, note_places, NULL);
    say("version %u.%u.%u", webkit_get_major_version(), webkit_get_minor_version(), webkit_get_micro_version());
    say("ready");
    gtk_main();
    resume_save();
    forget_again();
    guard_end(forgotten);
    unlink(frames);
    return 0;
}
