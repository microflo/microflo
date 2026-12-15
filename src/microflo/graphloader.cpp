/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 * MicroFlo may be freely distributed under the MIT license
 */

#include "graphloader.hpp"
#include <ArduinoJson.h>
#include <stdio.h>
#include <string.h>

namespace {

#define GRAPH_FAIL(code_, message_) \
    do { \
        out_error = Packet::makeError((code_), "graph", (message_)); \
        return MicroFlo::ErrorGraphLoadFailed; \
    } while (0)

// FBP graph node ids ("processes" keys) mapped to network node ids

// JSON value -> Packet under the declared value model. Objects/arrays and
// fractional numbers are outside the model and rejected (ERR_BAD_INPUT at
// the call site).
bool jsonToPacket(JsonVariant v, Packet &out)
{
    if (v.isNull()) {
        out = Packet::bang(); // FBP null data convention: a bang pulse
        return true;
    }
    if (v.is<bool>()) {
        out = Packet::makeBool(v.as<bool>());
        return true;
    }
    if (v.is<const char *>()) {
        const char *s = v.as<const char *>();
        if (strlen(s) > MICROFLO_MAX_STR_BYTES) {
            return false; // caller distinguishes ERR_LIMIT
        }
        out = Packet::makeStr(s, strlen(s));
        return true;
    }
    if (v.is<long>()) {
        out = Packet::makeInt((int32_t)v.as<long>());
        return true;
    }
    if (v.is<double>()) {
        const double d = v.as<double>();
        if (d != (double)((int32_t)d)) {
            return false; // fractional: outside the value model
        }
        out = Packet::makeInt((int32_t)d);
        return true;
    }
    return false;
}

// Instances of one graph level: subgraph nodes expanded during a build.
// Names are unique across nodes and instances of the level.
struct LevelInstances {
    char names[MICROFLO_MAX_SUBGRAPH_INSTANCES][MICROFLO_MAX_NODE_NAME + 1];
    int wirings[MICROFLO_MAX_SUBGRAPH_INSTANCES];
    int count;

    LevelInstances() : count(0) {}

    bool add(const char *name, int wiringIdx) {
        if (count >= MICROFLO_MAX_SUBGRAPH_INSTANCES || strlen(name) == 0
                || strlen(name) > MICROFLO_MAX_NODE_NAME || find(name) >= 0) {
            return false;
        }
        strncpy(names[count], name, MICROFLO_MAX_NODE_NAME);
        names[count][MICROFLO_MAX_NODE_NAME] = '\0';
        wirings[count] = wiringIdx;
        count++;
        return true;
    }

    int find(const char *name) const {
        if (!name) {
            return -1;
        }
        for (int i = 0; i < count; i++) {
            if (strcmp(names[i], name) == 0) {
                return i;
            }
        }
        return -1;
    }
};

} // namespace

// ---------------------------------------------------------------------------
// subgraph expansion (graphs as components)

