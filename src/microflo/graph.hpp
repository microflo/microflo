/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2013 Jon Nordby <jononor@gmail.com>
 * MicroFlo may be freely distributed under the MIT license
 *
 * Bounded global edge table (doc/modernization.md §6.2). Connections are
 * stored per-network, not per-component outport: this is what the
 * MICROFLO_MAX_EDGES limit requires, and it gives FBP 2.0 telemetry a
 * stable handle on every wire for edge-identification.
 */

#ifndef MICROFLO_GRAPH_H
#define MICROFLO_GRAPH_H

#include <stdint.h>

namespace MicroFlo {
    typedef uint8_t NodeId;
    typedef int8_t PortId;
    typedef int8_t PinId;
}

// Network limits (doc/modernization.md §6.2, volvelle components.md §1)
#ifdef MICROFLO_NODE_LIMIT
const int MICROFLO_MAX_NODES = MICROFLO_NODE_LIMIT;
#else
const int MICROFLO_MAX_NODES = 64;
#endif

#ifdef MICROFLO_EDGE_LIMIT
const int MICROFLO_MAX_EDGES = MICROFLO_EDGE_LIMIT;
#else
const int MICROFLO_MAX_EDGES = 128;
#endif

namespace MicroFlo {

// One wire in the graph: an outport of one node feeding an inport of another
struct Connection {
    NodeId source;
    PortId sourcePort;
    NodeId target;
    PortId targetPort;
    bool subscribed;
};

} // namespace MicroFlo

// Statically allocated, bounded table of graph edges
class EdgeTable {
public:
    EdgeTable() : count_(0) {}

    void reset() { count_ = 0; }
    int count() const { return count_; }

    const MicroFlo::Connection &at(int i) const { return edges_[i]; }
    MicroFlo::Connection &at(int i) { return edges_[i]; }

    // Adds an edge. Returns its index, or -1 if the table is full.
    int add(MicroFlo::NodeId source, MicroFlo::PortId sourcePort,
            MicroFlo::NodeId target, MicroFlo::PortId targetPort) {
        if (count_ >= MICROFLO_MAX_EDGES) {
            return -1;
        }
        MicroFlo::Connection &c = edges_[count_];
        c.source = source;
        c.sourcePort = sourcePort;
        c.target = target;
        c.targetPort = targetPort;
        c.subscribed = false;
        return count_++;
    }

    // Removes the edge at @index by swapping in the last edge.
    void removeAt(int index) {
        if (index < 0 || index >= count_) {
            return;
        }
        count_--;
        if (index != count_) {
            edges_[index] = edges_[count_];
        }
    }

    // Removes every edge touching a node (used by removeNode/clearNodes).
    void removeForNode(MicroFlo::NodeId nodeId) {
        int i = 0;
        while (i < count_) {
            const MicroFlo::Connection &c = edges_[i];
            if (c.source == nodeId || c.target == nodeId) {
                removeAt(i);
            } else {
                i++;
            }
        }
    }

    // First edge from an outport at or after @startIndex, or -1
    int findFrom(MicroFlo::NodeId source, MicroFlo::PortId sourcePort, int startIndex = 0) const {
        for (int i = startIndex; i < count_; i++) {
            if (edges_[i].source == source && edges_[i].sourcePort == sourcePort) {
                return i;
            }
        }
        return -1;
    }

private:
    MicroFlo::Connection edges_[MICROFLO_MAX_EDGES];
    int count_;
};

#endif // MICROFLO_GRAPH_H
