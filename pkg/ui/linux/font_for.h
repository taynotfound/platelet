// Which font of the system has a letter that Platelet's own faces lack. Drawing (text_linux.c) and measuring
// (wgpu_linux.c) both ask here, so that a word is as wide as it was measured.
#pragma once
#include <fontconfig/fontconfig.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// The family the desktop writes its menus in: KDE's own setting, or GTK's for desktops without one. Fontconfig
// answers with its usual sans when the family is missing, so a wrong name does no harm. Read once.
static inline const char *ui_linux_sans(void) {
    static char name[128];
    if (name[0]) return name;
    snprintf(name, sizeof name, "sans-serif");
    const char *desktop = getenv("XDG_CURRENT_DESKTOP"), *config = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    bool kde = desktop && strstr(desktop, "KDE");
    char path[1024], line[1024];
    if (config && *config) snprintf(path, sizeof path, "%s/%s", config, kde ? "kdeglobals" : "gtk-3.0/settings.ini");
    else snprintf(path, sizeof path, "%s/.config/%s", home ? home : "", kde ? "kdeglobals" : "gtk-3.0/settings.ini");
    FILE *f = fopen(path, "r");
    if (!f) return name;
    const char *key = kde ? "font=" : "gtk-font-name=", *section = kde ? "[General]" : "[Settings]";
    bool inside = false;
    while (fgets(line, sizeof line, f)) {
        if (line[0] == '[') { inside = !strncmp(line, section, strlen(section)); continue; }
        if (!inside || strncmp(line, key, strlen(key))) continue;
        char *v = line + strlen(key);
        if (kde) v[strcspn(v, ",\r\n")] = 0;                        // Inter,10,-1,5,…
        else {                                                      // Inter 10
            v[strcspn(v, ",\r\n")] = 0;
            char *last = strrchr(v, ' ');
            if (last && last[1] >= '0' && last[1] <= '9') *last = 0;
        }
        if (*v && strlen(v) < sizeof name) snprintf(name, sizeof name, "%s", v);
        break;
    }
    fclose(f);
    return name;
}

static inline bool ui_linux_font_for(uint32_t cp, char *path, size_t cap, int *index) {
    FcPattern *pat = FcPatternCreate();
    FcCharSet *want = pat ? FcCharSetCreate() : NULL;
    bool ok = false;
    if (want) {
        FcCharSetAddChar(want, cp);
        FcPatternAddCharSet(pat, FC_CHARSET, want);
        FcPatternAddString(pat, FC_FAMILY, (const FcChar8 *)"sans-serif");
        FcPatternAddBool(pat, FC_SCALABLE, FcTrue);
        FcPatternAddBool(pat, FC_COLOR, FcFalse);
        FcConfigSubstitute(NULL, pat, FcMatchPattern);
        FcDefaultSubstitute(pat);
        FcResult res = FcResultNoMatch;
        FcPattern *m = FcFontMatch(NULL, pat, &res);
        FcCharSet *has = NULL;
        FcChar8 *file = NULL;
        // The best match may still lack the letter.
        if (m && FcPatternGetCharSet(m, FC_CHARSET, 0, &has) == FcResultMatch && FcCharSetHasChar(has, cp) &&
            FcPatternGetString(m, FC_FILE, 0, &file) == FcResultMatch && file) {
            if (FcPatternGetInteger(m, FC_INDEX, 0, index) != FcResultMatch) *index = 0;
            int n = snprintf(path, cap, "%s", (const char *)file);
            ok = n > 0 && (size_t)n < cap;
        }
        if (m) FcPatternDestroy(m);
        FcCharSetDestroy(want);
    }
    if (pat) FcPatternDestroy(pat);
    return ok;
}
