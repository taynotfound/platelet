// platelet-key: passkeys that are not in the vault, on a security key or a phone. It is started for one request
// and ends with it. What a device sends is read here, away from pages and from the vault. A PIN comes
// in through a pipe, is used once, and is wiped.
//
// Lines in, fields parted by tabs, byte strings as base64url:
//   make SITE HASH LIST PROOF USERID USER SHOWN SITENAME ALGS STAY DIRECT
//   get SITE HASH LIST PROOF       PROOF and STAY: 0 no, 1 if possible, 2 a must. LIST is parted by spaces
//   usb | phone                    where to look. `again` looks once more for a key after a failure
//   pin TEXT | newpin TEXT | pick N
// The end of input calls everything off. Lines out, until the first of the last kind:
//   none | locked MODEL | choose | touch | finger [again] | work | pin TRIES [WHY] | newpin LEAST [WHY]
//   accounts NAME... | empty | fail TEXT
//   qr WIDTH CELLS | near HOST       only on the way to a phone, see `phone.h`
//   made ID AUTHDATA ATTESTATION PUBLICKEY ALG WAYS STAYS | signed ID AUTHDATA SIGNATURE USERID | held
#include "ctap.h"
#include "devices.h"
#include "phone.h"
#include "usb.h"
#include <openssl/crypto.h>
#include <stdio.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <unistd.h>

typedef struct {
    char *path, *said;       // `said` is the last thing it had to tell
    size_t in, out;
    int stop;
    bool pick_first, chosen, ended, waits;
    End end;
    char *result;
    Link *link;              // only a phone has its own from the start
    GThread *thread;
    GAsyncQueue *answers;
} Worker;

static GMainLoop *loop;
static GPtrArray *workers;
static Ask ask;
static char *shown;
static bool usb_on, phone_on;
static char locked[32]; // the line about a key that is there and may not be opened
static int threads;

static void out(const char *line) {
    if (!g_strcmp0(line, shown)) return;
    g_free(shown);
    shown = g_strdup(line);
    printf("%s\n", line);
    fflush(stdout);
}

static void call_off(Worker *w) {
    uint64_t one = 1;
    if (w->ended) return;
    if (w->link) phone_drop();
    else if (write(w->stop, &one, sizeof one) < 0) return;
    g_async_queue_push(w->answers, g_strdup(""));
}

// One line about all the keys together.
static void show(void) {
    Worker *front = NULL, *over = NULL;
    int choosing = 0;
    for (guint i = 0; i < workers->len; i++) {
        Worker *w = workers->pdata[i];
        if (w->ended) { if (w->end == END_EMPTY || w->end == END_FAILED) over = w; continue; }
        if (w->pick_first && !w->chosen) choosing++;
        else if (!front || w->chosen) front = w;
    }
    if (front) out(front->said ? front->said : "work");
    else if (choosing) out("choose");
    else if (over && over->end == END_EMPTY) out("empty");
    else if (over) { char *line = g_strdup_printf("fail %s", over->result); out(line); g_free(line); }
    else out(*locked ? locked : "none");
}

typedef struct { Worker *w; char *line; enum { SAID, CHOSEN, ENDED } what; End end; } News;

static gboolean quit(gpointer u) { (void)u; g_main_loop_quit(loop); return G_SOURCE_REMOVE; }

static gboolean finish(gpointer u) {
    // The phone is told that this was all, which takes a moment to go out.
    if (phone_end()) g_timeout_add(300, quit, NULL); else quit(u);
    return G_SOURCE_REMOVE;
}

static void done(const char *line) {
    out(line);
    usb_on = phone_on = false;
    for (guint i = 0; i < workers->len; i++) call_off(workers->pdata[i]);
    // The other keys get a moment to stop blinking.
    if (threads) g_timeout_add(1200, finish, NULL); else finish(NULL);
}

static gboolean on_news(gpointer u) {
    News *n = u;
    Worker *w = n->w;
    if (n->what == SAID) { g_free(w->said); w->said = g_steal_pointer(&n->line); }
    else if (n->what == CHOSEN) {
        w->chosen = true;
        for (guint i = 0; i < workers->len; i++) if (workers->pdata[i] != w) call_off(workers->pdata[i]);
    } else {
        w->ended = true;
        w->end = n->end;
        w->result = g_steal_pointer(&n->line);
        threads--;
        g_thread_join(w->thread);
        if (phone_on && w->end == END_GONE) { w->end = n->end = END_FAILED; g_free(w->result); w->result = g_strdup("The connection to the phone was lost."); }
        if (!usb_on && !phone_on) { if (!threads) finish(NULL); }
        else if (n->end == END_DONE) done(w->result);
        // When the key that was meant is out, whatever else is there starts over.
        else if (n->end == END_GONE && w->chosen) g_ptr_array_set_size(workers, 0);
        else if (n->end == END_GONE) g_ptr_array_remove(workers, w);
    }
    if (usb_on || phone_on) show();
    g_free(n->line);
    g_free(n);
    return G_SOURCE_REMOVE;
}

