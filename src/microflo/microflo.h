/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2013-2018 Jon Nordby <jononor@gmail.com>
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 * MicroFlo may be freely distributed under the MIT license
 */

#ifndef MICROFLO_H
#define MICROFLO_H

#include <stdint.h>
#include <stddef.h>
#include "debug.h"
#include "packet.hpp"
#include "graph.hpp"

class ComponentRegistry;

namespace MicroFlo {
struct ComponentMeta; // full definition in component.hpp
}

namespace MicroFlo {
    // NodeId/PortId/PinId typedefs and node/edge limits come from graph.hpp

    // API-level error codes. Error envelopes traveling as packets use the
    // shared ErrorCode:: constants (see packet.hpp).
    enum Error : int8_t {
        ErrorOk = 0,
        ErrorInvalidNode,
        ErrorUnknownComponent,
        ErrorInvalidArgument,
        ErrorLimitExceeded,
        ErrorInvalidPort,
        ErrorBadPacket,
        ErrorGraphLoadFailed,
    };
}

// Network limits (doc/modernization.md §6.2, volvelle components.md §1).
// MICROFLO_MAX_NODES and MICROFLO_MAX_EDGES live in graph.hpp.
#ifdef MICROFLO_MESSAGE_LIMIT
const int MICROFLO_MAX_MESSAGES = MICROFLO_MESSAGE_LIMIT;
#else
const int MICROFLO_MAX_MESSAGES = 128;
#endif

#ifdef MICROFLO_DISABLE_DEBUG
#else
#define MICROFLO_ENABLE_DEBUG
#endif

#ifdef MICROFLO_ENABLE_DEBUG

#define MICROFLO_DEBUG(handler, level, code) \
do { \
    microflo_debug(handler, level, code); \
} while(0)

#define MICROFLO_ASSERT(assertion, handler, level, code) \
do { \
    if (!(assertion)) { \
        microflo_debug(handler, level, code); \
        return; \
    } \
} while(0)

#else
#define MICROFLO_DEBUG(handler, level, code) \

#define MICROFLO_ASSERT(assertion, handler, level, code) \

#endif

#define MICROFLO_RETURN_VAL_IF_FAIL(assertion, retval) \
do { \
    if (!(assertion)) { \
        return retval; \
    } \
} while(0)

// Network

class Component;

struct Message {
    Packet pkg;
    MicroFlo::NodeId node;
    MicroFlo::PortId port;
    bool targetReferred; // case for IIPs and messages sent on external ports
};

class NetworkNotificationHandler;
class IO;
class MessageQueue;

class DebugHandler {
public:
    virtual void emitDebug(DebugLevel level, DebugId id) = 0;
};


class Network  {
    // For emitting debug on notificationHandler
    friend class Component;
    friend class DummyComponent;

public:
    static const MicroFlo::NodeId firstNodeId = 1; // 0=reserved: no-parent-node
    enum State {
        Invalid = -1,
        Reset,
        Stopped,
        Running
    };
public:
    Network(IO *io, MessageQueue *m, ComponentRegistry *registry);

    State currentState() { return state; }
    MicroFlo::Error start();
    MicroFlo::Error stop();

    MicroFlo::Error clearNodes();
    // Programmatic node creation (the embedding API): caller owns the instance
    MicroFlo::Error addNode(Component *node, MicroFlo::NodeId *out_id);
    // Node creation through the component registry (graph loading):
    // instantiates by case-sensitive string component id
    MicroFlo::Error addNode(const char *componentName, MicroFlo::NodeId *out_id);
    MicroFlo::Error removeNode(MicroFlo::NodeId nodeId);

    const ComponentRegistry *registry() const { return registry_; }

    // Connect an outport of one node, to the inport of another node
    MicroFlo::Error connect(Component *src, MicroFlo::PortId srcPort,
                 Component *target, MicroFlo::PortId targetPort);
    MicroFlo::Error connect(MicroFlo::NodeId srcId, MicroFlo::PortId srcPort,
                 MicroFlo::NodeId targetId, MicroFlo::PortId targetPort);
    // Disconnect
    MicroFlo::Error disconnect(Component *src, MicroFlo::PortId srcPort,
                 Component *target, MicroFlo::PortId targetPort);
    MicroFlo::Error disconnect(MicroFlo::NodeId srcId, MicroFlo::PortId srcPort,
                 MicroFlo::NodeId targetId, MicroFlo::PortId targetPort);

