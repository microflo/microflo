/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 * MicroFlo may be freely distributed under the MIT license
 *
 * Component model 2.0 (doc/modernization.md §6.3):
 *  - Component ids are strings in "group/Name" form, camelCase-exact and
 *    identical to the NoFlo variant.
 *  - Port metadata (names, wire types, latch/trigger disposition) is
 *    declared in C++ next to the component class via a metadata table.
 *    The table is the single source of truth, and no codegen runs. It
 *    drives graph validation and the FBP 2.0 component registry.
 *  - Latch inports store incoming values without producing output. IIPs
 *    target latch ports at network start. Trigger inports fire the
 *    component's action (volvelle components.md §1).
 *  - Registration is a static table compiled into the firmware: no
 *    dynamic component loading.
 */

#ifndef MICROFLO_COMPONENT_H
#define MICROFLO_COMPONENT_H

#include "microflo.h"

namespace MicroFlo {

// Wire type vocabulary of the component contract. "Any" ports accept
// every wire-safe payload type (for example flow/Gate in/out).
enum class WireType : uint8_t {
    Bang,
    Bool,
    Int,
    Str,
    Bytes,
    Any
};

// Latch vs trigger disposition (inports). Outports are always emitting.
enum class PortDisposition : uint8_t {
    Latch,
    Trigger
};

#define MICROFLO_MAX_PORT_NAME 16
#define MICROFLO_MAX_COMPONENT_NAME 32

struct PortMeta {
    const char *name;
    WireType wireType;
    PortDisposition disposition; // meaningful for inports. Outports are Trigger
};

struct ComponentMeta {
    const char *name;        // "group/Name", camelCase-exact
    const char *description;
    uint8_t inPortCount;
    uint8_t outPortCount;
    const PortMeta *ports;   // inports first, then outports
};

// Subgraph components: a graph definition wired as a component (FBP 2.0
// catalog kind "subgraph"). Definitions are registered at boot with their
// FBP JSON. The exported-port metadata is parsed at registration (see
// GraphLoader::registerSubgraph) and stored inline, so the registry,
// graph validation and the catalog treat a subgraph like any other
// component. The JSON is caller-owned (not copied): it must outlive the
// registry, for example a static string or a buffer kept by the embedder.
#ifndef MICROFLO_MAX_SUBGRAPHS
#define MICROFLO_MAX_SUBGRAPHS 8
#endif

#ifndef MICROFLO_MAX_SUBGRAPH_PORTS
#define MICROFLO_MAX_SUBGRAPH_PORTS 8
#endif

// One exported port of a subgraph: the public name and the child process
// + port it is wired to within the subgraph's own graph
struct SubgraphExport {
    char name[MICROFLO_MAX_EXPORT_NAME + 1];
    char node[MICROFLO_MAX_NODE_NAME + 1];
    char port[MICROFLO_MAX_PORT_NAME + 1];
    bool isOutport;
};

struct SubgraphDef {
    char name[MICROFLO_MAX_COMPONENT_NAME + 1];
    char description[64];
    const char *json;      // caller-owned FBP JSON, not copied
    uint16_t jsonLen;
    PortMeta ports[2 * MICROFLO_MAX_SUBGRAPH_PORTS];   // inports first, then outports
    SubgraphExport exports[MICROFLO_MAX_SUBGRAPH_PORTS]; // parallel to ports
    uint8_t inPortCount;
    uint8_t outPortCount;
    ComponentMeta meta;    // name/ports point into this def
};

// Case-sensitive lookup per the shared contract: "flow/Gate" != "flow/gate"
bool componentIdEquals(const char *a, const char *b);
int componentIdLength(const char *id);

} // namespace MicroFlo

// Bounded component registry: the compiled-in set of available components
#ifndef MICROFLO_MAX_COMPONENTS
#define MICROFLO_MAX_COMPONENTS 64
#endif

class Component;

typedef Component *(*ComponentFactory)();

class ComponentRegistry {
public:
    ComponentRegistry() : count_(0), subgraphCount_(0) {}

    // Registers a component. Returns false when the table is full or the
    // name is already taken (names are unique, case-sensitive).
    bool add(const MicroFlo::ComponentMeta *meta, ComponentFactory factory);

    // Registers a subgraph definition: reserves a slot that the graph
    // loader fills (registerSubgraph parses the graph JSON into it). The
    // component is immediately findable by name. Its metadata table
    // (exported ports) becomes valid once the loader filled the slot.
    MicroFlo::SubgraphDef *addSubgraph(const char *name);

    // Rolls back the most recent addSubgraph reservation (a registration
    // that failed mid-parse). Do not call with an empty table.
    void removeLastSubgraph() { if (subgraphCount_ > 0) subgraphCount_--; }

