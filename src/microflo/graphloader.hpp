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
    explicit GraphLoader(Network &network) : network_(network) {}

    // Loads an FBP JSON graph into the network (clearing any previous
    // graph). On failure the network is left cleared and out_error carries
    // the standard error envelope (source "graph").
    MicroFlo::Error load(const char *json, size_t length, Packet &out_error);

    // Graph process name by node id, or 0. Available after a successful load.
    const char *nodeName(MicroFlo::NodeId id) const;
    // Number of nodes added by the last load.
    MicroFlo::NodeId nodeCount() const { return nodeNames_.count > 0 ? nodeNames_.ids[nodeNames_.count - 1] : 0; }

private:
    Network &network_;
    NodeNames nodeNames_;
};

#endif // MICROFLO_GRAPHLOADER_H
