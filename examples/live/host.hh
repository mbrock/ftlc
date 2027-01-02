// MIT License, see LICENSE
// Include once, in the translation unit that owns the host loop.
#pragma once

#ifdef FTLC_LIVE_DYLIB
#include <dlfcn.h>
#include <stdexcept>
#endif

extern "C" {
unsigned long __ftl_live_state[5] = {};
void* __ftl_live_anchor();
#ifndef FTLC_LIVE_DYLIB
unsigned long ftl_live_prepare(unsigned long*, void*, const char*);
int ftl_live_commit(unsigned long);
#endif
}

namespace ftl::live {
#ifdef FTLC_LIVE_DYLIB
static void* symbol(const char* name) {
    static void* library = dlopen(FTLC_LIVE_DYLIB, RTLD_NOW);
    if (!library) throw std::runtime_error(dlerror());
    void* address = dlsym(library, name);
    if (!address) throw std::runtime_error(dlerror());
    return address;
}
#endif

unsigned long prepare() {
#ifdef FTLC_LIVE_DYLIB
    using Prepare = unsigned long (*)(unsigned long*, void*, const char*);
    static auto ftl_live_prepare = reinterpret_cast<Prepare>(symbol("ftl_live_prepare"));
#endif
    return ftl_live_prepare(__ftl_live_state, __ftl_live_anchor(), FTLC_LIVE_DIR);
}

bool commit(unsigned long revision) {
#ifdef FTLC_LIVE_DYLIB
    using Commit = int (*)(unsigned long);
    static auto ftl_live_commit = reinterpret_cast<Commit>(symbol("ftl_live_commit"));
#endif
    return ftl_live_commit(revision) != 0;
}

void poll() {
    if (auto revision = prepare()) commit(revision);
}
}
