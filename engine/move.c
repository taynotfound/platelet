// `platelet-webkit move find HOME CONFIG OUT` lists the browsers on this computer and the files among
// the downloads that can be moved in. `move bring HOME CONFIG PATH WHAT OUT` writes down what one of
// them holds. Nothing here touches passwords or sign-ins.
//
// Lines of `find`, with tabs between:   place KIND PATH BROWSER PROFILE WHAT    file PATH TYPE
// Lines of `bring`: mark FOLDER URL TITLE, visit AT COUNT URL TITLE, group NAME (the next number, from
// one), tab GROUP PINNED URL TITLE, engine NAME KEY URL, addon STORE ID NAME, zoom HOST PERCENT
//
// WHAT is made of: b bookmarks, h history, t tabs, e search engines, x extensions, z zoom; `find` also
// says p for passwords and c for sign-ins.
#include "borrow.h"
#include <fcntl.h>
#include <glib/gstdio.h>
#include <math.h>
#include <openssl/crypto.h>
#include <stdio.h>
#include <string.h>

int move_main(int argc, char **argv);

static FILE *out;

static void field(const char *s, gsize most) {
    // A field ends the line it is on nowhere but at its end.
    char *good = g_utf8_make_valid(s ? s : "", -1);
    if (strlen(good) > most) { char *cut = g_utf8_find_prev_char(good, good + most + 1); if (cut) *cut = 0; }
    g_strdelimit(good, "\t\r\n", ' ');
    fputs(good, out);
    g_free(good);
}
static void row(const char *head, const char *a, const char *b, const char *c) {
    fputs(head, out);
    const char *f[] = { a, b, c };
    for (int i = 0; i < 3 && f[i]; i++) { fputc('\t', out); field(f[i], i == 1 ? 8000 : 600); }
    fputc('\n', out);
}

// The page behind an address: reader views and tabs put to sleep by an extension carry it inside.
static char *real_url(const char *u) {
    static const char *wraps[] = { "about:reader?url=", "&uri=", "#url=", "&url=", "?url=" };
    if (!u) return NULL;
    if (g_str_has_prefix(u, "http://") || g_str_has_prefix(u, "https://")) return strlen(u) <= 8000 ? g_strdup(u) : NULL;
    if (!g_str_has_prefix(u, "about:reader") && !strstr(u, "-extension://")) return NULL;
    for (guint i = 0; i < G_N_ELEMENTS(wraps); i++) {
        const char *at = strstr(u, wraps[i]);
        if (!at) continue;
        at += strlen(wraps[i]);
        char *in = g_uri_unescape_string(at, NULL);
        if (in && (g_str_has_prefix(in, "http://") || g_str_has_prefix(in, "https://")) && strlen(in) <= 8000) return in;
        g_free(in);
    }
    return NULL;
}

// Bookmarks

static void mark(const char *folder, const char *url, const char *title) {
    if (url && (g_str_has_prefix(url, "http://") || g_str_has_prefix(url, "https://"))) row("mark", folder, url, title ? title : "");
}
static char *below(const char *folder, const char *name) {
    if (!name || !*name) return g_strdup(folder);
    return *folder ? g_strdup_printf("%s / %s", folder, name) : g_strdup(name);
}

static void chrome_marks(const J *node, const char *folder, int deep) {
    for (const J *j = json_get(node, "children") ? json_get(node, "children")->first : NULL; j && deep < 40; j = j->next) {
        if (*json_str(j, "url")) mark(folder, json_str(j, "url"), json_str(j, "name"));
        else { char *f = below(folder, json_str(j, "name")); chrome_marks(j, f, deep + 1); g_free(f); }
    }
}

// Firefox's own backup. Its top folders have fixed names inside, and nobody calls them by those.
static void fox_marks(const J *node, const char *folder, int deep) {
    for (const J *j = json_get(node, "children") ? json_get(node, "children")->first : NULL; j && deep < 40; j = j->next) {
        const char *root = json_str(j, "root");
        if (!strcmp(root, "tagsFolder")) continue;
        if (*json_str(j, "uri")) mark(folder, json_str(j, "uri"), json_str(j, "title"));
        else { char *f = *root ? g_strdup(folder) : below(folder, json_str(j, "title")); fox_marks(j, f, deep + 1); g_free(f); }
    }
}

typedef struct { gint64 up; char *title; } Folder;
static void free_folder(gpointer p) { g_free(((Folder *)p)->title); g_free(p); }

static void places_marks(sqlite3 *d) {
    sqlite3_stmt *s = NULL;
    GHashTable *folders = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, free_folder);
    if (sqlite3_prepare_v2(d, "SELECT id, parent, title, guid FROM moz_bookmarks WHERE type = 2 LIMIT 50000", -1, &s, NULL) == SQLITE_OK) while (sqlite3_step(s) == SQLITE_ROW) {
        Folder *f = g_new0(Folder, 1);
        gint64 *id = g_new(gint64, 1);
        const char *guid = (const char *)sqlite3_column_text(s, 3), *t = (const char *)sqlite3_column_text(s, 2);
        *id = sqlite3_column_int64(s, 0);
        f->up = sqlite3_column_int64(s, 1);
        // Fixed names of the folders everybody has.
        f->title = g_strdup(guid && g_str_has_suffix(guid, "_____") ? (!strcmp(guid, "tags________") ? NULL : "") : t ? t : "");
        g_hash_table_insert(folders, id, f);
    }
    sqlite3_finalize(s);
    if (sqlite3_prepare_v2(d, "SELECT b.parent, p.url, b.title FROM moz_bookmarks b JOIN moz_places p ON p.id = b.fk WHERE b.type = 1 ORDER BY b.parent, b.position LIMIT 50000", -1, &s, NULL) == SQLITE_OK) while (sqlite3_step(s) == SQLITE_ROW) {
        gint64 at = sqlite3_column_int64(s, 0);
        char *path = g_strdup("");
        bool tag = false;
        for (int deep = 0; deep < 40; deep++) {
            Folder *f = g_hash_table_lookup(folders, &at);
            if (!f) break;
            if (!f->title) { tag = true; break; }
            if (*f->title) { char *more = *path ? g_strdup_printf("%s / %s", f->title, path) : g_strdup(f->title); g_free(path); path = more; }
            if (at == f->up) break;
            at = f->up;
        }
        if (!tag) mark(path, (const char *)sqlite3_column_text(s, 1), (const char *)sqlite3_column_text(s, 2));
        g_free(path);
    }
    sqlite3_finalize(s);
    g_hash_table_unref(folders);
}

// Turns `&amp;` and its like back in place.
static void plain(char *s) {
    static const struct { const char *name; char is; } known[] = { { "&amp;", '&' }, { "&lt;", '<' }, { "&gt;", '>' }, { "&quot;", '"' }, { "&apos;", '\'' }, { "&#39;", '\'' } };
    char *o = s;
    while (*s) {
        if (*s == '&') {
            guint k = 0;
            while (k < G_N_ELEMENTS(known) && strncmp(s, known[k].name, strlen(known[k].name))) k++;
            if (k < G_N_ELEMENTS(known)) { *o++ = known[k].is; s += strlen(known[k].name); continue; }
            if (s[1] == '#') {
                char *end;
                gunichar u = (gunichar)(g_ascii_tolower(s[2]) == 'x' ? g_ascii_strtoull(s + 3, &end, 16) : g_ascii_strtoull(s + 2, &end, 10));
                // What stands for a sign is never shorter than the sign.
                if (*end == ';' && end - s > 3 && u > 31 && g_unichar_validate(u)) { o += g_unichar_to_utf8(u, o); s = end + 1; continue; }
            }
        }
        *o++ = *s++;
    }
    *o = 0;
}

