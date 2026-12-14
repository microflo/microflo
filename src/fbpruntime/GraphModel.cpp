/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 * MicroFlo may be freely distributed under the MIT license
 */

#include "GraphModel.hpp"
#include <SHA256.h>
#include <string.h>

namespace MicroFlo {
namespace Runtime {

// The serializer needs the private tables: implemented as a member.
size_t GraphModel::canonicalJson(char *buf, size_t cap) const
{
    // Collect live entities, sorted by id (insertion sort over small tables)
    const ModelNode *nodes[MODEL_MAX_NODES];
    int nodeCount = 0;
    for (int i = 0; i < MODEL_MAX_NODES; i++) {
        if (nodes_[i].used && !nodes_[i].tombstoned) {
            nodes[nodeCount++] = &nodes_[i];
        }
    }
    const ModelEdge *edges[MODEL_MAX_EDGES];
    int edgeCount = 0;
    for (int i = 0; i < MODEL_MAX_EDGES; i++) {
        if (edges_[i].used && !edges_[i].tombstoned) {
            edges[edgeCount++] = &edges_[i];
        }
    }
    const ModelIip *iips[MODEL_MAX_IIPS];
    int iipCount = 0;
    for (int i = 0; i < MODEL_MAX_IIPS; i++) {
        if (iips_[i].used && !iips_[i].tombstoned) {
            iips[iipCount++] = &iips_[i];
        }
    }
    const ModelExport *exports[MODEL_MAX_EXPORTS];
    int exportCount = 0;
    for (int i = 0; i < MODEL_MAX_EXPORTS; i++) {
        if (exports_[i].used && !exports_[i].tombstoned) {
            exports[exportCount++] = &exports_[i];
        }
    }
    for (int i = 1; i < nodeCount; i++) { // insertion sort by id
        const ModelNode *k = nodes[i];
        int j = i - 1;
        while (j >= 0 && strcmp(nodes[j]->id, k->id) > 0) {
            nodes[j + 1] = nodes[j];
            j--;
        }
        nodes[j + 1] = k;
    }
    for (int i = 1; i < edgeCount; i++) {
        const ModelEdge *k = edges[i];
        int j = i - 1;
        while (j >= 0 && strcmp(edges[j]->id, k->id) > 0) {
            edges[j + 1] = edges[j];
            j--;
        }
        edges[j + 1] = k;
    }
    for (int i = 1; i < iipCount; i++) {
        const ModelIip *k = iips[i];
        int j = i - 1;
        while (j >= 0 && strcmp(iips[j]->id, k->id) > 0) {
            iips[j + 1] = iips[j];
            j--;
        }
        iips[j + 1] = k;
    }

    size_t pos = 0;
    auto put = [&](const char *s) {
        const size_t len = strlen(s);
        if (pos + len < cap) {
            memcpy(buf + pos, s, len);
            pos += len;
        } else {
            // Truncate-safe: mark overflow by filling to cap
            const size_t room = cap > pos ? cap - pos - 1 : 0;
            memcpy(buf + pos, s, room);
            pos = cap - 1;
        }
    };
    auto putJsonStr = [&](const char *s) {
        put("\"");
        for (const char *p = s; *p; p++) {
            char one[2] = { *p, 0 };
            if (*p == '"' || *p == '\\') {
                put("\\");
            }
            put(one);
        }
        put("\"");
    };
    auto putPacketValue = [&](const Packet &p) {
        // IIP data as a JSON value under the value model
        switch (p.type()) {
        case Packet::Type::Bang: put("null"); break;
        case Packet::Type::Bool: put(p.asBool() ? "true" : "false"); break;
        case Packet::Type::Int: {
            char n[16];
            snprintf(n, sizeof(n), "%d", (int)p.asInt());
            put(n);
            break;
        }
        case Packet::Type::Str:
            putJsonStr(p.asStr());
            break;
        default:
            // Bytes payloads serialize as their MsgPack bytes would not be
            // JSON; use the hex form (deterministic, loader-compatible as a
            // string marker is not needed: the loader re-derives from JSON
            // only for scalar/struct values, so IIP Bytes are emitted as
            // their hex string form)
            put("\"0x");
            const uint8_t *d = p.asBytes();
            char hex[3];
            for (size_t i = 0; i < p.bytesLength(); i++) {
                snprintf(hex, sizeof(hex), "%02x", d[i]);
                put(hex);
            }
            put("\"");
            break;
        }
    };

    put("{\"connections\":[");
    for (int i = 0; i < edgeCount; i++) {
        if (i > 0) put(",");
        put("{\"from\":{\"port\":");
        putJsonStr(edges[i]->fromPort);
        put(",\"process\":");
        putJsonStr(edges[i]->fromNode);
        put("},\"id\":");
        putJsonStr(edges[i]->id);
        put(",\"tgt\":{\"port\":");
        putJsonStr(edges[i]->toPort);
        put(",\"process\":");
        putJsonStr(edges[i]->toNode);
        put("}}");
    }
    if (iipCount > 0) {
        if (edgeCount > 0) put(",");
        for (int i = 0; i < iipCount; i++) {
            if (i > 0) put(",");
            put("{\"data\":");
            putPacketValue(iips[i]->data);
            put(",\"id\":");
            putJsonStr(iips[i]->id);
            put(",\"tgt\":{\"port\":");
            putJsonStr(iips[i]->toPort);
            put(",\"process\":");
            putJsonStr(iips[i]->toNode);
            put("}}");
        }
    }
    put("],\"inports\":{");
    bool first = true;
    for (int i = 0; i < exportCount; i++) {
        if (exports[i]->isOutport) continue;
        if (!first) put(",");
        first = false;
        putJsonStr(exports[i]->publicName);
        put(":{\"node\":");
        putJsonStr(exports[i]->node);
        put(",\"port\":");
        putJsonStr(exports[i]->port);
        put("}");
    }
    put("},\"outports\":{");
    first = true;
    for (int i = 0; i < exportCount; i++) {
        if (!exports[i]->isOutport) continue;
        if (!first) put(",");
        first = false;
        putJsonStr(exports[i]->publicName);
        put(":{\"node\":");
        putJsonStr(exports[i]->node);
        put(",\"port\":");
        putJsonStr(exports[i]->port);
        put("}");
    }
    put("},\"processes\":{");
    for (int i = 0; i < nodeCount; i++) {
        if (i > 0) put(",");
        putJsonStr(nodes[i]->id);
        put(":{\"component\":");
        putJsonStr(nodes[i]->component);
        put("}");
    }
    put("}}");
    if (pos < cap) {
        buf[pos] = '\0';
    } else if (cap > 0) {
        buf[cap - 1] = '\0';
    }
    return pos;
}

const ModelNode *GraphModel::liveNodeAt(int i) const
{
    int n = 0;
    for (int k = 0; k < MODEL_MAX_NODES; k++) {
        if (nodes_[k].used && !nodes_[k].tombstoned) {
            if (n == i) return &nodes_[k];
            n++;
        }
    }
    return 0;
}

const ModelEdge *GraphModel::liveEdgeAt(int i) const
{
    int n = 0;
    for (int k = 0; k < MODEL_MAX_EDGES; k++) {
        if (edges_[k].used && !edges_[k].tombstoned) {
            if (n == i) return &edges_[k];
            n++;
        }
    }
    return 0;
}

const ModelIip *GraphModel::liveIipAt(int i) const
{
    int n = 0;
    for (int k = 0; k < MODEL_MAX_IIPS; k++) {
        if (iips_[k].used && !iips_[k].tombstoned) {
            if (n == i) return &iips_[k];
            n++;
        }
    }
    return 0;
}

const ModelExport *GraphModel::liveExportAt(int i) const
{
    int n = 0;
    for (int k = 0; k < MODEL_MAX_EXPORTS; k++) {
        if (exports_[k].used && !exports_[k].tombstoned) {
            if (n == i) return &exports_[k];
            n++;
        }
    }
    return 0;
}

int GraphModel::liveEdgeCount() const
{
    int n = 0;
    for (int k = 0; k < MODEL_MAX_EDGES; k++) {
        if (edges_[k].used && !edges_[k].tombstoned) n++;
    }
    return n;
}

int GraphModel::liveIipCount() const
{
    int n = 0;
    for (int k = 0; k < MODEL_MAX_IIPS; k++) {
        if (iips_[k].used && !iips_[k].tombstoned) n++;
    }
    return n;
}

int GraphModel::liveExportCount() const
{
    int n = 0;
    for (int k = 0; k < MODEL_MAX_EXPORTS; k++) {
        if (exports_[k].used && !exports_[k].tombstoned) n++;
    }
    return n;
}

void GraphModel::epoch(char out[65]) const
{
    static char json[2048];
    const size_t len = canonicalJson(json, sizeof(json));
    SHA256 hash;
    uint8_t digest[SHA256::HASH_SIZE];
    hash.reset();
    hash.update(json, len);
    hash.finalize(digest, sizeof(digest));
    static const char hexDigits[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out[i * 2] = hexDigits[digest[i] >> 4];
        out[i * 2 + 1] = hexDigits[digest[i] & 0x0F];
    }
    out[64] = '\0';
}

} // namespace Runtime
} // namespace MicroFlo
