/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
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
    // NodeId is 16-bit: the engine limit is a memory choice, not a type
    // cap (the FBP 2.0 runtime's per-node name table is sized by
    // MICROFLO_MAX_NODES, and the graph loader maps names to ids)
    typedef uint16_t NodeId;
    typedef int8_t PortId;
    typedef int8_t PinId;
}

// Network limits (doc/modernization.md §6.2, volvelle components.md §1)
#ifdef MICROFLO_NODE_LIMIT
const int MICROFLO_MAX_NODES = MICROFLO_NODE_LIMIT;
#else
const int MICROFLO_MAX_NODES = 64;
#endif
// The NodeId is a uint8_t: any loop bound by MICROFLO_MAX_NODES (e.g.
// Network::distributePacket) wraps when the limit exceeds 255, so the
// limit is structurally capped until NodeId widens.

#ifdef MICROFLO_EDGE_LIMIT
const int MICROFLO_MAX_EDGES = MICROFLO_EDGE_LIMIT;
#else
const int MICROFLO_MAX_EDGES = 128;
#endif

#define MICROFLO_MAX_NODE_NAME 32
#define MICROFLO_MAX_EXPORT_NAME 32

#ifndef MICROFLO_MAX_EXPORTS
#define MICROFLO_MAX_EXPORTS 16
#endif

// Per-component port bound. Volvelle set maximum is under 10 ports;
// overridable for component extensions.
#ifndef MICROFLO_MAX_PORTS_PER_COMPONENT
#define MICROFLO_MAX_PORTS_PER_COMPONENT 16
#endif

namespace MicroFlo {

// One wire in the graph: an outport of one node feeding an inport of another
struct Connection {
    NodeId source;
    PortId sourcePort;
    NodeId target;
    PortId targetPort;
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

// Exported graph ports: named inports/outports through which clients
// inject and observe packets (FBP 2.0 packet injection / telemetry).
struct GraphExport {
    char name[MICROFLO_MAX_EXPORT_NAME];
    MicroFlo::NodeId node;
    MicroFlo::PortId port; // global port index (inports 0..inPortCount-1, outports offset)
    bool isOutport;
};

class ExportTable {
public:
    ExportTable() : count_(0) {}

    void reset() { count_ = 0; }
    int count() const { return count_; }
    const GraphExport &at(int i) const { return exports_[i]; }

    // Returns the export index, or -1 when full or the name is taken
    int add(const char *name, MicroFlo::NodeId node, MicroFlo::PortId port, bool isOutport);

    // Case-sensitive lookup by exported port name, or -1
    int find(const char *name) const;

private:
    GraphExport exports_[MICROFLO_MAX_EXPORTS];
    int count_;
};

#endif // MICROFLO_GRAPH_H