// The file every browser writes its bookmarks to: HTML of a kind that never closes its tags.
static void html_marks(char *t) {
    GPtrArray *path = g_ptr_array_new_with_free_func(g_free);
    char *name = NULL;
    for (char *at = strchr(t, '<'); at; at = strchr(at, '<')) {
        at++;
        if (!g_ascii_strncasecmp(at, "dl", 2) && !g_ascii_isalnum(at[2])) {
            const char *up = path->len ? path->pdata[path->len - 1] : "";
            if (path->len < 200) g_ptr_array_add(path, below(up, name));
            g_clear_pointer(&name, g_free);
        } else if (!g_ascii_strncasecmp(at, "/dl", 3)) { if (path->len) g_ptr_array_set_size(path, (int)path->len - 1); }
        else if (!g_ascii_strncasecmp(at, "h3", 2) || !g_ascii_strncasecmp(at, "a ", 2)) {
            bool link = g_ascii_tolower(*at) == 'a';
            char *end = strchr(at, '>'), *stop = end ? strchr(end, '<') : NULL;
            if (!stop) break;
            char *title = g_strstrip(g_strndup(end + 1, (gsize)(stop - end - 1)));
            plain(title);
            *end = 0;
            if (!link) { g_free(name); name = title; at = stop; continue; }
            char *href = at;
            while (href && g_ascii_strncasecmp(href, "href=\"", 6)) href = strchr(href + 1, ' ') ? strchr(href + 1, ' ') + 1 : NULL;
            char *quote = href ? strchr(href + 6, '"') : NULL;
            if (quote) { *quote = 0; plain(href + 6); mark(path->len ? path->pdata[path->len - 1] : "", href + 6, title); }
            g_free(title);
            at = stop;
        }
    }
    g_free(name);
    g_ptr_array_unref(path);
}

// Tabs

typedef struct { char *id, *name; int number; } Group;
static void free_group(gpointer p) { Group *g = p; g_free(g->id); g_free(g->name); g_free(g); }
static GPtrArray *groups;
static int group_count;

static Group *add_group(const char *id, const char *name) {
    for (guint i = 0; i < groups->len; i++) if (!strcmp(((Group *)groups->pdata[i])->id, id)) return groups->pdata[i];
    Group *g = g_new0(Group, 1);
    g->id = g_strdup(id);
    g->name = g_strdup(name && *name ? name : "Unnamed");
    g_ptr_array_add(groups, g);
    return g;
}
// The number a tab in this group is written with. A group is only told of once it has a tab.
static int group_no(const char *id) {
    for (guint i = 0; id && *id && i < groups->len; i++) {
        Group *g = groups->pdata[i];
        if (strcmp(g->id, id)) continue;
        if (!g->number) { g->number = ++group_count; row("group", g->name, NULL, NULL); }
        return g->number;
    }
    return 0;
}
static void tab(int group, bool pinned, const char *url, const char *title) {
    char *u = real_url(url);
    if (!u) return;
    fprintf(out, "tab\t%d\t%d\t", group, pinned);
    field(u, 8000);
    fputc('\t', out);
    field(title && *title ? title : u, 600);
    fputc('\n', out);
    g_free(u);
}

// The text of a number or of a text, as a group's id may be either.
static const char *any_id(const J *j, char room[32]) {
    if (!j) return "";
    if (j->kind == 's') return j->s;
    if (j->kind == 'n' && fabs(j->n) < 1e15) { g_snprintf(room, 32, "%.0f", j->n); return room; }
    return "";
}

// Simple Tab Groups, from its storage or its backup: the groups, and the tabs of those put away.
static bool stg_groups(const J *list, bool with_tabs) {
    if (!list || list->kind != 'a') return false;
    char room[32];
    for (const J *g = list->first; g; g = g->next) {
        const char *id = any_id(json_get(g, "id"), room);
        if (!*id) continue;
        char *key = g_strdup_printf("stg %s", id);
        add_group(key, json_str(g, "title"));
        if (with_tabs || json_on(g, "isArchive")) for (const J *t = json_get(g, "tabs") ? json_get(g, "tabs")->first : NULL; t; t = t->next)
            if (g_str_has_prefix(json_str(t, "url"), "http")) tab(group_no(key), false, json_str(t, "url"), json_str(t, "title"));
        g_free(key);
    }
    return true;
}

static void fox_tab(const J *t, const char *outside, bool zen) {
    const J *list = json_get(t, "entries");
    int at = (int)CLAMP(json_num(t, "index", 1), 1, 1e6);
    const J *e = NULL;
    // The page it shows, or the one before it while that is still empty.
    for (const J *k = list ? list->first : NULL; k && at > 0; k = k->next, at--) if (!e || strcmp(json_str(k, "url"), "about:blank")) e = k;
    const char *url = e ? json_str(e, "url") : json_str(t, "userTypedValue"), *title = e ? json_str(e, "title") : "";
    char *real = real_url(url);
    g_free(real);
    if (!real || json_on(t, "zenIsEmpty")) return;
    char room[32], *key = NULL;
    const char *stg = json_str(json_get(t, "extData"), "extension:simple-tab-groups@drive4ik:groupId");
    if (*stg) {
        // Written as JSON: a text in quotes, or a number.
        char *bare = g_strdup(stg);
        g_strdelimit(bare, "\"", ' ');
        key = g_strdup_printf("stg %s", g_strstrip(bare));
        g_free(bare);
    }
    bool pinned = json_on(t, "pinned");
    // A pin of Zen belongs to its space; only what it calls essential shows in all of them.
    if (zen && pinned) pinned = json_on(t, "zenEssential");
    int n = key ? group_no(key) : 0;
    g_free(key);
    const char *own = any_id(json_get(t, "groupId"), room);
    if (!n && *own) n = group_no(own);
    if (!n && *json_str(t, "zenWorkspace")) n = group_no(json_str(t, "zenWorkspace"));
    if (!n) n = group_no(outside);
    tab(pinned ? 0 : n, pinned, url, title);
}

static void fox_groups(const J *list) {
    char room[32];
    for (const J *g = list && list->kind == 'a' ? list->first : NULL; g; g = g->next) {
        // Spaces of Zen carry theirs by another name.
        const char *id = any_id(json_get(g, "id") ? json_get(g, "id") : json_get(g, "uuid"), room);
        if (*id) add_group(id, json_str(g, "name"));
    }
}

static void fox_window(const J *w, int number, bool zen) {
    char *outside = NULL;
    if (number > 1) { outside = g_strdup_printf("window %d", number); char *name = g_strdup_printf("Window %d", number); add_group(outside, name); g_free(name); }
    fox_groups(json_get(w, "spaces"));
    fox_groups(json_get(w, "groups"));
    for (const J *t = json_get(w, "tabs") ? json_get(w, "tabs")->first : NULL; t; t = t->next) fox_tab(t, outside, zen);
    g_free(outside);
}

// What an extension keeps with `storage.local`, which Firefox holds in IndexedDB.

static uint32_t le32(const uint8_t *b) { return b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24; }

