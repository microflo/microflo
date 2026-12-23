/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 * MicroFlo may be freely distributed under the MIT license
 *
 * FBP Protocol 2.0 runtime implementation (doc/modernization.md §7).
 * Frames are flat positional MsgPack arrays (§1), decoded defensively:
 * malformed frames answer 0x17 MALFORMED, never decoded speculatively
 * past the value boundary, never crash. Unknown opcodes answer 0x17
 * UNKNOWN_COMMAND. Known-but-unserved commands answer 0x17 UNSUPPORTED.
 * Silence never carries semantics.
 *
 * Frame encoding uses the engine's bounded MsgPack subset codec rather
 * than the hideakitai/MsgPack dependency named in §7.6: the frames are
 * flat positional arrays of value-model scalars, which the bounded codec
 * serves without heap use on the data path. The hideakitai dependency
 * stays pinned for microReticulum.
 */

#include "Runtime.hpp"
#include "GraphModel.hpp"

#include "microflo/graphloader.hpp"
#include "microflo/msgpack.hpp"
#include "microflo/version.hpp"

#include <SHA256.h>
#include <ArduinoJson.h>
#include <string.h>
#include <stdio.h>

namespace MicroFlo {
namespace Runtime {

// Bounded telemetry event buffer. DATA events are stored structured and
// encoded at flush (§7: cadence is runtime policy)
#ifndef MICROFLO_TELEMETRY_EVENTS
#define MICROFLO_TELEMETRY_EVENTS 16
#endif

namespace {

// A value at the reader's position -> Packet under the value model.
// Array/Map values become their own MsgPack encoding in a Bytes packet
// (the decoded-value graph-port representation, volvelle §1).
Packet packetFromValue(MsgPack::Reader &r)
{
    switch (r.peek()) {
    case MsgPack::Type::Nil: {
        if (r.readNil()) {
            return Packet::bang(); // FBP null = bang
        }
        break;
    }
    case MsgPack::Type::Bool: {
        bool b = false;
        if (r.readBool(b)) {
            return Packet::makeBool(b);
        }
        break;
    }
    case MsgPack::Type::Int: {
        int32_t v = 0;
        if (r.readInt(v)) {
            return Packet::makeInt(v);
        }
        break;
    }
    case MsgPack::Type::Float: {
        double d = 0;
        if (r.readFloat(d)) {
            if (d == (double)((int32_t)d)) {
                return Packet::makeInt((int32_t)d);
            }
        }
        return Packet(); // fractional: outside the value model
    }
    case MsgPack::Type::Str: {
        const char *s = 0;
        size_t len = 0;
        if (r.readStr(s, len)) {
            if (len > MICROFLO_MAX_STR_BYTES) {
                return Packet(); // over the port bound
            }
            return Packet::makeStr(s, len);
        }
        break;
    }
    case MsgPack::Type::Bin: {
        const uint8_t *d = 0;
        size_t len = 0;
        if (r.readBin(d, len) && len <= MICROFLO_MAX_PACKET_BYTES) {
            return Packet::makeBytes(d, len);
        }
        return Packet();
    }
    case MsgPack::Type::Array:
    case MsgPack::Type::Map: {
        const size_t start = r.position();
        if (r.skip()) {
            return Packet::makeBytes(r.base() + start, r.position() - start);
        }
        break;
    }
    default:
        break;
    }
    return Packet(); // outside the value model / malformed
}

void writePacketValue(MsgPack::Writer &w, const Packet &p)
{
    switch (p.type()) {
    case Packet::Type::Bang:
        w.putNil();
        break;
    case Packet::Type::Bool:
        w.putBool(p.asBool());
        break;
    case Packet::Type::Int:
        w.putInt(p.asInt());
        break;
    case Packet::Type::Str:
        w.putStr(p.asStr(), p.strLength());
        break;
    case Packet::Type::Bytes:
        w.putRaw(p.asBytes(), p.bytesLength());
        break;
    default:
        w.putNil();
        break;
    }
}

void writeRef(MsgPack::Writer &w, const char *node, const char *port)
{
    w.putArrayHeader(2);
    if (node[0]) {
        w.putStr(node, strlen(node));
        w.putStr(port, strlen(port));
    } else {
        w.putNil();
        w.putNil();
    }
}

} // namespace

// Per-runtime scratch and telemetry state (single-threaded cooperative)
struct FbpRuntime::Impl {
    uint8_t lastFrame[MICROFLO_MAX_PACKET_BYTES];
    size_t lastFrameLen;
    struct TelEvent {
        uint8_t type;
        Plane *plane; // the plane the event belongs to (chunks group by it)
        char srcNode[MICROFLO_MAX_NODE_NAME + 1];
        char srcPort[MICROFLO_MAX_PORT_NAME + 1];
        char tgtNode[MICROFLO_MAX_NODE_NAME + 1];
        char tgtPort[MICROFLO_MAX_PORT_NAME + 1];
        bool hasTgt;
        Packet pkt;
    };

