/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 * MicroFlo may be freely distributed under the MIT license
 *
 * FBP Protocol 2.0 runtime process for native interop testing (§9): serves
 * the opcode surface over UDP loopback. A second process (the interop test
 * driver) connects and exercises the wire. This is the standalone-command
 * replacement for the removed JavaScript host's `microflo runtime`.
 *
 * Usage: fbp_runtime_process [port] [graph.json]
 */

#include "fbpruntime/Runtime.hpp"
#include "fbpruntime/UdpTransport.hpp"
#include "components/components.hpp"
#include "microflo/io.hpp"
#include "microflo/msgpack.hpp"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

int main(int argc, char **argv)
{
    const int port = argc > 1 ? atoi(argv[1]) : 4242;

    NullIO io;
    FixedMessageQueue queue;
    ComponentRegistry registry;
    if (!registerPureComponents(registry)) {
        fprintf(stderr, "runtime: component registration failed\n");
        return 2;
    }

    MicroFlo::Runtime::PermissiveCapabilityEvaluator caps;
    MicroFlo::Runtime::FbpRuntime runtime(&io, queue, registry);
    runtime.setNodeName("microflo-native");
    MicroFlo::Runtime::UdpTransport transport(runtime, port);
    runtime.attachTransport(transport, caps);
    transport.bind();

    // Optional boot graph: loaded into the main plane before serving
    if (argc > 2) {
        FILE *f = fopen(argv[2], "rb");
        if (!f) {
            fprintf(stderr, "runtime: cannot open graph %s\n", argv[2]);
            return 2;
        }
        fseek(f, 0, SEEK_END);
        const long size = ftell(f);
        fseek(f, 0, SEEK_SET);
        std::vector<char> buf(size + 1);
        const size_t len = fread(buf.data(), 1, size, f);
        fclose(f);
        if (!runtime.loadMainGraph(buf.data(), len)) {
            fprintf(stderr, "runtime: graph load failed\n");
            return 2;
        }
        fprintf(stderr, "runtime: boot graph loaded\n");
    }

    fprintf(stderr, "runtime: serving on udp/%d\n", port);
    while (true) {
        transport.poll(200);
        runtime.poll();
    }
    return 0;
}