#define MOST (128u << 20)
bool snappy(const uint8_t *b, gsize n, GByteArray *to);
bool snappy(const uint8_t *b, gsize n, GByteArray *to) {
    gsize i = 0, size = 0, base = to->len;
    for (int shift = 0;; shift += 7) { if (i >= n || shift > 28) return false; size |= (gsize)(b[i] & 127) << shift; if (!(b[i++] & 128)) break; }
    if (size > MOST - base) return false;
    g_byte_array_set_size(to, (guint)(base + size));
    uint8_t *o = to->data + base;
    gsize at = 0;
    while (i < n) {
        uint8_t tag = b[i++];
        gsize run = tag >> 2, back;
        if (!(tag & 3)) {
            if (run >= 60) { gsize more = run - 59; if (more > n - i) return false; run = 0; for (gsize k = 0; k < more; k++) run |= (gsize)b[i + k] << (8 * k); i += more; }
            run++;
            if (run > n - i || run > size - at) return false;
            memcpy(o + at, b + i, run);
            i += run; at += run;
            continue;
        }
        gsize need = (tag & 3) == 1 ? 1 : (tag & 3) == 2 ? 2 : 4;
        if (need > n - i) return false;
        if (need == 1) { back = (gsize)(tag >> 5) << 8 | b[i]; run = (run & 7) + 4; }
        else { back = need == 2 ? (gsize)b[i] | (gsize)b[i + 1] << 8 : le32(b + i); run++; }
        i += need;
        if (!back || back > at || run > size - at) return false;
        for (; run; run--, at++) o[at] = o[at - back];
    }
    return at == size;
}

// The same in pieces, as large values are kept in files of their own.
static bool snappy_file(const uint8_t *b, gsize n, GByteArray *to) {
    for (gsize i = 0; i < n;) {
        if (n - i < 4) return false;
        gsize size = le32(b + i) >> 8;
        uint8_t kind = b[i];
        i += 4;
        if (size > n - i) return false;
        if (kind == 0) { if (size < 4 || !snappy(b + i + 4, size - 4, to)) return false; }
        else if (kind == 1) { if (size < 4 || to->len + size > MOST) return false; g_byte_array_append(to, b + i + 4, (guint)size - 4); }
        else if (kind < 0x80) return false;
        i += size;
    }
    return true;
}

// Firefox's structured clone: words of eight bytes, a tag in the upper half and a value in the lower.
typedef struct { const uint8_t *b; gsize n, at; Pool *pool; GStringChunk *texts; } Clone;

static bool word(Clone *c, uint32_t *tag, uint32_t *value) {
    if (c->n - c->at < 8) return false;
    *value = le32(c->b + c->at); *tag = le32(c->b + c->at + 4);
    c->at += 8;
    return true;
}
static const char *clone_text(Clone *c, uint32_t value) {
    gsize len = value & 0x7fffffff;
    bool narrow = value >> 31;
    gsize bytes = narrow ? len : len * 2;
    if (bytes > c->n - c->at || (bytes + 7) / 8 * 8 > c->n - c->at) return NULL;
    char *s;
    if (narrow) s = g_convert((const char *)c->b + c->at, (gssize)len, "UTF-8", "ISO-8859-1", NULL, NULL, NULL);
    else s = g_convert_with_fallback((const char *)c->b + c->at, (gssize)bytes, "UTF-8", "UTF-16LE", "?", NULL, NULL, NULL);
    c->at += (bytes + 7) / 8 * 8;
    const char *kept = g_string_chunk_insert(c->texts, s ? s : "");
    g_free(s);
    return kept;
}
static J *clone_value(Clone *c, uint32_t tag, uint32_t value, int deep) {
    J *j = json_new(c->pool, '0');
    if (!j || deep > 100) return NULL;
    if (tag < 0xFFF00000) { uint64_t bits = (uint64_t)tag << 32 | value; j->kind = 'n'; memcpy(&j->n, &bits, 8); return j; }
    switch (tag & 0xFFFF) {
    case 0: case 1: return j;
    case 2: j->kind = 'b'; j->on = value != 0; return j;
    case 3: j->kind = 'n'; j->n = (int32_t)value; return j;
    case 4: case 11: j->kind = 's'; j->s = clone_text(c, value); return j->s ? j : NULL;
    case 5: c->at += 8; return c->at <= c->n ? j : NULL;
    case 13: return j; // one that was seen before
    case 7: case 8: {
        j->kind = (tag & 0xFFFF) == 7 ? 'a' : 'o';
        J **last = &j->first;
        uint32_t t, v;
        while (word(c, &t, &v)) {
            if (t == 0xFFFF0013) return j;
            const char *key = "";
            if (t == 0xFFFF0004) { key = clone_text(c, v); if (!key) return NULL; } else if (t != 0xFFFF0003) return NULL;
            if (!word(c, &t, &v)) return NULL;
            J *one = clone_value(c, t, v, deep + 1);
            if (!one) return NULL;
            one->key = key;
            *last = one;
            last = &one->next;
        }
        return NULL;
    }
    default: return NULL;
    }
}

static bool stg_storage(const char *profile) {
    char *prefs = g_build_filename(profile, "prefs.js", NULL), *text = file_read(prefs, 32 << 20, &(gsize){ 0 }), *uuid = NULL;
    g_free(prefs);
    char *at = text ? strstr(text, "simple-tab-groups@drive4ik\\\":\\\"") : NULL;
    if (at) { at += strlen("simple-tab-groups@drive4ik\\\":\\\""); uuid = g_strndup(at, 36); }
    g_free(text);
    if (!uuid || strlen(uuid) != 36 || strspn(uuid, "0123456789abcdef-") != 36) { g_free(uuid); return false; }
    char *folder = g_strdup_printf("%s/storage/default/moz-extension+++%s^userContextId=4294967295/idb", profile, uuid);
    char *file = g_build_filename(folder, "3647222921wleabcEoxlt-eengsairo.sqlite", NULL);
    sqlite3 *d = db_borrow(file);
    sqlite3_stmt *s = NULL;
    bool found = false;
    // A key is a text whose letters are one further on in the alphabet: "groups".
    if (d && sqlite3_prepare_v2(d, "SELECT data, file_ids FROM object_data WHERE key = x'30687370767174'", -1, &s, NULL) == SQLITE_OK && sqlite3_step(s) == SQLITE_ROW) {
        GByteArray *raw = g_byte_array_new();
        bool ok = false;
        if (sqlite3_column_type(s, 0) == SQLITE_INTEGER) {
            const char *ids = (const char *)sqlite3_column_text(s, 1);
            guint which = (guint)(sqlite3_column_int64(s, 0) & 0xFFFFFFFF);
            char **list = g_strsplit(ids ? ids : "", " ", 64);
            // A dot before the number marks a value of this kind.
            const char *id = which < g_strv_length(list) ? list[which] + (*list[which] == '.') : "";
            if (*id && strspn(id, "0123456789") == strlen(id)) {
                char *big = g_strdup_printf("%s/3647222921wleabcEoxlt-eengsairo.files/%s", folder, id);
                gsize n = 0;
                char *b = file_read(big, MOST, &n);
                ok = b && snappy_file((uint8_t *)b, n, raw);
                g_free(b); g_free(big);
            }
            g_strfreev(list);
        } else ok = snappy(sqlite3_column_blob(s, 0), (gsize)sqlite3_column_bytes(s, 0), raw);
        Clone c = { raw->data, raw->len, 0, pool_new(), g_string_chunk_new(4096) };
        uint32_t tag, value;
        if (ok && word(&c, &tag, &value)) {
            if (tag == 0xFFF10000) ok = word(&c, &tag, &value);
            J *list = ok ? clone_value(&c, tag, value, 0) : NULL;
            found = stg_groups(list, false);
        }
        pool_free(c.pool);
        g_string_chunk_free(c.texts);
        g_byte_array_unref(raw);
    }
    sqlite3_finalize(s);
    sqlite3_close(d);
    g_free(file); g_free(folder); g_free(uuid);
    return found;
}