static void post(Worker *w, int what, const char *line, End end) {
    News *n = g_new0(News, 1);
    n->w = w; n->what = what; n->line = g_strdup(line); n->end = end;
    g_idle_add(on_news, n);
}

static void on_tell(void *u, const char *line) { post(u, SAID, line, 0); }
static void on_touch(void *u) { (void)u; }

// Waits for the reader's answer. The empty one means that all is called off.
static char *on_wait(void *u) {
    char *s = g_async_queue_pop(((Worker *)u)->answers);
    if (*s) return s;
    g_free(s);
    return NULL;
}

static gpointer work(gpointer u) {
    Worker *w = u;
    GString *result = g_string_new(NULL);
    End end = END_GONE;
    int fd = devices_open(w->path);
    if (fd >= 0) {
        Link *l = usb_link(fd, w->in, w->out, w->stop);
        Talk t = { w, on_tell, on_wait };
        l->touch = on_touch;
        l->u = w;
        int got = usb_start(l);
        end = got ? (got == LINK_STOPPED ? END_STOPPED : END_GONE) : END_DONE;
        if (end == END_DONE && w->pick_first) {
            end = ctap_chosen(l, &t);
            if (end == END_DONE) post(w, CHOSEN, NULL, 0);
        }
        if (end == END_DONE) end = ctap_run(l, &ask, &t, result);
        usb_free(l);
    }
    post(w, ENDED, result->str, end);
    g_string_free(result, TRUE);
    return NULL;
}

static gpointer work_phone(gpointer u) {
    Worker *w = u;
    GString *result = g_string_new(NULL);
    Talk t = { w, on_tell, on_wait };
    End end = ctap_run(w->link, &ask, &t, result);
    post(w, ENDED, result->str, end);
    g_string_free(result, TRUE);
    return NULL;
}

static void on_phone(Link *l) {
    Worker *w = g_new0(Worker, 1);
    w->path = g_strdup("phone");
    w->link = l;
    w->stop = -1;
    w->answers = g_async_queue_new_full(g_free);
    l->touch = on_touch;
    l->u = w;
    g_ptr_array_add(workers, w);
    threads++;
    w->thread = g_thread_new("phone", work_phone, w);
}

static void free_device(gpointer p) { Device *d = p; g_free(d->path); g_free(d); }

// Looks which keys are plugged in, more than once a second while a request waits.
static gboolean on_look(gpointer first) {
    if (!usb_on) return G_SOURCE_REMOVE;
    GPtrArray *all = devices_usb();
    g_ptr_array_set_free_func(all, free_device);
    *locked = 0;
    for (guint i = workers->len; i-- > 0;) {
        Worker *w = workers->pdata[i];
        bool here = false;
        for (guint j = 0; j < all->len; j++) here |= !strcmp(((Device *)all->pdata[j])->path, w->path);
        if (!here && w->ended) g_ptr_array_remove_index(workers, i);
    }
    guint open = 0;
    for (guint j = 0; j < all->len; j++) { Device *d = all->pdata[j]; if (d->locked) g_snprintf(locked, sizeof locked, "locked %s", d->model); open += !d->locked; }
    for (guint j = 0; j < all->len; j++) {
        Device *d = all->pdata[j];
        bool known = d->locked;
        for (guint i = 0; i < workers->len; i++) known |= !strcmp(((Worker *)workers->pdata[i])->path, d->path);
        if (known) continue;
        Worker *w = g_new0(Worker, 1);
        w->path = g_strdup(d->path); w->in = d->in; w->out = d->out;
        w->stop = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
        w->answers = g_async_queue_new_full(g_free);
        w->pick_first = open > 1;
        g_ptr_array_add(workers, w);
        threads++;
        w->thread = g_thread_new("key", work, w);
    }
    g_ptr_array_unref(all);
    show();
    if (first) { g_timeout_add(700, on_look, NULL); return G_SOURCE_REMOVE; }
    return G_SOURCE_CONTINUE;
}

static void unflat(char *s) {
    char *o = s;
    for (; *s; s++) if (*s == '\\' && s[1]) { s++; *o++ = *s == 'n' ? ' ' : *s == 't' ? ' ' : *s; } else *o++ = *s;
    *o = 0;
}

