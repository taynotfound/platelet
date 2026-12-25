// Whether a document in a frame may use a feature that is meant for the top page alone, unless every page
// around it hands it on. This is the part of the Permissions Policy standard that WebKit leaves out.
#pragma once
#include <stdbool.h>
#include <stddef.h>

// One document. `declared` is its Permissions-Policy header and `old` its Feature-Policy header, NULL for
// none; several of them stand on lines of their own and must agree. `allow` is the attribute of the frame element that holds it, NULL for none, and `src` the
// origin of the address that element names; both mean nothing for the topmost document.
typedef struct { const char *origin, *declared, *old, *allow, *src; } PolicyDoc;

// `docs` begins with the topmost document and ends with the one that asks. The feature is one whose standard
// allowlist is 'self'. What cannot be read allows nothing.
bool policy_allows(const PolicyDoc *docs, size_t n, const char *feature);
