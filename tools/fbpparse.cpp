/*
 * MicroFlo 2.0 — .fbp parser driver (native host tool).
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 *
 * Runs the .fbp parser as a MicroFlo graph (graphs/fbpparse.fbp) on the
 * native build: loads the parser's own FBP JSON through GraphLoader,
 * feeds a .fbp source through its exported ports, and prints the FBP
 * JSON document the graph emits (or parse errors to stderr).
 *
 * The parser graph is self-paced: source chunks are appended to its line
 * queue, `end` marks end-of-file, and a single `pump` bang drives the
 * line loop to quiescence through the graph's internal feedback edges.
 *
 * Host-side authoring tool: the parser graph is a dataflow program of ~115
 * nodes; the firmware contract's 64/128/128 limits apply to device
 * deployments, not this native utility. Engine limits come from the PUBLIC
 * definitions on the MicroFlo library target (CMakeLists.txt) — this TU
 * and the library must agree on the engine layout, as test_fbpparse does.
 */

#include <cstdio>
#include <string>
#include <vector>

#include "microflo/microflo.h"
#include "microflo/component.hpp"
#include "microflo/graphloader.hpp"
#include "microflo/io.hpp"
#include "microflo/msgpack.hpp"
#include "components/components.hpp"
#include <ArduinoJson.h>
#include <memory>

namespace {

struct Capture : public NetworkNotificationHandler {
    std::vector<std::string> chunks;
    bool doneSeen = false;
    std::vector<std::string> errors;

    std::vector<std::string> nodeNames;
    int outNodeId = -1;
    int outPortId = -1;
    void note(int node, int port, int type) {
        fprintf(stderr, "[send] n%d(%d) type %d\n", node, port, type);
    }

    // Spiral guard: a non-consuming feedback loop shows up as unbounded
    // packet traffic. Record a tail and abort instead of hanging.
    bool traceFirst = false;
    static const size_t SPIRAL_LIMIT = 200000;
    size_t total = 0;
    struct Spot { int node; int port; int type; };
    Spot tail[64];
    size_t tailN = 0;