MicroFlo::Error expandSubgraph(Network &network, const ComponentRegistry &registry,
                               const MicroFlo::SubgraphDef &def,
                               const char *instancePath, int depth,
                               SubgraphWiringTable &out, Packet &out_error)
{
#define SG_FAIL(code_, message_) \
    do { \
        out_error = Packet::makeError((code_), "graph", (message_)); \
        return MicroFlo::ErrorGraphLoadFailed; \
    } while (0)

    if (depth > MICROFLO_MAX_SUBGRAPH_DEPTH) {
        SG_FAIL(ErrorCode::ERR_LIMIT, "subgraph nesting too deep");
    }
    if (!def.json || def.jsonLen == 0) {
        SG_FAIL(ErrorCode::ERR_BAD_INPUT, "subgraph definition has no graph");
    }
    if (strlen(instancePath) > MICROFLO_MAX_NODE_NAME) {
        SG_FAIL(ErrorCode::ERR_LIMIT, "subgraph instance path too long");
    }
    SubgraphWiring *wiring = out.add(instancePath, def.name);
    if (!wiring) {
        SG_FAIL(ErrorCode::ERR_LIMIT, "subgraph instance limit exceeded");
    }

    JsonDocument doc;
    const DeserializationError parseError = deserializeJson(doc, def.json, def.jsonLen);
    if (parseError) {
        SG_FAIL(ErrorCode::ERR_PARSE, parseError.c_str());
    }
    if (!doc["processes"].is<JsonObject>()) {
        SG_FAIL(ErrorCode::ERR_PARSE, "subgraph missing processes map");
    }

    // Per-level child names: bounded by the per-instance child budget, not
    // the whole-network node budget (recursion depth is bounded, so the
    // stack tables stay small on embedded targets)
    struct LevelNames {
        char names[MICROFLO_MAX_SUBGRAPH_NODES][MICROFLO_MAX_NODE_NAME + 1];
        MicroFlo::NodeId ids[MICROFLO_MAX_SUBGRAPH_NODES];
        char instNames[MICROFLO_MAX_SUBGRAPH_NODES][MICROFLO_MAX_NODE_NAME + 1];
        int instWirings[MICROFLO_MAX_SUBGRAPH_NODES];
        int count;
        int instCount;

        LevelNames() : count(0), instCount(0) {}

        bool addName(const char *name, MicroFlo::NodeId id) {
            if (count >= MICROFLO_MAX_SUBGRAPH_NODES || strlen(name) == 0
                    || strlen(name) > MICROFLO_MAX_NODE_NAME || findName(name) >= 0
                    || findInstance(name) >= 0) {
                return false;
            }
            strncpy(names[count], name, MICROFLO_MAX_NODE_NAME);
            names[count][MICROFLO_MAX_NODE_NAME] = '\0';
            ids[count] = id;
            count++;
            return true;
        }
        int findName(const char *name) const {
            if (!name) return -1;
            for (int i = 0; i < count; i++) {
                if (strcmp(names[i], name) == 0) return i;
            }
            return -1;
        }
        bool addInstance(const char *name, int wiringIdx) {
            if (instCount >= MICROFLO_MAX_SUBGRAPH_NODES || strlen(name) == 0
                    || strlen(name) > MICROFLO_MAX_NODE_NAME || findName(name) >= 0
                    || findInstance(name) >= 0) {
                return false;
            }
            strncpy(instNames[instCount], name, MICROFLO_MAX_NODE_NAME);
            instNames[instCount][MICROFLO_MAX_NODE_NAME] = '\0';
            instWirings[instCount] = wiringIdx;
            instCount++;
            return true;
        }
        int findInstance(const char *name) const {
            if (!name) return -1;
            for (int i = 0; i < instCount; i++) {
                if (strcmp(instNames[i], name) == 0) return i;
            }
            return -1;
        }
    };
    LevelNames names;

    // --- child nodes (recursing into nested subgraph instances) ------------
    JsonObject processes = doc["processes"].as<JsonObject>();
    for (JsonPair kv : processes) {
        const char *childName = kv.key().c_str();
        JsonVariant pdef = kv.value();
        if (!pdef["component"].is<const char *>()) {
            SG_FAIL(ErrorCode::ERR_PARSE, "subgraph process missing component");
        }
        const char *componentName = pdef["component"].as<const char *>();

        const MicroFlo::SubgraphDef *childDef = registry.findSubgraph(componentName);
        if (childDef) {
            const size_t pathLen = strlen(instancePath) + 1 + strlen(childName);
            if (strlen(childName) == 0 || pathLen > MICROFLO_MAX_NODE_NAME) {
                SG_FAIL(ErrorCode::ERR_LIMIT, "subgraph instance path too long");
            }
            char childPath[MICROFLO_MAX_NODE_NAME + 1];
            snprintf(childPath, sizeof(childPath), "%s.%s", instancePath, childName);
            const int childWiringIdx = out.count(); // the child's own slot
            const MicroFlo::Error err = expandSubgraph(network, registry, *childDef,
                                                       childPath, depth + 1, out, out_error);
            if (err != MicroFlo::ErrorOk) {
                return err; // out_error already set
            }
            if (!names.addInstance(childName, childWiringIdx)) {
                SG_FAIL(ErrorCode::ERR_LIMIT, "subgraph process id duplicate or too long");
            }
        } else {
            MicroFlo::NodeId nodeId = 0;
            const MicroFlo::Error err = network.addNode(componentName, &nodeId);
            if (err == MicroFlo::ErrorUnknownComponent) {
                SG_FAIL(ErrorCode::ERR_NOT_FOUND, componentName);
            } else if (err != MicroFlo::ErrorOk) {
                SG_FAIL(ErrorCode::ERR_LIMIT, "node limit exceeded");
            }
            if (!names.addName(childName, nodeId)) {
                SG_FAIL(ErrorCode::ERR_LIMIT, "subgraph process id duplicate or too long");
            }
            if (wiring->childCount >= MICROFLO_MAX_SUBGRAPH_NODES) {
                SG_FAIL(ErrorCode::ERR_LIMIT, "subgraph child node limit exceeded");
            }
            SubgraphChildNode &child = wiring->children[wiring->childCount++];
            strncpy(child.modelId, childName, MICROFLO_MAX_NODE_NAME);
            child.modelId[MICROFLO_MAX_NODE_NAME] = '\0';
            strncpy(child.component, componentName, MICROFLO_MAX_COMPONENT_NAME);
            child.component[MICROFLO_MAX_COMPONENT_NAME] = '\0';
            child.id = nodeId;
        }
    }

    // Resolve a def-graph endpoint to a network (node, port) pair. Instance
    // endpoints resolve through the instance's exported ports; the wiring
    // port table is index-parallel to the definition's interface table.
    auto resolveEndpoint = [&](const char *process, const char *port, bool wantOutport,
                               MicroFlo::NodeId &outNode, MicroFlo::PortId &outPort,
                               bool &outLatch) -> bool {
        const int instIdx = names.findInstance(process);
        if (instIdx >= 0) {
            const SubgraphWiring &w = out.at(names.instWirings[instIdx]);
            const MicroFlo::SubgraphDef *idef = registry.findSubgraph(w.component);
            if (!idef) {
                return false;
            }
            for (uint8_t i = 0; i < idef->inPortCount + idef->outPortCount; i++) {
                const MicroFlo::PortMeta &pm = idef->ports[i];
                const bool isOutport = (i >= idef->inPortCount);
                if (isOutport != wantOutport || !MicroFlo::componentIdEquals(pm.name, port)) {
                    continue;
                }
                outNode = w.ports[i].node;
                outPort = w.ports[i].port;
                outLatch = (pm.disposition == MicroFlo::PortDisposition::Latch);
                return true;
            }
            return false;
        }
        const int nameIdx = names.findName(process);
        if (nameIdx < 0) {
            return false;
        }
        outNode = names.ids[nameIdx];
        outPort = wantOutport ? network.outPortIndex(outNode, port)
                              : network.inPortIndex(outNode, port);
        if (outPort < 0) {
            return false;
        }
        outLatch = network.isLatchInport(outNode, outPort);
        return true;
    };

    // --- connections ---------------------------------------------------------
    JsonVariant connectionsVar = doc["connections"];
    if (!connectionsVar.isNull() && connectionsVar.is<JsonArray>()) {
        for (JsonVariant connVar : connectionsVar.as<JsonArray>()) {
            JsonObject conn = connVar.as<JsonObject>();
            JsonObject src = conn["src"];
            JsonObject tgt = conn["tgt"];
            if (tgt.isNull() || !tgt["process"].is<const char *>() || !tgt["port"].is<const char *>()) {
                SG_FAIL(ErrorCode::ERR_PARSE, "subgraph connection missing target");
            }
            const char *tgtProcess = tgt["process"].as<const char *>();
            const char *tgtPort = tgt["port"].as<const char *>();

            MicroFlo::NodeId tgtNode = 0;
            MicroFlo::PortId tgtPortIdx = 0;
            bool tgtLatch = false;
            if (!resolveEndpoint(tgtProcess, tgtPort, false, tgtNode, tgtPortIdx, tgtLatch)) {
                SG_FAIL(ErrorCode::ERR_NOT_FOUND, "subgraph connection target unknown");
            }

            if (src.isNull() || !src["process"].is<const char *>()) {
                // --- IIP: startup data into a latch inport ----------------
                JsonVariant data = conn["data"];
                if (data.isUnbound()) {
                    SG_FAIL(ErrorCode::ERR_PARSE, "subgraph IIP missing data");
                }
                if (!tgtLatch) {
                    SG_FAIL(ErrorCode::ERR_BAD_INPUT, "subgraph IIP target must be a latch inport");
                }
                if (data.is<const char *>() && strlen(data.as<const char *>()) > MICROFLO_MAX_STR_BYTES) {
                    SG_FAIL(ErrorCode::ERR_LIMIT, "subgraph IIP string too long");
                }
                Packet pkt;
                if (!jsonToPacket(data, pkt)) {
                    SG_FAIL(ErrorCode::ERR_BAD_INPUT, "subgraph IIP payload outside the value model");
                }
                if (network.sendMessageTo(tgtNode, tgtPortIdx, pkt) != MicroFlo::ErrorOk) {
                    SG_FAIL(ErrorCode::ERR_LIMIT, "message queue full");
                }
            } else {
                // --- edge ---------------------------------------------------
                if (!src["port"].is<const char *>()) {
                    SG_FAIL(ErrorCode::ERR_PARSE, "subgraph connection missing source port");
                }
                MicroFlo::NodeId srcNode = 0;
                MicroFlo::PortId srcPortIdx = 0;
                bool srcLatch = false;
                if (!resolveEndpoint(src["process"].as<const char *>(),
                                     src["port"].as<const char *>(), true,
                                     srcNode, srcPortIdx, srcLatch)) {
                    SG_FAIL(ErrorCode::ERR_NOT_FOUND, "subgraph connection source unknown");
                }
                if (network.connect(srcNode, srcPortIdx, tgtNode, tgtPortIdx) != MicroFlo::ErrorOk) {
                    SG_FAIL(ErrorCode::ERR_LIMIT, "edge limit exceeded");
                }
            }
        }
    }

    // --- exported ports -> wiring ---------------------------------------------
    for (const char *direction : { "inports", "outports" }) {
        JsonVariant exportsVar = doc[direction];
        if (exportsVar.isNull()) {
            continue;
        }
        if (!exportsVar.is<JsonObject>()) {
            SG_FAIL(ErrorCode::ERR_PARSE, "subgraph exports must be a map");
        }
        const bool isOutport = (strcmp(direction, "outports") == 0);
        for (JsonPair kv : exportsVar.as<JsonObject>()) {
            const char *exportName = kv.key().c_str();
            JsonObject portDef = kv.value();
            if (!portDef["process"].is<const char *>() || !portDef["port"].is<const char *>()) {
                SG_FAIL(ErrorCode::ERR_PARSE, "subgraph export missing process or port");
            }
            MicroFlo::NodeId node = 0;
            MicroFlo::PortId port = 0;
            bool latch = false;
            if (!resolveEndpoint(portDef["process"].as<const char *>(),
                                 portDef["port"].as<const char *>(), isOutport,
                                 node, port, latch)) {
                SG_FAIL(ErrorCode::ERR_NOT_FOUND, "subgraph export unknown");
            }
            if (wiring->portCount >= MICROFLO_MAX_SUBGRAPH_PORTS) {
                SG_FAIL(ErrorCode::ERR_LIMIT, "subgraph export limit exceeded");
            }
            SubgraphPortWire &wire = wiring->ports[wiring->portCount++];
            strncpy(wire.name, exportName, MICROFLO_MAX_EXPORT_NAME);
            wire.name[MICROFLO_MAX_EXPORT_NAME] = '\0';
            wire.node = node;
            wire.port = port;
            wire.isOutport = isOutport;
        }
    }

    return MicroFlo::ErrorOk;
#undef SG_FAIL
}