    MicroFlo::Error sendMessageFrom(Component *sender, MicroFlo::PortId senderPort, const Packet &pkg);
    MicroFlo::Error sendMessageTo(MicroFlo::NodeId targetId, MicroFlo::PortId targetPort, const Packet &pkg);

    MicroFlo::Error subscribeToPort(MicroFlo::NodeId nodeId, MicroFlo::PortId portId, bool enable);

    // Exported graph ports (built by the graph loader, also usable
    // programmatically). Names are case-sensitive.
    MicroFlo::Error addExport(const char *name, MicroFlo::NodeId nodeId, MicroFlo::PortId port, bool isOutport);
    const ExportTable &exports() const;

    // Port lookup against a node's component metadata. Inport indexes are
    // global (0..inPortCount-1); outport indexes are 0-based among outports,
    // as used by connect()/send(). Return -1 when node, component metadata
    // or port name is unknown.
    MicroFlo::PortId inPortIndex(MicroFlo::NodeId nodeId, const char *portName) const;
    MicroFlo::PortId outPortIndex(MicroFlo::NodeId nodeId, const char *portName) const;
    bool isLatchInport(MicroFlo::NodeId nodeId, MicroFlo::PortId port) const;

    MicroFlo::Error setIoValue(const uint8_t *buf, uint8_t len);

    // Optional per-delivery tracing (settable by embedders; nullptr disables).
    // Called once per edge delivery with source, target and the packet.
    static void (*deliveryTrace)(const Component *src, MicroFlo::PortId srcPort,
                                 const Component *tgt, MicroFlo::PortId tgtPort,
                                 const Packet &pkg);

    void setNotificationHandler(NetworkNotificationHandler *handler);

    void runTick();
    bool idle();

private:
    void distributePacket(const Packet &packet, MicroFlo::PortId port);
    void processMessages();

private:
    Component *nodes[MICROFLO_MAX_NODES];
    MicroFlo::NodeId lastAddedNodeIndex;

    ComponentRegistry *registry_;
    EdgeTable edges_;
    ExportTable exports_;
    MessageQueue *messageQueue;
    NetworkNotificationHandler *notificationHandler;
    IO *io;

    State state;
};

class NetworkNotificationHandler : public DebugHandler {
public:
    virtual void packetSent(const Message &m, const Component *sender, MicroFlo::PortId senderPort) = 0;
};

#ifdef MICROFLO_ENABLE_DEBUG
static void microflo_debug(DebugHandler *handler, DebugLevel level, DebugId code) {
    if (handler) {
        handler->emitDebug(level, code);
    }
}
#endif

// Interface for the global message queue
// allowing custom storage
class MessageQueue {
public:
    virtual void newTick() = 0; // indicates that we're now in a new tick
    virtual bool push(const Message &msg) = 0; // true on success. false on capacity exceeded
    virtual bool pop(Message &msg) = 0; // return true on success. false on no more messages *in current tick*
    virtual void clear() = 0; // should clear all
    virtual bool empty() = 0; // true when both tick queues hold no messages
};

// Simple statically allocated, fixed size queue
// Configure size using MICROFLO_MAX_MESSAGES
class FixedMessageQueue : public MessageQueue {
    typedef uint16_t MessageId;

    struct MessageRange {
        MessageRange()
            : read(0)
            , write(0)

        {
        }
        MessageId read;
        MessageId write;
    };

public:
    FixedMessageQueue()
        : delivering(0)
    {
        maxMessages = MICROFLO_MAX_MESSAGES;
    }

    virtual void newTick();
    virtual bool push(const Message &msg);
    virtual bool pop(Message &msg);
    virtual void clear();
    virtual bool empty();
private:
    MessageId maxMessages;
    // Double-buffered per tick: one queue delivers this tick's messages,
    // the other accepts what components emit during the tick. newTick()
    // swaps them, so a write index can never wrap over still-undelivered
    // messages (each side only holds one tick's traffic).
    Message messages[2][MICROFLO_MAX_MESSAGES];
    MessageRange ranges[2];
    uint8_t delivering;
};


// IO interface for components
// Used to move the sideeffects of I/O components out of the component,
// to allow different target implementations, and to let tests inject mocks

