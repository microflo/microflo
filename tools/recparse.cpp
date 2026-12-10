/*
 * MicroFlo 2.0 — .rec datasheet compiler driver (native host tool).
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 *
 * Runs the datasheet compiler (graphs/recparse.fbp) on the native build:
 * loads the compiler's own FBP JSON through GraphLoader, feeds a .rec
 * datasheet through its exported ports, and prints the compiled suite
 * model (JSON) the graph emits, with error texts on stderr.
 *
 * The compiler is self-paced: source chunks are appended to its line
 * queue, `end` marks end-of-file, and a single `pump` bang drives the
 * line loop to quiescence through the graph's internal feedback edges.
 *
 * Host-side authoring tool: links the CMake-built library whose PUBLIC
 * engine limits (255 nodes / 512 edges / 1024 messages) exceed the
 * firmware contract's defaults — the compiler graph is a dataflow program
 * of ~200 nodes; the embedded defaults apply to device deployments, not
 * this native utility.
 */

#include <cstdio>
#include <string>
#include <vector>
#include <memory>

#include "microflo/microflo.h"
#include "microflo/component.hpp"
#include "microflo/graphloader.hpp"
#include "microflo/io.hpp"
#include "microflo/msgpack.hpp"
#include "components/components.hpp"
#include <ArduinoJson.h>

namespace {

namespace {

// Edge-attributed trace state (MF_TRACE=1): node id -> graph process name,
// populated after graph load.
std::vector<std::string> g_nodeNames;

const char *traceName(const Component *c) {
    if (!c) {
        return "?";
    }
    const MicroFlo::NodeId id = c->id();
    if (id > 0 && id <= g_nodeNames.size()) {
        return g_nodeNames[id - 1].c_str();
    }
    return "?";
}

void deliveryTraceFn(const Component *src, MicroFlo::PortId srcPort,
                     const Component *tgt, MicroFlo::PortId tgtPort, const Packet &pkg) {
    const MicroFlo::ComponentMeta *sm = src ? src->meta() : 0;
    const MicroFlo::ComponentMeta *tm = tgt ? tgt->meta() : 0;
    char slabel[100] = {0};
    char tlabel[100] = {0};
    if (sm) {
        snprintf(slabel, sizeof(slabel), "%s(%s).%s", traceName(src), sm->name,
                 sm->ports[sm->inPortCount + srcPort].name);
    } else {
        snprintf(slabel, sizeof(slabel), "n?");
    }
    if (tm) {
        snprintf(tlabel, sizeof(tlabel), "%s(%s).%s", traceName(tgt), tm->name,
                 tm->ports[tgtPort].name);
    } else {
        snprintf(tlabel, sizeof(tlabel), "n?");
    }
    char val[64] = {0};
    if (pkg.isStr()) {
        snprintf(val, sizeof(val), " STR[%.*s]", (int)pkg.strLength(), pkg.asStr());
    } else if (pkg.isInt()) {
        snprintf(val, sizeof(val), " INT[%d]", (int)pkg.asInt());
    } else if (pkg.isBool()) {
        snprintf(val, sizeof(val), " BOOL[%d]", (int)pkg.asBool());
    } else if (pkg.isBang()) {
        snprintf(val, sizeof(val), " BANG");
    }
    fprintf(stderr, "[edge] %s -> %s%s\n", slabel, tlabel, val);
}

} // namespace

struct Capture : public NetworkNotificationHandler {
    std::vector<std::string> chunks;
    bool doneSeen = false;
    std::vector<std::string> errors;
    // populated after the graph loads: node id -> graph process name
    std::vector<std::string> nodeNames;

    MicroFlo::NodeId outNodeId = 0;
    MicroFlo::PortId outPortId = 0;
    // text/Join's outports are out, done in order: the done rides one port
    // past the export
    MicroFlo::PortId donePortId = 0;
    MicroFlo::NodeId errNodeId = 0;
    MicroFlo::PortId errPortId = 0;

