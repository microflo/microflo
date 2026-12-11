/*
 * RecCompiler — runs the .rec datasheet compiler graph on the native host.
 *
 * Shared by the tools/recparse driver and the test_fbpspec runner: loads
 * the compiler's FBP JSON through GraphLoader, feeds a .rec source through
 * the graph's exported ports, and drains the network to quiescence. The
 * graph is fully self-paced: source chunks append to its line queue, `end`
 * marks end-of-file, and a single `pump` bang starts the line loop; the
 * graph's internal feedback edges pace every line to completion.
 *
 * The compiled suite model (JSON) arrives on the `out` export; parse
 * errors and semantic warnings arrive on `errorText` as text.
 *
 * Engine limits: 768 nodes / 1024 edges / 8192 messages (the CMake-built
 * library's PUBLIC definitions — the compiler graph is ~680 nodes).
 */

#ifndef MICROFLO_RECCOMPILER_H
#define MICROFLO_RECCOMPILER_H

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include <memory>

#include "microflo/microflo.h"
#include "microflo/component.hpp"
#include "microflo/graphloader.hpp"
#include "microflo/io.hpp"
#include "microflo/msgpack.hpp"
#include "components/components.hpp"

// ---- edge-attributed delivery trace (MF_EDGE=1), driver tooling ----------
namespace recparse_detail {

inline std::vector<std::string> &traceNames() {
    static std::vector<std::string> names;
    return names;
}

inline const char *traceName(const Component *c) {
    if (!c) {
        return "?";
    }
    const MicroFlo::NodeId id = c->id();
    if (id > 0 && id <= traceNames().size()) {
        return traceNames()[id - 1].c_str();
    }
    return "?";
}

inline void deliveryTraceFn(const Component *src, MicroFlo::PortId srcPort,
                            const Component *tgt, MicroFlo::PortId tgtPort,
                            const Packet &pkg) {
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
    } else if (pkg.isBytes()) {
        snprintf(val, sizeof(val), " BYTES[%zu]", (size_t)pkg.bytesLength());
    }
    fprintf(stderr, "[edge] %s -> %s%s\n", slabel, tlabel, val);
}

} // namespace recparse_detail

struct RecCompilerResult {
    bool ok = false;
    bool done = false;
    std::string suiteJson;
    std::vector<std::string> errors;
};

class RecCompiler : public NetworkNotificationHandler {
public:
    // Node names indexed by node id (1-based), for trace tooling
    std::vector<std::string> nodeNames;

