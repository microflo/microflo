/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 * MicroFlo may be freely distributed under the MIT license
 *
 * FBP Protocol 2.0 runtime (doc/modernization.md §7). This header defines
 * the transport and capability boundaries plus the protocol constants.
 * The runtime is transport-agnostic: frames are flat positional MsgPack
 * arrays carried by the FbpTransport implementation (Reticulum links on
 * the device path, loopback/UDP in tests).
 */

#ifndef MICROFLO_FBP_RUNTIME_H
#define MICROFLO_FBP_RUNTIME_H

#include "microflo/microflo.h"
#include "microflo/component.hpp"
#include "microflo/graph.hpp"
#include "microflo/graphloader.hpp"
#include "microflo/msgpack.hpp"

namespace MicroFlo {
namespace Runtime {

// §2: the protocol generation
const uint8_t PROTOCOL_VERSION = 2;

// §3: the announce aspect, shared by all FBP runtimes
const char *const ANNOUNCE_ASPECT = "fbp.runtime";

// §4 capability mask bits
namespace Capability {
    const uint8_t GRAPH_READ = 0x01;
    const uint8_t GRAPH_EDIT = 0x02;
    const uint8_t METADATA_SYNC = 0x04;
    const uint8_t TELEMETRY_READ = 0x08;
    const uint8_t COMPONENT_READ = 0x10;
    const uint8_t COMPONENT_WRITE = 0x20;
    const uint8_t LIFECYCLE_CTRL = 0x40;
    const uint8_t ADMIN = 0x80;
}

// §5 limitation codes for 0x17 CMD_OP_REJECTED
namespace Reason {
    const uint8_t UNSPECIFIED = 0x00;
    const uint8_t HARDWARE_CONSTRAINED = 0x01;
    const uint8_t PERMISSION_DENIED = 0x02;
    const uint8_t LINK_SATURATED = 0x03;
    const uint8_t CONCURRENCY_LOCK = 0x04;
    const uint8_t UNSUPPORTED = 0x05;
    const uint8_t UNKNOWN_COMMAND = 0x06;
    const uint8_t MALFORMED = 0x07;
    const uint8_t PAYLOAD_UNSUPPORTED = 0x08;
    const uint8_t STUB = 0x09;
    const uint8_t INVALID_STATE = 0x0a;
    const uint8_t UNKNOWN_TARGET = 0x0b;
}

// §5 op types for 0x14 CMD_CRDT_UPDATE
namespace OpType {
    const uint8_t INSERT_NODE = 0x01;
    const uint8_t INSERT_EDGE = 0x02;
    const uint8_t INSERT_IIP = 0x03;
    const uint8_t TOMBSTONE = 0x04;
    const uint8_t UI_METADATA = 0x05; // dropped by constrained nodes
    const uint8_t INSERT_EXPORT = 0x06;
    const uint8_t INSERT_GROUP = 0x07;
}

// §7 flowtrace event types (the subset this runtime emits)
namespace EventType {
    const uint8_t DATA = 0x01;
    const uint8_t ERROR = 0x04;
    const uint8_t LIFECYCLE = 0x06;
}

// §7 lifecycle transition codes
namespace Lifecycle {
    const uint8_t START = 0x01;
    const uint8_t STOP = 0x02;
    const uint8_t SAFE_MODE = 0x03;
    const uint8_t FAILED = 0x04;
    const uint8_t PAUSED = 0x05;
    const uint8_t RESUMED = 0x06;
}

// §4 limitation codes
namespace Limitation {
    const uint8_t FULL_ACCESS = 0x00;
    const uint8_t HARDWARE_CONSTRAINED = 0x01;
    const uint8_t PERMISSION_DENIED = 0x02;
    const uint8_t LINK_SATURATED = 0x03;
    const uint8_t CONCURRENCY_LOCK = 0x04;
}

// Component kind vocabulary (§6)
namespace Kind {
    const char *const ELEMENTARY = "elementary";
    const char *const SUBGRAPH = "subgraph";
    const char *const STUB = "stub";
}

// Opcodes (the surface this runtime serves. Everything else answers 0x17)
namespace Cmd {
    const uint8_t AUTH_RESPONSE = 0x02;