static gint64 changed(const char *path) { GStatBuf st; return g_stat(path, &st) ? -1 : (gint64)st.st_mtime; }

static void fox_tabs(const char *profile) {
    // The first is written at the end of a run, the second all through it, and the third holds the
    // tabs of all windows in newer versions of Zen.
    static const char *files[] = { "sessionstore.jsonlz4", "sessionstore-backups/recovery.jsonlz4", "sessionstore-backups/recovery.baklz4", "sessionstore-backups/previous.jsonlz4" };
    char *zen = g_build_filename(profile, "zen-sessions.jsonlz4", NULL), *text = NULL;
    Pool *pool = pool_new();
    stg_storage(profile);
    J *own = g_file_test(zen, G_FILE_TEST_IS_REGULAR) ? json_file(pool, zen, &text) : NULL;
    if (own && json_get(own, "tabs") && json_get(own, "tabs")->first) fox_window(own, 1, true);
    else {
        char *best = NULL;
        gint64 when = -1;
        for (int i = 0; i < 4; i++) {
            char *f = g_build_filename(profile, files[i], NULL);
            // The last one is of the run before, and only counts when there is no other.
            if (changed(f) > when && !(i == 3 && best)) { when = changed(f); g_free(best); best = g_steal_pointer(&f); }
            g_free(f);
        }
        g_free(text);
        text = NULL;
        J *all = best ? json_file(pool, best, &text) : NULL;
        // Older versions of Zen name their spaces among the bookmarks.
        char *places = g_build_filename(profile, "places.sqlite", NULL);
        sqlite3 *d = all && (strstr(profile, "zen")) ? db_borrow(places) : NULL;
        sqlite3_stmt *s = NULL;
        bool is_zen = false;
        if (d && sqlite3_prepare_v2(d, "SELECT uuid, name FROM zen_workspaces LIMIT 500", -1, &s, NULL) == SQLITE_OK)
            while (sqlite3_step(s) == SQLITE_ROW) if (sqlite3_column_text(s, 0)) { add_group((const char *)sqlite3_column_text(s, 0), (const char *)sqlite3_column_text(s, 1)); is_zen = true; }
        sqlite3_finalize(s);
        sqlite3_close(d);
        g_free(places);
        int n = 0;
        for (const J *w = json_get(all, "windows") ? json_get(all, "windows")->first : NULL; w; w = w->next) if (!json_on(w, "isPrivate") && !json_on(w, "isPopup")) fox_window(w, ++n, is_zen);
        // Groups that were put away with all their tabs.
        for (const J *g = json_get(all, "savedGroups") ? json_get(all, "savedGroups")->first : NULL; g; g = g->next) {
            add_group(json_str(g, "id"), json_str(g, "name"));
            for (const J *t = json_get(g, "tabs") ? json_get(g, "tabs")->first : NULL; t; t = t->next) fox_tab(json_get(t, "state") ? json_get(t, "state") : t, json_str(g, "id"), false);
        }
        g_free(best);
    }
    pool_free(pool);
    g_free(text); g_free(zen);
}

// What Firefox Sync has brought to this computer of the tabs on the reader's other devices. Mozilla
// lets only its own programs into that service, but Firefox keeps a copy in the profile.
static void fox_devices(const char *profile) {
    char *file = g_build_filename(profile, "synced-tabs.db", NULL);
    sqlite3 *d = db_borrow(file);
    sqlite3_stmt *s = NULL;
    if (d && sqlite3_prepare_v2(d, "SELECT record, guid FROM tabs WHERE length(record) < 16000000 ORDER BY last_modified DESC LIMIT 40", -1, &s, NULL) == SQLITE_OK)
        while (sqlite3_step(s) == SQLITE_ROW) {
            const char *guid = (const char *)sqlite3_column_text(s, 1);
            char *text = g_strdup((const char *)sqlite3_column_text(s, 0));
            if (!text) continue;
            Pool *pool = pool_new();
            J *all = json_read(pool, text, strlen(text));
            const char *name = json_str(all, "clientName");
            char *id = g_strdup_printf("device %s", guid ? guid : "");
            add_group(id, name && *name ? name : "Another device");
            const J *tabs = json_get(all, "tabs");
            for (const J *t = tabs ? tabs->first : NULL; t; t = t->next) {
                const J *urls = json_get(t, "urlHistory");
                // The first address is the one that is open.
                char *u = urls && urls->first && urls->first->kind == 's' ? real_url(urls->first->s) : NULL;
                if (u) tab(group_no(id), false, u, json_str(t, "title"));
                g_free(u);
            }
            g_free(id);
            g_free(text);
            pool_free(pool);
        }
    sqlite3_finalize(s);
    sqlite3_close(d);
    g_free(file);
}

// Chromium writes down each change to its windows as a short record; playing them through gives what
// is open. Numbers of the records from components/sessions/core/session_service_commands.cc, and
// Vivaldi's own from the same file in its source.
typedef struct { char *url, *title; } Page;
typedef struct { int id, window, index, front; bool pinned; char *group, *more; GHashTable *pages; } Tab;
typedef struct { int id, kind, order; } Window;
typedef struct { const uint8_t *b; gsize n, at; } Pickle;

static void free_page(gpointer p) { Page *x = p; g_free(x->url); g_free(x->title); g_free(x); }
static void free_tab(gpointer p) { Tab *t = p; g_free(t->group); g_free(t->more); g_hash_table_unref(t->pages); g_free(t); }

static bool take(Pickle *p, int *v) { if (p->n - p->at < 4) return false; *v = (int)le32(p->b + p->at); p->at += 4; return true; }
static char *take_text(Pickle *p, bool wide) {
    int len;
    if (!take(p, &len) || len < 0) return NULL;
    gsize bytes = (gsize)len * (wide ? 2 : 1);
    if (bytes > p->n - p->at) return NULL;
    char *s = wide ? g_convert_with_fallback((const char *)p->b + p->at, (gssize)bytes, "UTF-8", "UTF-16LE", "?", NULL, NULL, NULL) : g_strndup((const char *)p->b + p->at, bytes);
    p->at = MIN(p->n, p->at + (bytes + 3) / 4 * 4);
    return s ? s : g_strdup("");
}
static Tab *tab_of(GHashTable *tabs, int id) {
    Tab *t = g_hash_table_lookup(tabs, GINT_TO_POINTER(id));
    if (!t && g_hash_table_size(tabs) < 100000) {
        t = g_new0(Tab, 1);
        t->id = id; t->front = -1;
        t->pages = g_hash_table_new_full(NULL, NULL, NULL, free_page);
        g_hash_table_insert(tabs, GINT_TO_POINTER(id), t);
    }
    return t;
}
static Window *window_of(GHashTable *windows, int id) {
    Window *w = g_hash_table_lookup(windows, GINT_TO_POINTER(id));
    if (!w) { w = g_new0(Window, 1); w->id = id; w->order = (int)g_hash_table_size(windows); g_hash_table_insert(windows, GINT_TO_POINTER(id), w); }
    return w;
}
static int by_window(gconstpointer a, gconstpointer b, gpointer windows) {
    const Tab *x = *(Tab *const *)a, *y = *(Tab *const *)b;
    const Window *v = g_hash_table_lookup(windows, GINT_TO_POINTER(x->window)), *w = g_hash_table_lookup(windows, GINT_TO_POINTER(y->window));
    int d = (v ? v->order : 1 << 30) - (w ? w->order : 1 << 30);
    return d ? d : x->index != y->index ? (x->index < y->index ? -1 : 1) : x->id < y->id ? -1 : x->id > y->id;
}

