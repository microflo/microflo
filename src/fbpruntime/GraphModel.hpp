/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 * MicroFlo may be freely distributed under the MIT license
 *
 * Canonical graph state for one plane (doc/modernization.md §7.5): the
 * runtime's authoritative entity tables. 0x14 ops mutate the model, the
 * model serializes to canonical FBP JSON, and the network rebuilds from
 * it through the standard GraphLoader. The plane epoch is the SHA-256 of
 * the canonical serialization.
 */

#ifndef MICROFLO_FBP_GRAPHMODEL_H
#define MICROFLO_FBP_GRAPHMODEL_H

#include "microflo/microflo.h"
#include "microflo/component.hpp"
#include "microflo/packet.hpp"
#include <string.h>
#include <stdio.h>


namespace MicroFlo {
namespace Runtime {

const int MODEL_MAX_NODES = MICROFLO_MAX_NODES;
const int MODEL_MAX_EDGES = MICROFLO_MAX_EDGES;
const int MODEL_MAX_IIPS = 32;
const int MODEL_MAX_EXPORTS = MICROFLO_MAX_EXPORTS;
const int MODEL_MAX_ID = MICROFLO_MAX_NODE_NAME;
const int MODEL_MAX_PORT_NAME = MICROFLO_MAX_PORT_NAME;

struct ModelNode {
    bool used;
    char id[MODEL_MAX_ID + 1];
    char component[MICROFLO_MAX_COMPONENT_NAME + 1];
    bool tombstoned;
};

struct ModelEdge {
    bool used;
    char id[MODEL_MAX_ID + 1];
    char fromNode[MODEL_MAX_ID + 1];
    char fromPort[MODEL_MAX_PORT_NAME + 1];
    char toNode[MODEL_MAX_ID + 1];
    char toPort[MODEL_MAX_PORT_NAME + 1];
    bool tombstoned;
};

struct ModelIip {
    bool used;
    char id[MODEL_MAX_ID + 1];
    char toNode[MODEL_MAX_ID + 1];
    char toPort[MODEL_MAX_PORT_NAME + 1];
    Packet data;
    bool tombstoned;
};

struct ModelExport {
    bool used;
    char id[MODEL_MAX_ID + 1];
    bool isOutport;
    char publicName[MICROFLO_MAX_EXPORT_NAME + 1];
    char node[MODEL_MAX_ID + 1];
    char port[MODEL_MAX_PORT_NAME + 1];
    bool tombstoned;
};

// Validation context: the model checks inserts against the component
// registry (component ids, port names, wire types)
class GraphModel {
public:
    explicit GraphModel(const ComponentRegistry &registry) : registry_(&registry) {
        reset(); // entity tables must start clean (stack/heap garbage otherwise)
    }

    void reset() {
        for (int i = 0; i < MODEL_MAX_NODES; i++) nodes_[i].used = false;
        for (int i = 0; i < MODEL_MAX_EDGES; i++) edges_[i].used = false;
        for (int i = 0; i < MODEL_MAX_IIPS; i++) iips_[i].used = false;
        for (int i = 0; i < MODEL_MAX_EXPORTS; i++) exports_[i].used = false;
    }

    // --- lookups -----------------------------------------------------------
    const ModelNode *findNode(const char *id) const {
        for (int i = 0; i < MODEL_MAX_NODES; i++) {
            if (nodes_[i].used && !nodes_[i].tombstoned
                    && strcmp(nodes_[i].id, id) == 0) {
                return &nodes_[i];
            }
        }
        return 0;
    }
    const ModelEdge *findEdge(const char *id) const {
        for (int i = 0; i < MODEL_MAX_EDGES; i++) {
            if (edges_[i].used && !edges_[i].tombstoned
                    && strcmp(edges_[i].id, id) == 0) {
                return &edges_[i];
            }
        }
        return 0;
    }
    const ModelIip *findIip(const char *id) const {
        for (int i = 0; i < MODEL_MAX_IIPS; i++) {
            if (iips_[i].used && !iips_[i].tombstoned
                    && strcmp(iips_[i].id, id) == 0) {
                return &iips_[i];
            }
        }
        return 0;
    }
    const ModelExport *findExport(const char *id) const {
        for (int i = 0; i < MODEL_MAX_EXPORTS; i++) {
            if (exports_[i].used && !exports_[i].tombstoned
                    && strcmp(exports_[i].id, id) == 0) {
                return &exports_[i];
            }
        }
        return 0;
    }
    // Kind of a live entity: 'n', 'e', 'i', 'x', or 0 when unknown
    char entityKind(const char *id) const {
        if (findNode(id)) return 'n';
        if (findEdge(id)) return 'e';
        if (findIip(id)) return 'i';
        if (findExport(id)) return 'x';
        return 0;
    }

