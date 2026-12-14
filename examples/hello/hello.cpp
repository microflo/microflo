/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 * MicroFlo may be freely distributed under the MIT license
 *
 * Hello world firmware (README example): loads an FBP JSON graph at
 * runtime through the GraphLoader and runs it to quiescence.
 *
 * The component set of a firmware is whatever it registers. Here the
 * stock pure components (src/components/) plus one example component:
 * example/Say prints every string delivered to its latch inport. The
 * graph (examples/hello/hello.fbp) sends its initial packet there.
 *
 * Native only: device firmwares embed their graph at build time or
 * bundle it (see examples/embedding.cpp for the C++ API path, and
 * doc/how-it-works.md for the graph-loading design).
 *
 * Usage: hello <graph.fbp.json>
 */

#include <stdio.h>
#include <string>
#include <memory>

#include "microflo/microflo.h"
#include "microflo/component.hpp"
#include "microflo/graphloader.hpp"
#include "microflo/io.hpp"
#include "microflo/msgpack.hpp"
#include "components/components.hpp"

namespace {

const MicroFlo::PortMeta SayPorts[] = {
    { "in", MicroFlo::WireType::Str, MicroFlo::PortDisposition::Latch },
};

const MicroFlo::ComponentMeta SayMeta = {
    "example/Say",
    "Prints each string it receives to the console",
    1, 0,
    SayPorts
};

// Initial packets (IIPs) target latch inports: printing from onLatched()
// is what makes the graph fire from its own startup data, with no
// external trigger needed.
class Say : public TriggeredComponent<1> {
public:
    Say() : TriggeredComponent<1>(SayMeta) {}
    // Latch-only component: nothing can trigger it, but the base's
    // onTrigger is pure so the override must exist
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)in;
        (void)port;
    }
    virtual void onLatched(MicroFlo::PortId port, Packet in) {
        (void)port;
        if (in.isStr()) {
            printf("%.*s\n", (int)in.strLength(), in.asStr());
            fflush(stdout);
        }
    }
};

std::string readFile(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "cannot open %s\n", path);
        exit(2);
    }
    std::string s;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        s.append(buf, n);
    }
    fclose(f);
    return s;
}

} // namespace

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: hello <graph.fbp.json>\n");
        return 2;
    }
    const std::string graphJson = readFile(argv[1]);

    NullIO io;
    // The queue is heap-allocated: the engine-limit sized queue is too
    // large for the main thread's stack (see test/interop/runtime_process.cpp)
    const std::unique_ptr<FixedMessageQueue> queue(new FixedMessageQueue());
    ComponentRegistry registry;

    const bool ok = registerPureComponents(registry)
        && registry.add(&SayMeta, []() -> Component * { return new Say(); });
    if (!ok) {
        fprintf(stderr, "component registration failed\n");
        return 2;
    }

    Network network(&io, queue.get(), &registry);
    GraphLoader loader(network);
    Packet error;
    if (loader.load(graphJson.c_str(), graphJson.size(), error) != MicroFlo::ErrorOk) {
        if (error.isStr()) {
            fprintf(stderr, "graph load failed: %.*s\n", (int)error.strLength(), error.asStr());
        } else {
            fprintf(stderr, "graph load failed\n");
        }
        return 2;
    }

    if (network.start() != MicroFlo::ErrorOk) {
        fprintf(stderr, "network start failed\n");
        return 2;
    }

    // Run to quiescence: each tick delivers one wave of messages, sends
    // land on the next wave, idle() reports when both buffers are empty.
    while (!network.idle()) {
        network.runTick();
    }
    return 0;
}