    const uint8_t CRDT_SYNC_REQ = 0x10;
    const uint8_t CRDT_UP_TO_DATE = 0x11;
    const uint8_t CRDT_STALE_EPOCH = 0x12;
    const uint8_t CRDT_UPDATE = 0x14;
    const uint8_t PLANE_DROP = 0x15;
    const uint8_t PLANE_LIST = 0x16;
    const uint8_t OP_REJECTED = 0x17;

    const uint8_t COMP_SYNC_REQ = 0x20;
    const uint8_t COMP_UP_TO_DATE = 0x21;
    const uint8_t COMP_MANIFEST = 0x22;
    const uint8_t COMP_DETAIL_REQ = 0x23;
    const uint8_t COMP_DETAIL_RES = 0x24;

    const uint8_t PUBSUB_SUB = 0x30;
    const uint8_t FLOWTRACE_CHUNK = 0x32;
    // The over-MDU reply carrier (§7 frame carriage, work document #57):
    // [0x33, rns_resource_token]. The token names a content-addressed
    // Reticulum Resource the client fetches with link.request(token)
    const uint8_t FRAME_REF = 0x33;

    const uint8_t RUN_CTRL = 0x40;
    const uint8_t PACKET_SEND = 0x47;
    const uint8_t GET_STATUS = 0x48;
    const uint8_t STREAM_OPEN = 0x49;
    const uint8_t STREAM_EOT = 0x4A;
}

// The peer identity as the transport reports it (Reticulum link identity
// hash on the device path. Arbitrary in tests)
struct PeerIdentity {
    uint8_t hash[16];
};

// Transport boundary: the runtime pushes frames and resource payloads.
// The transport delivers them and reports link lifecycle + inbound frames.
class FbpTransport {
public:
    virtual ~FbpTransport() {}

    // The peer link's usable payload, or 0 when the transport has no MDU
    // bound (loopback/test transports deliver whole frames): 0 = unlimited.
    // Reticulum links report their negotiated MTU-derived MDU. The protocol
    // floor (§7) is 431 when nothing else is known
    virtual size_t mdu(uintptr_t peer) const { return 0; }

