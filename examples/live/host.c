// MIT License, see LICENSE
// Compile with the system C compiler. Only the host's control thread calls
// prepare and commit. Worker threads can keep using earlier revisions.
#include <dlfcn.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <unistd.h>

typedef unsigned long Word;
_Static_assert(sizeof(Word) == 8 && sizeof(uintptr_t) == 8, "64-bit host required");

static Word seen;
static void *pending;
static Word *dispatch, *slots;

#ifdef FTLC_LIVE_GPU
// The shader and the native patch travel in the same immutable image.
const void *ftl_live_pending_symbol(const char *name) {
    return pending ? dlsym(pending, name) : NULL;
}
#endif

// The producer atomically renames a symlink to an immutable, numbered
// image inside a private build directory. Never load a path from the link.
Word ftl_live_prepare(Word *state, void *anchor, const char *dir) {
    char path[PATH_MAX], name[24];
    if (snprintf(path, sizeof path, "%s/current", dir) >= (int)sizeof path) return 0;
    ssize_t len = readlink(path, name, sizeof name);
    if (len <= 0 || len > 19) return 0;
    Word revision = 0;
    for (ssize_t i = 0; i < len; ++i) {
        if (name[i] < '0' || name[i] > '9') return 0;
        revision = 10 * revision + (name[i] - '0');
    }
    if (revision <= seen) return pending && revision == seen ? seen : 0;
    if (pending) dlclose(pending);
    pending = NULL;
    seen = revision;
    if (snprintf(path, sizeof path, "%s/%lu", dir, revision) >= (int)sizeof path) return 0;
    void *image = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!image) {
        fprintf(stderr, "ftlc: cannot load revision %lu: %s\n", revision, dlerror());
        return 0;
    }
    Word *r = dlsym(image, "ftl_live_revision");
    Word text = (Word)dlsym(image, "ftl_live_text");
    // Layout shared with LiveLink::link: session, revision, slot count,
    // import count, code bytes, replacement offsets (+1), host offsets.
    if (!text || !r || r[0] != state[1] || r[1] != revision || r[2] != state[2]
        || r[3] > state[4] || !r[4]) goto reject;
    for (Word i = 0; i < r[2]; ++i) {
        Word *entry = &r[5 + i];
        if (*entry > r[4]) goto reject;
        if (*entry) *entry += text - 1;
    }
    for (Word i = 0; i < r[3]; ++i) {
        Word *entry = &r[5 + r[2] + i];
        if (*entry >= state[4]) goto reject;
        *entry += (Word)anchor - state[3];
    }
    pending = image;
    dispatch = state;
    slots = r + 5;
    return revision;
reject:
    fprintf(stderr, "ftlc: incompatible revision %lu, keeping active code\n", revision);
    dlclose(image);
    return 0;
}

// This is the only publication point. Keep previously committed images
// mapped: return addresses and pointers into literals can outlive a turn.
int ftl_live_commit(Word revision) {
    if (!pending || seen != revision) return 0;
    __atomic_store_n(dispatch, (Word)slots, __ATOMIC_RELEASE);
    pending = NULL;
    fprintf(stderr, "ftlc: applied revision %lu\n", revision);
    return 1;
}