static void play(int id, const uint8_t *b, gsize n, bool vivaldi, GHashTable *tabs, GHashTable *windows) {
    int a = n >= 4 ? (int)le32(b) : 0, v = n >= 8 ? (int)le32(b + 4) : 0;
    Tab *t;
    Pickle p = { b, n, 4 };
    int group = vivaldi ? 27 : 25, named = vivaldi ? 29 : 27, pruned = vivaldi ? 26 : 24;
    if (n < 5) return;
    if (id == 0 && n >= 8) { window_of(windows, a); if ((t = tab_of(tabs, v))) t->window = a; }
    else if (id == 2 && n >= 8) { if ((t = tab_of(tabs, a))) t->index = v; }
    else if (id == 6) {
        int tab, index;
        if (!take(&p, &tab) || !take(&p, &index)) return;
        char *url = take_text(&p, false), *title = url ? take_text(&p, true) : NULL;
        if (!url || !(t = tab_of(tabs, tab))) { g_free(url); g_free(title); return; }
        Page *x = g_new0(Page, 1);
        x->url = url; x->title = title;
        g_hash_table_insert(t->pages, GINT_TO_POINTER(index), x);
    } else if (id == 7 && n >= 8) { if ((t = tab_of(tabs, a))) t->front = v; }
    else if (id == 9 && n >= 8) window_of(windows, a)->kind = v;
    else if (id == 12) { if ((t = tab_of(tabs, a))) t->pinned = b[4] != 0; }
    else if (id == 16) g_hash_table_remove(tabs, GINT_TO_POINTER(a));
    else if (id == 17) {
        GHashTableIter i;
        g_hash_table_iter_init(&i, tabs);
        while (g_hash_table_iter_next(&i, NULL, (gpointer *)&t)) if (t->window == a) g_hash_table_iter_remove(&i);
        g_hash_table_remove(windows, GINT_TO_POINTER(a));
    } else if ((id == 5 || id == 11 || id == pruned) && n >= 8 && (t = tab_of(tabs, a))) {
        // Steps of a tab's history that fell off: from one on, the first few, or some in between.
        int from = id == 11 ? 0 : v, count = id == 5 ? G_MAXINT : id == 11 ? v : n >= 12 ? (int)le32(b + 8) : 0;
        if (from < 0 || count <= 0) return;
        GHashTable *left = g_hash_table_new_full(NULL, NULL, NULL, free_page);
        GHashTableIter i;
        gpointer key, page;
        g_hash_table_iter_init(&i, t->pages);
        while (g_hash_table_iter_next(&i, &key, &page)) {
            int k = GPOINTER_TO_INT(key);
            if (k >= from && k - from < count) continue;
            g_hash_table_iter_steal(&i);
            g_hash_table_insert(left, GINT_TO_POINTER(k < from ? k : k - count), page);
        }
        g_hash_table_unref(t->pages);
        t->pages = left;
        if (id != 5 && t->front >= from) t->front = t->front - from < count ? from - 1 : t->front - count;
    } else if (id == group && n >= 25) {
        if (!(t = tab_of(tabs, a))) return;
        g_clear_pointer(&t->group, g_free);
        if (b[24]) t->group = g_strdup_printf("%08x%08x%08x%08x", le32(b + 12), le32(b + 8), le32(b + 20), le32(b + 16));
    } else if (id == named && n >= 24) {
        char *key = g_strdup_printf("%08x%08x%08x%08x", le32(b + 8), le32(b + 4), le32(b + 16), le32(b + 12));
        p.at = 20;
        char *name = take_text(&p, true);
        Group *g = add_group(key, name);
        if (name && *name) { g_free(g->name); g->name = g_strdup(name); }
        g_free(name); g_free(key);
    } else if (vivaldi && id == 21) {
        int tab;
        if (!take(&p, &tab)) return;
        char *more = take_text(&p, false);
        if ((t = tab_of(tabs, tab))) { g_free(t->more); t->more = more; } else g_free(more);
    }
}

static bool chrome_session(const char *file, const Place *place, Keys **keys) {
    gsize n = 0;
    uint8_t *b = (uint8_t *)file_read(file, 256 << 20, &n);
    bool vivaldi = !g_strcmp0(place->app, "vivaldi"), some = false;
    if (!b || n < 8 || memcmp(b, "SNSS", 4)) { g_free(b); return false; }
    uint32_t version = le32(b + 4);
    if (version != 1 && version != 3 && version != 5) { g_free(b); return false; }
    if (version == 5 && !*keys) { *keys = g_new0(Keys, 1); keys_get(place, *keys); }
    GHashTable *tabs = g_hash_table_new_full(NULL, NULL, NULL, free_tab), *windows = g_hash_table_new_full(NULL, NULL, NULL, g_free);
    g_ptr_array_set_size(groups, 0);
    for (gsize i = 8; n - i >= 4;) {
        gsize size = version == 5 ? le32(b + i) : b[i] | (gsize)b[i + 1] << 8;
        i += version == 5 ? 4 : 2;
        // What was being written when the browser stopped is cut short.
        if (!size || size > n - i) break;
        if (version == 5) {
            gsize len = 0;
            char *open = keys_open(*keys, b + i, size, &len);
            if (!open) break;
            if (len) play((uint8_t)*open, (uint8_t *)open + 1, len - 1, vivaldi, tabs, windows);
            OPENSSL_cleanse(open, len);
            g_free(open);
        } else play(b[i], b + i + 1, size - 1, vivaldi, tabs, windows);
        i += size;
    }
    if (vivaldi) {
        char *prefs = g_build_filename(place->path, "Preferences", NULL), *text = NULL, room[32];
        Pool *pool = pool_new();
        J *list = json_get(json_get(json_get(json_file(pool, prefs, &text), "vivaldi"), "workspaces"), "list");
        for (const J *w = list && list->kind == 'a' ? list->first : NULL; w; w = w->next) {
            char *key = g_strdup_printf("space %s", any_id(json_get(w, "id"), room));
            add_group(key, json_str(w, "name"));
            g_free(key);
        }
        pool_free(pool);
        g_free(text); g_free(prefs);
    }
    GPtrArray *order = g_hash_table_get_values_as_ptr_array(tabs);
    g_ptr_array_sort_with_data(order, by_window, windows);
    int window = 0, number = 0;
    char *outside = NULL;
    for (guint i = 0; i < order->len; i++) {
        Tab *t = order->pdata[i];
        Window *w = g_hash_table_lookup(windows, GINT_TO_POINTER(t->window));
        if (!w || w->kind != 0) continue;
        Page *x = g_hash_table_lookup(t->pages, GINT_TO_POINTER(t->front));
        for (int k = t->front; !x && k >= 0 && k > t->front - 200; k--) x = g_hash_table_lookup(t->pages, GINT_TO_POINTER(k));
        if (!x) { GHashTableIter k; g_hash_table_iter_init(&k, t->pages); if (!g_hash_table_iter_next(&k, NULL, (gpointer *)&x)) continue; }
        if (t->window != window) {
            window = t->window;
            g_clear_pointer(&outside, g_free);
            if (++number > 1) { outside = g_strdup_printf("window %d", number); char *name = g_strdup_printf("Window %d", number); add_group(outside, name); g_free(name); }
        }
        char *u = real_url(x->url);
        if (!u) continue;
        g_free(u);
        some = true;
        int g = group_no(t->group);
        if (!g && t->more) {
            char room[32], *more = g_strdup(t->more);
            Pool *pool = pool_new();
            J *own = json_read(pool, more, strlen(more));
            char *key = g_strdup_printf("space %s", any_id(json_get(own, "workspaceId"), room));
            g = group_no(key);
            g_free(key); g_free(more);
            pool_free(pool);
        }
        if (!g) g = group_no(outside);
        tab(t->pinned ? 0 : g, t->pinned, x->url, x->title);
    }
    g_free(outside);
    g_ptr_array_unref(order);
    g_hash_table_unref(tabs); g_hash_table_unref(windows);
    g_free(b);
    return some;
}