bool registerSubgraph(ComponentRegistry &registry, const char *name, const char *description,
                      const char *json, size_t length, Packet &out_error)
{
    bool reserved = false;
#define REG_FAIL(code_, message_) \
    do { \
        out_error = Packet::makeError((code_), "graph", (message_)); \
        if (reserved) { \
            registry.removeLastSubgraph(); \
        } \
        return false; \
    } while (0)

    if (!name || !name[0] || strlen(name) > MICROFLO_MAX_COMPONENT_NAME) {
        out_error = Packet::makeError(ErrorCode::ERR_BAD_INPUT, "graph", "invalid subgraph component id");
        return false;
    }
    if (registry.findSubgraph(name)) {
        out_error = Packet::makeError(ErrorCode::ERR_BAD_INPUT, "graph", "duplicate subgraph component id");
        return false;
    }

    JsonDocument doc;
    const DeserializationError parseError = deserializeJson(doc, json, length);
    if (parseError) {
        REG_FAIL(ErrorCode::ERR_PARSE, parseError.c_str());
    }
    if (!doc["processes"].is<JsonObject>()) {
        REG_FAIL(ErrorCode::ERR_PARSE, "subgraph missing processes map");
    }
    JsonObject processes = doc["processes"].as<JsonObject>();

    MicroFlo::SubgraphDef *def = registry.addSubgraph(name);
    if (!def) {
        REG_FAIL(ErrorCode::ERR_LIMIT, "subgraph registry full");
    }
    reserved = true;
    def->json = json;
    def->jsonLen = (uint16_t)(length > 0xFFFF ? 0xFFFF : length);
    strncpy(def->description, description ? description : "", sizeof(def->description) - 1);
    def->description[sizeof(def->description) - 1] = '\0';

    // Exported ports become the component's interface: inports first, then
    // outports, in the graph JSON's declaration order. The wire type and
    // latch/trigger disposition derive from the wired child component port,
    // and the index-parallel wiring table is filled by expandSubgraph in the
    // same order.
    uint8_t inCount = 0;
    uint8_t outCount = 0;
    uint8_t exportTotal = 0;
    for (const char *direction : { "inports", "outports" }) {
        JsonVariant exportsVar = doc[direction];
        if (exportsVar.isNull()) {
            continue;
        }
        if (!exportsVar.is<JsonObject>()) {
            REG_FAIL(ErrorCode::ERR_PARSE, "subgraph exports must be a map");
        }
        const bool isOutport = (strcmp(direction, "outports") == 0);
        for (JsonPair kv : exportsVar.as<JsonObject>()) {
            const char *exportName = kv.key().c_str();
            JsonObject portDef = kv.value();
            if (!portDef["process"].is<const char *>() || !portDef["port"].is<const char *>()) {
                REG_FAIL(ErrorCode::ERR_PARSE, "subgraph export missing process or port");
            }
            JsonObject proc = processes[portDef["process"].as<const char *>()];
            if (!proc["component"].is<const char *>()) {
                REG_FAIL(ErrorCode::ERR_NOT_FOUND, "subgraph export process unknown");
            }
            const MicroFlo::ComponentMeta *meta = registry.find(proc["component"].as<const char *>());
            if (!meta) {
                REG_FAIL(ErrorCode::ERR_NOT_FOUND, "subgraph export component unknown");
            }
            MicroFlo::PortId portIdx = -1;
            MicroFlo::WireType wireType = MicroFlo::WireType::Any;
            MicroFlo::PortDisposition disposition = MicroFlo::PortDisposition::Trigger;
            if (isOutport) {
                for (int i = 0; i < meta->outPortCount; i++) {
                    const MicroFlo::PortMeta &pm = meta->ports[meta->inPortCount + i];
                    if (MicroFlo::componentIdEquals(pm.name, portDef["port"].as<const char *>())) {
                        portIdx = (MicroFlo::PortId)i;
                        wireType = pm.wireType;
                        break;
                    }
                }
            } else {
                for (int i = 0; i < meta->inPortCount; i++) {
                    const MicroFlo::PortMeta &pm = meta->ports[i];
                    if (MicroFlo::componentIdEquals(pm.name, portDef["port"].as<const char *>())) {
                        portIdx = (MicroFlo::PortId)i;
                        wireType = pm.wireType;
                        disposition = pm.disposition;
                        break;
                    }
                }
            }
            if (portIdx < 0) {
                REG_FAIL(ErrorCode::ERR_NOT_FOUND, "subgraph export port unknown");
            }
            if (exportTotal >= MICROFLO_MAX_SUBGRAPH_PORTS) {
                REG_FAIL(ErrorCode::ERR_LIMIT, "subgraph export limit exceeded");
            }
            MicroFlo::SubgraphExport &ex = def->exports[exportTotal];
            strncpy(ex.name, exportName, MICROFLO_MAX_EXPORT_NAME);
            ex.name[MICROFLO_MAX_EXPORT_NAME] = '\0';
            strncpy(ex.node, portDef["process"].as<const char *>(), MICROFLO_MAX_NODE_NAME);
            ex.node[MICROFLO_MAX_NODE_NAME] = '\0';
            strncpy(ex.port, portDef["port"].as<const char *>(), MICROFLO_MAX_PORT_NAME);
            ex.port[MICROFLO_MAX_PORT_NAME] = '\0';
            ex.isOutport = isOutport;

            MicroFlo::PortMeta &pm = def->ports[exportTotal];
            pm.name = ex.name; // the def owns the name storage
            pm.wireType = wireType;
            pm.disposition = isOutport ? MicroFlo::PortDisposition::Trigger : disposition;
            exportTotal++;
            if (isOutport) {
                outCount++;
            } else {
                inCount++;
            }
        }
    }

    def->inPortCount = inCount;
    def->outPortCount = outCount;
    def->meta.name = def->name;
    def->meta.description = def->description;
    def->meta.inPortCount = inCount;
    def->meta.outPortCount = outCount;
    def->meta.ports = def->ports;
    return true;

#undef REG_FAIL
}