    // --- mutations (validated) ---------------------------------------------
    enum class OpError : uint8_t {
        Ok = 0,
        Duplicate,
        LimitExceeded,
        UnknownComponent,
        UnknownTarget,
        UnknownPort,
        BadValue,
        BadPayload,
    };

    OpError addNode(const char *id, const char *component) {
        if (entityKind(id)) {
            return OpError::Duplicate;
        }
        if (!registry_->find(component)) {
            return OpError::UnknownComponent;
        }
        ModelNode *slot = 0;
        for (int i = 0; i < MODEL_MAX_NODES; i++) {
            if (!nodes_[i].used) {
                slot = &nodes_[i];
                break;
            }
        }
        if (!slot) {
            return OpError::LimitExceeded;
        }
        fill(slot->id, id, sizeof(slot->id));
        fill(slot->component, component, sizeof(slot->component));
        slot->used = true;
        slot->tombstoned = false;
        return OpError::Ok;
    }

    OpError addEdge(const char *id, const char *fromNode, const char *fromPort,
                    const char *toNode, const char *toPort) {
        if (entityKind(id)) {
            return OpError::Duplicate;
        }
        const ModelNode *src = findNode(fromNode);
        const ModelNode *tgt = findNode(toNode);
        if (!src || !tgt) {
            return OpError::UnknownTarget;
        }
        const ComponentMeta *srcMeta = registry_->find(src->component);
        const ComponentMeta *tgtMeta = registry_->find(tgt->component);
        if (!srcMeta || !tgtMeta) {
            return OpError::UnknownComponent;
        }
        if (outPortIndexOf(*srcMeta, fromPort) < 0) {
            return OpError::UnknownPort;
        }
        if (inPortIndexOf(*tgtMeta, toPort) < 0) {
            return OpError::UnknownPort;
        }
        ModelEdge *slot = 0;
        for (int i = 0; i < MODEL_MAX_EDGES; i++) {
            if (!edges_[i].used) {
                slot = &edges_[i];
                break;
            }
        }
        if (!slot) {
            return OpError::LimitExceeded;
        }
        fill(slot->id, id, sizeof(slot->id));
        fill(slot->fromNode, fromNode, sizeof(slot->fromNode));
        fill(slot->fromPort, fromPort, sizeof(slot->fromPort));
        fill(slot->toNode, toNode, sizeof(slot->toNode));
        fill(slot->toPort, toPort, sizeof(slot->toPort));
        slot->used = true;
        slot->tombstoned = false;
        return OpError::Ok;
    }

    OpError addIip(const char *id, const char *toNode, const char *toPort, const Packet &data) {
        if (entityKind(id)) {
            return OpError::Duplicate;
        }
        const ModelNode *tgt = findNode(toNode);
        if (!tgt) {
            return OpError::UnknownTarget;
        }
        const ComponentMeta *meta = registry_->find(tgt->component);
        if (!meta) {
            return OpError::UnknownComponent;
        }
        const int portIdx = inPortIndexOf(*meta, toPort);
        if (portIdx < 0) {
            return OpError::UnknownPort;
        }
        // IIPs target (latch) inports per the shared contract. Data must
        // be a value-model packet (never Void)
        if (meta->ports[portIdx].disposition != PortDisposition::Latch) {
            return OpError::BadPayload;
        }
        if (!data.isData()) {
            return OpError::BadValue;
        }
        ModelIip *slot = 0;
        for (int i = 0; i < MODEL_MAX_IIPS; i++) {
            if (!iips_[i].used) {
                slot = &iips_[i];
                break;
            }
        }
        if (!slot) {
            return OpError::LimitExceeded;
        }
        fill(slot->id, id, sizeof(slot->id));
        fill(slot->toNode, toNode, sizeof(slot->toNode));
        fill(slot->toPort, toPort, sizeof(slot->toPort));
        slot->data = data;
        slot->used = true;
        slot->tombstoned = false;
        return OpError::Ok;
    }

    OpError addExport(const char *id, bool isOutport, const char *publicName,
                      const char *node, const char *port) {
        if (entityKind(id)) {
            return OpError::Duplicate;
        }
        const ModelNode *n = findNode(node);
        if (!n) {
            return OpError::UnknownTarget;
        }
        const ComponentMeta *meta = registry_->find(n->component);
        if (!meta) {
            return OpError::UnknownComponent;
        }
        if (isOutport ? outPortIndexOf(*meta, port) < 0
                      : inPortIndexOf(*meta, port) < 0) {
            return OpError::UnknownPort;
        }
        ModelExport *slot = 0;
        for (int i = 0; i < MODEL_MAX_EXPORTS; i++) {
            if (!exports_[i].used) {
                slot = &exports_[i];
                break;
            }
        }
        if (!slot) {
            return OpError::LimitExceeded;
        }
        fill(slot->id, id, sizeof(slot->id));
        slot->isOutport = isOutport;
        fill(slot->publicName, publicName, sizeof(slot->publicName));
        fill(slot->node, node, sizeof(slot->node));
        fill(slot->port, port, sizeof(slot->port));
        slot->used = true;
        slot->tombstoned = false;
        return OpError::Ok;
    }