static int newest_first(gconstpointer a, gconstpointer b) { return g_strcmp0(*(char *const *)b, *(char *const *)a); }

static void chrome_tabs(const Place *p) {
    char *folder = g_build_filename(p->path, "Sessions", NULL);
    GPtrArray *files = g_ptr_array_new_with_free_func(g_free);
    GDir *d = g_dir_open(folder, 0, NULL);
    // Their names end in the time they were begun, all with as many digits.
    for (const char *e; d && files->len < 50 && (e = g_dir_read_name(d));) if (g_str_has_prefix(e, "Session_")) g_ptr_array_add(files, g_build_filename(folder, e, NULL));
    if (d) g_dir_close(d);
    g_ptr_array_sort(files, newest_first);
    g_ptr_array_add(files, g_build_filename(p->path, "Current Session", NULL));
    g_ptr_array_add(files, g_build_filename(p->path, "Last Session", NULL));
    Keys *keys = NULL;
    for (guint i = 0; i < files->len; i++) if (chrome_session(files->pdata[i], p, &keys)) break;
    if (keys) { OPENSSL_cleanse(keys, sizeof *keys); g_free(keys); }
    g_ptr_array_unref(files);
    g_free(folder);
}

// History, zoom, search engines, extensions

static void visits(sqlite3 *d, const char *sql) {
    sqlite3_stmt *s = NULL;
    if (sqlite3_prepare_v2(d, sql, -1, &s, NULL) == SQLITE_OK) while (sqlite3_step(s) == SQLITE_ROW) {
        const char *url = (const char *)sqlite3_column_text(s, 2);
        if (!url || !(g_str_has_prefix(url, "https://") || g_str_has_prefix(url, "http://")) || strlen(url) >= 2000) continue;
        fprintf(out, "visit\t%lld\t%lld\t", MAX(sqlite3_column_int64(s, 0), 0), MAX(sqlite3_column_int64(s, 1), 1));
        field(url, 2000);
        fputc('\t', out);
        field((const char *)sqlite3_column_text(s, 3), 600);
        fputc('\n', out);
    }
    sqlite3_finalize(s);
}

static void zoom(const char *host, double k) {
    char part[16];
    if (!host || !*host || !(k >= 0.3 && k <= 5) || fabs(k - 1) < 0.02) return;
    g_snprintf(part, sizeof part, "%.0f", k * 100);
    row("zoom", host, part, NULL);
}

// `{searchTerms}` is where the words go, for Firefox and Chromium alike; `%s` is where they go here.
static void engine(const char *name, const char *key, const char *url) {
    if (!url || !g_str_has_prefix(url, "http") || strlen(url) > 900) return;
    GString *u = g_string_new(url);
    g_string_replace(u, "{searchTerms}", "%s", 0);
    if (strstr(u->str, "%s")) { while (*key == '@' || *key == ':') key++; row("engine", name, u->str, key); }
    g_string_free(u, TRUE);
}

static void fox_engines(const char *profile, sqlite3 *places) {
    char *file = g_build_filename(profile, "search.json.mozlz4", NULL), *text = NULL;
    Pool *pool = pool_new();
    J *list = json_get(json_file(pool, file, &text), "engines");
    for (const J *e = list ? list->first : NULL; e; e = e->next) {
        // Those that came with the browser are here already, or nobody asked for them.
        if (json_on(e, "_isAppProvided") || json_on(e, "_isConfigEngine") || !json_get(e, "_urls") || strstr(json_str(e, "_loadPath"), "[distribution]")) continue;
        for (const J *u = json_get(e, "_urls")->first; u; u = u->next) {
            if (*json_str(u, "type") && strcmp(json_str(u, "type"), "text/html")) continue;
            GString *t = g_string_new(json_str(u, "template"));
            for (const J *q = json_get(u, "params") ? json_get(u, "params")->first : NULL; q && t->len < 1000; q = q->next)
                g_string_append_printf(t, "%c%s=%s", strchr(t->str, '?') ? '&' : '?', json_str(q, "name"), json_str(q, "value"));
            const J *alias = json_get(e, "_definedAliases");
            const char *key = json_str(json_get(e, "_metaData"), "alias");
            if (!*key && alias && alias->first && alias->first->kind == 's') key = alias->first->s;
            engine(json_str(e, "_name"), key, t->str);
            g_string_free(t, TRUE);
            break;
        }
    }
    pool_free(pool);
    g_free(text); g_free(file);
    // Bookmarks with a keyword and a gap for words are search engines by another name.
    sqlite3_stmt *s = NULL;
    if (places && sqlite3_prepare_v2(places, "SELECT p.title, k.keyword, p.url FROM moz_keywords k JOIN moz_places p ON p.id = k.place_id WHERE p.url LIKE '%\\%s%' ESCAPE '\\' LIMIT 200", -1, &s, NULL) == SQLITE_OK)
        while (sqlite3_step(s) == SQLITE_ROW) { const char *t = (const char *)sqlite3_column_text(s, 0), *k = (const char *)sqlite3_column_text(s, 1); engine(t && *t ? t : k, k ? k : "", (const char *)sqlite3_column_text(s, 2)); }
    sqlite3_finalize(s);
}

static void fox_addons(const char *profile) {
    char *file = g_build_filename(profile, "extensions.json", NULL), *text = NULL;
    Pool *pool = pool_new();
    J *list = json_get(json_file(pool, file, &text), "addons");
    for (const J *a = list ? list->first : NULL; a; a = a->next)
        if (!strcmp(json_str(a, "type"), "extension") && !strcmp(json_str(a, "location"), "app-profile") && json_on(a, "active"))
            row("addon", "firefox", json_str(a, "id"), json_str(json_get(a, "defaultLocale"), "name"));
    pool_free(pool);
    g_free(text); g_free(file);
}

