// Which font of the system has a letter that Platelet's own faces lack. Drawing (text_linux.c) and measuring
// (wgpu_linux.c) both ask here, so that a word is as wide as it was measured.
#pragma once
#include <fontconfig/fontconfig.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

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