    void packetSent(const Message &m, const Component *sender, MicroFlo::PortId senderPort) override {
        if (getenv("MF_TRACE")) {
            char label[160] = {0};
            const char *graphName = 0;
            if (sender) {
                const MicroFlo::NodeId id = sender->id();
                if (id > 0 && id <= nodeNames.size()) {
                    graphName = nodeNames[id - 1].c_str();
                }
            }
            if (sender && sender->meta()) {
                if (graphName) {
                    snprintf(label, sizeof(label), "%s(%s).%s", graphName, sender->meta()->name,
                             sender->meta()->ports[sender->meta()->inPortCount + senderPort].name);
                } else {
                    snprintf(label, sizeof(label), "%s.%s", sender->meta()->name,
                             sender->meta()->ports[sender->meta()->inPortCount + senderPort].name);
                }
            } else {
                snprintf(label, sizeof(label), "n?");
            }
            if (m.pkg.isStr()) {
                fprintf(stderr, "[send] n%d %s STR[%.*s]\n", sender ? (int)sender->id() : -1, label, (int)m.pkg.strLength(), m.pkg.asStr());
            } else if (m.pkg.isInt()) {
                fprintf(stderr, "[send] n%d %s INT[%d]\n", sender ? (int)sender->id() : -1, label, (int)m.pkg.asInt());
            } else {
                fprintf(stderr, "[send] n%d %s type %d\n", sender ? (int)sender->id() : -1, label, (int)m.pkg.type());
            }
        }
        (void)senderPort;
        const bool isDocOut = sender && (int)sender->id() == outNodeId && (int)senderPort == outPortId;
        const bool isDocDone = sender && (int)sender->id() == outNodeId && (int)senderPort == donePortId;
        const bool isErrOut = sender && (int)sender->id() == errNodeId && (int)senderPort == errPortId;
        if (isDocOut && m.pkg.isStr()) {
            chunks.push_back(std::string(m.pkg.asStr(), m.pkg.strLength()));
        } else if (isDocDone && m.pkg.isBang()) {
            doneSeen = true;
        } else if (isErrOut && m.pkg.isStr()) {
            errors.push_back(std::string(m.pkg.asStr(), m.pkg.strLength()));
        }
    }
    void emitDebug(DebugLevel, DebugId) override {}
};

const char *exportPort(Network &net, const char *name, MicroFlo::NodeId *node, MicroFlo::PortId *port, bool *isOut) {
    const int idx = net.exports().find(name);
    if (idx < 0) {
        return 0;
    }
    const GraphExport &e = net.exports().at(idx);
    *node = e.node;
    *port = e.port;
    *isOut = e.isOutport;
    return e.name;
}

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
    if (argc != 3) {
        fprintf(stderr, "usage: recparse <compiler-graph.fbp.json> <source.rec>\n");
        return 2;
    }
    const std::string graphJson = readFile(argv[1]);
    const std::string source = readFile(argv[2]);

    // The queue is heap-allocated: 8192 messages x ~520 B/packet exceeds a
    // reasonable stack frame.
    std::unique_ptr<FixedMessageQueue> queue(new FixedMessageQueue());

    NullIO io;
    ComponentRegistry registry;
    Network network(&io, queue.get(), &registry);
    Capture capture;
    network.setNotificationHandler(&capture);

    if (!registerPureComponents(registry)) {
        fprintf(stderr, "component registration failed\n");
        return 2;
    }

    fprintf(stderr, "[trace] loading graph\n");
    Packet error;
    GraphLoader loader(network);
    if (loader.load(graphJson.c_str(), graphJson.size(), error) != MicroFlo::ErrorOk) {
        if (error.isStr()) {
            fprintf(stderr, "graph load failed: %.*s\n", (int)error.strLength(), error.asStr());
        } else if (error.isBytes()) {
            MsgPack::Reader r(error.asBytes(), error.bytesLength());
            size_t count = 0;
            char buf[256] = {0};
            int32_t code = 0;
            const char *src = 0;
            size_t slen = 0;
            const char *msg = 0;
            size_t mlen = 0;
            if (r.readArrayHeader(count) && count == 3 && r.readInt(code)
                && r.readStr(src, slen) && r.readStr(msg, mlen)) {
                snprintf(buf, sizeof(buf), "%.*s: %.*s", (int)slen, src, (int)mlen, msg);
            }
            fprintf(stderr, "graph load failed: %s\n", buf);
        } else {
            fprintf(stderr, "graph load failed\n");
        }
        return 2;
    }
    capture.nodeNames.clear();
    for (MicroFlo::NodeId id = 1; id <= loader.nodeCount(); id++) {
        const char *nm = loader.nodeName(id);
        capture.nodeNames.push_back(nm ? nm : "");
    }
    g_nodeNames = capture.nodeNames;
    Network::deliveryTrace = getenv("MF_EDGE") ? &deliveryTraceFn : 0;
    fprintf(stderr, "[trace] graph loaded, starting\n");
    if (network.start() != MicroFlo::ErrorOk) {
        fprintf(stderr, "network start failed\n");
        return 2;
    }