typedef void (*IOInterruptFunction)(void *user);

class IO {
    friend class Network; // for setting up debug
protected:
    DebugHandler *debug;
public:
    IO() : debug(0) {}
    virtual ~IO() {}

    // Testing
    virtual void setIoValue(const uint8_t *, uint8_t ) {
        MICROFLO_DEBUG(debug, DebugLevelError, DebugIoOperationNotImplemented);
    }

    // Serial
    virtual void SerialBegin(uint8_t serialDevice, int baudrate) = 0;
    virtual long SerialDataAvailable(uint8_t serialDevice) = 0;
    virtual unsigned char SerialRead(uint8_t serialDevice) = 0;
    virtual void SerialWrite(uint8_t serialDevice, unsigned char b) = 0;

    // Pin config
    enum PinMode {
        InputPin,
        OutputPin
    };
    enum PullupMode {
        PullNone,
        PullUp
    };
    virtual void PinSetMode(MicroFlo::PinId pin, PinMode mode) = 0;
    virtual void PinSetPullup(MicroFlo::PinId pin, PullupMode mode) = 0;

    // Digital
    virtual void DigitalWrite(MicroFlo::PinId pin, bool val) = 0;
    virtual bool DigitalRead(MicroFlo::PinId pin) = 0;

    // Analog
    // Values should be [0..1023], for now
    virtual long AnalogRead(MicroFlo::PinId pin) = 0;

    // Pwm
    // [0..100]
    virtual void PwmWrite(MicroFlo::PinId pin, long dutyPercent) = 0;

    // Timer
    virtual long TimerCurrentMs() = 0;
    virtual long TimerCurrentMicros() { return TimerCurrentMs()*1000; }

    // Interrupts
    struct Interrupt {
        enum Mode {
            OnLow,
            OnHigh,
            OnChange,
            OnRisingEdge,
            OnFallingEdge
        };
    };

    // XXX: user responsible for mapping pin number to interrupt number
    virtual void AttachExternalInterrupt(uint8_t interrupt, IO::Interrupt::Mode mode,
                                         IOInterruptFunction func, void *user) = 0;
};

// Component
class Component {
    friend class Network;
    friend class DummyComponent;
public:
    // @outPorts: number of outports the component exposes. Edge
    // connections themselves live in the network's global edge table.
    Component(int outPorts) : nPorts(outPorts) {
        for (int p = 0; p < MICROFLO_MAX_PORTS_PER_COMPONENT; p++) {
            subscribed_[p] = false;
        }
    }
    virtual ~Component() {}
    virtual void process(Packet in, MicroFlo::PortId port) = 0;

    // The component's metadata table; null for components not declared
    // through the metadata system (plain programmatic components).
    virtual const MicroFlo::ComponentMeta *meta() const { return 0; }

    MicroFlo::NodeId id() const { return nodeId; }
    int outPorts() const { return nPorts; }

    // Outport subscription state (telemetry/listening), independent of
    // whether the outport has connected edges
    void setSubscribed(MicroFlo::PortId port, bool enable) {
        if (port >= 0 && port < MICROFLO_MAX_PORTS_PER_COMPONENT) {
            subscribed_[port] = enable;
        }
    }
    bool isSubscribed(MicroFlo::PortId port) const {
        return port >= 0 && port < MICROFLO_MAX_PORTS_PER_COMPONENT && subscribed_[port];
    }

protected:
    IO *io;
    Network *network;
protected:
    void send(Packet out, MicroFlo::PortId port=0); // send packet out
private:
    void setNetwork(Network *net, int n, IO *io);
private:
    MicroFlo::PortId nPorts;
    bool subscribed_[MICROFLO_MAX_PORTS_PER_COMPONENT];

    MicroFlo::NodeId nodeId; // identifier in the network
};

class DummyComponent : public Component {
public:
    DummyComponent() : Component(0) {}
    virtual void process(Packet in, MicroFlo::PortId port) {
        MICROFLO_DEBUG(network->notificationHandler, DebugLevelError, DebugInvalidComponentUsed);
    }
};

// Convenience class for components which have exactly one output port.
class SingleOutputComponent : public Component {
public:
    SingleOutputComponent() : Component(1) {}
};

#endif // MICROFLO_H