    TelEvent events[MICROFLO_TELEMETRY_EVENTS];
    int eventCount;
    Plane *activePlane;
    long bootMs;
};

// ---------------------------------------------------------------------------
FbpRuntime::FbpRuntime(IO *io, MessageQueue &mainQueue, ComponentRegistry &registry,
                       FbpTransport &transport, CapabilityEvaluator &capabilities)
    : io_(io)
    , mainQueue_(mainQueue)
    , registry_(registry)
    , transport_(&transport)
    , capabilities_(&capabilities)
    , planes_(0)
    , planeCount_(0)
    , lastFlushMs_(0)
{
    impl_ = new Impl();
    impl_->eventCount = 0;
    impl_->activePlane = 0;
    impl_->lastFrameLen = 0;
    impl_->bootMs = io->TimerCurrentMs();
    nodeName_[0] = '\0';
    for (int i = 0; i < MICROFLO_MAX_PEERS; i++) {
        peers_[i].used = false;
        peers_[i].id = 0;
        peers_[i].grantedMask = 0;
        peers_[i].limitationCode = 0;
        peers_[i].handshakePending = false;
    }
    for (int i = 0; i < MICROFLO_MAX_SUBSCRIPTIONS; i++) {
        subs_[i].used = false;
        subs_[i].subId = 0;
        subs_[i].subIdIsStr = false;
        subs_[i].subIdStr[0] = '\0';
        subs_[i].peer = 0;
        subs_[i].flushIntervalMs = 0;
    }
    for (int i = 0; i < MICROFLO_MAX_STREAMS; i++) {
        streams_[i].used = false;
        streams_[i].planeIdx = -1;
        streams_[i].port[0] = '\0';
    }

    planeCount_ = 1 + MICROFLO_MAX_EPHEMERAL_PLANES + MICROFLO_MAX_SUBGRAPH_PLANES;
    planes_ = new Plane[planeCount_];
    for (int i = 0; i < planeCount_; i++) {
        planes_[i].used = false;
        planes_[i].ephemeral = i > 0 && i < firstSubgraphPlaneIdx();
        planes_[i].subgraph = false;
        planes_[i].parentPlaneIdx = -1;
        planes_[i].rootPlaneIdx = -1;
        planes_[i].instancePath[0] = '\0';
        planes_[i].instanceLeaf[0] = '\0';
        planes_[i].component[0] = '\0';
        planes_[i].portWireCount = 0;
        planes_[i].id[0] = '\0';
        planes_[i].model = 0;
        planes_[i].network = 0;
        planes_[i].queue = 0;
        planes_[i].running = false;
        planes_[i].epoch[0] = '\0';
        planes_[i].mintCount = 0;
        for (int n = 0; n < MICROFLO_MAX_NODES; n++) {
            planes_[i].nodeIds[n][0] = '\0';
        }
    }
    // The main plane always exists
    planes_[0].used = true;
    planes_[0].model = new GraphModel(registry_);
    planes_[0].network = new Network(io, &mainQueue, &registry_);
    planes_[0].network->setNotificationHandler(this);
    refreshEpoch(planes_[0]);
}

FbpRuntime::FbpRuntime(IO *io, MessageQueue &mainQueue, ComponentRegistry &registry)
    : io_(io)
    , mainQueue_(mainQueue)
    , registry_(registry)
    , transport_(0)
    , capabilities_(0)
    , planes_(0)
    , planeCount_(0)
    , lastFlushMs_(0)
{
    initCommon();
}

void FbpRuntime::initCommon()
{
    impl_ = new Impl();
    impl_->eventCount = 0;
    impl_->activePlane = 0;
    impl_->bootMs = io_->TimerCurrentMs();
    impl_->lastFrameLen = 0;
    nodeName_[0] = '\0';
    for (int i = 0; i < MICROFLO_MAX_PEERS; i++) {
        peers_[i].used = false;
        peers_[i].id = 0;
        peers_[i].grantedMask = 0;
        peers_[i].limitationCode = 0;
        peers_[i].handshakePending = false;
    }
    for (int i = 0; i < MICROFLO_MAX_SUBSCRIPTIONS; i++) {
        subs_[i].used = false;
        subs_[i].subId = 0;
        subs_[i].subIdIsStr = false;
        subs_[i].subIdStr[0] = '\0';
        subs_[i].peer = 0;
        subs_[i].flushIntervalMs = 0;
    }

    planeCount_ = 1 + MICROFLO_MAX_EPHEMERAL_PLANES + MICROFLO_MAX_SUBGRAPH_PLANES;
    planes_ = new Plane[planeCount_];
    for (int i = 0; i < planeCount_; i++) {
        planes_[i].used = false;
        planes_[i].ephemeral = i > 0 && i < firstSubgraphPlaneIdx();
        planes_[i].subgraph = false;
        planes_[i].parentPlaneIdx = -1;
        planes_[i].rootPlaneIdx = -1;
        planes_[i].instancePath[0] = '\0';
        planes_[i].instanceLeaf[0] = '\0';
        planes_[i].component[0] = '\0';
        planes_[i].portWireCount = 0;
        planes_[i].id[0] = '\0';
        planes_[i].model = 0;
        planes_[i].network = 0;
        planes_[i].queue = 0;
        planes_[i].running = false;
        planes_[i].epoch[0] = '\0';
        planes_[i].mintCount = 0;
        for (int n = 0; n < MICROFLO_MAX_NODES; n++) {
            planes_[i].nodeIds[n][0] = '\0';
        }
    }
    // The main plane always exists
    planes_[0].used = true;
    planes_[0].model = new GraphModel(registry_);
    planes_[0].network = new Network(io_, &mainQueue_, &registry_);
    planes_[0].network->setNotificationHandler(this);
    refreshEpoch(planes_[0]);
}

FbpRuntime::~FbpRuntime()
{
    for (int i = 0; i < planeCount_; i++) {
        delete planes_[i].model;
        // Subgraph planes are views over their parent's network and queue:
        // only the model is theirs
        if (!planes_[i].subgraph) {
            delete planes_[i].network;
            delete planes_[i].queue;
        }
    }
    delete[] planes_;
    delete impl_;
}

void FbpRuntime::setNodeName(const char *name)
{
    strncpy(nodeName_, name ? name : "", MICROFLO_MAX_NODE_NAME);
    nodeName_[MICROFLO_MAX_NODE_NAME] = '\0';
}

int FbpRuntime::subgraphPlaneCount() const
{
    int n = 0;
    for (int i = firstSubgraphPlaneIdx(); i < planeCount_; i++) {
        if (planes_[i].used && planes_[i].subgraph) {
            n++;
        }
    }
    return n;
}

const FbpRuntime::Plane *FbpRuntime::subgraphPlaneAt(int i) const
{
    int n = 0;
    for (int k = firstSubgraphPlaneIdx(); k < planeCount_; k++) {
        if (planes_[k].used && planes_[k].subgraph) {
            if (n == i) {
                return &planes_[k];
            }
            n++;
        }
    }
    return 0;
}

const char *FbpRuntime::subgraphPlaneId(int i) const
{
    const Plane *p = subgraphPlaneAt(i);
    return p ? p->id : "";
}

const char *FbpRuntime::subgraphPlaneParent(int i) const
{
    const Plane *p = subgraphPlaneAt(i);
    if (!p || p->parentPlaneIdx < 0 || p->parentPlaneIdx >= planeCount_) {
        return "";
    }
    const Plane &parent = planes_[p->parentPlaneIdx];
    return parent.id[0] ? parent.id : "main";
}

const char *FbpRuntime::subgraphPlaneNode(int i) const
{
    const Plane *p = subgraphPlaneAt(i);
    return p ? p->instanceLeaf : "";
}

const char *FbpRuntime::subgraphPlaneComponent(int i) const
{
    const Plane *p = subgraphPlaneAt(i);
    return p ? p->component : "";
}

bool FbpRuntime::loadMainGraph(const char *json, size_t len)
{
    Plane &main = planes_[0];
    Packet err;
    GraphLoader loader(*main.network);
    if (loader.load(json, len, err) != MicroFlo::ErrorOk) {
        return false;
    }
    // Adopt the loaded graph into the model: the loader's JSON is the
    // canonical shape the model serializes to. Subgraph components are
    // model entities like any other. rebuildPlane expands them.
    if (!adoptModelFromJson(*main.model, json, len)) {
        return false;
    }
    rebuildPlane(main);
    return true;
}

// ---------------------------------------------------------------------------
// peers + capabilities

FbpRuntime::Peer *FbpRuntime::findPeer(uintptr_t id)
{
    for (int i = 0; i < MICROFLO_MAX_PEERS; i++) {
        if (peers_[i].used && peers_[i].id == id) {
            return &peers_[i];
        }
    }
    return 0;
}

bool FbpRuntime::hasCapability(const Peer &peer, uint8_t bit) const
{
    return (peer.grantedMask & bit) != 0;
}

bool FbpRuntime::hasCapability(uintptr_t peerId, uint8_t bit)
{
    const Peer *peer = findPeer(peerId);
    return peer && peer->used && hasCapability(*peer, bit);
}

void FbpRuntime::sendCarried(uintptr_t peer, const uint8_t *data, size_t len, uint8_t capability)
{
    const size_t bound = transport_->mdu(peer);
    if (bound == 0 || len <= bound) {
        // Inline fits (or the transport has no MDU bound: loopback frames
        // are unlimited)
        transport_->sendFrame(peer, data, len);
        return;
    }
    char token[65];
    if (!transport_->serveResource(peer, data, len, capability, token, sizeof(token))) {
        // Cannot serve: the resource table is full. A rejection beats a
        // truncated frame. The client re-requests after a flush
        sendRejected(peer, 0, 0, Reason::LINK_SATURATED, "resource table full");
        return;
    }
    // [0x33, rns_resource_token]
    uint8_t buf[80];
    MsgPack::Writer w(buf, sizeof(buf));
    w.putArrayHeader(2);
    w.putInt(Cmd::FRAME_REF);
    w.putStr(token, strlen(token));
    if (w.ok()) {
        transport_->sendFrame(peer, buf, w.size());
    }
}

void FbpRuntime::onLinkEstablished(uintptr_t peerId, const PeerIdentity &identity)
{
    Peer *peer = findPeer(peerId);
    if (!peer) {
        for (int i = 0; i < MICROFLO_MAX_PEERS; i++) {
            if (!peers_[i].used) {
                peer = &peers_[i];
                break;
            }
        }
    }
    if (!peer) {
        return; // peer table full: the link exists but stays unserved
    }
    peer->used = true;
    peer->id = peerId;
    peer->identity = identity;
    peer->handshakePending = transport_ && transport_->handshakeOnIdentify();
    if (capabilities_) {
        capabilities_->evaluate(identity, peer->grantedMask, peer->limitationCode);
    } else {
        peer->grantedMask = 0;
        peer->limitationCode = Limitation::PERMISSION_DENIED;
    }
    if (!peer->handshakePending) {
        sendHandshake(*peer);
    }
}

void FbpRuntime::onRemoteIdentified(uintptr_t peerId)
{
    Peer *peer = findPeer(peerId);
    if (peer && peer->used && peer->handshakePending) {
        sendHandshake(*peer);
    }
}

void FbpRuntime::sendPendingHandshake(uintptr_t peerId)
{
    onRemoteIdentified(peerId);
}

void FbpRuntime::onLinkDropped(uintptr_t peerId)
{
    Peer *peer = findPeer(peerId);
    if (peer) {
        peer->used = false;
        peer->handshakePending = false;
    }
    for (int i = 0; i < MICROFLO_MAX_SUBSCRIPTIONS; i++) {
        if (subs_[i].used && subs_[i].peer == peerId) {
            subs_[i].used = false;
        }
    }
}

void FbpRuntime::sendHandshake(Peer &peer)
{
    peer.handshakePending = false;
    // [0x02, protocol_version, granted_mask, limitation_code,
    //  runtime_metadata, advertised_mask]
    const uint8_t advertised = Capability::GRAPH_READ | Capability::GRAPH_EDIT
        | Capability::TELEMETRY_READ | Capability::COMPONENT_READ
        | Capability::LIFECYCLE_CTRL;

    uint8_t buf[MICROFLO_MAX_PACKET_BYTES];
    MsgPack::Writer w(buf, sizeof(buf));
    w.putArrayHeader(6);
    w.putInt(Cmd::AUTH_RESPONSE);
    w.putInt(PROTOCOL_VERSION);
    w.putInt(peer.grantedMask);
    w.putInt(peer.limitationCode);
    w.putMapHeader(6);
    w.putStr("type", 4);
    w.putStr("microflo", 8);
    w.putStr("label", 5);
    w.putStr(nodeName_, strlen(nodeName_));
    w.putStr("version", 7);
    w.putStr(MICROFLO_VERSION, strlen(MICROFLO_VERSION));
    w.putStr("planes", 6);
    w.putStr("ephemeral", 9);
    w.putStr("value_model", 11);
    w.putStr("volvelle", strlen("volvelle"));
    w.putStr("source", 6);
    w.putBool(false);
    w.putInt(advertised);
    if (w.ok() && transportReady()) {
        transport_->sendFrame(peer.id, buf, w.size());
    }
}

void FbpRuntime::sendRejected(uintptr_t peer, uint8_t rejectedCmd, const char *planeId,
                              uint8_t reason, const char *message)
{
    // [0x17, rejected_cmd, plane_id, detail]. Detail is {reason, message?}
    uint8_t buf[MICROFLO_MAX_PACKET_BYTES];
    MsgPack::Writer w(buf, sizeof(buf));
    w.putArrayHeader(4);
    w.putInt(Cmd::OP_REJECTED);
    w.putInt(rejectedCmd);
    if (planeId && planeId[0]) {
        w.putStr(planeId, strlen(planeId));
    } else {
        w.putNil();
    }
    w.putMapHeader(message ? 2 : 1);
    w.putStr("reason", 6);
    w.putInt(reason);
    if (message) {
        w.putStr("message", 7);
        w.putStr(message, strlen(message));
    }
    if (w.ok() && transportReady()) {
        transport_->sendFrame(peer, buf, w.size());
    }
}

void FbpRuntime::broadcastFrame(const uint8_t *data, size_t len, uintptr_t exceptPeer)
{
    if (!transportReady()) {
        return;
    }
    for (int i = 0; i < MICROFLO_MAX_PEERS; i++) {
        if (peers_[i].used && peers_[i].id != exceptPeer) {
            transport_->sendFrame(peers_[i].id, data, len);
        }
    }
}

// ---------------------------------------------------------------------------
// planes

FbpRuntime::Plane *FbpRuntime::mainPlane()
{
    return &planes_[0];
}

FbpRuntime::Plane *FbpRuntime::resolvePlane(const char *planeId, bool materialize, uint8_t &reason)
{
    if (!planeId || planeId[0] == '\0') {
        return mainPlane();
    }
    if (strncmp(planeId, "sg/", 3) == 0) {
        // The sg/ namespace is runtime-reserved (§5): planes are minted at
        // network build and never materialized from client traffic. An id
        // outside the current tree answers UNSUPPORTED.
        Plane *p = findSubgraphPlane(planeId);
        if (!p) {
            reason = Reason::UNSUPPORTED;
        }
        return p;
    }
    for (int i = 1; i < firstSubgraphPlaneIdx(); i++) {
        if (planes_[i].used && strcmp(planes_[i].id, planeId) == 0) {
            return &planes_[i];
        }
    }
    if (!materialize) {
        reason = Reason::UNKNOWN_TARGET;
        return 0;
    }
    // Materialize a fresh ephemeral plane on first sync/op (§5)
    for (int i = 1; i < firstSubgraphPlaneIdx(); i++) {
        if (!planes_[i].used) {
            planes_[i].used = true;
            strncpy(planes_[i].id, planeId, MICROFLO_MAX_NODE_NAME);
            planes_[i].id[MICROFLO_MAX_NODE_NAME] = '\0';
            planes_[i].model = new GraphModel(registry_);
            planes_[i].queue = new FixedMessageQueue();
            planes_[i].network = new Network(io_, planes_[i].queue, &registry_);
            planes_[i].network->setNotificationHandler(this);
            planes_[i].running = false;
            planes_[i].epoch[0] = '\0';
        planes_[i].mintCount = 0;
            return &planes_[i];
        }
    }
    reason = Reason::HARDWARE_CONSTRAINED; // plane budget exhausted
    return 0;
}

FbpRuntime::Plane *FbpRuntime::findSubgraphPlane(const char *planeId)
{
    if (!planeId) {
        return 0;
    }
    for (int i = firstSubgraphPlaneIdx(); i < planeCount_; i++) {
        if (planes_[i].used && strcmp(planes_[i].id, planeId) == 0) {
            return &planes_[i];
        }
    }
    return 0;
}

bool FbpRuntime::adoptModelFromJson(GraphModel &model, const char *json, size_t len)
{
    JsonDocument doc;
    if (deserializeJson(doc, json, len)) {
        return false;
    }
    if (!doc["processes"].is<JsonObject>()) {
        return false;
    }
    model.reset();
    int autoId = 0;
    for (JsonPair kv : doc["processes"].as<JsonObject>()) {
        if (model.addNode(kv.key().c_str(), kv.value()["component"].as<const char *>())
            != GraphModel::OpError::Ok) {
            return false;
        }
    }
    JsonVariant connectionsVar = doc["connections"];
    if (!connectionsVar.isNull() && connectionsVar.is<JsonArray>()) {
        for (JsonVariant c : connectionsVar.as<JsonArray>()) {
            JsonObject conn = c.as<JsonObject>();
            char idBuf[MICROFLO_MAX_NODE_NAME + 8];
            snprintf(idBuf, sizeof(idBuf), "w%d", autoId++);
            if (!conn["tgt"]["process"].is<const char *>()
                    || !conn["tgt"]["port"].is<const char *>()) {
                return false;
            }
            if (!conn["src"].isNull()) {
                if (!conn["src"]["process"].is<const char *>()
                        || !conn["src"]["port"].is<const char *>()) {
                    return false;
                }
                if (model.addEdge(idBuf,
                                  conn["src"]["process"].as<const char *>(),
                                  conn["src"]["port"].as<const char *>(),
                                  conn["tgt"]["process"].as<const char *>(),
                                  conn["tgt"]["port"].as<const char *>())
                    != GraphModel::OpError::Ok) {
                    return false;
                }
            } else {
                // IIP: the data rides at the connection root
                JsonVariant d = conn["data"];
                Packet p;
                if (d.is<bool>()) {
                    p = Packet::makeBool(d.as<bool>());
                } else if (d.is<const char *>()) {
                    const char *s = d.as<const char *>();
                    if (strlen(s) > MICROFLO_MAX_STR_BYTES) {
                        return false;
                    }
                    p = Packet::makeStr(s, strlen(s));
                } else if (d.is<double>()) {
                    const double v = d.as<double>();
                    p = (v == (double)((int32_t)v)) ? Packet::makeInt((int32_t)v) : Packet();
                } else if (d.isNull()) {
                    p = Packet::bang();
                }
                if (!p.isData()) {
                    return false;
                }
                if (model.addIip(idBuf,
                                 conn["tgt"]["process"].as<const char *>(),
                                 conn["tgt"]["port"].as<const char *>(), p)
                    != GraphModel::OpError::Ok) {
                    return false;
                }
            }
        }
    }
    for (const char *direction : { "inports", "outports" }) {
        JsonVariant exportsVar = doc[direction];
        if (exportsVar.isNull()) {
            continue;
        }
        if (!exportsVar.is<JsonObject>()) {
            return false;
        }
        const bool isOutport = (strcmp(direction, "outports") == 0);
        for (JsonPair kv : exportsVar.as<JsonObject>()) {
            JsonObject portDef = kv.value();
            if (!portDef["process"].is<const char *>() || !portDef["port"].is<const char *>()) {
                return false;
            }
            char idBuf[MICROFLO_MAX_NODE_NAME + 8];
            snprintf(idBuf, sizeof(idBuf), "w%d", autoId++);
            if (model.addExport(idBuf, isOutport, kv.key().c_str(),
                                portDef["process"].as<const char *>(),
                                portDef["port"].as<const char *>()) != GraphModel::OpError::Ok) {
                return false;
            }
        }
    }
    return true;
}

bool FbpRuntime::resolveModelEndpoint(const Plane &plane, const SubgraphWiringTable *wirings,
                                      const char *nodeIdStr, const char *portStr, bool wantOutport,
                                      MicroFlo::NodeId &outNode, MicroFlo::PortId &outPort) const
{
    // A plain node of this plane's graph
    for (MicroFlo::NodeId n = Network::firstNodeId; n < MICROFLO_MAX_NODES; n++) {
        if (plane.nodeIds[n][0] && strcmp(plane.nodeIds[n], nodeIdStr) == 0) {
            outNode = n;
            outPort = wantOutport ? plane.network->outPortIndex(n, portStr)
                                  : plane.network->inPortIndex(n, portStr);
            return outPort >= 0;
        }
    }

    // A subgraph instance: re-target through the instance's exported ports
    // (index-parallel to the definition's interface table)
    auto throughWiring = [&](const char *component, const SubgraphPortWire *wires, uint8_t wireCount) -> bool {
        const MicroFlo::SubgraphDef *def = registry_.findSubgraph(component);
        if (!def) {
            return false;
        }
        for (uint8_t i = 0; i < def->inPortCount + def->outPortCount && i < wireCount; i++) {
            const MicroFlo::PortMeta &pm = def->ports[i];
            const bool isOutport = (i >= def->inPortCount);
            if (isOutport != wantOutport || !MicroFlo::componentIdEquals(pm.name, portStr)) {
                continue;
            }
            outNode = wires[i].node;
            outPort = wires[i].port;
            return true;
        }
        return false;
    };

    if (wirings) {
        for (int i = 0; i < wirings->count(); i++) {
            const SubgraphWiring &w = wirings->at(i);
            if (strcmp(w.instancePath, nodeIdStr) == 0) {
                return throughWiring(w.component, w.ports, w.portCount);
            }
        }
        return false;
    }
    const int parentIdx = (int)(&plane - planes_);
    for (int i = firstSubgraphPlaneIdx(); i < planeCount_; i++) {
        const Plane &p = planes_[i];
        if (p.used && p.subgraph && p.parentPlaneIdx == parentIdx
                && strcmp(p.instanceLeaf, nodeIdStr) == 0) {
            return throughWiring(p.component, p.portWires, p.portWireCount);
        }
    }
    return false;
}

void FbpRuntime::dropSubgraphPlane(Plane &plane)
{
    clearStreamsForPlane((int)(&plane - planes_));
    delete plane.model;
    plane.model = 0;
    // network/queue are shared with the root plane, never owned here: the
    // destructor frees them once from the owning slot
    plane.network = 0;
    plane.queue = 0;
    plane.used = false;
    plane.subgraph = false;
    plane.id[0] = '\0';
    plane.instancePath[0] = '\0';
    plane.instanceLeaf[0] = '\0';
    plane.component[0] = '\0';
    plane.portWireCount = 0;
    plane.parentPlaneIdx = -1;
    plane.rootPlaneIdx = -1;
}

FbpRuntime::Plane *FbpRuntime::findOwnedSubgraphPlane(int rootPlaneIdx, const char *instancePath)
{
    if (!instancePath) {
        return 0;
    }
    for (int i = firstSubgraphPlaneIdx(); i < planeCount_; i++) {
        if (planes_[i].used && planes_[i].subgraph
                && planes_[i].rootPlaneIdx == rootPlaneIdx
                && strcmp(planes_[i].instancePath, instancePath) == 0) {
            return &planes_[i];
        }
    }
    return 0;
}

void FbpRuntime::fillSubgraphPlane(Plane &plane, const SubgraphWiring &wiring,
                                   int parentPlaneIdx, int rootPlaneIdx, const char *planeId)
{
    plane.used = true;
    plane.subgraph = true;
    plane.ephemeral = false;
    strncpy(plane.id, planeId, MICROFLO_MAX_NODE_NAME);
    plane.id[MICROFLO_MAX_NODE_NAME] = '\0';
    plane.parentPlaneIdx = parentPlaneIdx;
    plane.rootPlaneIdx = rootPlaneIdx;
    strncpy(plane.instancePath, wiring.instancePath, MICROFLO_MAX_NODE_NAME);
    plane.instancePath[MICROFLO_MAX_NODE_NAME] = '\0';
    const char *dot = strrchr(wiring.instancePath, '.');
    strncpy(plane.instanceLeaf, dot ? dot + 1 : wiring.instancePath, MICROFLO_MAX_NODE_NAME);
    plane.instanceLeaf[MICROFLO_MAX_NODE_NAME] = '\0';
    strncpy(plane.component, wiring.component, MICROFLO_MAX_COMPONENT_NAME);
    plane.component[MICROFLO_MAX_COMPONENT_NAME] = '\0';
    plane.portWireCount = wiring.portCount;
    for (uint8_t i = 0; i < wiring.portCount; i++) {
        plane.portWires[i] = wiring.ports[i];
    }
    // The children live in the parent's network and share its queue: the
    // plane is a view, not a second engine
    plane.network = planes_[rootPlaneIdx].network;
    plane.queue = planes_[rootPlaneIdx].queue;
    plane.running = false;
    plane.mintCount = 0;
    for (int n = 0; n < MICROFLO_MAX_NODES; n++) {
        plane.nodeIds[n][0] = '\0';
    }
    for (int c = 0; c < wiring.childCount; c++) {
        const MicroFlo::NodeId nid = wiring.children[c].id;
        if (nid >= Network::firstNodeId && nid < MICROFLO_MAX_NODES) {
            strncpy(plane.nodeIds[nid], wiring.children[c].modelId, MICROFLO_MAX_NODE_NAME);
            plane.nodeIds[nid][MICROFLO_MAX_NODE_NAME] = '\0';
        }
    }
}

// The plane tree follows the component's presence in the built graph (§5):
// every expanded instance gets a deterministic sg/<parent>/<node_id> plane,
// and instances that disappeared from the graph drop theirs.
void FbpRuntime::reconcileSubgraphPlanes(Plane &parent, const SubgraphWiringTable &wirings)
{
    const int rootIdx = (int)(&parent - planes_);
    const bool parentIsMain = (rootIdx == 0);

    // Register or refresh one plane per expanded instance. The wiring table
    // lists owners before their descendants, so nested ids chain up through
    // the already-registered owner planes.
    for (int i = 0; i < wirings.count(); i++) {
        const SubgraphWiring &w = wirings.at(i);
        const char *dot = strrchr(w.instancePath, '.');
        Plane *owner = 0;
        if (dot) {
            char ownerPath[MICROFLO_MAX_NODE_NAME + 1];
            const size_t ownerLen = (size_t)(dot - w.instancePath);
            memcpy(ownerPath, w.instancePath, ownerLen);
            ownerPath[ownerLen] = '\0';
            owner = findOwnedSubgraphPlane(rootIdx, ownerPath);
            if (!owner) {
                continue; // owner plane unavailable: the instance stays unlisted
            }
        }
        const char *leaf = dot ? dot + 1 : w.instancePath;
        const char *parentSegment = owner ? owner->id : (parentIsMain ? "main" : parent.id);
        char planeId[MICROFLO_MAX_NODE_NAME + 1];
        snprintf(planeId, sizeof(planeId), "sg/%s/%s", parentSegment, leaf);
        if (strlen(planeId) > MICROFLO_MAX_NODE_NAME) {
            continue; // id over the bound: runs, but is not plane-inspectable
        }

        Plane *plane = findSubgraphPlane(planeId);
        const bool fresh = !plane;
        if (fresh) {
            // allocate a free subgraph slot
            for (int k = firstSubgraphPlaneIdx(); k < planeCount_; k++) {
                if (!planes_[k].used) {
                    plane = &planes_[k];
                    break;
                }
            }
            if (!plane) {
                continue; // plane budget exhausted
            }
        }
        const int parentIdx = owner ? (int)(owner - planes_) : rootIdx;
        fillSubgraphPlane(*plane, w, parentIdx, rootIdx, planeId);
        if (!plane->model) {
            plane->model = new GraphModel(registry_);
        }
        const MicroFlo::SubgraphDef *def = registry_.findSubgraph(w.component);
        if (def && adoptModelFromJson(*plane->model, def->json, def->jsonLen)) {
            refreshEpoch(*plane);
        } else if (fresh) {
            // Definition unusable: no plane service for this instance
            dropSubgraphPlane(*plane);
            continue;
        }
    }

    // Instances that disappeared drop their planes. Descendant planes of a
    // dropped instance drop with it (their paths are absent from the
    // rebuilt wiring table too, so one pass over this root suffices)
    for (int i = firstSubgraphPlaneIdx(); i < planeCount_; i++) {
        Plane &p = planes_[i];
        if (!p.used || !p.subgraph || p.rootPlaneIdx != rootIdx) {
            continue;
        }
        bool present = false;
        for (int k = 0; k < wirings.count(); k++) {
            if (strcmp(wirings.at(k).instancePath, p.instancePath) == 0) {
                present = true;
                break;
            }
        }
        if (!present) {
            dropSubgraphPlane(p);
        }
    }
}

void FbpRuntime::refreshEpoch(Plane &plane)
{
    plane.model->epoch(plane.epoch);
}

const char *FbpRuntime::modelIdOf(const Plane &plane, MicroFlo::NodeId nodeId) const
{
    if (nodeId >= Network::firstNodeId && nodeId < MICROFLO_MAX_NODES) {
        return plane.nodeIds[nodeId];
    }
    return "";
}

// Rebuild the plane's network from the canonical model (§7.5:
// stop -> mutate -> rebuild -> start, returning to the pre-op run state).
// Subgraph model nodes expand recursively into the same network (graphs as
// components). Parent-graph ports touching an instance re-target through
// the instance's exported ports. Afterwards the subgraph plane tree is
// reconciled to follow the component's presence in the built graph (§5).
void FbpRuntime::rebuildPlane(Plane &plane)
{
    const bool wasRunning = plane.running;
    plane.running = false;
    plane.network->clearNodes();

    for (int i = 0; i < MICROFLO_MAX_NODES; i++) {
        plane.nodeIds[i][0] = '\0';
    }

    SubgraphWiringTable wirings;
    Packet expandError;

    // Nodes
    for (int i = 0; i < plane.model->liveNodeCount(); i++) {
        const ModelNode *n = plane.model->liveNodeAt(i);
        const MicroFlo::SubgraphDef *def = registry_.findSubgraph(n->component);
        if (def) {
            if (expandSubgraph(*plane.network, registry_, *def, n->id, 1,
                               wirings, expandError) != MicroFlo::ErrorOk) {
                continue; // expansion failure: the instance is absent
            }
            continue;
        }
        MicroFlo::NodeId nid = 0;
        if (plane.network->addNode(n->component, &nid) != MicroFlo::ErrorOk) {
            continue;
        }
        if (nid < MICROFLO_MAX_NODES) {
            strncpy(plane.nodeIds[nid], n->id, MICROFLO_MAX_NODE_NAME);
            plane.nodeIds[nid][MICROFLO_MAX_NODE_NAME] = '\0';
        }
    }

    // Endpoint resolution: model id + port name -> network (node, port).
    // Plain nodes resolve through the plane's node id mapping. Subgraph
    // instances through this rebuild's wiring table.
    auto resolveEndpoint = [&](const char *modelId, const char *port, bool wantOutport,
                               MicroFlo::NodeId &outNode, MicroFlo::PortId &outPort) -> bool {
        if (resolveModelEndpoint(plane, &wirings, modelId, port, wantOutport, outNode, outPort)) {
            return true;
        }
        return false;
    };

    // Edges
    for (int i = 0; i < plane.model->liveEdgeCount(); i++) {
        const ModelEdge *e = plane.model->liveEdgeAt(i);
        MicroFlo::NodeId src = 0;
        MicroFlo::NodeId tgt = 0;
        MicroFlo::PortId srcPort = 0;
        MicroFlo::PortId tgtPort = 0;
        if (!resolveEndpoint(e->fromNode, e->fromPort, true, src, srcPort)) {
            continue;
        }
        if (!resolveEndpoint(e->toNode, e->toPort, false, tgt, tgtPort)) {
            continue;
        }
        plane.network->connect(src, srcPort, tgt, tgtPort);
    }

    // IIPs
    for (int i = 0; i < plane.model->liveIipCount(); i++) {
        const ModelIip *ip = plane.model->liveIipAt(i);
        MicroFlo::NodeId tgt = 0;
        MicroFlo::PortId port = 0;
        if (!resolveEndpoint(ip->toNode, ip->toPort, false, tgt, port)) {
            continue;
        }
        plane.network->sendMessageTo(tgt, port, ip->data);
    }

    // Subscribe telemetry on every outport of every node, including the
    // expanded subgraph children
    for (int i = 0; i < plane.model->liveNodeCount(); i++) {
        const ModelNode *n = plane.model->liveNodeAt(i);
        for (MicroFlo::NodeId nid = Network::firstNodeId; nid < MICROFLO_MAX_NODES; nid++) {
            if (plane.nodeIds[nid][0] && strcmp(plane.nodeIds[nid], n->id) == 0) {
                const MicroFlo::ComponentMeta *meta = registry_.find(n->component);
                if (meta) {
                    for (int p = 0; p < meta->outPortCount; p++) {
                        plane.network->subscribeToPort(nid, (MicroFlo::PortId)p, true);
                    }
                }
                break;
            }
        }
    }
    for (int i = 0; i < wirings.count(); i++) {
        const SubgraphWiring &w = wirings.at(i);
        for (int c = 0; c < w.childCount; c++) {
            const MicroFlo::ComponentMeta *meta = registry_.find(w.children[c].component);
            if (!meta) {
                continue;
            }
            for (int p = 0; p < meta->outPortCount; p++) {
                plane.network->subscribeToPort(w.children[c].id, (MicroFlo::PortId)p, true);
            }
        }
    }

    refreshEpoch(plane);
    reconcileSubgraphPlanes(plane, wirings);
    plane.running = wasRunning;
}

// ---------------------------------------------------------------------------
// frame dispatch

void FbpRuntime::onFrame(uintptr_t peerId, const uint8_t *data, size_t len)
{
    Peer *peer = findPeer(peerId);
    if (!peer || !peer->used) {
        return; // frames from unestablished links are dropped
    }
    handleFrame(*peer, data, len);
}

void FbpRuntime::handleFrame(Peer &peer, const uint8_t *data, size_t len)
{
    if (len <= sizeof(impl_->lastFrame)) {
        memcpy(impl_->lastFrame, data, len);
        impl_->lastFrameLen = len;
    } else {
        impl_->lastFrameLen = 0;
    }
    MsgPack::Reader r(data, len);
    size_t arity = 0;
    if (r.peek() != MsgPack::Type::Array || !r.readArrayHeader(arity)) {
        sendRejected(peer.id, 0, 0, Reason::MALFORMED, "frame is not an array");
        return;
    }
    int32_t opcode = 0;
    if (r.peek() != MsgPack::Type::Int || !r.readInt(opcode) || opcode < 0 || opcode > 255) {
        sendRejected(peer.id, 0, 0, Reason::MALFORMED, "invalid opcode");
        return;
    }

    switch (opcode) {
    case Cmd::AUTH_RESPONSE:
        // runtime→client only
        sendRejected(peer.id, (uint8_t)opcode, 0, Reason::UNSUPPORTED, 0);
        break;
    case Cmd::CRDT_SYNC_REQ:
        handleSyncReq(peer, r);
        break;
    case Cmd::CRDT_UPDATE:
        handleUpdate(peer, r);
        break;
    case Cmd::PLANE_DROP:
        handlePlaneDrop(peer, r);
        break;
    case Cmd::PLANE_LIST:
        handlePlaneList(peer);
        break;
    case Cmd::COMP_SYNC_REQ:
        handleCompSyncReq(peer, r);
        break;
    case Cmd::COMP_DETAIL_REQ:
        handleCompDetailReq(peer, r);
        break;
    case Cmd::PUBSUB_SUB:
        handlePubsubSub(peer, r);
        break;
    case Cmd::RUN_CTRL:
        handleRunCtrl(peer, r);
        break;
    case Cmd::PACKET_SEND:
        handlePacketSend(peer, r);
        break;
    case Cmd::STREAM_OPEN:
        handleStreamOpen(peer, r);
        break;
    case Cmd::STREAM_EOT:
        handleStreamEot(peer, r);
        break;
    case Cmd::GET_STATUS:
        handleGetStatus(peer);
        break;
    case Cmd::CRDT_UP_TO_DATE:
    case Cmd::CRDT_STALE_EPOCH:
    case Cmd::OP_REJECTED:
    case Cmd::COMP_UP_TO_DATE:
    case Cmd::COMP_MANIFEST:
    case Cmd::COMP_DETAIL_RES:
    case Cmd::FLOWTRACE_CHUNK:
        // runtime→client frames sent by a client: outside this surface
        sendRejected(peer.id, (uint8_t)opcode, 0, Reason::UNSUPPORTED, 0);
        break;
    default:
        sendRejected(peer.id, (uint8_t)opcode, 0, Reason::UNKNOWN_COMMAND, 0);
        break;
    }
}

// ---------------------------------------------------------------------------
// 0x10 CRDT_SYNC_REQ: [0x10, plane_id, epoch_id, {client clocks}]

void FbpRuntime::handleSyncReq(Peer &peer, MsgPack::Reader &args)
{
    // plane_id: nil or string
    char planeId[MICROFLO_MAX_NODE_NAME + 1];
    planeId[0] = '\0';
    {
        const MsgPack::Type t = args.peek();
        if (t == MsgPack::Type::Nil) {
            args.readNil();
        } else if (t == MsgPack::Type::Str) {
            const char *s = 0;
            size_t len = 0;
            if (!args.readStr(s, len) || len > MICROFLO_MAX_NODE_NAME) {
                sendRejected(peer.id, Cmd::CRDT_SYNC_REQ, 0, Reason::MALFORMED, "bad plane id");
                return;
            }
            memcpy(planeId, s, len);
            planeId[len] = '\0';
        } else {
            sendRejected(peer.id, Cmd::CRDT_SYNC_REQ, 0, Reason::MALFORMED, "bad plane id");
            return;
        }
    }
    // epoch_id: string (the client's known epoch). Empty or nil means unknown
    char clientEpoch[65];
    clientEpoch[0] = '\0';
    {
        const MsgPack::Type t = args.peek();
        if (t == MsgPack::Type::Nil) {
            args.readNil();
        } else if (t == MsgPack::Type::Str) {
            const char *s = 0;
            size_t len = 0;
            if (!args.readStr(s, len) || len >= sizeof(clientEpoch)) {
                sendRejected(peer.id, Cmd::CRDT_SYNC_REQ, 0, Reason::MALFORMED, "bad epoch");
                return;
            }
            memcpy(clientEpoch, s, len);
            clientEpoch[len] = '\0';
        } else {
            args.skip(); // tolerate
        }
    }
    // client clocks map: skipped (convergence handled via ops)
    if (!args.skip()) {
        sendRejected(peer.id, Cmd::CRDT_SYNC_REQ, 0, Reason::MALFORMED, "bad clocks");
        return;
    }

    uint8_t reason = Reason::UNSPECIFIED;
    Plane *plane = resolvePlane(planeId, true, reason);
    if (!plane) {
        sendRejected(peer.id, Cmd::CRDT_SYNC_REQ, planeId, reason, 0);
        return;
    }
    if (!hasCapability(peer, Capability::GRAPH_READ)) {
        sendRejected(peer.id, Cmd::CRDT_SYNC_REQ, planeId, Reason::PERMISSION_DENIED, 0);
        return;
    }

    if (clientEpoch[0] && strcmp(clientEpoch, plane->epoch) == 0) {
        // [0x11, plane_id, epoch_id]
        uint8_t buf[MICROFLO_MAX_PACKET_BYTES];
        MsgPack::Writer w(buf, sizeof(buf));
        w.putArrayHeader(3);
        w.putInt(Cmd::CRDT_UP_TO_DATE);
        if (plane->id[0]) {
            w.putStr(plane->id, strlen(plane->id));
        } else {
            w.putNil();
        }
        w.putStr(plane->epoch, 64);
        if (w.ok()) {
            transport_->sendFrame(peer.id, buf, w.size());
        }
        return;
    }

    // [0x12, plane_id, new_epoch_id, rns_resource_hash] + baseline push
    uint8_t baseline[MICROFLO_MAX_FRAME_BYTES];
    const size_t baselineLen = plane->model->canonicalJson((char *)baseline, sizeof(baseline));

    // The baseline hash: SHA-256 hex of the payload (the Resource digest)
    char resourceHash[65];
    {
        SHA256 hash;
        uint8_t digest[SHA256::HASH_SIZE];
        hash.reset();
        hash.update(baseline, baselineLen);
        hash.finalize(digest, sizeof(digest));
        static const char hexDigits[] = "0123456789abcdef";
        for (int i = 0; i < 32; i++) {
            resourceHash[i * 2] = hexDigits[digest[i] >> 4];
            resourceHash[i * 2 + 1] = hexDigits[digest[i] & 0x0F];
        }
        resourceHash[64] = '\0';
    }

    uint8_t buf[MICROFLO_MAX_PACKET_BYTES];
    MsgPack::Writer w(buf, sizeof(buf));
    w.putArrayHeader(4);
    w.putInt(Cmd::CRDT_STALE_EPOCH);
    if (plane->id[0]) {
        w.putStr(plane->id, strlen(plane->id));
    } else {
        w.putNil();
    }
    w.putStr(plane->epoch, 64);
    if (plane->ephemeral) {
        // Op-built planes carry the "ephemeral" sentinel: the client
        // re-syncs from its op log (§5)
        w.putStr("ephemeral", 9);
    } else {
        w.putStr(resourceHash, 64);
    }
    if (w.ok()) {
        transport_->sendFrame(peer.id, buf, w.size());
    }
    if (!plane->ephemeral) {
        transport_->sendResource(peer.id, resourceHash, baseline, baselineLen);
    }
}

// ---------------------------------------------------------------------------
// 0x14 CRDT_UPDATE: [0x14, plane_id, client_id, logical_clock, op_type,
//                    entity_id, payload]

void FbpRuntime::handleUpdate(Peer &peer, MsgPack::Reader &args)
{
    char planeId[MICROFLO_MAX_NODE_NAME + 1];
    planeId[0] = '\0';
    {
        const MsgPack::Type t = args.peek();
        if (t == MsgPack::Type::Nil) {
            args.readNil();
        } else if (t == MsgPack::Type::Str) {
            const char *s = 0;
            size_t len = 0;
            if (!args.readStr(s, len) || len > MICROFLO_MAX_NODE_NAME) {
                sendRejected(peer.id, Cmd::CRDT_UPDATE, 0, Reason::MALFORMED, "bad plane id");
                return;
            }
            memcpy(planeId, s, len);
            planeId[len] = '\0';
        } else {
            sendRejected(peer.id, Cmd::CRDT_UPDATE, 0, Reason::MALFORMED, "bad plane id");
            return;
        }
    }
    // client_id (string, up to 64. The reference client uses a full
    // identity-hash hex), logical_clock (uint): echoed on rejection
    char clientId[65];
    clientId[0] = '\0';
    {
        const char *s = 0;
        size_t len = 0;
        if (args.peek() == MsgPack::Type::Str && args.readStr(s, len)
                && len <= 64) {
            memcpy(clientId, s, len);
            clientId[len] = '\0';
        } else {
            args.skip();
        }
    }
    int32_t clock = 0;
    if (args.peek() == MsgPack::Type::Int) {
        args.readInt(clock);
    } else {
        args.skip();
    }

    if (!hasCapability(peer, Capability::GRAPH_EDIT)) {
        sendRejected(peer.id, Cmd::CRDT_UPDATE, planeId, Reason::PERMISSION_DENIED, 0);
        return;
    }

    int32_t opType = 0;
    if (args.peek() != MsgPack::Type::Int || !args.readInt(opType)) {
        sendRejected(peer.id, Cmd::CRDT_UPDATE, planeId, Reason::MALFORMED, "bad op type");
        return;
    }
    char entityId[MICROFLO_MAX_NODE_NAME + 1];
    entityId[0] = '\0';
    {
        const MsgPack::Type t = args.peek();
        if (t == MsgPack::Type::Nil) {
            args.readNil();
        } else if (t == MsgPack::Type::Str) {
            const char *s = 0;
            size_t len = 0;
            if (!args.readStr(s, len) || len > MICROFLO_MAX_NODE_NAME) {
                sendRejected(peer.id, Cmd::CRDT_UPDATE, planeId, Reason::MALFORMED, "bad entity id");
                return;
            }
            memcpy(entityId, s, len);
            entityId[len] = '\0';
        } else {
            sendRejected(peer.id, Cmd::CRDT_UPDATE, planeId, Reason::MALFORMED, "bad entity id");
            return;
        }
    }
    // Payload map
    if (args.peek() != MsgPack::Type::Map) {
        sendRejected(peer.id, Cmd::CRDT_UPDATE, planeId, Reason::MALFORMED, "payload must be a map");
        return;
    }
    MsgPack::Reader payloadReader = args;

    uint8_t reason = Reason::UNSPECIFIED;
    Plane *plane = resolvePlane(planeId, true, reason);
    if (!plane) {
        sendRejected(peer.id, Cmd::CRDT_UPDATE, planeId, reason, 0);
        return;
    }
    if (plane->subgraph) {
        // Subgraph planes are views over the registered definition: their
        // state is runtime-owned and not client-editable (§5)
        sendRejected(peer.id, Cmd::CRDT_UPDATE, planeId, Reason::UNSUPPORTED, 0);
        return;
    }

    // Decode the payload map in place (bounded field walk)
    size_t pairs = 0;
    if (!args.readMapHeader(pairs)) {
        sendRejected(peer.id, Cmd::CRDT_UPDATE, planeId, Reason::MALFORMED, "payload must be a map");
        return;
    }
    const char *component = 0;
    size_t componentLen = 0;
    const char *fromNode = 0, *fromPort = 0, *toNode = 0, *toPort = 0;
    size_t fromNodeLen = 0, fromPortLen = 0, toNodeLen = 0, toPortLen = 0;
    const char *publicName = 0;
    size_t publicNameLen = 0;
    bool directionOut = false;
    bool haveData = false;
    Packet dataPacket;
    bool sawAny = false;

    // The payload map is walked twice (validation pass + value copy). The
    // reader position is saved for the second pass.
    const size_t payloadStart = args.position();

    for (size_t i = 0; i < pairs; i++) {
        const char *key = 0;
        size_t keyLen = 0;
        if (!args.readStr(key, keyLen)) {
            sendRejected(peer.id, Cmd::CRDT_UPDATE, planeId, Reason::MALFORMED, "bad payload key");
            return;
        }
        if (keyLen == 9 && memcmp(key, "component", 9) == 0) {
            if (args.peek() == MsgPack::Type::Str && args.readStr(component, componentLen)) {
                sawAny = true;
                continue;
            }
        } else if (keyLen == 4 && memcmp(key, "from", 4) == 0
                   && args.peek() == MsgPack::Type::Map) {
            size_t refPairs = 0;
            MsgPack::Reader ref = args;
            if (ref.readMapHeader(refPairs)) {
                for (size_t k = 0; k < refPairs; k++) {
                    const char *rk = 0;
                    size_t rkLen = 0;
                    if (!ref.readStr(rk, rkLen)) break;
                    if (rkLen == 4 && memcmp(rk, "node", 4) == 0) {
                        ref.readStr(fromNode, fromNodeLen);
                    } else if (rkLen == 4 && memcmp(rk, "port", 4) == 0) {
                        ref.readStr(fromPort, fromPortLen);
                    } else {
                        ref.skip();
                    }
                }
                args.seekTo(ref.position());
                sawAny = true;
                continue;
            }
        } else if (keyLen == 2 && memcmp(key, "to", 2) == 0
                   && args.peek() == MsgPack::Type::Map) {
            size_t refPairs = 0;
            MsgPack::Reader ref = args;
            if (ref.readMapHeader(refPairs)) {
                for (size_t k = 0; k < refPairs; k++) {
                    const char *rk = 0;
                    size_t rkLen = 0;
                    if (!ref.readStr(rk, rkLen)) break;
                    if (rkLen == 4 && memcmp(rk, "node", 4) == 0) {
                        ref.readStr(toNode, toNodeLen);
                    } else if (rkLen == 4 && memcmp(rk, "port", 4) == 0) {
                        ref.readStr(toPort, toPortLen);
                    } else {
                        ref.skip();
                    }
                }
                args.seekTo(ref.position());
                sawAny = true;
                continue;
            }
        } else if (keyLen == 8 && memcmp(key, "internal", 8) == 0
                   && args.peek() == MsgPack::Type::Map) {
            // Insert export: the internal ref carries the wired node/port
            size_t refPairs = 0;
            MsgPack::Reader ref = args;
            if (ref.readMapHeader(refPairs)) {
                for (size_t k = 0; k < refPairs; k++) {
                    const char *rk = 0;
                    size_t rkLen = 0;
                    if (!ref.readStr(rk, rkLen)) break;
                    if (rkLen == 4 && memcmp(rk, "node", 4) == 0) {
                        ref.readStr(toNode, toNodeLen);
                    } else if (rkLen == 4 && memcmp(rk, "port", 4) == 0) {
                        ref.readStr(toPort, toPortLen);
                    } else {
                        ref.skip();
                    }
                }
                args.seekTo(ref.position());
                sawAny = true;
                continue;
            }
        } else if (keyLen == 4 && memcmp(key, "data", 4) == 0) {
            Packet p = packetFromValue(args);
            if (p.isData()) {
                dataPacket = p;
                haveData = true;
                sawAny = true;
                continue;
            }
            sendRejected(peer.id, Cmd::CRDT_UPDATE, planeId, Reason::PAYLOAD_UNSUPPORTED,
                         "IIP data outside the value model");
            return;
        } else if (keyLen == 6 && memcmp(key, "public", 6) == 0) {
            if (args.peek() == MsgPack::Type::Str && args.readStr(publicName, publicNameLen)) {
                sawAny = true;
                continue;
            }
        } else if (keyLen == 9 && memcmp(key, "direction", 9) == 0) {
            const char *s = 0;
            size_t len = 0;
            if (args.peek() == MsgPack::Type::Str && args.readStr(s, len)) {
                // The fbp graph vocabulary is inport/outport. The compact
                // in/out forms are accepted too
                directionOut = (len == 7 && memcmp(s, "outport", 7) == 0)
                    || (len == 3 && memcmp(s, "out", 3) == 0);
                sawAny = true;
                continue;
            }
        } else if (keyLen == 8 && memcmp(key, "metadata", 8) == 0) {
            args.skip(); // UI metadata rides the op but is not graph state
            sawAny = true;
            continue;
        }
        args.skip(); // unknown fields skipped (additive evolution)
    }

    (void)payloadStart;
    (void)sawAny;
    (void)payloadReader;

    GraphModel::OpError opErr = GraphModel::OpError::Ok;
    switch (opType) {
    case OpType::INSERT_NODE: {
        char compBuf[MICROFLO_MAX_COMPONENT_NAME + 1];
        if (!component || componentLen == 0 || componentLen > MICROFLO_MAX_COMPONENT_NAME) {
            sendRejected(peer.id, Cmd::CRDT_UPDATE, planeId, Reason::MALFORMED, "missing component");
            return;
        }
        memcpy(compBuf, component, componentLen);
        compBuf[componentLen] = '\0';
        opErr = plane->model->addNode(entityId, compBuf);
        break;
    }
    case OpType::INSERT_EDGE: {
        char fn[MICROFLO_MAX_NODE_NAME + 1], fp[MICROFLO_MAX_PORT_NAME + 1];
        char tn[MICROFLO_MAX_NODE_NAME + 1], tp[MICROFLO_MAX_PORT_NAME + 1];
        if (!fromNode || !fromPort || !toNode || !toPort
                || fromNodeLen > MICROFLO_MAX_NODE_NAME || fromPortLen > MICROFLO_MAX_PORT_NAME
                || toNodeLen > MICROFLO_MAX_NODE_NAME || toPortLen > MICROFLO_MAX_PORT_NAME) {
            sendRejected(peer.id, Cmd::CRDT_UPDATE, planeId, Reason::MALFORMED, "edge refs missing");
            return;
        }
        memcpy(fn, fromNode, fromNodeLen); fn[fromNodeLen] = '\0';
        memcpy(fp, fromPort, fromPortLen); fp[fromPortLen] = '\0';
        memcpy(tn, toNode, toNodeLen); tn[toNodeLen] = '\0';
        memcpy(tp, toPort, toPortLen); tp[toPortLen] = '\0';
        opErr = plane->model->addEdge(entityId, fn, fp, tn, tp);
        break;
    }
    case OpType::INSERT_IIP: {
        char tn[MICROFLO_MAX_NODE_NAME + 1], tp[MICROFLO_MAX_PORT_NAME + 1];
        if (!toNode || !toPort || !haveData
                || toNodeLen > MICROFLO_MAX_NODE_NAME || toPortLen > MICROFLO_MAX_PORT_NAME) {
            sendRejected(peer.id, Cmd::CRDT_UPDATE, planeId, Reason::MALFORMED, "IIP refs missing");
            return;
        }
        memcpy(tn, toNode, toNodeLen); tn[toNodeLen] = '\0';
        memcpy(tp, toPort, toPortLen); tp[toPortLen] = '\0';
        opErr = plane->model->addIip(entityId, tn, tp, dataPacket);
        break;
    }
    case OpType::INSERT_EXPORT: {
        char pn[MICROFLO_MAX_EXPORT_NAME + 1];
        char n[MICROFLO_MAX_NODE_NAME + 1], p[MICROFLO_MAX_PORT_NAME + 1];
        if (!publicName || !toNode || !toPort
                || publicNameLen > MICROFLO_MAX_EXPORT_NAME
                || toNodeLen > MICROFLO_MAX_NODE_NAME || toPortLen > MICROFLO_MAX_PORT_NAME) {
            // exports reuse the internal-ref fields as {node,port}
            sendRejected(peer.id, Cmd::CRDT_UPDATE, planeId, Reason::MALFORMED, "export fields missing");
            return;
        }
        memcpy(pn, publicName, publicNameLen); pn[publicNameLen] = '\0';
        memcpy(n, toNode, toNodeLen); n[toNodeLen] = '\0';
        memcpy(p, toPort, toPortLen); p[toPortLen] = '\0';
        // Exports may arrive with a nil entity_id (the reference runner's
        // fixture ops): mint a unique id. The public name collides when a
        // component exports an inport and outport under the same name
        char minted[16];
        snprintf(minted, sizeof(minted), "x%d", ++plane->mintCount);
        opErr = plane->model->addExport(entityId[0] ? entityId : minted, directionOut,
                                        pn, n, p);
        break;
    }
    case OpType::TOMBSTONE:
        opErr = plane->model->tombstone(entityId);
        break;
    case OpType::UI_METADATA:
        // Positional metadata is droppable by constrained nodes (§5);
        // the op still echoes for convergence
        break;
    case OpType::INSERT_GROUP:
        sendRejected(peer.id, Cmd::CRDT_UPDATE, planeId, Reason::UNSUPPORTED, 0);
        return;
    default:
        // Unknown op types: reject when authoritative for the state (§1)
        sendRejected(peer.id, Cmd::CRDT_UPDATE, planeId, Reason::UNSUPPORTED, 0);
        return;
    }

    if (opErr != GraphModel::OpError::Ok) {
        uint8_t reason = Reason::UNSPECIFIED;
        const char *message = 0;
        switch (opErr) {
        case GraphModel::OpError::Duplicate: reason = Reason::INVALID_STATE; message = "entity exists"; break;
        case GraphModel::OpError::LimitExceeded: reason = Reason::HARDWARE_CONSTRAINED; message = "graph limit"; break;
        case GraphModel::OpError::UnknownComponent: reason = Reason::UNKNOWN_TARGET; message = "unknown component"; break;
        case GraphModel::OpError::UnknownTarget: reason = Reason::UNKNOWN_TARGET; message = "unknown process"; break;
        case GraphModel::OpError::UnknownPort: reason = Reason::UNKNOWN_TARGET; message = "unknown port"; break;
        case GraphModel::OpError::BadValue: reason = Reason::PAYLOAD_UNSUPPORTED; message = "value outside the model"; break;
        case GraphModel::OpError::BadPayload: reason = Reason::PAYLOAD_UNSUPPORTED; message = "IIP target must be a latch inport"; break;
        default: break;
        }
        // [0x17, 0x14, plane_id, {client_id, logical_clock, entity_id, reason}]
        uint8_t buf[MICROFLO_MAX_PACKET_BYTES];
        MsgPack::Writer w(buf, sizeof(buf));
        w.putArrayHeader(4);
        w.putInt(Cmd::OP_REJECTED);
        w.putInt(Cmd::CRDT_UPDATE);
        if (planeId[0]) {
            w.putStr(planeId, strlen(planeId));
        } else {
            w.putNil();
        }
        w.putMapHeader(4);
        w.putStr("client_id", 9);
        w.putStr(clientId, strlen(clientId));
        w.putStr("logical_clock", 13);
        w.putInt(clock);
        w.putStr("entity_id", 9);
        w.putStr(entityId, strlen(entityId));
        w.putStr("reason", 6);
        w.putInt(reason);
        if (w.ok()) {
            transport_->sendFrame(peer.id, buf, w.size());
        }
        return;
    }

    // §7.5: stop -> mutate -> rebuild -> start
    rebuildPlane(*plane);

    // Convergence: echo the op to the other peers (raw frame forward)
    broadcastFrame(impl_->lastFrame, impl_->lastFrameLen, peer.id);
}

void FbpRuntime::handlePlaneDrop(Peer &peer, MsgPack::Reader &args)
{
    if (!hasCapability(peer, Capability::LIFECYCLE_CTRL)) {
        sendRejected(peer.id, Cmd::PLANE_DROP, 0, Reason::PERMISSION_DENIED, 0);
        return;
    }
    char planeId[MICROFLO_MAX_NODE_NAME + 1];
    planeId[0] = '\0';
    {
        const MsgPack::Type t = args.peek();
        if (t == MsgPack::Type::Nil) {
            // The main plane is not droppable
            sendRejected(peer.id, Cmd::PLANE_DROP, 0, Reason::INVALID_STATE, "main plane");
            return;
        }
        if (t == MsgPack::Type::Str) {
            const char *s = 0;
            size_t len = 0;
            if (!args.readStr(s, len) || len > MICROFLO_MAX_NODE_NAME) {
                sendRejected(peer.id, Cmd::PLANE_DROP, 0, Reason::MALFORMED, "bad plane id");
                return;
            }
            memcpy(planeId, s, len);
            planeId[len] = '\0';
        } else {
            sendRejected(peer.id, Cmd::PLANE_DROP, 0, Reason::MALFORMED, "bad plane id");
            return;
        }
    }
    uint8_t reason = Reason::UNSPECIFIED;
    Plane *plane = resolvePlane(planeId, false, reason);
    if (!plane || plane == mainPlane()) {
        // Unknown planes report the resolved reason (UNKNOWN_TARGET, or
        // UNSUPPORTED inside the runtime-minted sg/ namespace)
        sendRejected(peer.id, Cmd::PLANE_DROP, planeId,
                     plane ? Reason::INVALID_STATE : reason, 0);
        return;
    }
    if (plane->subgraph) {
        // Subgraph planes follow their component's presence in the graph:
        // never dropped via a lifecycle command (§5)
        sendRejected(peer.id, Cmd::PLANE_DROP, planeId, Reason::INVALID_STATE, 0);
        return;
    }
    // Stop the plane's network and discard its state wholesale (§5)
    clearStreamsForPlane((int)(plane - planes_));
    // Subgraph instances inside a dropped ephemeral plane drop with it
    for (int i = firstSubgraphPlaneIdx(); i < planeCount_; i++) {
        if (planes_[i].used && planes_[i].rootPlaneIdx == (int)(plane - planes_)) {
            dropSubgraphPlane(planes_[i]);
        }
    }
    plane->running = false;
    plane->network->clearNodes();
    plane->model->reset();
    plane->used = false;
    plane->id[0] = '\0';

    // Ack by echoing the frame to the requesting context only (§5)
    // [0x15, plane_id]
    uint8_t buf[MICROFLO_MAX_PACKET_BYTES];
    MsgPack::Writer w(buf, sizeof(buf));
    w.putArrayHeader(2);
    w.putInt(Cmd::PLANE_DROP);
    w.putStr(planeId, strlen(planeId));
    if (w.ok()) {
        transport_->sendFrame(peer.id, buf, w.size());
    }
}

void FbpRuntime::handlePlaneList(Peer &peer)
{
    if (!hasCapability(peer, Capability::GRAPH_READ)) {
        sendRejected(peer.id, Cmd::PLANE_LIST, 0, Reason::PERMISSION_DENIED, 0);
        return;
    }
    // [0x16, [[plane_id, kind, parent_plane, node_id, component, name], ...]]
    // Subgraph planes carry their tree position: the parent plane id ("main"
    // standing in for the nil root), the instance node id, and the component
    // that resolves the plane to its catalog definition (§5)
    int live = 0;
    for (int i = 0; i < planeCount_; i++) {
        if (planes_[i].used) {
            live++;
        }
    }
    uint8_t buf[MICROFLO_MAX_PACKET_BYTES];
    MsgPack::Writer w(buf, sizeof(buf));
    w.putArrayHeader(2);
    w.putInt(Cmd::PLANE_LIST);
    w.putArrayHeader((size_t)live);
    for (int i = 0; i < planeCount_; i++) {
        if (!planes_[i].used) {
            continue;
        }
        w.putArrayHeader(6);
        if (planes_[i].id[0]) {
            w.putStr(planes_[i].id, strlen(planes_[i].id));
        } else {
            w.putNil();
        }
        if (planes_[i].subgraph) {
            w.putStr("subgraph", 8);
            const char *parent = (planes_[i].parentPlaneIdx >= 0
                                  && planes_[i].parentPlaneIdx < planeCount_
                                  && planes_[planes_[i].parentPlaneIdx].id[0])
                ? planes_[planes_[i].parentPlaneIdx].id : "main";
            w.putStr(parent, strlen(parent));
            w.putStr(planes_[i].instanceLeaf, strlen(planes_[i].instanceLeaf));
            w.putStr(planes_[i].component, strlen(planes_[i].component));
        } else {
            w.putStr(planes_[i].ephemeral ? "ephemeral" : "main",
                     planes_[i].ephemeral ? 9 : 4);
            w.putNil(); // parent_plane: ephemera are roots
            w.putNil(); // node_id: n/a outside subgraphs
            w.putNil(); // component_name: n/a outside subgraphs
        }
        w.putNil(); // name
    }
    if (w.ok()) {
        // Over-MDU listings ride the 0x33 carriage (§7)
        sendCarried(peer.id, buf, w.size(), Capability::GRAPH_READ);
    }
}

// ---------------------------------------------------------------------------
// component registry (0x20-0x24)

// Canonical signature serialization: deterministic JSON over the kind and
// the full port field set. Cross-implementation byte stability is pinned
// by the interop suite (doc/modernization.md §9). Keys sorted: in, out, type.
const char *kindOf(const ComponentRegistry &registry, const MicroFlo::ComponentMeta &meta)
{
    // Subgraphs are graphs wired as components (FBP 2.0 catalog §6). The
    // built-in pure set is elementary. Identity check against the def's
    // meta: ids are unique in the registry.
    const MicroFlo::SubgraphDef *def = registry.findSubgraph(meta.name);
    if (def && &def->meta == &meta) {
        return Kind::SUBGRAPH;
    }
    return Kind::ELEMENTARY;
}

const char *wireTypeName(MicroFlo::WireType t)
{
    switch (t) {
    case MicroFlo::WireType::Bang: return "bang";
    case MicroFlo::WireType::Bool: return "bool";
    case MicroFlo::WireType::Int: return "int";
    case MicroFlo::WireType::Str: return "string";
    case MicroFlo::WireType::Bytes: return "buffer";
    case MicroFlo::WireType::Any: return "any";
    }
    return "any";
}

void canonicalSignature(const ComponentRegistry &registry, const MicroFlo::ComponentMeta &meta, char *out, size_t cap)
{
    size_t pos = 0;
    auto put = [&](const char *s) {
        const size_t len = strlen(s);
        if (pos + len < cap) {
            memcpy(out + pos, s, len);
            pos += len;
        }
    };
    auto putStr = [&](const char *s) {
        put("\"");
        put(s);
        put("\"");
    };
    put("{\"in\":[");
    for (int i = 0; i < meta.inPortCount; i++) {
        if (i > 0) put(",");
        put("{\"id\":");
        putStr(meta.ports[i].name);
        put(",\"type\":");
        putStr(wireTypeName(meta.ports[i].wireType));
        put("}");
    }
    put("],\"out\":[");
    for (int i = 0; i < meta.outPortCount; i++) {
        const MicroFlo::PortMeta &pm = meta.ports[meta.inPortCount + i];
        if (i > 0) put(",");
        put("{\"id\":");
        putStr(pm.name);
        put(",\"type\":");
        putStr(wireTypeName(pm.wireType));
        put("}");
    }
    put("],\"type\":");
    putStr(kindOf(registry, meta));
    put("}");
    if (pos < cap) {
        out[pos] = '\0';
    } else if (cap) {
        out[cap - 1] = '\0';
    }
}

void sha256Hex(const uint8_t *data, size_t len, char out[65])
{
    SHA256 hash;
    uint8_t digest[SHA256::HASH_SIZE];
    hash.reset();
    hash.update(data, len);
    hash.finalize(digest, sizeof(digest));
    static const char hexDigits[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out[i * 2] = hexDigits[digest[i] >> 4];
        out[i * 2 + 1] = hexDigits[digest[i] & 0x0F];
    }
    out[64] = '\0';
}

void FbpRuntime::handleCompSyncReq(Peer &peer, MsgPack::Reader &args)
{
    if (!hasCapability(peer, Capability::COMPONENT_READ)) {
        sendRejected(peer.id, Cmd::COMP_SYNC_REQ, 0, Reason::PERMISSION_DENIED, 0);
        return;
    }
    char clientHash[65];
    clientHash[0] = '\0';
    {
        const char *s = 0;
        size_t len = 0;
        if (args.peek() == MsgPack::Type::Str && args.readStr(s, len) && len < sizeof(clientHash)) {
            memcpy(clientHash, s, len);
            clientHash[len] = '\0';
        }
    }

    // Components sorted by name for the canonical manifest serialization
    int idx[MICROFLO_MAX_COMPONENTS];
    int count = registry_.count();
    for (int i = 0; i < count; i++) idx[i] = i;
    for (int i = 1; i < count; i++) {
        int k = idx[i];
        int j = i - 1;
        while (j >= 0 && strcmp(registry_.at(idx[j])->name, registry_.at(k)->name) > 0) {
            idx[j + 1] = idx[j];
            j--;
        }
        idx[j + 1] = k;
    }

    // registry_hash: SHA-256 over the canonical sorted-key JSON manifest
    // (§6 canonical manifest serialization. Byte stability is pinned by the
    // interop suite)
    static char canonical[MICROFLO_MAX_FRAME_BYTES];
    size_t cpos = 0;
    auto cput = [&](const char *s) {
        const size_t len = strlen(s);
        if (cpos + len < sizeof(canonical)) {
            memcpy(canonical + cpos, s, len);
            cpos += len;
        }
    };
    auto cputStr = [&](const char *s) {
        cput("\"");
        cput(s);
        cput("\"");
    };
    cput("{");
    for (int i = 0; i < count; i++) {
        const MicroFlo::ComponentMeta *meta = registry_.at(idx[i]);
        if (i > 0) cput(",");
        cputStr(meta->name);
        cput(": [");
        char sig[768];
        canonicalSignature(registry_, *meta, sig, sizeof(sig));
        char hash[65];
        sha256Hex((const uint8_t *)sig, strlen(sig), hash);
        cputStr(hash);
        cput(", ");
        cputStr(kindOf(registry_, *meta));
        cput("]");
    }
    cput("}");

    char registryHash[65];
    sha256Hex((const uint8_t *)canonical, cpos, registryHash);

    if (clientHash[0] && strcmp(clientHash, registryHash) == 0) {
        // [0x21]
        uint8_t buf[8];
        MsgPack::Writer w(buf, sizeof(buf));
        w.putArrayHeader(1);
        w.putInt(Cmd::COMP_UP_TO_DATE);
        if (w.ok()) {
            transport_->sendFrame(peer.id, buf, w.size());
        }
        return;
    }
    // [0x22, registry_hash, {name: [sig_hash, kind]}]. The manifest map
    // rides as MsgPack, not JSON text
    uint8_t buf[MICROFLO_MAX_FRAME_BYTES];
    MsgPack::Writer w(buf, sizeof(buf));
    w.putArrayHeader(3);
    w.putInt(Cmd::COMP_MANIFEST);
    w.putStr(registryHash, 64);
    w.putMapHeader((size_t)count);
    for (int i = 0; i < count; i++) {
        const MicroFlo::ComponentMeta *meta = registry_.at(idx[i]);
        w.putStr(meta->name, strlen(meta->name));
        char sig[768];
        canonicalSignature(registry_, *meta, sig, sizeof(sig));
        char hash[65];
        sha256Hex((const uint8_t *)sig, strlen(sig), hash);
        w.putArrayHeader(2);
        w.putStr(hash, 64);
        w.putStr(kindOf(registry_, *meta), strlen(kindOf(registry_, *meta)));
    }
    if (w.ok()) {
        // Over-MDU manifests ride the 0x33 carriage (§7)
        sendCarried(peer.id, buf, w.size(), Capability::COMPONENT_READ);
    }
}

void FbpRuntime::handleCompDetailReq(Peer &peer, MsgPack::Reader &args)
{
    if (!hasCapability(peer, Capability::COMPONENT_READ)) {
        sendRejected(peer.id, Cmd::COMP_DETAIL_REQ, 0, Reason::PERMISSION_DENIED, 0);
        return;
    }
    if (args.peek() != MsgPack::Type::Array) {
        sendRejected(peer.id, Cmd::COMP_DETAIL_REQ, 0, Reason::MALFORMED, "expected name array");
        return;
    }
    size_t names = 0;
    if (!args.readArrayHeader(names)) {
        return;
    }
    // [0x24, {name: {type, in: [...], out: [...]}}]
    // Collect the requested names (bounded), then emit details for
    // the resolvable ones. The full detail response frame is oversized, and
    // the mesh transport chunks it
    char wanted[64][MICROFLO_MAX_COMPONENT_NAME + 1];
    int wantedCount = 0;
    for (size_t i = 0; i < names && wantedCount < 64; i++) {
        const char *n = 0;
        size_t len = 0;
        if (!args.readStr(n, len) || len > MICROFLO_MAX_COMPONENT_NAME) {
            continue;
        }
        memcpy(wanted[wantedCount], n, len);
        wanted[wantedCount][len] = '\0';
        if (registry_.find(wanted[wantedCount])) {
            wantedCount++;
        }
    }
    uint8_t buf[MICROFLO_MAX_FRAME_BYTES];
    MsgPack::Writer w(buf, sizeof(buf));
    w.putArrayHeader(2);
    w.putInt(Cmd::COMP_DETAIL_RES);
    w.putMapHeader((size_t)wantedCount);

    for (int wi = 0; wi < wantedCount; wi++) {
        const char *nameBuf = wanted[wi];
        const size_t len = strlen(nameBuf);
        const MicroFlo::ComponentMeta *meta = registry_.find(nameBuf);
        if (!meta) {
            continue;
        }
        w.putStr(nameBuf, len);
        w.putMapHeader(3);
        w.putStr("type", 4);
        w.putStr(kindOf(registry_, *meta), strlen(kindOf(registry_, *meta)));
        w.putStr("in", 2);
        w.putArrayHeader((size_t)meta->inPortCount);
        for (int p = 0; p < meta->inPortCount; p++) {
            w.putMapHeader(3);
            w.putStr("id", 2);
            w.putStr(meta->ports[p].name, strlen(meta->ports[p].name));
            w.putStr("type", 4);
            w.putStr(wireTypeName(meta->ports[p].wireType),
                     strlen(wireTypeName(meta->ports[p].wireType)));
            w.putStr("control", 7);
            w.putBool(meta->ports[p].disposition == PortDisposition::Latch);
        }
        w.putStr("out", 3);
        w.putArrayHeader((size_t)meta->outPortCount);
        for (int p = 0; p < meta->outPortCount; p++) {
            const PortMeta &pm = meta->ports[meta->inPortCount + p];
            w.putMapHeader(2);
            w.putStr("id", 2);
            w.putStr(pm.name, strlen(pm.name));
            w.putStr("type", 4);
            w.putStr(wireTypeName(pm.wireType), strlen(wireTypeName(pm.wireType)));
        }
    }
    if (w.ok()) {
        // Over-MDU details ride the 0x33 carriage (§7)
        sendCarried(peer.id, buf, w.size(), Capability::COMPONENT_READ);
    }
}

// ---------------------------------------------------------------------------
// telemetry (0x30/0x32)

void FbpRuntime::handlePubsubSub(Peer &peer, MsgPack::Reader &args)
{
    if (!hasCapability(peer, Capability::TELEMETRY_READ)) {
        sendRejected(peer.id, Cmd::PUBSUB_SUB, 0, Reason::PERMISSION_DENIED, 0);
        return;
    }
    int32_t subId = 0;
    uint32_t subIdUsed = 0;
    bool subIdIsStr = false;
    char subIdStr[65];
    subIdStr[0] = '\0';
    {
        const MsgPack::Type t = args.peek();
        if (t == MsgPack::Type::Int) {
            args.readInt(subId);
            subIdUsed = (uint32_t)subId;
        } else if (t == MsgPack::Type::Str) {
            // The reference client uses string sub ids (for example
            // "fbp-spec-runner"). Hash them into the uint32 sub id space
            const char *s = 0;
            size_t len = 0;
            if (!args.readStr(s, len) || len > 64) {
                sendRejected(peer.id, Cmd::PUBSUB_SUB, 0, Reason::MALFORMED, "bad sub id");
                return;
            }
            subIdIsStr = true;
            memcpy(subIdStr, s, len);
            subIdStr[len] = '\0';
            subIdUsed = 0;
            for (size_t i = 0; i < len; i++) {
                subIdUsed = subIdUsed * 31 + (uint32_t)(uint8_t)s[i];
            }
        } else {
            sendRejected(peer.id, Cmd::PUBSUB_SUB, 0, Reason::MALFORMED, "bad sub id");
            return;
        }
    }
    // target_type, target_id: skipped (whole-runtime subscription)
    args.skip();
    args.skip();
    int32_t flush = 0;
    if (args.peek() == MsgPack::Type::Int) {
        args.readInt(flush);
    }
    for (int i = 0; i < MICROFLO_MAX_SUBSCRIPTIONS; i++) {
        if (!subs_[i].used || (subs_[i].peer == peer.id && subs_[i].subId == subIdUsed
                && (subs_[i].subIdIsStr == subIdIsStr)
                && (!subIdIsStr || strcmp(subs_[i].subIdStr, subIdStr) == 0))) {
            subs_[i].used = true;
            subs_[i].subId = subIdUsed;
            subs_[i].subIdIsStr = subIdIsStr;
            if (subIdIsStr) {
                strcpy(subs_[i].subIdStr, subIdStr);
            } else {
                subs_[i].subIdStr[0] = '\0';
            }
            subs_[i].peer = peer.id;
            subs_[i].flushIntervalMs = (uint32_t)(flush > 0 ? flush : 0);
            return;
        }
    }
    sendRejected(peer.id, Cmd::PUBSUB_SUB, 0, Reason::LINK_SATURATED, "subscription table full");
}

// ---------------------------------------------------------------------------
// execution control (0x40/0x47/0x48)

void FbpRuntime::handleRunCtrl(Peer &peer, MsgPack::Reader &args)
{
    if (!hasCapability(peer, Capability::LIFECYCLE_CTRL)) {
        sendRejected(peer.id, Cmd::RUN_CTRL, 0, Reason::PERMISSION_DENIED, 0);
        return;
    }
    int32_t action = 0;
    if (args.peek() != MsgPack::Type::Int || !args.readInt(action)) {
        sendRejected(peer.id, Cmd::RUN_CTRL, 0, Reason::MALFORMED, "bad action");
        return;
    }
    char planeId[MICROFLO_MAX_NODE_NAME + 1];
    planeId[0] = '\0';
    {
        const MsgPack::Type t = args.peek();
        if (t == MsgPack::Type::Nil) {
            args.readNil();
        } else if (t == MsgPack::Type::Str) {
            const char *s = 0;
            size_t len = 0;
            if (!args.readStr(s, len) || len > MICROFLO_MAX_NODE_NAME) {
                sendRejected(peer.id, Cmd::RUN_CTRL, 0, Reason::MALFORMED, "bad plane id");
                return;
            }
            memcpy(planeId, s, len);
            planeId[len] = '\0';
        }
    }
    uint8_t reason = Reason::UNSPECIFIED;
    Plane *plane = resolvePlane(planeId, false, reason);
    if (!plane) {
        sendRejected(peer.id, Cmd::RUN_CTRL, planeId, reason, 0);
        return;
    }
    if (plane->subgraph) {
        // Lifecycle never targets subgraph planes. It follows the parent (§5)
        sendRejected(peer.id, Cmd::RUN_CTRL, planeId, Reason::UNSUPPORTED, 0);
        return;
    }

    // [0x01 Pause, 0x02 Resume, 0x03 Step, 0x04 Start, 0x05 Stop]
    // The engine gates delivery on its own state: mirror the flag into
    // Network::start()/stop().
    switch (action) {
    case 0x01: // Pause: stop processing; queued packets keep buffering
        plane->running = false;
        plane->network->stop();
        recordLifecycle(Lifecycle::PAUSED, *plane);
        break;
    case 0x02: // Resume
        plane->running = true;
        plane->network->start();
        recordLifecycle(Lifecycle::RESUMED, *plane);
        break;
    case 0x03: // Step: not served (§7.4: pause/resume/start/stop)
        sendRejected(peer.id, Cmd::RUN_CTRL, planeId, Reason::UNSUPPORTED, 0);
        return;
    case 0x04: // Start
        plane->running = true;
        plane->network->start();
        recordLifecycle(Lifecycle::START, *plane);
        break;
    case 0x05: // Stop
        plane->running = false;
        plane->network->stop();
        recordLifecycle(Lifecycle::STOP, *plane);
        break;
    default:
        sendRejected(peer.id, Cmd::RUN_CTRL, planeId, Reason::MALFORMED, "bad action");
        return;
    }
    // Lifecycle changes stream to all telemetry subscribers (§7)
    flushTelemetry();
}

void FbpRuntime::handlePacketSend(Peer &peer, MsgPack::Reader &args)
{
    if (!hasCapability(peer, Capability::LIFECYCLE_CTRL)) {
        sendRejected(peer.id, Cmd::PACKET_SEND, 0, Reason::PERMISSION_DENIED, 0);
        return;
    }
    char planeId[MICROFLO_MAX_NODE_NAME + 1];
    planeId[0] = '\0';
    {
        const MsgPack::Type t = args.peek();
        if (t == MsgPack::Type::Nil) {
            args.readNil();
        } else if (t == MsgPack::Type::Str) {
            const char *s = 0;
            size_t len = 0;
            if (!args.readStr(s, len) || len > MICROFLO_MAX_NODE_NAME) {
                sendRejected(peer.id, Cmd::PACKET_SEND, 0, Reason::MALFORMED, "bad plane id");
                return;
            }
            memcpy(planeId, s, len);
            planeId[len] = '\0';
        } else {
            sendRejected(peer.id, Cmd::PACKET_SEND, 0, Reason::MALFORMED, "bad plane id");
            return;
        }
    }
    const char *portName = 0;
    size_t portLen = 0;
    if (args.peek() != MsgPack::Type::Str || !args.readStr(portName, portLen)
            || portLen > MICROFLO_MAX_EXPORT_NAME) {
        sendRejected(peer.id, Cmd::PACKET_SEND, planeId, Reason::MALFORMED, "bad port");
        return;
    }
    char port[MICROFLO_MAX_EXPORT_NAME + 1];
    memcpy(port, portName, portLen);
    port[portLen] = '\0';

    // §7 upload-referenced payloads: the single-key map {"rns": token}
    // resolves against the sending link's buffered uploads. Unresolved
    // references are rejected, never silently dropped. The wire type is
    // the discrimination: a string/map/binary value is inline, the map with
    // exactly one string key `rns` is an upload reference
    Packet payload;
    {
        const MsgPack::Type t = args.peek();
        if (t == MsgPack::Type::Map) {
            MsgPack::Reader probe = args;
            size_t probePairs = 0;
            if (probe.readMapHeader(probePairs) && probePairs == 1) {
                const char *k = 0;
                size_t klen = 0;
                if (probe.peek() == MsgPack::Type::Str && probe.readStr(k, klen)
                        && klen == 3 && memcmp(k, "rns", 3) == 0
                        && probe.peek() == MsgPack::Type::Str) {
                    const char *tok = 0;
                    size_t tokLen = 0;
                    if (!probe.readStr(tok, tokLen) || tokLen == 0 || tokLen > 64) {
                        sendRejected(peer.id, Cmd::PACKET_SEND, planeId, Reason::MALFORMED, "bad upload token");
                        return;
                    }
                    char token[65];
                    memcpy(token, tok, tokLen);
                    token[tokLen] = '\0';
                    uint8_t uploaded[MICROFLO_MAX_UPLOAD_BYTES];
                    size_t uploadedLen = 0;
                    if (!transport_->takeUpload(peer.id, token, uploaded, sizeof(uploaded), uploadedLen)) {
                        sendRejected(peer.id, Cmd::PACKET_SEND, planeId, Reason::PAYLOAD_UNSUPPORTED,
                                     "payload upload not found or already consumed");
                        return;
                    }
                    MsgPack::Reader valueReader(uploaded, uploadedLen);
                    payload = packetFromValue(valueReader);
                    if (!payload.isData()) {
                        sendRejected(peer.id, Cmd::PACKET_SEND, planeId, Reason::PAYLOAD_UNSUPPORTED, 0);
                        return;
                    }
                    // skip the reference map in the outer reader
                    args.skip();
                }
            }
        }
        if (!payload.isData()) {
            payload = packetFromValue(args);
            if (!payload.isData()) {
                sendRejected(peer.id, Cmd::PACKET_SEND, planeId, Reason::PAYLOAD_UNSUPPORTED, 0);
                return;
            }
        }
    }

    uint8_t reason = Reason::UNSPECIFIED;
    Plane *plane = resolvePlane(planeId, false, reason);
    if (!plane) {
        sendRejected(peer.id, Cmd::PACKET_SEND, planeId, reason, 0);
        return;
    }
    if (plane->subgraph) {
        // Remote-subgraph packets are a deliberate protocol omission (§12,
        // follow-on to 0x47). Parent-plane injection rides the parent's
        // exports, which re-target through instance boundaries
        sendRejected(peer.id, Cmd::PACKET_SEND, planeId, Reason::UNSUPPORTED, 0);
        return;
    }

    // The port is an exported inport of the plane (main) or the fixture's
    // exported inport (ephemeral)
    const ModelExport *ex = 0;
    for (int i = 0; i < plane->model->liveExportCount(); i++) {
        const ModelExport *e = plane->model->liveExportAt(i);
        if (!e->isOutport && strcmp(e->publicName, port) == 0) {
            ex = e;
            break;
        }
    }
    if (!ex) {
        sendRejected(peer.id, Cmd::PACKET_SEND, planeId, Reason::UNKNOWN_TARGET, "unknown export");
        return;
    }

    // Resolve the export to node+port and inject. Exports targeting a
    // subgraph instance re-target through the instance boundary
    MicroFlo::NodeId tgt = 0;
    MicroFlo::PortId portIdx = 0;
    if (!resolveModelEndpoint(*plane, 0, ex->node, ex->port, false, tgt, portIdx)) {
        sendRejected(peer.id, Cmd::PACKET_SEND, planeId, Reason::UNKNOWN_TARGET, 0);
        return;
    }
    impl_->activePlane = plane;
    plane->network->sendMessageTo(tgt, portIdx, payload);
}

// ---------------------------------------------------------------------------
// client streams (0x49/0x4A)
//
// A stream holds an exported inport open across many 0x47 packets until
// the EOT. The remote fbp-spec runner's case flow requires it. This
// engine has no EOT-driven auto-stop, so the open state is bookkeeping:
// the port stays connected, packets enqueue as usual, and the EOT just
// closes the stream. No success reply matches the reference's
// fire-and-forget pattern. Failures answer 0x17.

void FbpRuntime::clearStreamsForPlane(int planeIdx)
{
    for (int i = 0; i < MICROFLO_MAX_STREAMS; i++) {
        if (streams_[i].used && streams_[i].planeIdx == planeIdx) {
            streams_[i].used = false;
            streams_[i].planeIdx = -1;
            streams_[i].port[0] = '\0';
        }
    }
}

void FbpRuntime::handleStreamOpen(Peer &peer, MsgPack::Reader &args)
{
    if (!hasCapability(peer, Capability::LIFECYCLE_CTRL)) {
        sendRejected(peer.id, Cmd::STREAM_OPEN, 0, Reason::PERMISSION_DENIED, 0);
        return;
    }
    char planeId[MICROFLO_MAX_NODE_NAME + 1];
    planeId[0] = '\0';
    {
        const MsgPack::Type t = args.peek();
        if (t == MsgPack::Type::Nil) {
            args.readNil();
        } else if (t == MsgPack::Type::Str) {
            const char *s = 0;
            size_t len = 0;
            if (!args.readStr(s, len) || len > MICROFLO_MAX_NODE_NAME) {
                sendRejected(peer.id, Cmd::STREAM_OPEN, 0, Reason::MALFORMED, "bad plane id");
                return;
            }
            memcpy(planeId, s, len);
            planeId[len] = '\0';
        } else {
            sendRejected(peer.id, Cmd::STREAM_OPEN, 0, Reason::MALFORMED, "bad plane id");
            return;
        }
    }
    const char *portName = 0;
    size_t portLen = 0;
    if (args.peek() != MsgPack::Type::Str || !args.readStr(portName, portLen)
            || portLen == 0 || portLen > MICROFLO_MAX_EXPORT_NAME) {
        sendRejected(peer.id, Cmd::STREAM_OPEN, planeId, Reason::MALFORMED, "bad port");
        return;
    }
    char port[MICROFLO_MAX_EXPORT_NAME + 1];
    memcpy(port, portName, portLen);
    port[portLen] = '\0';

    uint8_t reason = Reason::UNSPECIFIED;
    Plane *plane = resolvePlane(planeId, false, reason);
    if (!plane) {
        sendRejected(peer.id, Cmd::STREAM_OPEN, planeId, reason, 0);
        return;
    }
    if (plane->subgraph) {
        sendRejected(peer.id, Cmd::STREAM_OPEN, planeId, Reason::UNSUPPORTED, 0);
        return;
    }

    // The stream target is an exported inport of the plane
    bool found = false;
    for (int i = 0; i < plane->model->liveExportCount(); i++) {
        const ModelExport *e = plane->model->liveExportAt(i);
        if (!e->isOutport && strcmp(e->publicName, port) == 0) {
            found = true;
            break;
        }
    }
    if (!found) {
        sendRejected(peer.id, Cmd::STREAM_OPEN, planeId, Reason::UNKNOWN_TARGET, "unknown export");
        return;
    }

    // One stream per (plane, port)
    for (int i = 0; i < MICROFLO_MAX_STREAMS; i++) {
        if (streams_[i].used && streams_[i].planeIdx == (int)(plane - planes_)
                && strcmp(streams_[i].port, port) == 0) {
            sendRejected(peer.id, Cmd::STREAM_OPEN, planeId, Reason::INVALID_STATE,
                         "a client stream is already open on that port");
            return;
        }
    }
    for (int i = 0; i < MICROFLO_MAX_STREAMS; i++) {
        if (!streams_[i].used) {
            streams_[i].used = true;
            streams_[i].planeIdx = (int)(plane - planes_);
            memcpy(streams_[i].port, port, portLen);
            streams_[i].port[portLen] = '\0';
            return;
        }
    }
    sendRejected(peer.id, Cmd::STREAM_OPEN, planeId, Reason::LINK_SATURATED,
                 "stream table full");
}

void FbpRuntime::handleStreamEot(Peer &peer, MsgPack::Reader &args)
{
    if (!hasCapability(peer, Capability::LIFECYCLE_CTRL)) {
        sendRejected(peer.id, Cmd::STREAM_EOT, 0, Reason::PERMISSION_DENIED, 0);
        return;
    }
    char planeId[MICROFLO_MAX_NODE_NAME + 1];
    planeId[0] = '\0';
    {
        const MsgPack::Type t = args.peek();
        if (t == MsgPack::Type::Nil) {
            args.readNil();
        } else if (t == MsgPack::Type::Str) {
            const char *s = 0;
            size_t len = 0;
            if (!args.readStr(s, len) || len > MICROFLO_MAX_NODE_NAME) {
                sendRejected(peer.id, Cmd::STREAM_EOT, 0, Reason::MALFORMED, "bad plane id");
                return;
            }
            memcpy(planeId, s, len);
            planeId[len] = '\0';
        } else {
            sendRejected(peer.id, Cmd::STREAM_EOT, 0, Reason::MALFORMED, "bad plane id");
            return;
        }
    }
    const char *portName = 0;
    size_t portLen = 0;
    if (args.peek() != MsgPack::Type::Str || !args.readStr(portName, portLen)
            || portLen == 0 || portLen > MICROFLO_MAX_EXPORT_NAME) {
        sendRejected(peer.id, Cmd::STREAM_EOT, planeId, Reason::MALFORMED, "bad port");
        return;
    }
    char port[MICROFLO_MAX_EXPORT_NAME + 1];
    memcpy(port, portName, portLen);
    port[portLen] = '\0';

    uint8_t reason = Reason::UNSPECIFIED;
    Plane *plane = resolvePlane(planeId, false, reason);
    if (!plane) {
        sendRejected(peer.id, Cmd::STREAM_EOT, planeId, reason, 0);
        return;
    }
    if (plane->subgraph) {
        sendRejected(peer.id, Cmd::STREAM_EOT, planeId, Reason::UNSUPPORTED, 0);
        return;
    }
    for (int i = 0; i < MICROFLO_MAX_STREAMS; i++) {
        if (streams_[i].used && streams_[i].planeIdx == (int)(plane - planes_)
                && strcmp(streams_[i].port, port) == 0) {
            streams_[i].used = false;
            streams_[i].planeIdx = -1;
            streams_[i].port[0] = '\0';
            return;
        }
    }
    sendRejected(peer.id, Cmd::STREAM_EOT, planeId, Reason::INVALID_STATE,
                 "no open stream on that port");
}

void FbpRuntime::handleGetStatus(Peer &peer)
{
    if (!hasCapability(peer, Capability::GRAPH_READ)) {
        sendRejected(peer.id, Cmd::GET_STATUS, 0, Reason::PERMISSION_DENIED, 0);
        return;
    }
    Plane &main = *mainPlane();
    // [0x48, epoch_id, run_state, uptime_ms, advertised_mask]
    const uint8_t advertised = Capability::GRAPH_READ | Capability::GRAPH_EDIT
        | Capability::TELEMETRY_READ | Capability::COMPONENT_READ
        | Capability::LIFECYCLE_CTRL;
    const uint8_t runState = main.running ? 0x01 : 0x00;

    uint8_t buf[MICROFLO_MAX_PACKET_BYTES];
    MsgPack::Writer w(buf, sizeof(buf));
    w.putArrayHeader(5);
    w.putInt(Cmd::GET_STATUS);
    w.putStr(main.epoch, 64);
    w.putInt(runState);
    w.putInt((int32_t)(io_->TimerCurrentMs() - impl_->bootMs));
    w.putInt(advertised);
    if (w.ok()) {
        transport_->sendFrame(peer.id, buf, w.size());
    }
}

// ---------------------------------------------------------------------------
// telemetry plumbing

// One DATA event per model edge from this outport. A send with no model
// edges (unconnected, or crossing the instance boundary outward) emits once
// with a nil target on the owning plane
void FbpRuntime::emitDataEvents(Plane &plane, const char *modelId, const char *portName,
                                const Packet &pkg, bool nilFallback)
{
    bool emitted = false;
    for (int i = 0; i < plane.model->liveEdgeCount(); i++) {
        const ModelEdge *e = plane.model->liveEdgeAt(i);
        if (strcmp(e->fromNode, modelId) != 0 || strcmp(e->fromPort, portName) != 0) {
            continue;
        }
        if (impl_->eventCount >= MICROFLO_TELEMETRY_EVENTS) {
            break;
        }
        Impl::TelEvent &ev = impl_->events[impl_->eventCount++];
        ev.type = EventType::DATA;
        ev.plane = &plane;
        strncpy(ev.srcNode, modelId, MICROFLO_MAX_NODE_NAME);
        strncpy(ev.srcPort, portName, MICROFLO_MAX_PORT_NAME);
        strncpy(ev.tgtNode, e->toNode, MICROFLO_MAX_NODE_NAME);
        strncpy(ev.tgtPort, e->toPort, MICROFLO_MAX_PORT_NAME);
        ev.hasTgt = true;
        ev.pkt = pkg;
        emitted = true;
    }
    if (!emitted && nilFallback && impl_->eventCount < MICROFLO_TELEMETRY_EVENTS) {
        Impl::TelEvent &ev = impl_->events[impl_->eventCount++];
        ev.type = EventType::DATA;
        ev.plane = &plane;
        strncpy(ev.srcNode, modelId, MICROFLO_MAX_NODE_NAME);
        strncpy(ev.srcPort, portName, MICROFLO_MAX_PORT_NAME);
        ev.hasTgt = false;
        ev.pkt = pkg;
    }
}

// The plane whose model a send belongs to: subgraph children live in their
// root plane's network, so the active plane resolves through the plane tree
FbpRuntime::Plane *FbpRuntime::owningPlaneOf(const Component &sender)
{
    Plane *active = impl_->activePlane;
    if (!active) {
        return 0;
    }
    if (sender.id() < Network::firstNodeId || sender.id() >= MICROFLO_MAX_NODES) {
        return active;
    }
    for (int i = firstSubgraphPlaneIdx(); i < planeCount_; i++) {
        const Plane &p = planes_[i];
        // Children are only ever sent from the network their plane is a
        // view over (never during that network's tick from another plane's
        // expansion), so the network pointer disambiguates planes that
        // reuse node id ranges
        if (p.used && p.subgraph && p.network == active->network
                && p.nodeIds[sender.id()][0]) {
            return &planes_[i];
        }
    }
    return active;
}

void FbpRuntime::packetSent(const Message &m, const Component *sender, MicroFlo::PortId senderPort)
{
    if (!sender || !impl_->activePlane || senderPort < 0) {
        return;
    }
    Plane *plane = owningPlaneOf(*sender);
    if (!plane) {
        return;
    }
    const char *modelId = modelIdOf(*plane, sender->id());
    if (!modelId[0]) {
        return;
    }
    const ModelNode *node = plane->model->findNode(modelId);
    if (!node) {
        return;
    }
    const MicroFlo::ComponentMeta *meta = registry_.find(node->component);
    if (!meta || senderPort >= meta->outPortCount) {
        return;
    }
    const char *portName = meta->ports[meta->inPortCount + senderPort].name;

    emitDataEvents(*plane, modelId, portName, m.pkg, true);

    // Effective-plane attribution walks outward: when the emitting physical
    // port is the instance's exported outport, the packet also belongs to
    // the parent plane's edges from that instance port (and onward, for
    // nested instances)
    Plane *cur = plane;
    while (cur->subgraph) {
        const MicroFlo::SubgraphDef *def = registry_.findSubgraph(cur->component);
        if (!def) {
            break;
        }
        bool wired = false;
        for (uint8_t i = def->inPortCount;
                i < (uint8_t)(def->inPortCount + def->outPortCount)
                    && i < cur->portWireCount; i++) {
            const SubgraphPortWire &wire = cur->portWires[i];
            if (wire.node == sender->id() && wire.port == senderPort) {
                if (cur->parentPlaneIdx < 0 || cur->parentPlaneIdx >= planeCount_) {
                    break;
                }
                Plane &parent = planes_[cur->parentPlaneIdx];
                emitDataEvents(parent, cur->instanceLeaf, def->ports[i].name, m.pkg, false);
                cur = &parent;
                wired = true;
                break;
            }
        }
        if (!wired) {
            break;
        }
    }
}

void FbpRuntime::emitDebug(DebugLevel level, DebugId id)
{
    (void)level;
    (void)id;
}

void FbpRuntime::recordLifecycle(uint8_t transition, Plane &plane)
{
    if (impl_->eventCount >= MICROFLO_TELEMETRY_EVENTS) {
        return;
    }
    Impl::TelEvent &ev = impl_->events[impl_->eventCount++];
    ev.type = EventType::LIFECYCLE;
    ev.plane = &plane;
    ev.srcNode[0] = '\0';
    ev.srcPort[0] = '\0';
    ev.hasTgt = false;
    ev.pkt = Packet::makeInt(transition);
}

void FbpRuntime::flushTelemetry()
{
    if (impl_->eventCount == 0) {
        return;
    }
    const long now = io_->TimerCurrentMs();

    // Group the buffered events by their plane: a chunk carries exactly
    // one plane's id, and consumers filter per plane (the remote fbp-spec
    // runner matches chunk.planeId)
    int groupCount = 0;
    Plane *groups[MICROFLO_TELEMETRY_EVENTS];
    for (int e = 0; e < impl_->eventCount; e++) {
        Plane *p = impl_->events[e].plane;
        bool seen = false;
        for (int g = 0; g < groupCount; g++) {
            if (groups[g] == p) {
                seen = true;
                break;
            }
        }
        if (!seen) {
            groups[groupCount++] = p;
        }
    }

    for (int s = 0; s < MICROFLO_MAX_SUBSCRIPTIONS; s++) {
        if (!subs_[s].used) {
            continue;
        }
        for (int g = 0; g < groupCount; g++) {
            Plane &plane = groups[g] ? *groups[g] : *mainPlane();
            // §7 chunk-split carriage: each flush emits as many chunks as
            // the peer MDU requires, split chronologically. Each chunk's
            // deltas are relative to its own base timestamp. A single event
            // whose own chunk would still overflow rides the 0x33 carriage
            const size_t bound = transport_->mdu(subs_[s].peer);
            const size_t mdu = bound == 0 ? MICROFLO_MAX_FRAME_BYTES : bound;

            // Encode each of this plane's events standalone (bounded), then
            // compose chunks that fit exactly, with no header patching
            struct EncEvent {
                Plane *plane;
                uint8_t bytes[512];
                size_t len;
            };
            EncEvent enc[MICROFLO_TELEMETRY_EVENTS];
            int encCount = 0;
            for (int e = 0; e < impl_->eventCount; e++) {
                if (impl_->events[e].plane != groups[g]) {
                    continue;
                }
                const Impl::TelEvent &ev = impl_->events[e];
                EncEvent &out = enc[encCount];
                out.plane = ev.plane;
                MsgPack::Writer w(out.bytes, sizeof(out.bytes));
                w.putArrayHeader(3);
                w.putInt(0); // delta: coarse cadence is runtime policy
                w.putInt(ev.type);
                if (ev.type == EventType::DATA) {
                    w.putArrayHeader(3);
                    writeRef(w, ev.srcNode, ev.srcPort);
                    if (ev.hasTgt) {
                        writeRef(w, ev.tgtNode, ev.tgtPort);
                    } else {
                        w.putNil();
                    }
                    writePacketValue(w, ev.pkt);
                } else if (ev.type == EventType::LIFECYCLE) {
                    w.putInt(ev.pkt.asInt());
                } else {
                    w.putNil();
                }
                out.len = w.ok() ? w.size() : 0;
                encCount++;
                if (encCount >= MICROFLO_TELEMETRY_EVENTS) {
                    break;
                }
            }

            size_t idx = 0;
            while (idx < (size_t)encCount) {
                // Greedily fill one chunk: header + as many events as fit
                uint8_t buf[MICROFLO_MAX_FRAME_BYTES];
                MsgPack::Writer w(buf, sizeof(buf));
                w.putArrayHeader(5);
                w.putInt(Cmd::FLOWTRACE_CHUNK);
                if (subs_[s].subIdIsStr) {
                    w.putStr(subs_[s].subIdStr, strlen(subs_[s].subIdStr));
                } else {
                    w.putInt((int32_t)subs_[s].subId);
                }
                if (plane.id[0]) {
                    w.putStr(plane.id, strlen(plane.id));
                } else {
                    w.putNil();
                }
                w.putInt((int32_t)(now - impl_->bootMs));
                const size_t headerLen = w.size();
                size_t events = 0;
                size_t total = headerLen + 1; // + fixarray header
                while (idx + events < (size_t)encCount
                       && total + enc[idx + events].len <= mdu) {
                    total += enc[idx + events].len;
                    events++;
                }
                if (events == 0) {
                    // The single event's own chunk overflows the MDU: the
                    // 0x33 carriage carries it (§7)
                    MsgPack::Writer big(buf, sizeof(buf));
                    big.putArrayHeader(5);
                    big.putInt(Cmd::FLOWTRACE_CHUNK);
                    if (subs_[s].subIdIsStr) {
                        big.putStr(subs_[s].subIdStr, strlen(subs_[s].subIdStr));
                    } else {
                        big.putInt((int32_t)subs_[s].subId);
                    }
                    if (plane.id[0]) {
                        big.putStr(plane.id, strlen(plane.id));
                    } else {
                        big.putNil();
                    }
                    big.putInt((int32_t)(now - impl_->bootMs));
                    big.putArrayHeader(1);
                    big.putRaw(enc[idx].bytes, enc[idx].len);
                    if (big.ok()) {
                        sendCarried(subs_[s].peer, buf, big.size(), Capability::TELEMETRY_READ);
                    }
                    idx++;
                    continue;
                }
                w.putArrayHeader(events);
                for (size_t k = 0; k < events; k++) {
                    w.putRaw(enc[idx + k].bytes, enc[idx + k].len);
                }
                if (w.ok()) {
                    transport_->sendFrame(subs_[s].peer, buf, w.size());
                }
                idx += events;
            }
        }
    }
    impl_->eventCount = 0;
}

void FbpRuntime::poll()
{
    for (int i = 0; i < planeCount_; i++) {
        if (!planes_[i].used || !planes_[i].running) {
            continue;
        }
        impl_->activePlane = &planes_[i];
        planes_[i].network->runTick();
    }
    impl_->activePlane = mainPlane();
    flushTelemetry();
    impl_->activePlane = 0;
}

} // namespace Runtime
} // namespace MicroFlo