    // A protocol frame (flat MsgPack array) to the peer's link
    virtual void sendFrame(uintptr_t peer, const uint8_t *data, size_t len) = 0;
    // A baseline payload delivered out-of-band (Reticulum Resource on the
    // device path). @hash names it (hex) for the 0x12 reference
    virtual void sendResource(uintptr_t peer, const char *hash, const uint8_t *data, size_t len) = 0;
    // Serve an over-MDU frame as a content-addressed Resource (the 0x33
    // carriage, §7). Writes the resource token (hex, ≤ 65 bytes incl. NUL)
    // and gates every fetch on the given capability bit. Returns false when
    // the transport cannot serve (the table is full). The caller must then
    // not send the carrier
    virtual bool serveResource(uintptr_t peer, const uint8_t *data, size_t len,
                               uint8_t capability, char *outToken, size_t outTokenCap) {
        (void)peer;
        (void)data;
        (void)len;
        (void)capability;
        (void)outToken;
        (void)outTokenCap;
        return false;
    }
    // Consume one buffered upload (the "noflo/upload" path): the
    // single-use bytes a referencing frame (0x47 with the {"rns": token}
    // payload) resolves. Only uploads pushed over the same peer's link
    // resolve. A token is not a capability, but it is not portable across
    // peers either. Returns false when unknown or already consumed
    virtual bool takeUpload(uintptr_t peer, const char *token, uint8_t *out, size_t outCap, size_t &outLen) {
        (void)peer;
        (void)token;
        (void)out;
        (void)outCap;
        (void)outLen;
        return false;
    }
    // Whether the 0x02 handshake waits for the peer's verified identity
    // (zero-trust RNS links) instead of going out at link establishment
    virtual bool handshakeOnIdentify() const { return false; }
};

// §7.3 capability plane boundary. The volvelle firmware supplies the
// Dacar-backed evaluator. MicroFlo ships a permissive default.
class CapabilityEvaluator {
public:
    virtual ~CapabilityEvaluator() {}
    // Given a verified peer identity, produce the granted capability mask
    // and a limitation code. Synchronous, bounded, called on link establishment.
    virtual void evaluate(const PeerIdentity &peer, uint8_t &grantedMask, uint8_t &limitationCode) = 0;
};

// Permissive default evaluator (full access, for development)
class PermissiveCapabilityEvaluator : public CapabilityEvaluator {
public:
    virtual void evaluate(const PeerIdentity &, uint8_t &grantedMask, uint8_t &limitationCode) {
        grantedMask = 0xFF;
        limitationCode = Limitation::FULL_ACCESS;
    }
};


// Wire frame bound. Graph-state frames (registry manifests, baselines)
// exceed the packet value bound. Mesh transports segment or Resource them.
#ifndef MICROFLO_MAX_FRAME_BYTES
#define MICROFLO_MAX_FRAME_BYTES 8192
#endif

// §7 frame carriage: the protocol MDU floor. Every frame family MUST be
// correct at this floor per SPEC §7. A negotiated larger MTU is an optimization.
#ifndef MICROFLO_DEFAULT_MDU
#define MICROFLO_DEFAULT_MDU 431
#endif
// The upload path: over-MDU client payloads (0x25 sources, 0x2a bodies,
// 0x47 payloads) ride link.request(UPLOAD_PATH, bytes) and are buffered
// content-addressed per link, single-use, until a referencing frame consumes them
#ifndef MICROFLO_UPLOAD_PATH
#define MICROFLO_UPLOAD_PATH "noflo/upload"
#endif
#ifndef MICROFLO_MAX_UPLOADS
#define MICROFLO_MAX_UPLOADS 4
#endif
#ifndef MICROFLO_MAX_UPLOAD_BYTES
#define MICROFLO_MAX_UPLOAD_BYTES 1024
#endif
// Served resources (the 0x33 carriage + the 0x12 baseline): bounded, oldest evicted
#ifndef MICROFLO_MAX_SERVED_RESOURCES
#define MICROFLO_MAX_SERVED_RESOURCES 4
#endif
#ifndef MICROFLO_MAX_PEERS
#define MICROFLO_MAX_PEERS 4
#endif
#ifndef MICROFLO_MAX_SUBSCRIPTIONS
#define MICROFLO_MAX_SUBSCRIPTIONS 4
#endif
#ifndef MICROFLO_MAX_EPHEMERAL_PLANES
#define MICROFLO_MAX_EPHEMERAL_PLANES 1
#endif
// Subgraph planes: one per live subgraph instance in any built graph
// (main or ephemeral), registered with deterministic sg/<parent>/<node_id>
// ids at network build. Over-budget instances still run (expansion is
// bounded by MICROFLO_MAX_SUBGRAPH_INSTANCES). Only their plane surface
// (sync, listing, telemetry attribution) is missing.
#ifndef MICROFLO_MAX_SUBGRAPH_PLANES
#define MICROFLO_MAX_SUBGRAPH_PLANES 8
#endif
#ifndef MICROFLO_MAX_STREAMS
#define MICROFLO_MAX_STREAMS 8
#endif

class GraphModel;

// The FBP 2.0 runtime. Owns the main plane and the bounded ephemeral
// fixture planes (§7.7), serves the opcode surface over the transport,
// and drives network rebuilds through the standard GraphLoader.
class FbpRuntime : public NetworkNotificationHandler {
public:
    FbpRuntime(IO *io, MessageQueue &mainQueue, ComponentRegistry &registry,
               FbpTransport &transport, CapabilityEvaluator &capabilities);
    // Two-phase construction: attach the transport after building the
    // runtime (the transport references the runtime back)
    FbpRuntime(IO *io, MessageQueue &mainQueue, ComponentRegistry &registry);
    ~FbpRuntime();
    void attachTransport(FbpTransport &transport, CapabilityEvaluator &capabilities) {
        transport_ = &transport;
        capabilities_ = &capabilities;
    }