static void fox_zoom(const char *profile) {
    char *file = g_build_filename(profile, "content-prefs.sqlite", NULL);
    sqlite3 *d = db_borrow(file);
    sqlite3_stmt *s = NULL;
    if (d && sqlite3_prepare_v2(d, "SELECT g.name, p.value FROM prefs p JOIN groups g ON g.id = p.groupID JOIN settings t ON t.id = p.settingID WHERE t.name = 'browser.content.full-zoom' LIMIT 1000", -1, &s, NULL) == SQLITE_OK)
        while (sqlite3_step(s) == SQLITE_ROW) zoom((const char *)sqlite3_column_text(s, 0), sqlite3_column_double(s, 1));
    sqlite3_finalize(s);
    sqlite3_close(d);
    g_free(file);
}

static void chrome_engines(const char *profile) {
    char *file = g_build_filename(profile, "Web Data", NULL);
    sqlite3 *d = db_borrow(file);
    sqlite3_stmt *s = NULL;
    // Every search box ever used is in there. Those the reader wants are the active ones they made.
    const char *sql = d && db_has(d, "keywords", "is_active") ? "SELECT short_name, keyword, url FROM keywords WHERE prepopulate_id = 0 AND is_active = 1 LIMIT 200"
        : "SELECT short_name, keyword, url FROM keywords WHERE prepopulate_id = 0 AND safe_for_autoreplace = 0 LIMIT 200";
    if (d && sqlite3_prepare_v2(d, sql, -1, &s, NULL) == SQLITE_OK) while (sqlite3_step(s) == SQLITE_ROW) {
        const char *key = (const char *)sqlite3_column_text(s, 1);
        engine((const char *)sqlite3_column_text(s, 0), key ? key : "", (const char *)sqlite3_column_text(s, 2));
    }
    sqlite3_finalize(s);
    sqlite3_close(d);
    g_free(file);
}

// The name in a manifest, which may stand in a list of words beside it.
static char *manifest_name(const char *folder) {
    char *file = g_build_filename(folder, "manifest.json", NULL), *text = NULL, *words = NULL, *name = NULL;
    Pool *pool = pool_new();
    J *m = json_file(pool, file, &text);
    const char *n = json_str(m, "name");
    // Themes and apps are not extensions.
    if (m && !json_get(m, "theme") && !json_get(m, "app")) {
        if (g_str_has_prefix(n, "__MSG_") && strlen(n) > 8) {
            char *key = g_strndup(n + 6, strlen(n) - 8), *place = g_path_get_basename(json_str(m, "default_locale"));
            char *list = g_build_filename(folder, "_locales", place, "messages.json", NULL);
            for (J *j = json_file(pool, list, &words); j; j = NULL) for (J *k = j->first; k; k = k->next) if (k->key && !g_ascii_strcasecmp(k->key, key)) name = g_strdup(json_str(k, "message"));
            g_free(key); g_free(place); g_free(list);
        } else name = g_strdup(n);
    }
    pool_free(pool);
    g_free(text); g_free(words); g_free(file);
    return name;
}

static void chrome_addons(const char *profile) {
    // These come with every Chrome.
    static const char *own[] = { "nmmhkkegccagdldgiimedpiccmgmieda", "ghbmnnjooekpmoecnnnilnnbdlolhkhi", "mhjfbmdgcfjbbpaeojofohoefgiehjai", "pkedcjkdefgpdelpbcmbmeomcjbeemfm" };
    char *all = g_build_filename(profile, "Extensions", NULL);
    GDir *d = g_dir_open(all, 0, NULL);
    int count = 0;
    for (const char *id; d && count < 300 && (id = g_dir_read_name(d));) {
        if (strlen(id) != 32 || strspn(id, "abcdefghijklmnop") != 32) continue;
        bool known = false;
        for (guint i = 0; i < G_N_ELEMENTS(own); i++) if (!strcmp(own[i], id)) known = true;
        if (known) continue;
        char *versions = g_build_filename(all, id, NULL), *name = NULL;
        GDir *v = g_dir_open(versions, 0, NULL);
        for (const char *e; v && !name && (e = g_dir_read_name(v));) { char *one = g_build_filename(versions, e, NULL); name = manifest_name(one); g_free(one); }
        if (v) g_dir_close(v);
        if (name) { row("addon", "chrome", id, name); count++; }
        g_free(name); g_free(versions);
    }
    if (d) g_dir_close(d);
    g_free(all);
}

static void chrome_zoom(const char *profile) {
    char *file = g_build_filename(profile, "Preferences", NULL), *text = NULL;
    Pool *pool = pool_new();
    J *levels = json_get(json_get(json_file(pool, file, &text), "partition"), "per_host_zoom_levels");
    int count = 0;
    for (const J *part = levels && levels->kind == 'o' ? levels->first : NULL; part; part = part->next)
        for (const J *h = part->kind == 'o' ? part->first : NULL; h && count < 1000; h = h->next, count++) zoom(h->key, pow(1.2, h->kind == 'n' ? h->n : json_num(h, "zoom_level", 0)));
    pool_free(pool);
    g_free(text); g_free(file);
}

#define LATEST "4000"

static void bring_place(const Place *p, const char *what) {
    if (p->kind == 'f') {
        char *file = g_build_filename(p->path, "places.sqlite", NULL);
        sqlite3 *d = strpbrk(what, "bhe") ? db_borrow(file) : NULL;
        if (d && strchr(what, 'b')) places_marks(d);
        if (d && strchr(what, 'h')) visits(d, "SELECT last_visit_date / 1000000, visit_count, url, title FROM moz_places WHERE last_visit_date > 0 AND hidden = 0 ORDER BY 1 DESC LIMIT " LATEST);
        if (strchr(what, 'e')) fox_engines(p->path, d);
        sqlite3_close(d);
        g_free(file);
        if (strchr(what, 't')) fox_tabs(p->path);
        if (strchr(what, 'd')) fox_devices(p->path);
        if (strchr(what, 'x')) fox_addons(p->path);
        if (strchr(what, 'z')) fox_zoom(p->path);
        return;
    }
    if (strchr(what, 'b')) {
        char *file = g_build_filename(p->path, "Bookmarks", NULL), *text = NULL;
        Pool *pool = pool_new();
        J *roots = json_get(json_file(pool, file, &text), "roots");
        // Vivaldi keeps what was thrown away beside the rest.
        for (const J *r = roots && roots->kind == 'o' ? roots->first : NULL; r; r = r->next) if (strcmp(r->key, "trash")) chrome_marks(r, "", 0);
        pool_free(pool);
        g_free(text); g_free(file);
    }
    if (strchr(what, 'h')) {
        char *file = g_build_filename(p->path, "History", NULL);
        sqlite3 *d = db_borrow(file);
        // Chromium counts from the year 1601.
        if (d) visits(d, "SELECT last_visit_time / 1000000 - 11644473600, visit_count, url, title FROM urls WHERE last_visit_time > 0 AND hidden = 0 ORDER BY 1 DESC LIMIT " LATEST);
        sqlite3_close(d);
        g_free(file);
    }
    if (strchr(what, 't')) chrome_tabs(p);
    if (strchr(what, 'e')) chrome_engines(p->path);
    if (strchr(what, 'x')) chrome_addons(p->path);
    if (strchr(what, 'z')) chrome_zoom(p->path);
}

