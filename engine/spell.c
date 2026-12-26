// Spelling for the engine for calls: `platelet-push spell`. Uses Enchant and the system's dictionaries, as the full
// engine does, because Chromium would fetch its own from Google.
//
// Reads lines, with tabs between: `N check WORD WORD ...` is answered by `N` and the wrong ones, `N guess WORD` by `N`
// and up to five others, `N learn WORD` by `N`. Ends when its input does.
#include "spell.h"
#include <dlfcn.h>
#include <glib.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>

static void *(*init)(void);
static void *(*request)(void *, const char *);
static int (*check)(void *, const char *, ssize_t);
static char **(*suggest)(void *, const char *, ssize_t, size_t *);
static void (*learn)(void *, const char *, ssize_t);
static void (*let_go)(void *, char **);

static GPtrArray *lists;

static void open_lists(void) {
    lists = g_ptr_array_new();
    void *lib = dlopen("libenchant-2.so.2", RTLD_NOW);
    if (!lib) return;
    *(void **)&init = dlsym(lib, "enchant_broker_init");
    *(void **)&request = dlsym(lib, "enchant_broker_request_dict");
    *(void **)&check = dlsym(lib, "enchant_dict_check");
    *(void **)&suggest = dlsym(lib, "enchant_dict_suggest");
    *(void **)&learn = dlsym(lib, "enchant_dict_add");
    *(void **)&let_go = dlsym(lib, "enchant_dict_free_string_list");
    void *broker = init && request && check && suggest && learn && let_go ? init() : NULL;
    if (!broker) return;
    // The same choice as in webkit.c. Without a region a language has no dictionary of its own.
    bool any = false;
    for (const char *const *n = g_get_language_names(); *n; n++) if (strchr(*n, '_') && !strpbrk(*n, ".@")) {
        any = true;
        void *d = request(broker, *n);
        if (d) g_ptr_array_add(lists, d);
    }
    void *d = any ? NULL : request(broker, "en_US");
    if (d) g_ptr_array_add(lists, d);
}

// A word is right if one of the languages knows it, or if there is none to ask.
static bool right(const char *word) {
    for (guint i = 0; i < lists->len; i++) if (check(lists->pdata[i], word, -1) <= 0) return true;
    return !lists->len;
}

int spell_main(void) {
    open_lists();
    char *line = NULL;
    size_t room = 0;
    for (ssize_t n; (n = getline(&line, &room, stdin)) > 0;) {
        if (line[n - 1] == '\n') line[n - 1] = 0;
        char **p = g_utf8_validate(line, -1, NULL) ? g_strsplit(line, "\t", -1) : NULL;
        guint parts = p ? g_strv_length(p) : 0;
        if (parts) fputs(p[0], stdout);
        if (parts > 1 && !strcmp(p[1], "check")) { for (guint i = 2; i < parts; i++) if (*p[i] && !right(p[i])) printf("\t%s", p[i]); }
        else if (parts == 3 && *p[2] && !strcmp(p[1], "guess")) {
            // The first of each language before the second of any.
            GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
            char **all[8] = { 0 };
            size_t have[8] = { 0 };
            guint langs = MIN(lists->len, 8);
            for (guint i = 0; i < langs; i++) all[i] = suggest(lists->pdata[i], p[2], -1, &have[i]);
            for (size_t k = 0; k < 5; k++) for (guint i = 0; i < langs; i++)
                if (all[i] && k < have[i] && out->len < 5 && !strpbrk(all[i][k], "\t\n") && !g_ptr_array_find_with_equal_func(out, all[i][k], g_str_equal, NULL)) g_ptr_array_add(out, g_strdup(all[i][k]));
            for (guint i = 0; i < langs; i++) if (all[i]) let_go(lists->pdata[i], all[i]);
            for (guint i = 0; i < out->len; i++) printf("\t%s", (char *)out->pdata[i]);
            g_ptr_array_unref(out);
        } else if (parts == 3 && *p[2] && !strcmp(p[1], "learn")) for (guint i = 0; i < lists->len; i++) learn(lists->pdata[i], p[2], -1);
        if (parts) { putchar('\n'); fflush(stdout); }
        g_strfreev(p);
    }
    return 0;
}