    // Transport callbacks
    void onLinkEstablished(uintptr_t peer, const PeerIdentity &identity);
    // §4: the 0x02 handshake rides on a VERIFIED identity: send when the
    // client's identify() arrives (avoids racing the client's listener)
    void onRemoteIdentified(uintptr_t peer);
    void sendPendingHandshake(uintptr_t peer);
    void onLinkDropped(uintptr_t peer);
    void onFrame(uintptr_t peer, const uint8_t *data, size_t len);

    // NetworkNotificationHandler: DATA telemetry from the plane networks
    virtual void packetSent(const Message &m, const Component *sender, MicroFlo::PortId senderPort);
    virtual void emitDebug(DebugLevel level, DebugId id);

    // Periodic poll: telemetry flush cadence is runtime policy (§7)
    void poll();

    // The node name advertised in the handshake metadata
    void setNodeName(const char *name);

    // Loading the boot graph into the main plane (device boot contract)
    bool loadMainGraph(const char *json, size_t len);

    // Introspection: the subgraph plane tree registered by the last network
    // rebuild (embedder/testing surface). Deterministic sg/<parent>/<node>
    // ids, one per live subgraph instance across all planes.
    int subgraphPlaneCount() const;
    const char *subgraphPlaneId(int i) const;
    const char *subgraphPlaneParent(int i) const;
    const char *subgraphPlaneNode(int i) const;
    const char *subgraphPlaneComponent(int i) const;

private:
    struct Peer {
        bool used;
        uintptr_t id;
        PeerIdentity identity;
        uint8_t grantedMask;
        uint8_t limitationCode;
        bool handshakePending;
    };

    struct Subscription {
        bool used;
        uint32_t subId;
        bool subIdIsStr;
        char subIdStr[65];
        uintptr_t peer;
        uint32_t flushIntervalMs;
    };

    // A client stream held open on an exported inport (0x49/0x4A): the
    // reference attaches a driver socket so the network's end predicate
    // never fires while the stream is open. This engine has no EOT-driven
    // auto-stop, so the state is bookkeeping. The port stays connected
    // across 0x47 packets until the EOT
    struct Stream {
        bool used;
        int planeIdx; // index into planes_
        char port[MICROFLO_MAX_EXPORT_NAME + 1];
    };

    struct Plane {
        bool used;
        bool ephemeral;
        bool subgraph; // runtime-minted sg/ plane: view over the parent's network
        char id[MICROFLO_MAX_NODE_NAME + 1]; // empty = main
        GraphModel *model;
        Network *network;
        FixedMessageQueue *queue;
        bool running;
        char epoch[65];
        int mintCount; // synthetic entity ids for nil-id export ops
        // NodeId-1 -> graph model entity id (refreshed at rebuild)
        char nodeIds[MICROFLO_MAX_NODES][MICROFLO_MAX_NODE_NAME + 1];

        // Subgraph planes only: position in the plane tree and the wiring of
        // the instance this plane is a view over
        int parentPlaneIdx; // the owner instance's plane, else the graph's root plane
        int rootPlaneIdx;   // the plane whose graph the expansion ran on
        char instancePath[MICROFLO_MAX_NODE_NAME + 1]; // dotted path from the root graph
        char instanceLeaf[MICROFLO_MAX_NODE_NAME + 1]; // node id in the parent graph
        char component[MICROFLO_MAX_COMPONENT_NAME + 1];
        SubgraphPortWire portWires[MICROFLO_MAX_SUBGRAPH_PORTS]; // index-parallel to the def's ports
        uint8_t portWireCount;
    };

    void handleFrame(Peer &peer, const uint8_t *data, size_t len);
    void sendRejected(uintptr_t peer, uint8_t rejectedCmd, const char *planeId,
                      uint8_t reason, const char *message);
    // The peer's granted capability check, exposed for the transport's
    // capability-gated resource fetches (the 0x33 carriage, §7)
public:
    bool hasCapability(uintptr_t peer, uint8_t bit);
private:
    // §7 frame carriage: frames over the peer's MDU ride a content-addressed
    // Resource answered with [0x33, token]. The token's every fetch is
    // capability-gated on the referenced command family
    void sendCarried(uintptr_t peer, const uint8_t *data, size_t len, uint8_t capability);
    void sendHandshake(Peer &peer);
    void broadcastFrame(const uint8_t *data, size_t len, uintptr_t exceptPeer);
    bool transportReady() const { return transport_ != 0; }
    void initCommon();