    // Removals share the tombstone. The kind is resolved from the registration
    OpError tombstone(const char *id) {
        for (int i = 0; i < MODEL_MAX_NODES; i++) {
            if (nodes_[i].used && !nodes_[i].tombstoned && strcmp(nodes_[i].id, id) == 0) {
                nodes_[i].tombstoned = true;
                tombstoneReferences(id);
                return OpError::Ok;
            }
        }
        for (int i = 0; i < MODEL_MAX_EDGES; i++) {
            if (edges_[i].used && !edges_[i].tombstoned && strcmp(edges_[i].id, id) == 0) {
                edges_[i].tombstoned = true;
                return OpError::Ok;
            }
        }
        for (int i = 0; i < MODEL_MAX_IIPS; i++) {
            if (iips_[i].used && !iips_[i].tombstoned && strcmp(iips_[i].id, id) == 0) {
                iips_[i].tombstoned = true;
                return OpError::Ok;
            }
        }
        for (int i = 0; i < MODEL_MAX_EXPORTS; i++) {
            if (exports_[i].used && !exports_[i].tombstoned && strcmp(exports_[i].id, id) == 0) {
                exports_[i].tombstoned = true;
                return OpError::Ok;
            }
        }
        return OpError::UnknownTarget;
    }

    // --- serialization + epoch ---------------------------------------------
    // Canonical FBP JSON (sorted keys, the fbp-graph shape). The same
    // bytes feed the epoch hash and the GraphLoader rebuild.
    size_t canonicalJson(char *buf, size_t cap) const;

    // SHA-256 hex digest of the canonical serialization (64 chars + NUL)
    void epoch(char out[65]) const;

    int nodeCount() const {
        int n = 0;
        for (int i = 0; i < MODEL_MAX_NODES; i++) {
            if (nodes_[i].used && !nodes_[i].tombstoned) n++;
        }
        return n;
    }

    // Live-entity iteration for rebuilds and telemetry (id-sorted)
    int liveNodeCount() const { return nodeCount(); }
    const ModelNode *liveNodeAt(int i) const;
    const ModelEdge *liveEdgeAt(int i) const;
    const ModelIip *liveIipAt(int i) const;
    const ModelExport *liveExportAt(int i) const;
    int liveEdgeCount() const;
    int liveIipCount() const;
    int liveExportCount() const;
    const ComponentRegistry &registry() const { return *registry_; }

private:
    static void fill(char *dst, const char *src, size_t cap) {
        strncpy(dst, src ? src : "", cap - 1);
        dst[cap - 1] = '\0';
    }
    static int inPortIndexOf(const ComponentMeta &meta, const char *name) {
        for (int i = 0; i < meta.inPortCount; i++) {
            if (componentIdEquals(meta.ports[i].name, name)) {
                return i;
            }
        }
        return -1;
    }
    static int outPortIndexOf(const ComponentMeta &meta, const char *name) {
        for (int i = 0; i < meta.outPortCount; i++) {
            if (componentIdEquals(meta.ports[meta.inPortCount + i].name, name)) {
                return i;
            }
        }
        return -1;
    }
    void tombstoneReferences(const char *nodeId) {
        for (int i = 0; i < MODEL_MAX_EDGES; i++) {
            if (edges_[i].used && !edges_[i].tombstoned
                    && (strcmp(edges_[i].fromNode, nodeId) == 0
                        || strcmp(edges_[i].toNode, nodeId) == 0)) {
                edges_[i].tombstoned = true;
            }
        }
        for (int i = 0; i < MODEL_MAX_IIPS; i++) {
            if (iips_[i].used && !iips_[i].tombstoned
                    && strcmp(iips_[i].toNode, nodeId) == 0) {
                iips_[i].tombstoned = true;
            }
        }
        for (int i = 0; i < MODEL_MAX_EXPORTS; i++) {
            if (exports_[i].used && !exports_[i].tombstoned
                    && strcmp(exports_[i].node, nodeId) == 0) {
                exports_[i].tombstoned = true;
            }
        }
    }

    const ComponentRegistry *registry_;
    ModelNode nodes_[MODEL_MAX_NODES];
    ModelEdge edges_[MODEL_MAX_EDGES];
    ModelIip iips_[MODEL_MAX_IIPS];
    ModelExport exports_[MODEL_MAX_EXPORTS];
};

} // namespace Runtime
} // namespace MicroFlo

#endif // MICROFLO_FBP_GRAPHMODEL_H
