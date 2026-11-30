/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 * MicroFlo may be freely distributed under the MIT license
 *
 * FBP Protocol 2.0 runtime process for native testing (§9): serves the
 * opcode surface over Reticulum, with the UDP interface that
 * @reticulum/node clients (e.g. fbp-spec-runner 2.0.0-alpha.15) speak.
 * The raw-tagged-UDP harness mode is kept for C++-only wire tests that
 * do not need a full RNS stack in the loop.
 *
 * Usage: fbp_runtime_process [--rns-udp] [port] [graph.json]
 *   default     raw tagged-UDP harness mode (port = bind port)
 *   --rns-udp   serve over Reticulum with a UDPInterface on the port
 */

#include "fbpruntime/Runtime.hpp"
#include "fbpruntime/UdpTransport.hpp"
#include "fbpruntime/RnsTransport.hpp"
#include "components/components.hpp"
#include "microflo/io.hpp"
#include "microflo/msgpack.hpp"

#include "fbpruntime/rns/UDPInterface.h"
#include <microStore/Adapters/UniversalFileSystem.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

static bool loadGraph(MicroFlo::Runtime::FbpRuntime &runtime, const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "runtime: cannot open graph %s\n", path);
        return false;
    }
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    std::vector<char> buf(size + 1);
    const size_t len = fread(buf.data(), 1, size, f);
    fclose(f);
    if (!runtime.loadMainGraph(buf.data(), len)) {
        fprintf(stderr, "runtime: graph load failed\n");
        return false;
    }
    fprintf(stderr, "runtime: boot graph loaded\n");
    return true;
}

namespace MicroFlo {
namespace Runtime {
RnsTransport *RnsTransport::instance_ = 0;
}
}

int main(int argc, char **argv)
{
    int argi = 1;
    bool rnsUdp = false;
    if (argi < argc && strcmp(argv[argi], "--rns-udp") == 0) {
        rnsUdp = true;
        argi++;
    }
    const int port = argi < argc ? atoi(argv[argi]) : 4242;
    const char *graphPath = argi + 1 < argc ? argv[argi + 1] : 0;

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

    if (rnsUdp) {
        // Real RNS over UDP: the mode @reticulum/node clients connect to.
        // Announce discovery, link establishment and frames are all RNS.
        static RNS::Reticulum reticulum;
        static RNS::Interface udpInterface({RNS::Type::NONE});
        static MicroFlo::Runtime::RnsTransport transport(runtime, "microflo-native");
        transport.begin(reticulum);

        microStore::FileSystem filesystem{microStore::Adapters::UniversalFileSystem()};
        filesystem.init();
        RNS::Utilities::OS::register_filesystem(filesystem);

        udpInterface = new UDPInterface();
        udpInterface.mode(RNS::Type::Interface::MODE_GATEWAY);
        RNS::Transport::register_interface(udpInterface);
        udpInterface.start();

        reticulum.transport_enabled(false);
        reticulum.probe_destination_enabled(true);
        reticulum.start();
        fprintf(stderr, "runtime: serving over RNS/UDP, destination %s\n",
                transport.destinationHash().c_str());

        if (graphPath && !loadGraph(runtime, graphPath)) {
            return 2;
        }

        while (true) {
            reticulum.loop();
            runtime.poll();
        }
        return 0;
    }

    // Tagged-UDP harness mode (C++-only wire tests)
    MicroFlo::Runtime::UdpTransport transport(runtime, port);
    runtime.attachTransport(transport, caps);
    transport.bind();

    if (graphPath && !loadGraph(runtime, graphPath)) {
        return 2;
    }

    fprintf(stderr, "runtime: serving on udp/%d\n", port);
    while (true) {
        transport.poll(200);
        runtime.poll();
    }
    return 0;
}