    Plane *mainPlane();
    Plane *resolvePlane(const char *planeId, bool materialize, uint8_t &reason);
    void rebuildPlane(Plane &plane);
    void refreshEpoch(Plane &plane);
    const char *modelIdOf(const Plane &plane, MicroFlo::NodeId nodeId) const;

    // Subgraph plane tree: registration/reconciliation at network build
    // (deterministic sg/<parent>/<node_id> ids), plus endpoint resolution
    // through instance wirings (parent-graph ports re-target into the
    // expanded children)
    void reconcileSubgraphPlanes(Plane &parent, const SubgraphWiringTable &wirings);
    void fillSubgraphPlane(Plane &plane, const SubgraphWiring &wiring,
                           int parentPlaneIdx, int rootPlaneIdx, const char *planeId);
    void dropSubgraphPlane(Plane &plane);
    Plane *findSubgraphPlane(const char *planeId);
    Plane *findOwnedSubgraphPlane(int rootPlaneIdx, const char *instancePath);
    int firstSubgraphPlaneIdx() const { return 1 + MICROFLO_MAX_EPHEMERAL_PLANES; }
    bool resolveModelEndpoint(const Plane &plane, const SubgraphWiringTable *wirings,
                              const char *nodeIdStr, const char *portStr, bool wantOutport,
                              MicroFlo::NodeId &outNode, MicroFlo::PortId &outPort) const;
    bool adoptModelFromJson(GraphModel &model, const char *json, size_t len);

    // opcode handlers (peer pre-validated)
    void handleSyncReq(Peer &peer, MsgPack::Reader &args);
    void handleUpdate(Peer &peer, MsgPack::Reader &args);
    void handlePlaneDrop(Peer &peer, MsgPack::Reader &args);
    void handlePlaneList(Peer &peer);
    void handleCompSyncReq(Peer &peer, MsgPack::Reader &args);
    void handleCompDetailReq(Peer &peer, MsgPack::Reader &args);
    void handlePubsubSub(Peer &peer, MsgPack::Reader &args);
    void handleRunCtrl(Peer &peer, MsgPack::Reader &args);
    void handlePacketSend(Peer &peer, MsgPack::Reader &args);
    void handleStreamOpen(Peer &peer, MsgPack::Reader &args);
    void handleStreamEot(Peer &peer, MsgPack::Reader &args);
    void clearStreamsForPlane(int planeIdx);
    void handleGetStatus(Peer &peer);

    // telemetry
    void recordData(const Plane &plane, const Component *sender,
                    MicroFlo::PortId senderPort, const Packet &pkt);
    void recordLifecycle(uint8_t transition, Plane &plane);
    void flushTelemetry();
    // Effective-plane attribution (§5): a send belongs to the subgraph
    // plane whose instance contains the sender, and also to each ancestor
    // plane whose model edge carries it across the instance boundary
    void emitDataEvents(Plane &plane, const char *modelId, const char *portName,
                        const Packet &pkg, bool nilFallback);
    Plane *owningPlaneOf(const Component &sender);

    Peer *findPeer(uintptr_t id);
    bool hasCapability(const Peer &peer, uint8_t bit) const;

    struct Impl;
    Impl *impl_;

    IO *io_;
    MessageQueue &mainQueue_;
    ComponentRegistry &registry_;
    FbpTransport *transport_;
    CapabilityEvaluator *capabilities_;

    char nodeName_[MICROFLO_MAX_NODE_NAME + 1];
    Peer peers_[MICROFLO_MAX_PEERS];
    Subscription subs_[MICROFLO_MAX_SUBSCRIPTIONS];
    Stream streams_[MICROFLO_MAX_STREAMS];

    Plane *planes_;
    int planeCount_;

    const Plane *subgraphPlaneAt(int i) const;

    long lastFlushMs_;
};

} // namespace Runtime
} // namespace MicroFlo

#endif // MICROFLO_FBP_RUNTIME_H