    void packetSent(const Message &m, const Component *sender, MicroFlo::PortId senderPort) override {
        (void)sender;
        const bool isDocOut = sender && (int)sender->id() == outNodeId && (int)senderPort == outPortId;
        if (tailN < 64) {
            tail[tailN++] = { sender ? sender->id() : -1, senderPort, (int)m.pkg.type() };
        } else {
            for (size_t i = 1; i < 64; i++) {
                tail[i - 1] = tail[i];
            }
            tail[63] = { sender ? sender->id() : -1, senderPort, (int)m.pkg.type() };
        }
        if (++total > SPIRAL_LIMIT) {
            fprintf(stderr, "spiral detected after %zu sends; tail:\n", total);
            for (size_t i = 0; i < tailN; i++) {
                note(tail[i].node, tail[i].port, tail[i].type);
            }
            exit(3);
        }
        if (traceFirst) {
            const char *extra = "";
            char errbuf[128] = {0};
            if (m.pkg.isStr()) {
                snprintf(errbuf, sizeof(errbuf), " STR[%.*s]", (int)m.pkg.strLength(), m.pkg.asStr());
                extra = errbuf;
            } else if (m.pkg.isBytes()) {
                MsgPack::Reader r(m.pkg.asBytes(), m.pkg.bytesLength());
                size_t cnt = 0;
                int32_t code = 0;
                const char *src = 0; size_t slen = 0;
                const char *msg = 0; size_t mlen = 0;
                if (r.readArrayHeader(cnt) && cnt == 3 && r.readInt(code) && r.readStr(src, slen) && r.readStr(msg, mlen)) {
                    snprintf(errbuf, sizeof(errbuf), " ERR[%.*s: %.*s]", (int)slen, src, (int)mlen, msg);
                    extra = errbuf;
                } else {
                    static char hex[160];
                    size_t n = m.pkg.bytesLength() < 24 ? m.pkg.bytesLength() : 24;
                    size_t o = 0;
                    for (size_t i = 0; i < n; i++) { o += snprintf(hex + o, sizeof(hex) - o, "%02x ", m.pkg.asBytes()[i]); }
                    snprintf(hex + o, sizeof(hex) - o, "...");
                    extra = hex;
                }
            }
            fprintf(stderr, "[send] n%d.%s(%d) type %d%s%s\n",
                    sender ? (int)sender->id() : -1,
                    sender && sender->meta() ? sender->meta()->ports[sender->meta()->inPortCount + senderPort].name : "?",
                    senderPort, (int)m.pkg.type(),
                    isDocOut ? " <DOC>" : "", extra);
        }
        (void)senderPort;
        if (isDocOut && m.pkg.isStr()) {
            chunks.push_back(std::string(m.pkg.asStr(), m.pkg.strLength()));
        } else if (isDocOut && m.pkg.isBang()) {
            doneSeen = true;
        } else if (isDocOut && m.pkg.isBytes()) {
            MsgPack::Reader r(m.pkg.asBytes(), m.pkg.bytesLength());
            size_t pairs = 0;
            if (r.readMapHeader(pairs) && pairs == 3) {
                const char *k = 0;
                size_t klen = 0;
                int32_t code = 0;
                bool haveCode = r.readStr(k, klen) && r.readInt(code);
                const char *src = 0;
                size_t slen = 0;
                const bool haveSrc = haveCode && r.readStr(src, slen);
                const char *msg = 0;
                size_t mlen = 0;
                const bool haveMsg = haveSrc && r.readStr(msg, mlen);
                if (haveMsg) {
                    errors.push_back(std::string(msg, mlen));
                    return;
                }
            }
            chunks.push_back("<bytes>");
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
        fprintf(stderr, "usage: fbpparse <parser-graph.fbp.json> <source.fbp>\n");
        return 2;
    }
    const std::string graphJson = readFile(argv[1]);
    const std::string source = readFile(argv[2]);

    NullIO io;
    const std::unique_ptr<FixedMessageQueue> queue{new FixedMessageQueue()};
    ComponentRegistry registry;
    Network network(&io, queue.get(), &registry);
    Capture capture;
    network.setNotificationHandler(&capture);

    if (!registerPureComponents(registry)) {
        fprintf(stderr, "component registration failed\n");
        return 2;
    }

    Packet error;
    GraphLoader loader(network);
    if (getenv("FBPPARSE_TRACE")) {
        capture.traceFirst = true;
        // Node ids follow the graph JSON's process order
        FILE *jf = fopen(argv[1], "rb");
        if (jf) {
            std::string json;
            char buf[4096];
            size_t n;
            while ((n = fread(buf, 1, sizeof(buf), jf)) > 0) { json.append(buf, n); }
            fclose(jf);
            size_t pos = 0;
            while ((pos = json.find("\"processes\"", pos)) != std::string::npos) { break; }
            // naive ordered scan of "name": {"component"
            size_t p2 = json.find('{', pos);
            while (p2 != std::string::npos && p2 < json.size()) {
                size_t keyEnd = json.find('\"', p2 + 1);
                if (keyEnd == std::string::npos) break;
                size_t keyStart = json.rfind('\"', keyEnd - 1);
                if (keyStart == std::string::npos) break;
                capture.nodeNames.push_back(json.substr(keyStart + 1, keyEnd - keyStart - 1));
                p2 = json.find('{', keyEnd);
                if (p2 == std::string::npos) break;
                if (json.compare(p2, 1, "}") == 0) break;
                // crude: stop after 200 entries
                if (capture.nodeNames.size() > 200) break;
                // advance to the next key
                size_t comma = json.find(',', keyEnd);
                size_t brace = json.find('}', keyEnd);
                if (brace != std::string::npos && (comma == std::string::npos || brace < comma)) break;
                p2 = json.find('\"', comma);
                if (p2 == std::string::npos) break;
                p2 = json.find('{', p2);
            }
        }
        fprintf(stderr, "[trace] %zu process names\n", capture.nodeNames.size());
    }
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
        fprintf(stderr, "parser graph lacks the source/end/pump exports\n");
        return 2;
    }
    MicroFlo::NodeId outNode = 0, errNode = 0;
    MicroFlo::PortId outPort = 0, errPort = 0;
    if (exportPort(network, "out", &outNode, &outPort, &isOut) && isOut) {
        network.subscribeToPort(outNode, outPort, true);
        capture.outNodeId = (int)outNode;
        capture.outPortId = (int)outPort;
    }
    if (exportPort(network, "error", &errNode, &errPort, &isOut) && isOut) {
        network.subscribeToPort(errNode, errPort, true);
    }
    // Dump the edge table for debugging
    if (getenv("MF_EDGES")) {
        fprintf(stderr, "[edgetable]\n");
        for (int i = 0; i < 512; i++) {
            // edge table is private; skip - use connections dump instead
            break;
        }
    }
    // Spiral-guard telemetry: subscribe to every outport so the capture sees
    // the full packet stream (NodeId is uint8_t: 255 nodes max)
    for (int n = 0; n < 256; n++) {
        for (int p = 0; p < 8; p++) {
            network.subscribeToPort((MicroFlo::NodeId)n, (MicroFlo::PortId)p, true);
        }
    }

    fprintf(stderr, "[trace] feeding source\n");
    // Feed the source in 255-byte chunks (the Str wire cap), pumping after
    // each chunk: one pump drains every complete line buffered so far (the
    // line queue is bounded, so feeding must interleave with draining).
    // A fixed tick budget per chunk lets the self-paced line loop quiesce
    // before the next pump (quiescent ticks are no-ops).
    const int kDrainTicks = 2000;
    for (size_t pos = 0; pos < source.size(); pos += 255) {
        const size_t n = source.size() - pos < 255 ? source.size() - pos : 255;
        if (network.sendMessageTo(srcNode, srcPort, Packet::makeStr(source.c_str() + pos, n)) != MicroFlo::ErrorOk) {
            fprintf(stderr, "queue full feeding source\n");
            return 2;
        }
        network.sendMessageTo(pumpNode, pumpPort, Packet::bang());
        for (int tick = 0; tick < kDrainTicks; tick++) {
            network.runTick();
        }
    }
    network.sendMessageTo(endNode, endPort, Packet::bang());
    network.sendMessageTo(pumpNode, pumpPort, Packet::bang());
    fprintf(stderr, "[trace] end sent, final drain\n");
    // The message queue double-buffers per tick and latch-only deliveries
    // produce no sends, so quiescence cannot be judged from notifications:
    // run a fixed tick budget (quiescent ticks are no-ops).
    for (int tick = 0; tick < 20000; tick++) {
        network.runTick();
    }
    fprintf(stderr, "[trace] tick done, %zu chunks\n", capture.chunks.size());

    for (const std::string &err : capture.errors) {
        fprintf(stderr, "parse error: %s\n", err.c_str());
    }
    std::string doc;
    for (const std::string &chunk : capture.chunks) {
        doc += chunk;
    }
    printf("%s\n", doc.c_str());
    return capture.errors.empty() ? 0 : 1;
}
