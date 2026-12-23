/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 * MicroFlo may be freely distributed under the MIT license
 *
 * FBP Protocol 2.0 runtime process for native testing (§9): serves the
 * opcode surface over Reticulum, with the UDP interface that
 * @reticulum/node clients (for example fbp-spec-runner 2.0.0-alpha.15) speak.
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
#include <memory>
#include <vector>
#include <unistd.h>
#include <stdlib.h>
#include <chrono>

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
    setvbuf(stdout, NULL, _IOLBF, 0);
    setvbuf(stderr, NULL, _IOLBF, 0);
    int argi = 1;
    bool rnsUdp = false;
    if (argi < argc && strcmp(argv[argi], "--rns-udp") == 0) {
        rnsUdp = true;
        argi++;
    }
    const int port = argi < argc ? atoi(argv[argi]) : 4242;
    const char *graphPath = argi + 1 < argc ? argv[argi + 1] : 0;

    NullIO io;
    // The queue is heap-allocated: 8192 messages x ~520 B exceeds the main
    // thread's stack budget on platforms with eager stack probing
    const std::unique_ptr<FixedMessageQueue> queue(new FixedMessageQueue());
    ComponentRegistry registry;
    if (!registerPureComponents(registry)) {
        fprintf(stderr, "runtime: component registration failed\n");
        return 2;
    }

    // Unique node name per run (passed by the interop driver): stale
    // runtimes from failed runs announce with older names and are ignored
    const char *nodeName = getenv("FBP_NODE_NAME");
    if (!nodeName || !nodeName[0]) {
        nodeName = "microflo-native";
    }
    MicroFlo::Runtime::PermissiveCapabilityEvaluator caps;
    MicroFlo::Runtime::FbpRuntime runtime(&io, *queue, registry);
    runtime.setNodeName(nodeName);

    if (rnsUdp) {
        // Real RNS over UDP: the mode @reticulum/node clients connect to.
        // Announce discovery, link establishment and frames are all RNS.
        static RNS::Reticulum reticulum;
        static UDPInterface udpInterfaceImpl;
        static RNS::Interface udpInterface({RNS::Type::NONE});
        static std::string transportName(nodeName);
        static MicroFlo::Runtime::RnsTransport transport(runtime, transportName.c_str());

        // A filesystem is required by Reticulum. RNS_PERSIST_* are off in
        // the build, so known destinations do not persist (stale announces
        // from storage would confuse discovery)
        // Isolated storage: fresh per process run, so stale persisted
        // destinations never re-announce
        char storePath[] = "/tmp/fbp-runtime-store-XXXXXX";
        mkdtemp(storePath);
        microStore::FileSystem filesystem{
            microStore::Adapters::PosixFileSystem(storePath)};
        filesystem.init();
        RNS::Utilities::OS::register_filesystem(filesystem);

        udpInterface = new UDPInterface();
        // Point-to-point loopback on one host: the interop driver listens
        // on port+1 and forwards here
        udpInterfaceImpl.set_local_endpoint("0.0.0.0", port);
        udpInterfaceImpl.set_remote_endpoint("127.0.0.1", port + 1);
        udpInterface = &udpInterfaceImpl;
        udpInterface.mode(RNS::Type::Interface::MODE_GATEWAY);
        RNS::Transport::register_interface(udpInterface);
        udpInterface.start();

        reticulum.transport_enabled(false);
        reticulum.probe_destination_enabled(true);
        reticulum.start();
        runtime.attachTransport(transport, caps);
        transport.setup();
        transport.announce();
        fprintf(stderr, "runtime: serving over RNS/UDP, destination %s\n",
                transport.destinationHash().c_str());

        if (graphPath && !loadGraph(runtime, graphPath)) {
            return 2;
        }

        // Discovery keepalive: re-announce every 3 s in test mode
        // (§7.2: the jittered interval is the caller's policy)
        long lastAnnounce = 0;
        while (true) {
            reticulum.loop();
            runtime.poll();
            const long now = (long)(std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count());
            if (lastAnnounce == 0 || now - lastAnnounce > 3000) {
                lastAnnounce = now;
                transport.announce();
            }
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