    RecCompilerResult compile(const char *graphJson, size_t graphLen,
                              const char *source, size_t sourceLen) {
        RecCompilerResult result;
        const bool edgeTrace = getenv("MF_EDGE") != 0;
        const bool sendTrace = getenv("MF_TRACE") != 0;

        // The queue and network are heap-allocated: 8192 messages x ~520 B/packet
        // and the Network's node/edge tables together exceed the main thread's
        // default stack on embedded-style runners.
        std::unique_ptr<FixedMessageQueue> queue(new FixedMessageQueue());
        NullIO io;
        ComponentRegistry registry;
        std::unique_ptr<Network> network(new Network(&io, queue.get(), &registry));
        network->setNotificationHandler(this);
        if (!registerPureComponents(registry)) {
            result.errors.push_back("component registration failed");
            return result;
        }

        Packet error;
        GraphLoader loader(*network);
        if (loader.load(graphJson, graphLen, error) != MicroFlo::ErrorOk) {
            result.errors.push_back(loadErrorText(error));
            return result;
        }
        nodeNames.clear();
        for (MicroFlo::NodeId id = 1; id <= loader.nodeCount(); id++) {
            const char *nm = loader.nodeName(id);
            nodeNames.push_back(nm ? nm : "");
        }
        recparse_detail::traceNames() = nodeNames;
        Network::deliveryTrace = edgeTrace ? &recparse_detail::deliveryTraceFn : 0;
        if (network->start() != MicroFlo::ErrorOk) {
            result.errors.push_back("network start failed");
            return result;
        }

        MicroFlo::NodeId srcNode = 0, endNode = 0, pumpNode = 0;
        MicroFlo::PortId srcPort = 0, endPort = 0, pumpPort = 0;
        bool isOut = false;
        if (!exportPort(*network, "source", &srcNode, &srcPort, &isOut)
            || !exportPort(*network, "end", &endNode, &endPort, &isOut)
            || !exportPort(*network, "pump", &pumpNode, &pumpPort, &isOut)) {
            result.errors.push_back("compiler graph lacks the source/end/pump exports");
            return result;
        }
        if (exportPort(*network, "out", &outNodeId_, &outPortId_, &isOut) && isOut) {
            network->subscribeToPort(outNodeId_, outPortId_, true);
            donePortId_ = outPortId_ + 1;
            network->subscribeToPort(outNodeId_, donePortId_, true);
        }
        if (exportPort(*network, "errorText", &errNodeId_, &errPortId_, &isOut) && isOut) {
            network->subscribeToPort(errNodeId_, errPortId_, true);
        }
        // Spiral-guard telemetry: subscribe to every outport so the capture
        // sees the full packet stream (NodeId is uint8_t: 256 nodes max)
        for (int n = 0; n < 256; n++) {
            for (int p = 0; p < 8; p++) {
                network->subscribeToPort((MicroFlo::NodeId)n, (MicroFlo::PortId)p, true);
            }
        }

        // Feed the whole source without pumping: the graph's own machinery
        // (SetInit11/TbTopicDone/SetFirstGroup/TbCasePump) owns line pacing.
        for (size_t pos = 0; pos < sourceLen; pos += 255) {
            const size_t n = sourceLen - pos < 255 ? sourceLen - pos : 255;
            if (network->sendMessageTo(srcNode, srcPort, Packet::makeStr(source + pos, n))
                != MicroFlo::ErrorOk) {
                result.errors.push_back("queue full feeding source");
                return result;
            }
            for (int tick = 0; tick < 200; tick++) {
                network->runTick();
            }
        }
            network->sendMessageTo(endNode, endPort, Packet::bang());
            network->sendMessageTo(pumpNode, pumpPort, Packet::bang());
        // A generous tick budget: the machinery is fully self-paced (EOF
        // waits for line completions via a relay-delayed done-side check).
        // Drain until the machinery has been idle for a sustained stretch:
        // a single idle observation can happen while text/Join buffers
        // pieces internally, so require several consecutive spaced-out
        // idle ticks.
        int idleStreak = 0;
        for (int tick = 0; tick < 20000000; tick++) {
            network->runTick();
            if (tick % 64 == 63) {
                if (network->idle()) {
                    if (++idleStreak >= 16) {
                        break;
                    }
                } else {
                    idleStreak = 0;
                }
            }
        }
        Network::deliveryTrace = 0;
        (void)sendTrace;

        result.errors = errors_;
        result.done = doneSeen_;
        std::string doc;
        for (const std::string &chunk : chunks_) {
            doc += chunk;
        }
        result.suiteJson = doc;
        result.ok = errors_.empty() && doneSeen_;
        return result;
    }

private:
    static std::string loadErrorText(const Packet &error) {
        if (error.isStr()) {
            return std::string("graph load failed: ") + std::string(error.asStr(), error.strLength());
        }
        if (error.isBytes()) {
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
                snprintf(buf, sizeof(buf), "graph load failed: %.*s: %.*s",
                         (int)slen, src, (int)mlen, msg);
            } else {
                snprintf(buf, sizeof(buf), "graph load failed");
            }
            return buf;
        }
        return "graph load failed";
    }

    const char *exportPort(Network &net, const char *name, MicroFlo::NodeId *node,
                           MicroFlo::PortId *port, bool *isOut) {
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

    void packetSent(const Message &m, const Component *sender, MicroFlo::PortId senderPort) override {
        (void)senderPort;
        const bool isDocOut = sender && (int)sender->id() == (int)outNodeId_ && (int)senderPort == (int)outPortId_;
        const bool isDocDone = sender && (int)sender->id() == (int)outNodeId_ && (int)senderPort == (int)donePortId_;
        const bool isErrOut = sender && (int)sender->id() == (int)errNodeId_ && (int)senderPort == (int)errPortId_;
        if (isDocOut && m.pkg.isStr()) {
            chunks_.push_back(std::string(m.pkg.asStr(), m.pkg.strLength()));
        } else if (isDocDone && m.pkg.isBang()) {
            doneSeen_ = true;
        } else if (isErrOut && m.pkg.isStr()) {
            errors_.push_back(std::string(m.pkg.asStr(), m.pkg.strLength()));
        }
    }
    void emitDebug(DebugLevel, DebugId) override {}

    std::vector<std::string> chunks_;
    bool doneSeen_ = false;
    std::vector<std::string> errors_;
    MicroFlo::NodeId outNodeId_ = 0;
    MicroFlo::PortId outPortId_ = 0;
    MicroFlo::PortId donePortId_ = 0;
    MicroFlo::NodeId errNodeId_ = 0;
    MicroFlo::PortId errPortId_ = 0;
};

#endif // MICROFLO_RECCOMPILER_H
