// The places where films were stopped: a small table, kept in a file only its owner can read. One line per film:
// page, length and place in seconds, whether it was paused, and when that was, parted by tabs.
#include "resume.h"
#include <glib.h>
#include <glib/gstdio.h>
#include <math.h>
#include <string.h>

#define MOST 300
#define DAYS 60
#define DAY ((gint64)24 * 60 * 60)

typedef struct { char *page; double length, at; bool paused; gint64 when; } Film;

static GPtrArray *kept, *lone; // newest last
static char *path;
static bool stay = true;
static guint soon;

static void film_free(gpointer p) { Film *f = p; g_free(f->page); g_free(f); }
static GPtrArray *table(bool alone) {
    GPtrArray **t = alone ? &lone : &kept;
    if (!*t) *t = g_ptr_array_new_with_free_func(film_free);
    return *t;
}

// The same film may come with a length that differs a little, as each quality is cut on its own.
static int find(GPtrArray *t, const char *page, double length) {
    for (guint i = t->len; i-- > 0;) {
        const Film *f = g_ptr_array_index(t, i);
        if (fabs(f->length - length) <= 2 && !strcmp(f->page, page)) return (int)i;
    }
    return -1;
}

static void put(GPtrArray *t, const char *page, double length, double at, bool paused, gint64 when) {
    int had = find(t, page, length);
    if (had >= 0) g_ptr_array_remove_index(t, (guint)had);
    if (t->len >= MOST) g_ptr_array_remove_index(t, 0);
    Film *f = g_new0(Film, 1);
    *f = (Film){ g_strdup(page), length, at, paused, when };
    g_ptr_array_add(t, f);
}

void resume_save(void) {
    if (soon) { g_source_remove(soon); soon = 0; }
    if (!path || !stay || !kept) return;
    if (!kept->len) { g_unlink(path); return; }
    GString *s = g_string_new(NULL);
    for (guint i = 0; i < kept->len; i++) {
        const Film *f = g_ptr_array_index(kept, i);
        char length[G_ASCII_DTOSTR_BUF_SIZE], at[G_ASCII_DTOSTR_BUF_SIZE];
        g_ascii_formatd(length, sizeof length, "%.1f", f->length);
        g_ascii_formatd(at, sizeof at, "%.1f", f->at);
        g_string_append_printf(s, "%s\t%s\t%s\t%d\t%" G_GINT64_FORMAT "\n", f->page, length, at, f->paused, f->when);
    }
    g_file_set_contents_full(path, s->str, (gssize)s->len, G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL);
    g_string_free(s, TRUE);
}

static gboolean save_now(gpointer u) { (void)u; soon = 0; resume_save(); return G_SOURCE_REMOVE; }
static void save_soon(void) { if (!soon && stay) soon = g_timeout_add_seconds(10, save_now, NULL); }

void resume_start(const char *file) {
    g_free(path);
    path = g_strdup(file);
    char *text = NULL;
    if (!g_file_get_contents(path, &text, NULL, NULL)) return;
    char **lines = g_strsplit(text, "\n", -1);
    gint64 now = g_get_real_time() / G_USEC_PER_SEC;
    for (int i = 0; lines[i]; i++) {
        char **p = g_strsplit(lines[i], "\t", -1);
        if (g_strv_length(p) == 5) {
            gint64 when = g_ascii_strtoll(p[4], NULL, 10);
            if (now - when < DAYS * DAY) put(table(false), p[0], g_ascii_strtod(p[1], NULL), g_ascii_strtod(p[2], NULL), *p[3] == '1', when);
        }
        g_strfreev(p);
    }
    g_strfreev(lines);
    g_free(text);
}

void resume_stays(bool stays) {
    stay = stays;
    if (stay) { save_soon(); return; }
    if (soon) { g_source_remove(soon); soon = 0; }
    if (path) g_unlink(path);
}

char *resume_say(const char *message, bool alone) {
    char **p = g_strsplit(message, "\t", 5), *answer = NULL;
    guint n = g_strv_length(p);
    double length = n > 2 ? g_ascii_strtod(p[2], NULL) : 0;
    if (n > 2 && *p[1] && isfinite(length) && length > 0) {
        GPtrArray *t = table(alone);
        int had = find(t, p[1], length);
        if (!strcmp(p[0], "ask") && had >= 0) {
            const Film *f = g_ptr_array_index(t, had);
            char at[G_ASCII_DTOSTR_BUF_SIZE];
            g_ascii_formatd(at, sizeof at, "%.1f", f->at);
            answer = g_strdup_printf("%s %d", at, f->paused);
        } else if (!strcmp(p[0], "drop") && had >= 0) {
            g_ptr_array_remove_index(t, (guint)had);
            if (!alone) save_soon();
        } else if (!strcmp(p[0], "keep") && n == 5) {
            double at = g_ascii_strtod(p[3], NULL);
            if (isfinite(at) && at > 0 && at < length) {
                put(t, p[1], length, at, *p[4] == '1', g_get_real_time() / G_USEC_PER_SEC);
                if (!alone) save_soon();
            }
        }
    }
    g_strfreev(p);
    return answer ? answer : g_strdup("");
}

static bool below(const char *page, const char *host) {
    size_t n = strcspn(page, "/:"), h = strlen(host);
    return n >= h && !g_ascii_strncasecmp(page + n - h, host, h) && (n == h || page[n - h - 1] == '.');
}

void resume_forget_page(const char *url) {
    const char *from = strstr(url, "://");
    from = from ? from + 3 : url;
    size_t host = strcspn(from, "/?#"), n = strcspn(from, "?#");
    const char *film = g_strstr_len(from, (gssize)host, "youtube") ? strpbrk(from + n, "?&") : NULL;
    while (film && strncmp(film + 1, "v=", 2)) film = strpbrk(film + 1, "?&");
    char *page = film ? g_strdup_printf("www.youtube.com/watch?v=%.11s", film + 3) : g_strndup(from, n);
    for (guint i = kept ? kept->len : 0; i-- > 0;) {
        const char *had = ((Film *)g_ptr_array_index(kept, i))->page;
        if (film ? !strcmp(had, page) : strcspn(had, "?") == n && !strncmp(had, page, n)) g_ptr_array_remove_index(kept, i);
    }
    g_free(page);
    resume_save();
}

void resume_forget(const char *host) {
    GPtrArray *all[] = { kept, lone };
    for (size_t k = 0; k < G_N_ELEMENTS(all); k++)
        for (guint i = all[k] ? all[k]->len : 0; i-- > 0;)
            if (!host || below(((Film *)g_ptr_array_index(all[k], i))->page, host)) g_ptr_array_remove_index(all[k], i);
    resume_save();
}
