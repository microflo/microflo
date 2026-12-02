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

#include "microflo.h"

class GraphLoader {
public:
    explicit GraphLoader(Network &network) : network_(network) {}

    // Loads an FBP JSON graph into the network (clearing any previous
    // graph). On failure the network is left cleared and out_error carries
    // the standard error envelope (source "graph").
    MicroFlo::Error load(const char *json, size_t length, Packet &out_error);

private:
    Network &network_;
};

#endif // MICROFLO_GRAPHLOADER_H
