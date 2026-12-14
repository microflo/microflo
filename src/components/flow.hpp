/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 * MicroFlo may be freely distributed under the MIT license
 *
 * Routing & gating components (volvelle components.md §2, the flow group).
 * Latch inports store control values; trigger inports fire the action.
 */

#ifndef MICROFLO_COMPONENTS_FLOW_H
#define MICROFLO_COMPONENTS_FLOW_H

#include "microflo/component.hpp"

namespace MicroFlo {
namespace Components {

// flow/Gate: forwards in to out only when open == true
const PortMeta GatePorts[] = {
    { "open", WireType::Bool, PortDisposition::Latch },
    { "in",   WireType::Any,  PortDisposition::Trigger },
    { "out",  WireType::Any,  PortDisposition::Trigger },
};
const ComponentMeta GateMeta = {
    "flow/Gate", "Forwards in to out only when open is true; drops otherwise",
    2, 1, GatePorts
};
class Gate : public TriggeredComponent<2> {
public:
    Gate() : TriggeredComponent<2>(GateMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        const Packet open = latched(0, Packet::makeBool(false));
        if (open.asBool()) {
            send(in, outPortIndex("out"));
        }
    }
};

// flow/Switch: if/else router
const PortMeta SwitchPorts[] = {
    { "select",   WireType::Bool, PortDisposition::Latch },
    { "in",       WireType::Any,  PortDisposition::Trigger },
    { "trueOut",  WireType::Any,  PortDisposition::Trigger },
    { "falseOut", WireType::Any,  PortDisposition::Trigger },
};
const ComponentMeta SwitchMeta = {
    "flow/Switch", "Sends in to trueOut when select is true, else falseOut",
    2, 2, SwitchPorts
};
class Switch : public TriggeredComponent<2> {
public:
    Switch() : TriggeredComponent<2>(SwitchMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        const Packet select = latched(0, Packet::makeBool(false));
        send(in, select.asBool() ? outPortIndex("trueOut") : outPortIndex("falseOut"));
    }
};

// flow/Demux: routes in to out<index> (0..3); drops if index > 3
const PortMeta DemuxPorts[] = {
    { "index", WireType::Int, PortDisposition::Latch },
    { "in",    WireType::Any, PortDisposition::Trigger },
    { "out0",  WireType::Any, PortDisposition::Trigger },
    { "out1",  WireType::Any, PortDisposition::Trigger },
    { "out2",  WireType::Any, PortDisposition::Trigger },
    { "out3",  WireType::Any, PortDisposition::Trigger },
};
const ComponentMeta DemuxMeta = {
    "flow/Demux", "Routes in to out<index>; drops when index is above 3",
    2, 4, DemuxPorts
};
class Demux : public TriggeredComponent<2> {
public:
    Demux() : TriggeredComponent<2>(DemuxMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        const Packet index = latched(0, Packet::makeInt(0));
        const int32_t i = index.asInt();
        if (i < 0 || i > 3) {
            return; // drop
        }
        send(in, (MicroFlo::PortId)i); // outports are 0-based: out0..out3
    }
};

// flow/Merge: deterministic fan-in of up to 4 wires
const PortMeta MergePorts[] = {
    { "in0", WireType::Any, PortDisposition::Trigger },
    { "in1", WireType::Any, PortDisposition::Trigger },
    { "in2", WireType::Any, PortDisposition::Trigger },
    { "in3", WireType::Any, PortDisposition::Trigger },
    { "out", WireType::Any, PortDisposition::Trigger },
};
const ComponentMeta MergeMeta = {
    "flow/Merge", "Merges up to 4 input lanes onto out in arrival order",
    4, 1, MergePorts
};
class Merge : public TriggeredComponent<4> {
public:
    Merge() : TriggeredComponent<4>(MergeMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        send(in, outPortIndex("out"));
    }
};

// flow/Split: clones in to all out0..3 ports
const PortMeta SplitPorts[] = {
    { "in",   WireType::Any, PortDisposition::Trigger },
    { "out0", WireType::Any, PortDisposition::Trigger },
    { "out1", WireType::Any, PortDisposition::Trigger },
    { "out2", WireType::Any, PortDisposition::Trigger },
    { "out3", WireType::Any, PortDisposition::Trigger },
};
const ComponentMeta SplitMeta = {
    "flow/Split", "Clones in to all connected out0..3 ports",
    1, 4, SplitPorts
};
class Split : public TriggeredComponent<1> {
public:
    Split() : TriggeredComponent<1>(SplitMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        for (MicroFlo::PortId out = 0; out < 4; out++) {
            send(in, out); // outports are 0-based: out0..out3
        }
    }
};

// flow/Latch: holds the latest value, emits on release
const PortMeta LatchPorts[] = {
    { "value",   WireType::Any,  PortDisposition::Latch },
    { "release", WireType::Bang, PortDisposition::Trigger },
    { "out",     WireType::Any,  PortDisposition::Trigger },
};
const ComponentMeta LatchMeta = {
    "flow/Latch", "Holds the latest value and emits it whenever release fires",
    2, 1, LatchPorts
};
class Latch : public TriggeredComponent<2> {
public:
    Latch() : TriggeredComponent<2>(LatchMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)in;
        (void)port;
        if (hasLatched(0)) {
            send(latched(0), outPortIndex("out"));
        }
    }
};

// flow/Once: emits the first in after start or reset, then blocks
// NOTE: reset acts as a trigger pulse per the conformance suites
const PortMeta OncePorts[] = {
    { "reset", WireType::Bang, PortDisposition::Trigger },
    { "in",    WireType::Any,  PortDisposition::Trigger },
    { "out",   WireType::Any,  PortDisposition::Trigger },
};
const ComponentMeta OnceMeta = {
    "flow/Once", "Emits the first in packet after start or reset, then blocks",
    2, 1, OncePorts
};
class Once : public TriggeredComponent<2> {
public:
    Once() : TriggeredComponent<2>(OnceMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        if (port == 0) { // reset
            armed_ = true;
            return;
        }
        if (!armed_) {
            return; // blocked
        }
        armed_ = false;
        send(in, outPortIndex("out"));
    }
private:
    bool armed_ = true;
};

// flow/DropRepeat: emits in only when it differs from the last emitted value
// NOTE: reset acts as a trigger pulse per the conformance suites
const PortMeta DropRepeatPorts[] = {
    { "reset", WireType::Bang,     PortDisposition::Trigger },
    { "in",    WireType::Any,      PortDisposition::Trigger },
    { "out",   WireType::Any,      PortDisposition::Trigger },
};
const ComponentMeta DropRepeatMeta = {
    "flow/DropRepeat", "Emits in only when its value differs from the last emitted value",
    2, 1, DropRepeatPorts
};
class DropRepeat : public TriggeredComponent<2> {
public:
    DropRepeat() : TriggeredComponent<2>(DropRepeatMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        if (port == 0) { // reset
            hasLast_ = false;
            return;
        }
        if (hasLast_ && in == last_) {
            return;
        }
        last_ = in;
        hasLast_ = true;
        send(in, outPortIndex("out"));
    }
private:
    Packet last_;
    bool hasLast_ = false;
};

// flow/Pipe: forwards any arriving packet unchanged. A pure pass-through
// relay: it never inspects the payload, so its outport declares Any — the
// payload it emits is exactly the payload it received.
const PortMeta PipePorts[] = {
    { "in",  WireType::Any, PortDisposition::Trigger },
    { "out", WireType::Any, PortDisposition::Trigger },
};
const ComponentMeta PipeMeta = {
    "flow/Pipe", "Forwards any arriving packet unchanged",
    1, 1, PipePorts
};
class Pipe : public TriggeredComponent<1> {
public:
    Pipe() : TriggeredComponent<1>(PipeMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        send(in, outPortIndex("out"));
    }
};

// flow/Const: emits the latched value whenever trigger fires
const PortMeta ConstPorts[] = {
    { "value",   WireType::Any,  PortDisposition::Latch },
    { "trigger", WireType::Bang, PortDisposition::Trigger },
    { "out",     WireType::Any,  PortDisposition::Trigger },
};
const ComponentMeta ConstMeta = {
    "flow/Const", "Emits the latched value whenever trigger fires",
    2, 1, ConstPorts
};
class Const : public TriggeredComponent<2> {
public:
    Const() : TriggeredComponent<2>(ConstMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)in;
        (void)port;
        if (hasLatched(0)) {
            send(latched(0), outPortIndex("out"));
        }
    }
};

} // namespace Components
} // namespace MicroFlo

#endif // MICROFLO_COMPONENTS_FLOW_H
