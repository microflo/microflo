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
struct NodeNames {
    char names[MICROFLO_MAX_NODES][MICROFLO_MAX_NODE_NAME + 1];
    MicroFlo::NodeId ids[MICROFLO_MAX_NODES];
    int count;

    NodeNames() : count(0) {}

    bool add(const char *name, MicroFlo::NodeId id) {
        if (count >= MICROFLO_MAX_NODES) {
            return false;
        }
        const size_t len = strlen(name);
        if (len == 0 || len > MICROFLO_MAX_NODE_NAME) {
            return false;
        }
        if (find(name) >= 0) {
            return false; // duplicate process id
        }
        strncpy(names[count], name, MICROFLO_MAX_NODE_NAME);
        names[count][MICROFLO_MAX_NODE_NAME] = '\0';
        ids[count] = id;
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

} // namespace

MicroFlo::Error GraphLoader::load(const char *json, size_t length, Packet &out_error)
{
    network_.clearNodes();

    JsonDocument doc;
    const DeserializationError parseError = deserializeJson(doc, json, length);
    if (parseError) {
        GRAPH_FAIL(ErrorCode::ERR_PARSE, parseError.c_str());
    }

    if (!doc["processes"].is<JsonObject>()) {
        GRAPH_FAIL(ErrorCode::ERR_PARSE, "missing processes map");
    }

    NodeNames nodeNames;

    // --- nodes -----------------------------------------------------------
    JsonObject processes = doc["processes"].as<JsonObject>();
    for (JsonPair kv : processes) {
        const char *nodeName = kv.key().c_str();
        JsonVariant def = kv.value();
        if (!def["component"].is<const char *>()) {
            GRAPH_FAIL(ErrorCode::ERR_PARSE, "process missing component");
        }
        const char *componentName = def["component"].as<const char *>();

        MicroFlo::NodeId nodeId = 0;
        const MicroFlo::Error err = network_.addNode(componentName, &nodeId);
        if (err == MicroFlo::ErrorUnknownComponent) {
            GRAPH_FAIL(ErrorCode::ERR_NOT_FOUND, componentName);
        } else if (err != MicroFlo::ErrorOk) {
            GRAPH_FAIL(ErrorCode::ERR_LIMIT, "node limit exceeded");
        }
        if (!nodeNames.add(nodeName, nodeId)) {
            GRAPH_FAIL(ErrorCode::ERR_LIMIT, "process id invalid or too long");
        }
    }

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

            const int tgtIdx = nodeNames.find(tgt["process"].as<const char *>());
            if (tgtIdx < 0) {
                GRAPH_FAIL(ErrorCode::ERR_NOT_FOUND, "connection target process unknown");
            }
            const MicroFlo::NodeId tgtNode = nodeNames.ids[tgtIdx];

            if (src.isNull() || !src["process"].is<const char *>()) {
                // --- IIP -----------------------------------------------------
                // Standard FBP JSON: the data rides at the connection root
                JsonVariant data = conn["data"];
                if (data.isUnbound()) {
                    GRAPH_FAIL(ErrorCode::ERR_PARSE, "IIP missing data");
                }
                const MicroFlo::PortId port = network_.inPortIndex(tgtNode, tgt["port"].as<const char *>());
                if (port < 0) {
                    GRAPH_FAIL(ErrorCode::ERR_NOT_FOUND, "connection target port unknown");
                }
                if (!network_.isLatchInport(tgtNode, port)) {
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
                const MicroFlo::Error err = network_.sendMessageTo(tgtNode, port, pkt);
                if (err != MicroFlo::ErrorOk) {
                    GRAPH_FAIL(ErrorCode::ERR_LIMIT, "message queue full");
                }
            } else {
                // --- edge ------------------------------------------------------
                if (!src["port"].is<const char *>()) {
                    GRAPH_FAIL(ErrorCode::ERR_PARSE, "connection missing source port");
                }
                const int srcIdx = nodeNames.find(src["process"].as<const char *>());
                if (srcIdx < 0) {
                    GRAPH_FAIL(ErrorCode::ERR_NOT_FOUND, "connection source process unknown");
                }
                const MicroFlo::NodeId srcNode = nodeNames.ids[srcIdx];

                const MicroFlo::PortId srcPort = network_.outPortIndex(srcNode, src["port"].as<const char *>());
                if (srcPort < 0) {
                    char detail[96];
                    snprintf(detail, sizeof(detail), "connection source port unknown: %s.%s",
                             src["process"].as<const char *>(), src["port"].as<const char *>());
                    GRAPH_FAIL(ErrorCode::ERR_NOT_FOUND, detail);
                }
                const MicroFlo::PortId tgtPort = network_.inPortIndex(tgtNode, tgt["port"].as<const char *>());
                if (tgtPort < 0) {
                    char detail[96];
                    snprintf(detail, sizeof(detail), "connection target port unknown: %s.%s",
                             tgt["process"].as<const char *>(), tgt["port"].as<const char *>());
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
            const int nodeIdx = nodeNames.find(portDef["process"].as<const char *>());
            if (nodeIdx < 0) {
                GRAPH_FAIL(ErrorCode::ERR_NOT_FOUND, "export process unknown");
            }
            const MicroFlo::NodeId node = nodeNames.ids[nodeIdx];
            const MicroFlo::PortId port = isOutport
                ? network_.outPortIndex(node, portDef["port"].as<const char *>())
                : network_.inPortIndex(node, portDef["port"].as<const char *>());
            if (port < 0) {
                GRAPH_FAIL(ErrorCode::ERR_NOT_FOUND, "export port unknown");
            }
            if (network_.addExport(exportName, node, port, isOutport) != MicroFlo::ErrorOk) {
                GRAPH_FAIL(ErrorCode::ERR_LIMIT, "export limit exceeded or duplicate name");
            }
        }
    }

    return MicroFlo::ErrorOk;
}
