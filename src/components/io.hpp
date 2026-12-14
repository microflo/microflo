/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2013-2018 Jon Nordby <jononor@gmail.com>
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 * MicroFlo may be freely distributed under the MIT license
 *
 * Embedded I/O components retained from microflo-core for standalone use
 * (doc/modernization.md §8.1), rebuilt on the 2.0 component API. Per the
 * shared conventions, all I/O source components are poll-driven: a poll
 * (Bang) trigger fired by the main loop or a clock keeps packet dispatch
 * 100% cooperative inside Network::runTick().
 */

#ifndef MICROFLO_COMPONENTS_IO_H
#define MICROFLO_COMPONENTS_IO_H

#include "microflo/component.hpp"

namespace MicroFlo {
namespace Components {

// io/DigitalRead: polls a digital pin
const PortMeta DigitalReadPorts[] = {
    { "pin",   WireType::Int,  PortDisposition::Latch },
    { "poll",  WireType::Bang, PortDisposition::Trigger },
    { "value", WireType::Bool, PortDisposition::Trigger },
};
const ComponentMeta DigitalReadMeta = {
    "io/DigitalRead", "Reads a digital pin level on poll",
    2, 1, DigitalReadPorts
};
class DigitalRead : public TriggeredComponent<2> {
public:
    DigitalRead() : TriggeredComponent<2>(DigitalReadMeta) {}
    virtual void onLatched(MicroFlo::PortId port, Packet in) {
        if (port == 0 && in.isInt() && in.asInt() >= 0) {
            io->PinSetMode((PinId)in.asInt(), IO::InputPin);
        }
    }
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)in;
        (void)port;
        const Packet pin = latched(0, Packet());
        if (!pin.isInt() || pin.asInt() < 0) {
            return; // no pin wired
        }
        send(Packet::makeBool(io->DigitalRead((PinId)pin.asInt())), outPortIndex("value"));
    }
};

// io/DigitalWrite: writes a digital pin level
const PortMeta DigitalWritePorts[] = {
    { "pin",  WireType::Int,  PortDisposition::Latch },
    { "in",   WireType::Bool, PortDisposition::Trigger },
};
const ComponentMeta DigitalWriteMeta = {
    "io/DigitalWrite", "Writes a digital pin level",
    2, 0, DigitalWritePorts
};
class DigitalWrite : public TriggeredComponent<2> {
public:
    DigitalWrite() : TriggeredComponent<2>(DigitalWriteMeta) {}
    virtual void onLatched(MicroFlo::PortId port, Packet in) {
        if (port == 0 && in.isInt() && in.asInt() >= 0) {
            io->PinSetMode((PinId)in.asInt(), IO::OutputPin);
        }
    }
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        const Packet pin = latched(0, Packet());
        if (!pin.isInt() || pin.asInt() < 0) {
            return; // no pin wired
        }
        io->DigitalWrite((PinId)pin.asInt(), in.asBool());
    }
};

// io/AnalogRead: polls an analog pin (0..1023)
const PortMeta AnalogReadPorts[] = {
    { "pin",   WireType::Int,  PortDisposition::Latch },
    { "poll",  WireType::Bang, PortDisposition::Trigger },
    { "value", WireType::Int,  PortDisposition::Trigger },
};
const ComponentMeta AnalogReadMeta = {
    "io/AnalogRead", "Reads an analog pin level (0..1023) on poll",
    2, 1, AnalogReadPorts
};
class AnalogRead : public TriggeredComponent<2> {
public:
    AnalogRead() : TriggeredComponent<2>(AnalogReadMeta) {}
    virtual void onLatched(MicroFlo::PortId port, Packet in) {
        if (port == 0 && in.isInt() && in.asInt() >= 0) {
            io->PinSetMode((PinId)in.asInt(), IO::InputPin);
        }
    }
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)in;
        (void)port;
        const Packet pin = latched(0, Packet());
        if (!pin.isInt() || pin.asInt() < 0) {
            return; // no pin wired
        }
        send(Packet::makeInt((int32_t)io->AnalogRead((PinId)pin.asInt())), outPortIndex("value"));
    }
};

// io/PwmWrite: writes a PWM duty (0..100), clamped
const PortMeta PwmWritePorts[] = {
    { "pin",  WireType::Int, PortDisposition::Latch },
    { "duty", WireType::Int, PortDisposition::Trigger },
};
const ComponentMeta PwmWriteMeta = {
    "io/PwmWrite", "Writes a PWM duty cycle (0..100) to a pin",
    2, 0, PwmWritePorts
};
class PwmWrite : public TriggeredComponent<2> {
public:
    PwmWrite() : TriggeredComponent<2>(PwmWriteMeta) {}
    virtual void onLatched(MicroFlo::PortId port, Packet in) {
        if (port == 0 && in.isInt() && in.asInt() >= 0) {
            io->PinSetMode((PinId)in.asInt(), IO::OutputPin);
        }
    }
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        const Packet pin = latched(0, Packet());
        if (!pin.isInt() || pin.asInt() < 0) {
            return; // no pin wired
        }
        int32_t duty = in.asInt();
        if (duty < 0) {
            duty = 0;
        }
        if (duty > 100) {
            duty = 100;
        }
        io->PwmWrite((PinId)pin.asInt(), duty);
    }
};

// io/Timer: emits a Bang each time the latched interval has elapsed.
// Polled by an explicit poll trigger, and automatically by the engine
// tick: standalone graphs (no host or driver) get a wall of polls from
// the per-tick broadcast, which is what makes blink-and-timer graphs
// work on any board without wiring a poll loop by hand.
const PortMeta TimerPorts[] = {
    { "interval", WireType::Int,  PortDisposition::Latch },
    { "poll",     WireType::Bang, PortDisposition::Trigger },
    { "out",      WireType::Bool, PortDisposition::Trigger },
};
const ComponentMeta TimerMeta = {
    "io/Timer", "Emits a Bang every time the latched interval elapses",
    2, 1, TimerPorts
};
class Timer : public TriggeredComponent<2> {
public:
    Timer() : TriggeredComponent<2>(TimerMeta) {}
    // Tick packets are not data, so the TriggeredComponent base filters
    // them out before onTrigger(); override process() to catch them here
    virtual void process(Packet in, MicroFlo::PortId port) {
        if (in.isTick()) {
            poll();
            return;
        }
        TriggeredComponent<2>::process(in, port);
    }
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)in;
        (void)port;
        poll();
    }
private:
    void poll() {
        const long now = io->TimerCurrentMs();
        if (!started_) {
            started_ = true;
            lastEmitMs_ = now;
            return;
        }
        const Packet interval = latched(0, Packet::makeInt(1000));
        const long intervalMs = interval.isInt() && interval.asInt() > 0 ? interval.asInt() : 1000;
        if (now - lastEmitMs_ >= intervalMs) {
            lastEmitMs_ += intervalMs; // drift-corrected
            if (lastEmitMs_ + intervalMs < now) {
                lastEmitMs_ = now; // fell far behind: resync
            }
            send(Packet::makeBool(true), outPortIndex("out"));
        }
    }
    long lastEmitMs_ = 0;
    bool started_ = false;
};

} // namespace Components
} // namespace MicroFlo

#endif // MICROFLO_COMPONENTS_IO_H