// What a file is, by its beginning: "marks", "groups" for Simple Tab Groups, "passwords", or NULL.
static const char *file_kind(const char *path) {
    FILE *f = fopen(path, "r");
    char head[4096] = "";
    gsize n = f ? fread(head, 1, sizeof head - 1, f) : 0;
    if (f) fclose(f);
    head[n] = 0;
    if (g_str_has_prefix(head, "mozLz40") || strstr(head, "NETSCAPE-Bookmark") || strstr(head, "\"placesRoot\"") || (strstr(head, "\"roots\"") && strstr(head, "\"checksum\""))) return "marks";
    if (strchr("{\xef", *head) && *head && (strstr(head, "\"groups\"") || strstr(path, "STG-backup") || strstr(path, "simple-tab-groups"))) return "groups";
    if (g_str_has_suffix(path, ".csv")) {
        char *first = g_ascii_strdown(head, (gssize)strcspn(head, "\r\n"));
        bool yes = strstr(first, "password") && strchr(first, ',');
        OPENSSL_cleanse(head, sizeof head);
        g_free(first);
        return yes ? "passwords" : NULL;
    }
    return NULL;
}

static void bring_file(const char *path) {
    char *text = NULL;
    const char *kind = file_kind(path);
    if (!kind || !strcmp(kind, "passwords")) return;
    gsize n = 0;
    Pool *pool = pool_new();
    if (!strcmp(kind, "marks") && (text = file_read(path, 64 << 20, &n)) && strncmp(text, "mozLz40", 7) && *text != '{') html_marks(text);
    else {
        g_free(text);
        J *all = json_file(pool, path, &text);
        if (json_get(all, "roots")) { for (const J *r = json_get(all, "roots")->first; r; r = r->next) if (r->key && strcmp(r->key, "trash")) chrome_marks(r, "", 0); }
        else if (json_get(all, "groups")) {
            for (const J *t = json_get(all, "pinnedTabs") ? json_get(all, "pinnedTabs")->first : NULL; t; t = t->next) tab(0, true, json_str(t, "url"), json_str(t, "title"));
            stg_groups(json_get(all, "groups"), true);
        } else fox_marks(all, "", 0);
    }
    pool_free(pool);
    g_free(text);
}

static bool is_there(const char *folder, const char *name) {
    char *f = g_build_filename(folder, name, NULL);
    bool ok = g_file_test(f, G_FILE_TEST_EXISTS);
    g_free(f);
    return ok;
}

static void look_in(const char *folder, int deep, int *left) {
    GDir *d = g_dir_open(folder, 0, NULL);
    for (const char *e; d && *left > 0 && (e = g_dir_read_name(d));) {
        char *f = g_build_filename(folder, e, NULL);
        if (deep && g_str_has_prefix(e, "STG-backups") && g_file_test(f, G_FILE_TEST_IS_DIR)) look_in(f, deep - 1, left);
        const char *kind = g_str_has_suffix(e, ".html") || g_str_has_suffix(e, ".json") || g_str_has_suffix(e, ".jsonlz4") || g_str_has_suffix(e, ".csv") ? file_kind(f) : NULL;
        if (kind) { (*left)--; row("file", kind, f, NULL); }
        g_free(f);
    }
    if (d) g_dir_close(d);
}

static void find(const char *home, const char *config) {
    GPtrArray *all = places_find(home, config);
    for (guint i = 0; i < all->len; i++) {
        Place *p = all->pdata[i];
        GString *has = g_string_new(NULL);
        if (p->kind == 'f') {
            g_string_append(has, "bh");
            if (is_there(p->path, "sessionstore.jsonlz4") || is_there(p->path, "sessionstore-backups") || is_there(p->path, "zen-sessions.jsonlz4")) g_string_append_c(has, 't');
            if (is_there(p->path, "synced-tabs.db")) g_string_append_c(has, 'd');
            g_string_append(has, "exz");
            if (is_there(p->path, "logins.json") && is_there(p->path, "key4.db")) g_string_append_c(has, 'p');
            if (is_there(p->path, "cookies.sqlite")) g_string_append_c(has, 'c');
        } else {
            if (is_there(p->path, "Bookmarks")) g_string_append_c(has, 'b');
            if (is_there(p->path, "History")) g_string_append_c(has, 'h');
            if (is_there(p->path, "Sessions") || is_there(p->path, "Current Session")) g_string_append_c(has, 't');
            if (is_there(p->path, "Web Data")) g_string_append_c(has, 'e');
            if (is_there(p->path, "Extensions")) g_string_append_c(has, 'x');
            g_string_append_c(has, 'z');
            if (is_there(p->path, "Login Data")) g_string_append_c(has, 'p');
            if (is_there(p->path, "Cookies") || is_there(p->path, "Network/Cookies")) g_string_append_c(has, 'c');
        }
        fprintf(out, "place\t%c\t", p->kind);
        field(p->path, 4000); fputc('\t', out); field(p->browser, 60); fputc('\t', out); field(p->name, 60);
        fprintf(out, "\t%s\n", has->str);
        g_string_free(has, TRUE);
    }
    g_ptr_array_unref(all);
    int left = 12;
    const char *down = g_get_user_special_dir(G_USER_DIRECTORY_DOWNLOAD);
    if (down) look_in(down, 1, &left);
}

// The cookies in WebKit's own file, a line for each as webkit.c tells them: for the engine of ordinary pages, when it is new here.
static void jar(const char *file) {
    sqlite3 *d = db_borrow(file);
    sqlite3_stmt *s = NULL;
    if (d && sqlite3_prepare_v2(d, "SELECT host, path, name, value, expiry, isSecure, isHttpOnly, sameSite FROM moz_cookies", -1, &s, NULL) == SQLITE_OK) while (sqlite3_step(s) == SQLITE_ROW) {
        const char *t[4];
        bool good = true;
        for (int i = 0; i < 4; i++) { t[i] = (const char *)sqlite3_column_text(s, i); if (!t[i] || strpbrk(t[i], "\t\n\r")) good = false; }
        if (good) fprintf(out, "%s\t%s\t%s\t%s\t%lld\t%d\t%d\t%d\n", t[0], t[1], t[2], t[3], (long long)sqlite3_column_int64(s, 4), sqlite3_column_int(s, 5), sqlite3_column_int(s, 6), sqlite3_column_int(s, 7));
    }
    sqlite3_finalize(s);
    sqlite3_close(d);
}

int move_main(int argc, char **argv) {
    // argv: program, "move", what to do, HOME, CONFIG and the rest
    if (argc < 6) return 2;
    const char *to = argv[argc - 1];
    // Made anew, and readable by the owner alone.
    g_unlink(to);
    int fd = g_open(to, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    out = fd < 0 ? NULL : fdopen(fd, "w");
    if (!out) return 1;
    groups = g_ptr_array_new_with_free_func(free_group);
    if (!strcmp(argv[2], "find") && argc == 6) find(argv[3], argv[4]);
    else if (!strcmp(argv[2], "jar") && argc == 6) jar(argv[3]);
    else if (!strcmp(argv[2], "file") && argc == 6) bring_file(argv[4]);
    else if (!strcmp(argv[2], "bring") && argc == 8) {
        GPtrArray *all = places_find(argv[3], argv[4]);
        // `*` stands for every browser there is.
        for (guint i = 0; i < all->len; i++) {
            Place *p = all->pdata[i];
            if (strcmp(argv[5], "*") && strcmp(argv[5], p->path)) continue;
            g_ptr_array_set_size(groups, 0);
            bring_place(p, argv[6]);
        }
        g_ptr_array_unref(all);
    }
    g_ptr_array_unref(groups);
    return fclose(out) ? 1 : 0;
}