    MicroFlo::NodeId srcNode = 0, endNode = 0, pumpNode = 0;
    MicroFlo::PortId srcPort = 0, endPort = 0, pumpPort = 0;
    bool isOut = false;
    if (!exportPort(network, "source", &srcNode, &srcPort, &isOut)
        || !exportPort(network, "end", &endNode, &endPort, &isOut)
        || !exportPort(network, "pump", &pumpNode, &pumpPort, &isOut)) {
        fprintf(stderr, "compiler graph lacks the source/end/pump exports\n");
        return 2;
    }
    if (exportPort(network, "out", &capture.outNodeId, &capture.outPortId, &isOut) && isOut) {
        network.subscribeToPort(capture.outNodeId, capture.outPortId, true);
        capture.donePortId = capture.outPortId + 1;
        network.subscribeToPort(capture.outNodeId, capture.donePortId, true);
    }
    if (exportPort(network, "errorText", &capture.errNodeId, &capture.errPortId, &isOut) && isOut) {
        network.subscribeToPort(capture.errNodeId, capture.errPortId, true);
    }
    // Spiral-guard telemetry: subscribe to every outport so the capture
    // sees the full packet stream (NodeId is uint8_t: 256 nodes max)
    for (int n = 0; n < 256; n++) {
        for (int p = 0; p < 8; p++) {
            network.subscribeToPort((MicroFlo::NodeId)n, (MicroFlo::PortId)p, true);
        }
    }

    // Feed the source in 255-byte chunks (the Str wire cap), pumping after
    // each chunk: one pump drains every complete line buffered so far. A
    // Feed the whole source without pumping: the graph's own machinery
    // (SetInit9/TbTopicDone/SetFirstGroup/TbCasePump) owns line pacing.
    // Driver pumps per chunk would inject lines mid-chain while earlier
    // lines are still processing.
    fprintf(stderr, "[trace] feeding source\n");
    for (size_t pos = 0; pos < source.size(); pos += 255) {
        const size_t n = source.size() - pos < 255 ? source.size() - pos : 255;
        if (network.sendMessageTo(srcNode, srcPort, Packet::makeStr(source.c_str() + pos, n)) != MicroFlo::ErrorOk) {
            fprintf(stderr, "queue full feeding source\n");
            return 2;
        }
        for (int tick = 0; tick < 200; tick++) {
            network.runTick();
        }
    }
    network.sendMessageTo(endNode, endPort, Packet::bang());
    network.sendMessageTo(pumpNode, pumpPort, Packet::bang());
    fprintf(stderr, "[trace] end sent, final drain\n");
    // A generous tick budget: the machinery is fully self-paced (EOF waits
    // for line completions via a relay-delayed done-side check).
    // Drain until the machinery has been idle for a sustained stretch:
    // a single idle observation can happen while text/Join buffers pieces
    // internally, so require several consecutive spaced-out idle ticks.
    int idleStreak = 0;
    for (int tick = 0; tick < 20000000; tick++) {
        network.runTick();
        if (tick % 64 == 63) {
            if (network.idle()) {
                if (++idleStreak >= 16) {
                    break;
                }
            } else {
                idleStreak = 0;
            }
        }
    }

    for (const std::string &err : capture.errors) {
        fprintf(stderr, "recparse error: %s\n", err.c_str());
    }
    std::string doc;
    for (const std::string &chunk : capture.chunks) {
        doc += chunk;
    }
    printf("%s\n", doc.c_str());
    return (capture.errors.empty() && capture.doneSeen) ? 0 : 1;
}
