/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 * MicroFlo may be freely distributed under the MIT license
 *
 * Runtime FBP JSON graph loader (doc/modernization.md §6.4).
 * Loads graphs as data — the canonical format produced by the fbp-graph
 * toolchain: { processes: { id: { component } }, connections: [ { src:
 * { process, port } | { data }, tgt: { process, port } } ], inports/
 * outports (exports) }. Graphs are data: bundles install without reflash.
 *
 * Loading clears and rebuilds the network (the §7.5 rebuild semantics);
 * all failures are reported as an error envelope, never a crash. JSON
 * parsing uses ArduinoJson at boot/setup time — the no-heap rule applies
 * to the packet data path, not one-shot graph loading.
 */

#ifndef MICROFLO_GRAPHLOADER_H
#define MICROFLO_GRAPHLOADER_H

#include <string.h>

#include "microflo.h"
#include "component.hpp"

// Subgraph expansion (graphs as components): the wiring of one subgraph
// instance within a built network. @instancePath is the dotted path of
// instance names from the loaded graph's root ("inst1", "outer.inner");
// children and ports carry model ids *relative to the instance*, which is
// what the FBP runtime's subgraph-plane models use.
#ifndef MICROFLO_MAX_SUBGRAPH_INSTANCES
#define MICROFLO_MAX_SUBGRAPH_INSTANCES 16
#endif

#ifndef MICROFLO_MAX_SUBGRAPH_NODES
#define MICROFLO_MAX_SUBGRAPH_NODES 32
#endif

// How deeply subgraph definitions may nest (a def referencing another def).
// Guards against definition cycles: a self-referencing family is cut off by
// the depth limit, reported as a load error.
#ifndef MICROFLO_MAX_SUBGRAPH_DEPTH
#define MICROFLO_MAX_SUBGRAPH_DEPTH 4
#endif

struct SubgraphPortWire {
    char name[MICROFLO_MAX_EXPORT_NAME + 1];
    MicroFlo::NodeId node;
    MicroFlo::PortId port;
    bool isOutport;
};

struct SubgraphChildNode {
    char modelId[MICROFLO_MAX_NODE_NAME + 1];
    char component[MICROFLO_MAX_COMPONENT_NAME + 1];
    MicroFlo::NodeId id;
};

struct SubgraphWiring {
    char instancePath[MICROFLO_MAX_NODE_NAME + 1];
    char component[MICROFLO_MAX_COMPONENT_NAME + 1];
    SubgraphPortWire ports[MICROFLO_MAX_SUBGRAPH_PORTS];
    uint8_t portCount;
    SubgraphChildNode children[MICROFLO_MAX_SUBGRAPH_NODES];
    int childCount;
};

// Bounded, statically allocated table of the subgraph instances expanded
// during one graph build (one load, or one runtime network rebuild)
class SubgraphWiringTable {
public:
    SubgraphWiringTable() : count_(0) {}

    void reset() { count_ = 0; }
    int count() const { return count_; }
    bool full() const { return count_ >= MICROFLO_MAX_SUBGRAPH_INSTANCES; }
    const SubgraphWiring &at(int i) const { return wirings_[i]; }

    // Returns the slot to fill, or 0 when full
    SubgraphWiring *add(const char *instancePath, const char *component) {
        if (full()) {
            return 0;
        }
        SubgraphWiring &w = wirings_[count_];
        memset(&w, 0, sizeof(w));
        strncpy(w.instancePath, instancePath ? instancePath : "", MICROFLO_MAX_NODE_NAME);
        w.instancePath[MICROFLO_MAX_NODE_NAME] = '\0';
        strncpy(w.component, component ? component : "", MICROFLO_MAX_COMPONENT_NAME);
        w.component[MICROFLO_MAX_COMPONENT_NAME] = '\0';
        return &wirings_[count_++];
    }

private:
    SubgraphWiring wirings_[MICROFLO_MAX_SUBGRAPH_INSTANCES];
    int count_;
};

// Expands one subgraph instance into the network: recursively builds the
// definition's graph (nodes, edges, IIPs) with the instance's child nodes
// added to @network, recording every level's wiring into @out. @depth is
// the recursion budget; exceeding it (definition cycles) is a load error.
MicroFlo::Error expandSubgraph(Network &network, const ComponentRegistry &registry,
                               const MicroFlo::SubgraphDef &def,
                               const char *instancePath, int depth,
                               SubgraphWiringTable &out, Packet &out_error);

// Registers a subgraph component from FBP JSON: reserves the registry slot,
// parses the graph's exported ports into the def's metadata table (wire
// types and dispositions derived from the wired child component ports), and
// stores the JSON pointer for later expansion. The JSON must stay valid for
// the lifetime of the registry (caller-owned). On failure nothing is
// registered and out_error carries the standard error envelope.
bool registerSubgraph(ComponentRegistry &registry, const char *name, const char *description,
                      const char *json, size_t length, Packet &out_error);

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

class GraphLoader {
public:
    explicit GraphLoader(Network &network) : network_(network), instanceCount_(0) {}

    // Loads an FBP JSON graph into the network (clearing any previous
    // graph). On failure the network is left cleared and out_error carries
    // the standard error envelope (source "graph"). Nodes whose component
    // is a registered subgraph are expanded recursively (graphs as
    // components); the expansion wirings stay queryable afterwards.
    MicroFlo::Error load(const char *json, size_t length, Packet &out_error);

    // Graph process name by node id, or 0. Available after a successful load.
    const char *nodeName(MicroFlo::NodeId id) const;
    // Number of nodes added by the last load.
    MicroFlo::NodeId nodeCount() const { return nodeNames_.count > 0 ? nodeNames_.ids[nodeNames_.count - 1] : 0; }

    // Subgraph instances expanded by the last load (top-level instances
    // only; nested levels are reachable through their wiring's children)
    int instanceCount() const { return instanceCount_; }
    const SubgraphWiring &instanceWiring(int i) const { return instanceWirings_[i]; }

private:
    Network &network_;
    NodeNames nodeNames_;
    SubgraphWiring instanceWirings_[MICROFLO_MAX_SUBGRAPH_INSTANCES];
    int instanceCount_;
};

#endif // MICROFLO_GRAPHLOADER_H