// ---------------------------------------------------------------------------
// graph loading

MicroFlo::Error GraphLoader::load(const char *json, size_t length, Packet &out_error)
{
    network_.clearNodes();
    nodeNames_.count = 0;
    instanceCount_ = 0;

    JsonDocument doc;
    const DeserializationError parseError = deserializeJson(doc, json, length);
    if (parseError) {
        GRAPH_FAIL(ErrorCode::ERR_PARSE, parseError.c_str());
    }

    if (!doc["processes"].is<JsonObject>()) {
        GRAPH_FAIL(ErrorCode::ERR_PARSE, "missing processes map");
    }

    NodeNames &nodeNames = nodeNames_;
    SubgraphWiringTable wirings;
    LevelInstances instances;

    // --- nodes -----------------------------------------------------------
    // Subgraph components expand recursively into the same network; edges
    // and IIPs referencing the instance re-target through its exported
    // ports. Registered subgraphs are never instantiated as network nodes.
    JsonObject processes = doc["processes"].as<JsonObject>();
    for (JsonPair kv : processes) {
        const char *nodeName = kv.key().c_str();
        JsonVariant def = kv.value();
        if (!def["component"].is<const char *>()) {
            GRAPH_FAIL(ErrorCode::ERR_PARSE, "process missing component");
        }
        const char *componentName = def["component"].as<const char *>();

        const MicroFlo::SubgraphDef *subgraph = network_.registry()->findSubgraph(componentName);
        if (subgraph) {
            if (nodeNames.find(nodeName) >= 0) {
                GRAPH_FAIL(ErrorCode::ERR_LIMIT, "process id invalid or too long");
            }
            const int wiringIdx = wirings.count();
            const MicroFlo::Error err = expandSubgraph(network_, *network_.registry(), *subgraph,
                                                       nodeName, 1, wirings, out_error);
            if (err != MicroFlo::ErrorOk) {
                return err; // out_error already set
            }
            if (!instances.add(nodeName, wiringIdx)) {
                GRAPH_FAIL(ErrorCode::ERR_LIMIT, "process id invalid or too long");
            }
        } else {
            MicroFlo::NodeId nodeId = 0;
            const MicroFlo::Error err = network_.addNode(componentName, &nodeId);
            if (err == MicroFlo::ErrorUnknownComponent) {
                GRAPH_FAIL(ErrorCode::ERR_NOT_FOUND, componentName);
            } else if (err != MicroFlo::ErrorOk) {
                GRAPH_FAIL(ErrorCode::ERR_LIMIT, "node limit exceeded");
            }
            if (instances.find(nodeName) >= 0) {
                GRAPH_FAIL(ErrorCode::ERR_LIMIT, "process id invalid or too long");
            }
            if (!nodeNames.add(nodeName, nodeId)) {
                GRAPH_FAIL(ErrorCode::ERR_LIMIT, "process id invalid or too long");
            }
        }
    }

    // Endpoint resolution against this level: subgraph instances re-target
    // through their exported ports, plain nodes through the network's port
    // metadata. @outLatch reports the resolved inport's disposition (IIP
    // targets must be latches, also through an instance boundary).
    auto resolveEndpoint = [&](const char *process, const char *port, bool wantOutport,
                               MicroFlo::NodeId &outNode, MicroFlo::PortId &outPort,
                               bool &outLatch) -> bool {
        const int instIdx = instances.find(process);
        if (instIdx >= 0) {
            const SubgraphWiring &w = wirings.at(instances.wirings[instIdx]);
            const MicroFlo::SubgraphDef *idef = network_.registry()->findSubgraph(w.component);
            if (!idef) {
                return false;
            }
            for (uint8_t i = 0; i < idef->inPortCount + idef->outPortCount; i++) {
                const MicroFlo::PortMeta &pm = idef->ports[i];
                const bool isOutport = (i >= idef->inPortCount);
                if (isOutport != wantOutport || !MicroFlo::componentIdEquals(pm.name, port)) {
                    continue;
                }
                outNode = w.ports[i].node;
                outPort = w.ports[i].port;
                outLatch = (pm.disposition == MicroFlo::PortDisposition::Latch);
                return true;
            }
            return false;
        }
        const int nodeIdx = nodeNames.find(process);
        if (nodeIdx < 0) {
            return false;
        }
        outNode = nodeNames.ids[nodeIdx];
        outPort = wantOutport ? network_.outPortIndex(outNode, port)
                              : network_.inPortIndex(outNode, port);
        if (outPort < 0) {
            return false;
        }
        outLatch = network_.isLatchInport(outNode, outPort);
        return true;
    };

    // --- connections -------------------------------------------------------
    // Edges connect process outports to process inports; IIPs inject
    // startup data into (latch) inports per the shared contract.
    JsonVariant connectionsVar = doc["connections"];
    if (!connectionsVar.isNull() && connectionsVar.is<JsonArray>()) {
        for (JsonVariant connVar : connectionsVar.as<JsonArray>()) {
            JsonObject conn = connVar.as<JsonObject>();
            JsonObject src = conn["src"];
            JsonObject tgt = conn["tgt"];
            if (tgt.isNull() || !tgt["process"].is<const char *>() || !tgt["port"].is<const char *>()) {
                GRAPH_FAIL(ErrorCode::ERR_PARSE, "connection missing target");
            }

            MicroFlo::NodeId tgtNode = 0;
            MicroFlo::PortId tgtPort = 0;
            bool tgtLatch = false;
            if (!resolveEndpoint(tgt["process"].as<const char *>(), tgt["port"].as<const char *>(),
                                 false, tgtNode, tgtPort, tgtLatch)) {
                GRAPH_FAIL(ErrorCode::ERR_NOT_FOUND, "connection target process unknown");
            }

            if (src.isNull() || !src["process"].is<const char *>()) {
                // --- IIP -----------------------------------------------------
                // Standard FBP JSON: the data rides at the connection root
                JsonVariant data = conn["data"];
                if (data.isUnbound()) {
                    GRAPH_FAIL(ErrorCode::ERR_PARSE, "IIP missing data");
                }
                if (!tgtLatch) {
                    char detail[128];
                    snprintf(detail, sizeof(detail), "IIP target must be a latch inport: %s.%s",
                             tgt["process"].as<const char *>(), tgt["port"].as<const char *>());
                    GRAPH_FAIL(ErrorCode::ERR_BAD_INPUT, detail);
                }
                // Over-long strings are a limit violation, not a model one
                if (data.is<const char *>() && strlen(data.as<const char *>()) > MICROFLO_MAX_STR_BYTES) {
                    GRAPH_FAIL(ErrorCode::ERR_LIMIT, "IIP string too long");
                }
                Packet pkt;
                if (!jsonToPacket(data, pkt)) {
                    GRAPH_FAIL(ErrorCode::ERR_BAD_INPUT, "IIP payload outside the value model");
                }
                const MicroFlo::Error err = network_.sendMessageTo(tgtNode, tgtPort, pkt);
                if (err != MicroFlo::ErrorOk) {
                    GRAPH_FAIL(ErrorCode::ERR_LIMIT, "message queue full");
                }
            } else {
                // --- edge ------------------------------------------------------
                if (!src["port"].is<const char *>()) {
                    GRAPH_FAIL(ErrorCode::ERR_PARSE, "connection missing source port");
                }
                MicroFlo::NodeId srcNode = 0;
                MicroFlo::PortId srcPort = 0;
                bool srcLatch = false;
                if (!resolveEndpoint(src["process"].as<const char *>(), src["port"].as<const char *>(),
                                     true, srcNode, srcPort, srcLatch)) {
                    char detail[96];
                    snprintf(detail, sizeof(detail), "connection source port unknown: %s.%s",
                             src["process"].as<const char *>(), src["port"].as<const char *>());
                    GRAPH_FAIL(ErrorCode::ERR_NOT_FOUND, detail);
                }
                const MicroFlo::Error err = network_.connect(srcNode, srcPort, tgtNode, tgtPort);
                if (err != MicroFlo::ErrorOk) {
                    GRAPH_FAIL(ErrorCode::ERR_LIMIT, "edge limit exceeded");
                }
            }
        }
    }

    // --- exported ports ------------------------------------------------------
    for (const char *direction : { "inports", "outports" }) {
        JsonVariant exportsVar = doc[direction];
        if (exportsVar.isNull()) {
            continue;
        }
        if (!exportsVar.is<JsonObject>()) {
            GRAPH_FAIL(ErrorCode::ERR_PARSE, "exports must be a map");
        }
        const bool isOutport = (strcmp(direction, "outports") == 0);
        for (JsonPair kv : exportsVar.as<JsonObject>()) {
            const char *exportName = kv.key().c_str();
            JsonObject portDef = kv.value();
            if (!portDef["process"].is<const char *>() || !portDef["port"].is<const char *>()) {
                GRAPH_FAIL(ErrorCode::ERR_PARSE, "export missing process or port");
            }
            MicroFlo::NodeId node = 0;
            MicroFlo::PortId port = 0;
            bool latch = false;
            if (!resolveEndpoint(portDef["process"].as<const char *>(), portDef["port"].as<const char *>(),
                                 isOutport, node, port, latch)) {
                GRAPH_FAIL(ErrorCode::ERR_NOT_FOUND, "export process unknown");
            }
            if (network_.addExport(exportName, node, port, isOutport) != MicroFlo::ErrorOk) {
                GRAPH_FAIL(ErrorCode::ERR_LIMIT, "export limit exceeded or duplicate name");
            }
        }
    }

    // Keep the top-level expansion wirings for introspection
    for (int i = 0; i < instances.count; i++) {
        instanceWirings_[i] = wirings.at(instances.wirings[i]);
    }
    instanceCount_ = instances.count;

    return MicroFlo::ErrorOk;
}

const char *GraphLoader::nodeName(MicroFlo::NodeId id) const {
    for (int i = 0; i < nodeNames_.count; i++) {
        if (nodeNames_.ids[i] == id) {
            return nodeNames_.names[i];
        }
    }
    return 0;
}
