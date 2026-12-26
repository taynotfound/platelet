#include "ime.h"
#include <string.h>

typedef struct { WebKitInputMethodContext parent; WebKitWebView *web; ImeSay say; char *text; guint caret; bool in, told; GdkRectangle at; } Ime;
typedef struct { WebKitInputMethodContextClass parent; } ImeClass;
G_DEFINE_TYPE(Ime, ime, WEBKIT_TYPE_INPUT_METHOD_CONTEXT)

static void tell(Ime *i) {
    bool on = i->in && webkit_input_method_context_get_input_purpose(&i->parent) != WEBKIT_INPUT_PURPOSE_PASSWORD;
    if (on || i->told) i->say(i->web, on, i->at.x, i->at.y, i->at.width, i->at.height);
    i->told = on;
}

static void get_preedit(WebKitInputMethodContext *c, char **text, GList **lines, guint *caret) {
    Ime *i = (Ime *)c;
    const char *t = i->text ? i->text : "";
    if (text) *text = g_strdup(t);
    if (lines) *lines = *t ? g_list_append(NULL, webkit_input_method_underline_new(0, g_utf8_strlen(t, -1))) : NULL;
    if (caret) *caret = i->caret;
}
static gboolean filter_key(WebKitInputMethodContext *c, GdkEventKey *e) { (void)c; (void)e; return FALSE; }
static void focus_in(WebKitInputMethodContext *c) { ((Ime *)c)->in = true; tell((Ime *)c); }
static void focus_out(WebKitInputMethodContext *c) { ((Ime *)c)->in = false; tell((Ime *)c); }
static void cursor_area(WebKitInputMethodContext *c, int x, int y, int w, int h) {
    Ime *i = (Ime *)c;
    GdkRectangle at = { x, y, w, h };
    if (gdk_rectangle_equal(&at, &i->at)) return;
    i->at = at;
    if (i->told) tell(i);
}
static void reset(WebKitInputMethodContext *c) { g_clear_pointer(&((Ime *)c)->text, g_free); }
static void on_purpose(GObject *o, GParamSpec *p, gpointer u) { (void)p; (void)u; if (((Ime *)o)->in) tell((Ime *)o); }
static void finalize(GObject *o) { g_free(((Ime *)o)->text); G_OBJECT_CLASS(ime_parent_class)->finalize(o); }

static void ime_class_init(ImeClass *k) {
    WebKitInputMethodContextClass *c = &k->parent;
    c->get_preedit = get_preedit;
    c->filter_key_event = filter_key;
    c->notify_focus_in = focus_in;
    c->notify_focus_out = focus_out;
    c->notify_cursor_area = cursor_area;
    c->reset = reset;
    G_OBJECT_CLASS(k)->finalize = finalize;
}
static void ime_init(Ime *i) { (void)i; }

void ime_dress(WebKitWebView *web, ImeSay say) {
    Ime *i = g_object_new(ime_get_type(), NULL);
    i->web = web;
    i->say = say;
    g_signal_connect(i, "notify::input-purpose", G_CALLBACK(on_purpose), NULL);
    webkit_web_view_set_input_method_context(web, &i->parent);
    g_object_unref(i);
}

static Ime *ime_of(WebKitWebView *web) {
    WebKitInputMethodContext *c = webkit_web_view_get_input_method_context(web);
    return c && G_TYPE_CHECK_INSTANCE_TYPE(c, ime_get_type()) ? (Ime *)c : NULL;
}

void ime_preedit(WebKitWebView *web, const char *text, int caret) {
    Ime *i = ime_of(web);
    if (!i || !i->told) return;
    bool had = i->text != NULL;
    if (!had && !*text) return;
    if (!had) g_signal_emit_by_name(i, "preedit-started");
    g_free(i->text);
    i->text = *text ? g_strdup(text) : NULL;
    // The browser counts bytes, WebKit characters.
    i->caret = (guint)g_utf8_strlen(text, CLAMP(caret, 0, (int)strlen(text)));
    g_signal_emit_by_name(i, "preedit-changed");
    if (!*text) g_signal_emit_by_name(i, "preedit-finished");
}

bool ime_commit(WebKitWebView *web, const char *text) {
    Ime *i = ime_of(web);
    // One letter of an alphabet comes from a key. A sign of a script that no key has, or more than one, does not.
    if (!i || !i->told || (!i->text && g_utf8_strlen(text, -1) < 2 && g_utf8_get_char(text) < 0x2E80)) return false;
    bool had = i->text != NULL;
    g_clear_pointer(&i->text, g_free);
    i->caret = 0;
    g_signal_emit_by_name(i, "committed", text);
    if (had) g_signal_emit_by_name(i, "preedit-finished");
    return true;
}
