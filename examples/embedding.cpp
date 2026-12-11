/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2013-2018 Jon Nordby <jononor@gmail.com>
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 * MicroFlo may be freely distributed under the MIT license
 *
 * Embedding API example (MicroFlo 2.0): build a graph programmatically in
 * C++ for firmware that does not load graphs at runtime. The runtime-load
 * path (FBP JSON via GraphLoader) is shown in the test suites and is what
 * volvelle bundles use.
 *
 * Builds natively (uses the Linux IO backend) and on embedded targets with
 * the Arduino IO backend.
 */

#include "microflo.h"
#include "component.hpp"
#include "io.hpp" // NullIO

#ifdef ARDUINO
#include "arduino_io.hpp" // provided by the firmware project
#else
#include "linux.hpp"
#endif

#include <stdio.h>

namespace {

const MicroFlo::PortMeta PlusOnePorts[] = {
    { "in",  MicroFlo::WireType::Int, MicroFlo::PortDisposition::Trigger },
    { "out", MicroFlo::WireType::Int, MicroFlo::PortDisposition::Trigger },
};

const MicroFlo::ComponentMeta PlusOneMeta = {
    "example/PlusOne",
    "Counts upwards from 0, with step 1",
    1, 1,
    PlusOnePorts
};

class PlusOne : public TriggeredComponent<1> {
public:
    PlusOne() : TriggeredComponent<1>(PlusOneMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        send(Packet::makeInt(in.asInt() + 1), 0);
    }
};

const MicroFlo::PortMeta PrintPorts[] = {
    { "in", MicroFlo::WireType::Int, MicroFlo::PortDisposition::Trigger },
};

const MicroFlo::ComponentMeta PrintMeta = {
    "example/PrintInteger",
    "Prints integers to stdout/serial",
    1, 0,
    PrintPorts
};

class PrintInteger : public TriggeredComponent<1> {
public:
    PrintInteger() : TriggeredComponent<1>(PrintMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        printf("%d\n", in.asInt());
        fflush(stdout);
    }
};

} // namespace

#ifdef ARDUINO

void setup() {
    Serial.begin(115200);
}

void loop() {
    // Firmware loop: drive the network from the Arduino scheduler
    static Network *network = 0;
    if (!network) {
        // (see the volvelle firmware for the full boot wiring)
        return;
    }
    network->runTick();
}

#else

int main(void) {
    NullIO io;
    FixedMessageQueue queue;
    ComponentRegistry registry;
    Network network(&io, &queue, &registry);

    registry.add(&PlusOneMeta, []() { return (Component *)new PlusOne(); });
    registry.add(&PrintMeta, []() { return (Component *)new PrintInteger(); });

    MicroFlo::NodeId plusOneId = 0;
    MicroFlo::NodeId printId = 0;
    network.addNode("example/PlusOne", &plusOneId);
    network.addNode("example/PrintInteger", &printId);
    network.connect(plusOneId, 0, printId, 0);

    network.start();
    network.sendMessageTo(plusOneId, 0, Packet::makeInt(13));
    network.runTick();
    network.runTick(); // the sent packet is delivered on the next tick
    return 0;
}

#endif