static bool read_ask(char *line) {
    char **a = g_strsplit(line, "\t", -1);
    guint n = g_strv_length(a);
    ask.make = g_str_has_prefix(line, "make ");
    bool ok = n == (ask.make ? 11 : 4);
    if (ok) {
        for (guint i = 0; i < n; i++) unflat(a[i]);
        gsize hn = 0;
        ask.site = g_strdup(strchr(a[0], ' ') + 1);
        uint8_t *hash = b64url_open(a[1], &hn);
        ok = hn == 32;
        if (ok) memcpy(ask.hash, hash, 32);
        g_free(hash);
        ask.list = g_ptr_array_new();
        char **ids = g_strsplit(a[2], " ", -1);
        for (char **id = ids; *id; id++) if (**id) { gsize in; uint8_t *d = b64url_open(*id, &in); if (in && in <= 1023) g_ptr_array_add(ask.list, g_bytes_new(d, in)); g_free(d); }
        g_strfreev(ids);
        // A list of ids none of which can be real is still not an open question.
        if (*a[2] && !ask.list->len) g_ptr_array_add(ask.list, g_bytes_new("", 1));
        ask.proof = atoi(a[3]);
    }
    if (ok && ask.make) {
        ask.user = b64url_open(a[4], &ask.user_n);
        ask.user_name = g_strdup(a[5]); ask.shown = g_strdup(a[6]); ask.site_name = g_strdup(a[7]);
        char **algs = g_strsplit(a[8], " ", -1);
        for (char **g = algs; *g && ask.alg_count < 16; g++) {
            int v = atoi(*g);
            // What we can also hand to the page as a public key.
            if (v == -7 || v == -8 || v == -257) ask.algs[ask.alg_count++] = v;
        }
        g_strfreev(algs);
        ask.stay = atoi(a[9]);
        ask.direct = *a[10] == '1';
        ok = ask.user_n && ask.user_n <= 64 && ask.alg_count;
    }
    g_strfreev(a);
    return ok;
}

static void on_line(char *line) {
    if (!ask.site) { if (!read_ask(line)) { out("fail This request makes no sense."); g_main_loop_quit(loop); } return; }
    if (!strcmp(line, "phone") && !usb_on && !phone_on) {
        phone_on = true;
        phone_start(ask.make, &(PhoneTalk){ out, on_phone });
    } else if (!strcmp(line, "usb") && !usb_on && !phone_on) { usb_on = true; on_look(GINT_TO_POINTER(1)); }
    else if (!strcmp(line, "again") && usb_on) { for (guint i = 0; i < workers->len; i++) call_off(workers->pdata[i]); g_ptr_array_set_size(workers, 0); g_clear_pointer(&shown, g_free); on_look(GINT_TO_POINTER(0)); }
    else if (g_str_has_prefix(line, "pin ") || g_str_has_prefix(line, "newpin ") || g_str_has_prefix(line, "pick ")) {
        char *what = strchr(line, ' ') + 1;
        bool pick = line[1] == 'i' && line[2] == 'c';
        unflat(what);
        for (guint i = 0; i < workers->len; i++) {
            Worker *w = workers->pdata[i];
            // Only to a key that has asked just this.
            if (w->ended || !w->said || !*what || !g_str_has_prefix(w->said, pick ? "accounts" : line[0] == 'n' ? "newpin " : "pin ")) continue;
            g_free(w->said);
            w->said = NULL;
            g_async_queue_push(w->answers, g_strdup(what));
            break;
        }
        show();
    }
}

static gboolean on_input(GIOChannel *c, GIOCondition on, gpointer u) {
    (void)c; (void)u; (void)on;
    static char line[65536];
    static size_t have;
    ssize_t n = read(0, line + have, sizeof line - 1 - have);
    if (n <= 0) {
        // Nobody listens any more, or the reader said no.
        usb_on = phone_on = false;
        for (guint i = 0; i < workers->len; i++) call_off(workers->pdata[i]);
        if (threads) g_timeout_add(1200, finish, NULL); else finish(NULL);
        return G_SOURCE_REMOVE;
    }
    have += (size_t)n;
    line[have] = 0;
    for (char *end; (end = memchr(line, '\n', have));) {
        *end = 0;
        size_t used = (size_t)(end + 1 - line);
        on_line(line);
        OPENSSL_cleanse(line, used);
        memmove(line, line + used, have - used);
        have -= used;
    }
    if (have == sizeof line - 1) have = 0;
    return G_SOURCE_CONTINUE;
}

int main(void) {
    prctl(PR_SET_DUMPABLE, 0);
    mlockall(MCL_CURRENT | MCL_FUTURE | MCL_ONFAULT);
    loop = g_main_loop_new(NULL, FALSE);
    workers = g_ptr_array_new();
    GIOChannel *c = g_io_channel_unix_new(0);
    g_io_add_watch(c, G_IO_IN | G_IO_HUP | G_IO_ERR, on_input, NULL);
    g_main_loop_run(loop);
    // Threads that did not stop in time end with the process.
    _exit(0);
}
