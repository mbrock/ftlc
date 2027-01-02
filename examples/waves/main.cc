// MIT License, see LICENSE
#include "host.hh"
#include "waves.hh"
#include <cstdio>

void advance(World*, unsigned);
extern "C" World* start();
extern "C" bool prepare_pipeline(unsigned long revision);
extern "C" void finish_pipeline(bool accepted);
extern "C" void dispatch_and_compare(unsigned long revision);
extern "C" void stop();

int main() {
    World* world = start();
    unsigned long current = 0, attempted = 0;
    for (;;) {
        int command = getchar();
        if (command == EOF || command == 'q') break;
        // No calls or GPU work span this boundary. After commit, the only
        // step left is swapping handles, which cannot fail.
        auto revision = ftl::live::prepare();
        if (revision && revision != attempted) {
            attempted = revision;
            if (prepare_pipeline(revision)) {
                bool ok = ftl::live::commit(revision);
                finish_pipeline(ok);
                if (ok) current = revision;
            }
        }
        for (unsigned i = 0; i < world->count; ++i) advance(world, i);
        dispatch_and_compare(current);
    }
    stop();
}
