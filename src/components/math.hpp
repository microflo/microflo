/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 * MicroFlo may be freely distributed under the MIT license
 *
 * Comparison & threshold components (volvelle components.md §2, math/*).
 * All arithmetic is signed Int (32-bit), explicitly saturating.
 */

#ifndef MICROFLO_COMPONENTS_MATH_H
#define MICROFLO_COMPONENTS_MATH_H

#include "microflo/component.hpp"
#include <string.h>

namespace MicroFlo {
namespace Components {

// Saturating Int32 helpers (C++ overflow is UB, not saturating)
inline int32_t satAdd(int32_t a, int32_t b) {
    if (b > 0 && a > 2147483647 - b) {
        return 2147483647;
    }
    if (b < 0 && a < (-2147483647 - 1) - b) {
        return -2147483647 - 1;
    }
    return a + b;
}
inline int32_t satSub(int32_t a, int32_t b) {
    if (b < 0 && a > 2147483647 + b) {
        return 2147483647;
    }
    if (b > 0 && a < (-2147483647 - 1) + b) {
        return -2147483647 - 1;
    }
    return a - b;
}

// math/Compare: threshold comparison
const PortMeta ComparePorts[] = {
    { "threshold", WireType::Int,  PortDisposition::Latch },
    { "value",     WireType::Int,  PortDisposition::Trigger },
    { "below",     WireType::Bool, PortDisposition::Trigger },
    { "equal",     WireType::Bool, PortDisposition::Trigger },
    { "above",     WireType::Bool, PortDisposition::Trigger },
};
const ComponentMeta CompareMeta = {
    "math/Compare", "Emits value < threshold on below, == on equal, > on above",
    2, 3, ComparePorts
};
class Compare : public TriggeredComponent<2> {
public:
    Compare() : TriggeredComponent<2>(CompareMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        const Packet threshold = latched(0, Packet::makeInt(0));
        const int32_t v = in.asInt();
        const int32_t t = threshold.asInt();
        if (v < t) {
            send(Packet::makeBool(true), outPortIndex("below"));
        } else if (v == t) {
            send(Packet::makeBool(true), outPortIndex("equal"));
        } else {
            send(Packet::makeBool(true), outPortIndex("above"));
        }
    }
};

// math/InRange: inclusive bounds check
const PortMeta InRangePorts[] = {
    { "min",     WireType::Int,  PortDisposition::Latch },
    { "max",     WireType::Int,  PortDisposition::Latch },
    { "value",   WireType::Int,  PortDisposition::Trigger },
    { "inside",  WireType::Bool, PortDisposition::Trigger },
    { "outside", WireType::Bool, PortDisposition::Trigger },
};
const ComponentMeta InRangeMeta = {
    "math/InRange", "Inclusive bounds check (min <= value && value <= max)",
    3, 2, InRangePorts
};
class InRange : public TriggeredComponent<3> {
public:
    InRange() : TriggeredComponent<3>(InRangeMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        const Packet mn = latched(0, Packet::makeInt(0));
        const Packet mx = latched(1, Packet::makeInt(0));
        const int32_t v = in.asInt();
        const bool inside = (v >= mn.asInt() && v <= mx.asInt());
        send(Packet::makeBool(inside), outPortIndex("inside"));
    }
};

// math/StrEqual: exact string equality
const PortMeta StrEqualPorts[] = {
    { "expected", WireType::Str,  PortDisposition::Latch },
    { "value",    WireType::Str,  PortDisposition::Trigger },
    { "match",    WireType::Bool, PortDisposition::Trigger },
    { "yes",      WireType::Bang, PortDisposition::Trigger },
    { "no",       WireType::Bang, PortDisposition::Trigger },
};
const ComponentMeta StrEqualMeta = {
    "math/StrEqual", "Exact string equality check",
    2, 3, StrEqualPorts
};
class StrEqual : public TriggeredComponent<2> {
public:
    StrEqual() : TriggeredComponent<2>(StrEqualMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        const Packet expected = latched(0, Packet());
        const bool equal = hasLatched(0)
            && in.strLength() == expected.strLength()
            && memcmp(in.asStr(), expected.asStr(), in.strLength()) == 0;
        send(Packet::makeBool(equal), outPortIndex("match"));
        send(Packet::bang(), outPortIndex(equal ? "yes" : "no"));
    }
};

// math/Add: saturating a + b
const PortMeta AddPorts[] = {
    { "b",   WireType::Int, PortDisposition::Latch },
    { "a",   WireType::Int, PortDisposition::Trigger },
    { "out", WireType::Int, PortDisposition::Trigger },
};
const ComponentMeta AddMeta = {
    "math/Add", "Saturating 32-bit a + b",
    2, 1, AddPorts
};
class Add : public TriggeredComponent<2> {
public:
    Add() : TriggeredComponent<2>(AddMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        const Packet b = latched(0, Packet::makeInt(0));
        send(Packet::makeInt(satAdd(in.asInt(), b.asInt())), outPortIndex("out"));
    }
};

// math/Sub: saturating a - b
const PortMeta SubPorts[] = {
    { "b",   WireType::Int, PortDisposition::Latch },
    { "a",   WireType::Int, PortDisposition::Trigger },
    { "out", WireType::Int, PortDisposition::Trigger },
};
const ComponentMeta SubMeta = {
    "math/Sub", "Saturating 32-bit a - b",
    2, 1, SubPorts
};
class Sub : public TriggeredComponent<2> {
public:
    Sub() : TriggeredComponent<2>(SubMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        const Packet b = latched(0, Packet::makeInt(0));
        send(Packet::makeInt(satSub(in.asInt(), b.asInt())), outPortIndex("out"));
    }
};

// math/Clamp: clamps value into [min, max]
const PortMeta ClampPorts[] = {
    { "min",   WireType::Int, PortDisposition::Latch },
    { "max",   WireType::Int, PortDisposition::Latch },
    { "value", WireType::Int, PortDisposition::Trigger },
    { "out",   WireType::Int, PortDisposition::Trigger },
};
const ComponentMeta ClampMeta = {
    "math/Clamp", "Clamps value into [min, max]",
    3, 1, ClampPorts
};
class Clamp : public TriggeredComponent<3> {
public:
    Clamp() : TriggeredComponent<3>(ClampMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        const Packet mn = latched(0, Packet::makeInt(0));
        const Packet mx = latched(1, Packet::makeInt(0));
        int32_t v = in.asInt();
        if (v < mn.asInt()) {
            v = mn.asInt();
        }
        if (v > mx.asInt()) {
            v = mx.asInt();
        }
        send(Packet::makeInt(v), outPortIndex("out"));
    }
};

// math/Count: increments by step on inc, resets to 0 on reset
// NOTE: reset acts as a trigger pulse per the conformance suites
const PortMeta CountPorts[] = {
    { "reset", WireType::Bang, PortDisposition::Trigger },
    { "step",  WireType::Int,  PortDisposition::Latch },
    { "inc",   WireType::Bang, PortDisposition::Trigger },
    { "count", WireType::Int,  PortDisposition::Trigger },
};
const ComponentMeta CountMeta = {
    "math/Count", "Increments counter by step on inc, resets to 0 on reset",
    3, 1, CountPorts
};
class Count : public TriggeredComponent<3> {
public:
    Count() : TriggeredComponent<3>(CountMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)in;
        if (port == 0) { // reset
            value_ = 0;
            send(Packet::makeInt(value_), outPortIndex("count"));
            return;
        }
        const Packet step = latched(1, Packet::makeInt(1));
        value_ = satAdd(value_, step.asInt());
        send(Packet::makeInt(value_), outPortIndex("count"));
    }
private:
    int32_t value_ = 0;
};

} // namespace Components
} // namespace MicroFlo

#endif // MICROFLO_COMPONENTS_MATH_H