    const MicroFlo::ComponentMeta *find(const char *name) const;

    // Subgraph definition lookup, or 0. Case-sensitive, by component id.
    const MicroFlo::SubgraphDef *findSubgraph(const char *name) const;

    int count() const { return count_; }
    const MicroFlo::ComponentMeta *at(int i) const { return i >= 0 && i < count_ ? entries_[i].meta : 0; }
    ComponentFactory factoryAt(int i) const { return i >= 0 && i < count_ ? entries_[i].factory : 0; }

    int subgraphCount() const { return subgraphCount_; }
    const MicroFlo::SubgraphDef *subgraphAt(int i) const { return i >= 0 && i < subgraphCount_ ? &subgraphs_[i] : 0; }

    void reset() { count_ = 0; subgraphCount_ = 0; }

private:
    struct Entry {
        const MicroFlo::ComponentMeta *meta;
        ComponentFactory factory;
    };
    Entry entries_[MICROFLO_MAX_COMPONENTS];
    int count_;
    MicroFlo::SubgraphDef subgraphs_[MICROFLO_MAX_SUBGRAPHS];
    int subgraphCount_;
};

// Base class carrying the component's metadata. Networks hold a registry
// (injected, not global) so tests and multi-plane runtime states stay
// isolated.
class MetaComponent : public Component {
public:
    MetaComponent(const MicroFlo::ComponentMeta &meta)
        : Component(meta.outPortCount)
        , meta_(&meta)
    {}

    virtual const MicroFlo::ComponentMeta *meta() const { return meta_; }

    const MicroFlo::ComponentMeta &metaTable() const { return *meta_; }

    // Inport index by name, or -1. Outports index from inPortCount.
    MicroFlo::PortId portIndex(const char *name) const;

    // Outport index for send() (0-based among outports), or -1.
    // Searches only the outport range: inports and outports may share names
    // (for example msg/SetField's record latch and record outport).
    MicroFlo::PortId outPortIndex(const char *name) const {
        for (int i = 0; i < meta_->outPortCount; i++) {
            if (MicroFlo::componentIdEquals(meta_->ports[meta_->inPortCount + i].name, name)) {
                return (MicroFlo::PortId)i;
            }
        }
        return -1;
    }

    bool isLatchPort(MicroFlo::PortId port) const {
        return port >= 0 && port < meta_->inPortCount
            && meta_->ports[port].disposition == MicroFlo::PortDisposition::Latch;
    }

protected:
    const MicroFlo::ComponentMeta *meta_;
};

// Standard component shape: latch inports store values without output,
// trigger inports call onTrigger(). Latch storage is bounded by the
// component's own inport count (declared via the template parameter).
// Components needing tick/bracket handling override process() instead.
template <int IN_PORTS>
class TriggeredComponent : public MetaComponent {
public:
    TriggeredComponent(const MicroFlo::ComponentMeta &meta)
        : MetaComponent(meta)
    {
        for (int i = 0; i < IN_PORTS; i++) {
            latched_[i] = false;
        }
    }

    virtual void process(Packet in, MicroFlo::PortId port) {
        if (!in.isData() || port < 0 || port >= meta_->inPortCount) {
            return;
        }
        if (isLatchPort(port)) {
            latches_[port] = in;
            latched_[port] = true;
            onLatched(port, in);
            return;
        }
        onTrigger(in, port);
    }

    // Called after a latch inport stored a value. Default: nothing.
    // Components with a re-evaluation clause (logic/And, logic/Or per the
    // shared contract) override this to emit from the updated state.
    virtual void onLatched(MicroFlo::PortId port, Packet in) {
        (void)port;
        (void)in;
    }

    // The latched value of a control port. defaultVal when never latched
    Packet latched(MicroFlo::PortId port, const Packet &defaultVal = Packet()) const {
        if (port < 0 || port >= IN_PORTS || !latched_[port]) {
            return defaultVal;
        }
        return latches_[port];
    }
    bool hasLatched(MicroFlo::PortId port) const {
        return port >= 0 && port < IN_PORTS && latched_[port];
    }

    virtual void onTrigger(Packet in, MicroFlo::PortId port) = 0;

private:
    Packet latches_[IN_PORTS];
    bool latched_[IN_PORTS];
};

// Component declaration macro: defines the factory function binding a
// component class to its metadata table. Usage next to the class:
//   MICROFLO_COMPONENT(Gate, GateMeta)
#define MICROFLO_COMPONENT(ClassName, MetaName) \
    static Component *create_##ClassName() { return new ClassName(); } \
    static ComponentFactory ClassName##_factory = &create_##ClassName;

#endif // MICROFLO_COMPONENT_H
