/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 * MicroFlo may be freely distributed under the MIT license
 *
 * Boolean logic components (volvelle components.md §2, the logic group).
 * And/Or re-evaluate when the latched b changes after a has fired once.
 */

#ifndef MICROFLO_COMPONENTS_LOGIC_H
#define MICROFLO_COMPONENTS_LOGIC_H

#include "microflo/component.hpp"

namespace MicroFlo {
namespace Components {

// logic/Not: boolean inversion
const PortMeta NotPorts[] = {
    { "in",  WireType::Bool, PortDisposition::Trigger },
    { "out", WireType::Bool, PortDisposition::Trigger },
};
const ComponentMeta NotMeta = {
    "logic/Not", "Boolean inversion (!in)",
    1, 1, NotPorts
};
class Not : public TriggeredComponent<1> {
public:
    Not() : TriggeredComponent<1>(NotMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        send(Packet::makeBool(!in.asBool()), outPortIndex("out"));
    }
};

// logic/And: a && b; re-evaluates when b changes after a has fired once
const PortMeta AndPorts[] = {
    { "b",   WireType::Bool, PortDisposition::Latch },
    { "a",   WireType::Bool, PortDisposition::Trigger },
    { "out", WireType::Bool, PortDisposition::Trigger },
};
const ComponentMeta AndMeta = {
    "logic/And", "Emits a && b when a triggers; re-evaluates if b changes after a has fired once",
    2, 1, AndPorts
};
class And : public TriggeredComponent<2> {
public:
    And() : TriggeredComponent<2>(AndMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        lastA_ = in;
        aHasFired_ = true;
        const Packet b = latched(0, Packet::makeBool(false));
        send(Packet::makeBool(in.asBool() && b.asBool()), outPortIndex("out"));
    }
    virtual void onLatched(MicroFlo::PortId port, Packet in) {
        (void)port;
        if (aHasFired_) {
            send(Packet::makeBool(lastA_.asBool() && in.asBool()), outPortIndex("out"));
        }
    }
private:
    Packet lastA_;
    bool aHasFired_ = false;
};

// logic/Or: a || b; re-evaluates when b changes after a has fired once
const PortMeta OrPorts[] = {
    { "b",   WireType::Bool, PortDisposition::Latch },
    { "a",   WireType::Bool, PortDisposition::Trigger },
    { "out", WireType::Bool, PortDisposition::Trigger },
};
const ComponentMeta OrMeta = {
    "logic/Or", "Emits a || b when a triggers; re-evaluates if b changes after a has fired once",
    2, 1, OrPorts
};
class Or : public TriggeredComponent<2> {
public:
    Or() : TriggeredComponent<2>(OrMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        lastA_ = in;
        aHasFired_ = true;
        const Packet b = latched(0, Packet::makeBool(false));
        send(Packet::makeBool(in.asBool() || b.asBool()), outPortIndex("out"));
    }
    virtual void onLatched(MicroFlo::PortId port, Packet in) {
        (void)port;
        if (aHasFired_) {
            send(Packet::makeBool(lastA_.asBool() || in.asBool()), outPortIndex("out"));
        }
    }
private:
    Packet lastA_;
    bool aHasFired_ = false;
};

// logic/Xor: a != b
const PortMeta XorPorts[] = {
    { "b",   WireType::Bool, PortDisposition::Latch },
    { "a",   WireType::Bool, PortDisposition::Trigger },
    { "out", WireType::Bool, PortDisposition::Trigger },
};
const ComponentMeta XorMeta = {
    "logic/Xor", "Emits a != b when a triggers",
    2, 1, XorPorts
};
class Xor : public TriggeredComponent<2> {
public:
    Xor() : TriggeredComponent<2>(XorMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        if (port == 0) {
            return; // Xor has no re-evaluation clause
        }
        const Packet b = latched(0, Packet::makeBool(false));
        send(Packet::makeBool(in.asBool() != b.asBool()), outPortIndex("out"));
    }
};

// logic/Toggle: flips a stored boolean on every trigger and emits it.
// The start latch sets the initial (or, when re-latched, current) state.
const PortMeta TogglePorts[] = {
    { "start", WireType::Bool, PortDisposition::Latch },
    { "in",    WireType::Any,  PortDisposition::Trigger },
    { "out",   WireType::Bool, PortDisposition::Trigger },
};
const ComponentMeta ToggleMeta = {
    "logic/Toggle", "Flips a stored boolean on every trigger and emits it; start sets the state",
    2, 1, TogglePorts
};
class Toggle : public TriggeredComponent<2> {
public:
    Toggle() : TriggeredComponent<2>(ToggleMeta) {}
    virtual void onLatched(MicroFlo::PortId port, Packet in) {
        if (port == 0 && in.isBool()) {
            state_ = in.asBool();
        }
    }
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)in;
        if (port != 1) {
            return; // in
        }
        state_ = !state_;
        send(Packet::makeBool(state_), outPortIndex("out"));
    }
private:
    bool state_ = false;
};

// logic/Sticky: set-once boolean with explicit clear. Fires true on any
// true input and stays true until cleared; each input emits the current
// state, so downstream latches follow the accumulation.
const PortMeta StickyPorts[] = {
    { "value", WireType::Bool, PortDisposition::Trigger },
    { "clear", WireType::Bang, PortDisposition::Trigger },
    { "out",   WireType::Bool, PortDisposition::Trigger },
};
const ComponentMeta StickyMeta = {
    "logic/Sticky", "Set-once boolean with explicit clear; emits the accumulated state on every input",
    2, 1, StickyPorts
};
class Sticky : public TriggeredComponent<2> {
public:
    Sticky() : TriggeredComponent<2>(StickyMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        if (port == 1) { // clear
            state_ = false;
            send(Packet::makeBool(state_), outPortIndex("out"));
            return;
        }
        if (in.asBool()) {
            state_ = true;
        }
        send(Packet::makeBool(state_), outPortIndex("out"));
    }
private:
    bool state_ = false;
};

} // namespace Components
} // namespace MicroFlo

#endif // MICROFLO_COMPONENTS_LOGIC_H
