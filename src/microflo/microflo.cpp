/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2013-2018 Jon Nordby <jononor@gmail.com>
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 * MicroFlo may be freely distributed under the MIT license
 */

#ifndef MICROFLO_CPP
#define MICROFLO_CPP

#include "microflo.h"
#include "component.hpp"

#ifdef HOST_BUILD
#include <cstring>
#else
#include "string.h"
#endif

#define MICROFLO_VALID_NODEID(id) \
   (id >= Network::firstNodeId && id <= lastAddedNodeIndex)

void Component::send(Packet out, MicroFlo::PortId port) {
    MICROFLO_ASSERT(port < nPorts,
                    network->notificationHandler, DebugLevelError, DebugComponentSendInvalidPort);

    network->sendMessageFrom(this, port, out);
}

void Component::setNetwork(Network *net, int n, IO *i) {
    network = net;
    nodeId = n;
    io = i;
    for (int p = 0; p < MICROFLO_MAX_PORTS_PER_COMPONENT; p++) {
        subscribed_[p] = false;
    }
}

void (*Network::deliveryTrace)(const Component *, MicroFlo::PortId, const Component *, MicroFlo::PortId, const Packet &) = 0;

Network::Network(IO *io, MessageQueue *m, ComponentRegistry *registry)
    : lastAddedNodeIndex(Network::firstNodeId)
    , registry_(registry)
    , messageQueue(m)
    , notificationHandler(0)
    , io(io)
    , state(Reset)
{
    for (int i=0; i<MICROFLO_MAX_NODES; i++) {
        nodes[i] = 0;
    }
}

void Network::setNotificationHandler(NetworkNotificationHandler *handler) {
    notificationHandler = handler;
    io->debug = handler;
}

void Network::processMessages() {
    Message msg;
    messageQueue->newTick();

    while (messageQueue->pop(msg)) {
        if (msg.targetReferred) {
            // IIP / explicit targeting: deliver straight to the node+port
            Component *target = nodes[msg.node];
            if (!target) {
                continue; // node was removed after the message was queued
            }
            target->process(msg.pkg, msg.port);
            continue;
        }

        // Sender-referred: resolve through the edge table
        Component *sender = nodes[msg.node];
        if (!sender) {
            continue; // sender was removed after the message was queued
        }
        if (msg.port < 0 || msg.port >= sender->outPorts()) {
            MICROFLO_DEBUG(notificationHandler, DebugLevelError, DebugComponentSendInvalidPort);
            continue;
        }

        // Notify once per send when the outport is subscribed
        if (sender->isSubscribed(msg.port) && notificationHandler) {
            notificationHandler->packetSent(msg, sender, msg.port);
        }

        // Deliver to every edge from this outport
        for (int i = edges_.findFrom(msg.node, msg.port); i >= 0;
             i = edges_.findFrom(msg.node, msg.port, i + 1)) {
            const MicroFlo::Connection &c = edges_.at(i);
            Component *target = nodes[c.target];
            if (target) {
                if (deliveryTrace) {
                    deliveryTrace(sender, msg.port, target, c.targetPort, msg.pkg);
                }
                target->process(msg.pkg, c.targetPort);
            }
        }
    }
}

/* Note: must be interrupt-safe */
MicroFlo::Error Network::sendMessageFrom(Component *sender, MicroFlo::PortId senderPort, const Packet &pkg) {
    MICROFLO_RETURN_VAL_IF_FAIL(sender, MicroFlo::ErrorInvalidNode);

    Message msg;
    msg.pkg = pkg;
    msg.targetReferred = false;
    msg.node = sender->id();
    msg.port = senderPort;
    messageQueue->push(msg);

    return MicroFlo::ErrorOk;
}

MicroFlo::Error Network::sendMessageTo(MicroFlo::NodeId targetId, MicroFlo::PortId targetPort, const Packet &pkg) {
    MICROFLO_RETURN_VAL_IF_FAIL(MICROFLO_VALID_NODEID(targetId), MicroFlo::ErrorInvalidNode);
    MICROFLO_RETURN_VAL_IF_FAIL(pkg.isData(), MicroFlo::ErrorBadPacket);

    Message msg;
    msg.pkg = pkg;
    msg.targetReferred = true;
    msg.node = targetId;
    msg.port = targetPort;
    messageQueue->push(msg);

    return MicroFlo::ErrorOk;
}

void Network::distributePacket(const Packet &packet, MicroFlo::PortId port) {

    for (MicroFlo::NodeId i=0; i<MICROFLO_MAX_NODES; i++) {
        if (nodes[i]) {
            nodes[i]->process(packet, port);
        }
    }
}

bool Network::idle()
{
    return messageQueue->empty();
}

void Network::runTick() {
    if (state != Running) {
        return;
    }

    // TODO: consider the balance between scheduling and messaging (bounded-buffer problem)

    // Deliver messages
    processMessages();

    // Schedule
    distributePacket(Packet::tick(), -1);
}

MicroFlo::Error Network::connect(MicroFlo::NodeId srcId, MicroFlo::PortId srcPort,
                      MicroFlo::NodeId targetId,MicroFlo::PortId targetPort) {
    MICROFLO_RETURN_VAL_IF_FAIL(MICROFLO_VALID_NODEID(srcId) && MICROFLO_VALID_NODEID(targetId),
                                MicroFlo::ErrorInvalidNode);

    return connect(nodes[srcId], srcPort, nodes[targetId], targetPort);
}

MicroFlo::Error Network::connect(Component *src, MicroFlo::PortId srcPort,
                      Component *target, MicroFlo::PortId targetPort) {
    MICROFLO_RETURN_VAL_IF_FAIL(src && target, MicroFlo::ErrorInvalidNode);
    MICROFLO_RETURN_VAL_IF_FAIL(srcPort >= 0 && srcPort < src->outPorts(), MicroFlo::ErrorInvalidPort);

    if (edges_.add(src->id(), srcPort, target->id(), targetPort) < 0) {
        return MicroFlo::ErrorLimitExceeded;
    }
    return MicroFlo::ErrorOk;
}

MicroFlo::Error Network::disconnect(MicroFlo::NodeId srcId, MicroFlo::PortId srcPort,
                      MicroFlo::NodeId targetId,MicroFlo::PortId targetPort) {
    MICROFLO_RETURN_VAL_IF_FAIL(MICROFLO_VALID_NODEID(srcId) && MICROFLO_VALID_NODEID(targetId),
                            MicroFlo::ErrorInvalidNode);

    return disconnect(nodes[srcId], srcPort, nodes[targetId], targetPort);
}

MicroFlo::Error Network::disconnect(Component *src, MicroFlo::PortId srcPort,
                      Component *target, MicroFlo::PortId targetPort) {
    MICROFLO_RETURN_VAL_IF_FAIL(src && target, MicroFlo::ErrorInvalidNode);

    // Remove every edge matching the full src/port/target/port tuple
    int i = 0;
    while (i < edges_.count()) {
        const MicroFlo::Connection &c = edges_.at(i);
        if (c.source == src->id() && c.sourcePort == srcPort
                && c.target == target->id() && c.targetPort == targetPort) {
            edges_.removeAt(i);
        } else {
            i++;
        }
    }
    return MicroFlo::ErrorOk;
}

MicroFlo::Error Network::addNode(Component *node, MicroFlo::NodeId *out_id) {
    MICROFLO_RETURN_VAL_IF_FAIL(node, MicroFlo::ErrorInvalidArgument);
    MICROFLO_RETURN_VAL_IF_FAIL(lastAddedNodeIndex < MICROFLO_MAX_NODES, MicroFlo::ErrorLimitExceeded);

    const int nodeId = lastAddedNodeIndex;
    nodes[nodeId] = node;
    node->setNetwork(this, nodeId, this->io);

    lastAddedNodeIndex++;
    if (out_id) {
        *out_id = nodeId;
    }
    return MicroFlo::ErrorOk;
}

MicroFlo::Error Network::addNode(const char *componentName, MicroFlo::NodeId *out_id) {
    MICROFLO_RETURN_VAL_IF_FAIL(registry_, MicroFlo::ErrorUnknownComponent);
    const MicroFlo::ComponentMeta *meta = registry_->find(componentName);
    MICROFLO_RETURN_VAL_IF_FAIL(meta, MicroFlo::ErrorUnknownComponent);
    // Subgraph components are expanded by the graph loader (graphs as
    // components); they have no runtime instance to add directly
    MICROFLO_RETURN_VAL_IF_FAIL(!registry_->findSubgraph(componentName), MicroFlo::ErrorInvalidArgument);
    ComponentFactory factory = 0;
    for (int i = 0; i < registry_->count(); i++) {
        if (registry_->at(i) == meta) {
            factory = registry_->factoryAt(i);
            break;
        }
    }
    MICROFLO_RETURN_VAL_IF_FAIL(factory, MicroFlo::ErrorUnknownComponent);
    Component *node = factory();
    MICROFLO_RETURN_VAL_IF_FAIL(node, MicroFlo::ErrorUnknownComponent);
    const MicroFlo::Error err = addNode(node, out_id);
    if (err != MicroFlo::ErrorOk) {
        delete node;
    }
    return err;
}

MicroFlo::Error Network::removeNode(MicroFlo::NodeId nodeId) {
    MICROFLO_RETURN_VAL_IF_FAIL(nodeId <= lastAddedNodeIndex, MicroFlo::ErrorInvalidNode);
    Component *node = nodes[nodeId];
    MICROFLO_RETURN_VAL_IF_FAIL(node, MicroFlo::ErrorInvalidNode);

    edges_.removeForNode(nodeId);
    delete node;
    nodes[nodeId] = 0;

    return MicroFlo::ErrorOk;
}

MicroFlo::Error Network::clearNodes() {

    for (int i=0; i<MICROFLO_MAX_NODES; i++) {
        if (nodes[i]) {
            delete nodes[i];
            nodes[i] = 0;
        }
    }
    lastAddedNodeIndex = Network::firstNodeId;
    edges_.reset();
    exports_.reset();
    messageQueue->clear();
    return MicroFlo::ErrorOk;
}

MicroFlo::Error Network::start() {
    state = Running;
    return MicroFlo::ErrorOk;
}

MicroFlo::Error Network::stop() {
    state = Stopped;
    return MicroFlo::ErrorOk;
}

MicroFlo::Error Network::setIoValue(const uint8_t *args, uint8_t len) {
    io->setIoValue(args, len);
    return MicroFlo::ErrorOk;
}

MicroFlo::Error Network::subscribeToPort(MicroFlo::NodeId nodeId, MicroFlo::PortId portId, bool enable) {
    MICROFLO_RETURN_VAL_IF_FAIL(MICROFLO_VALID_NODEID(nodeId),
                                MicroFlo::ErrorInvalidNode);
    Component *c = nodes[nodeId];
    MICROFLO_RETURN_VAL_IF_FAIL(c,
                            MicroFlo::ErrorInvalidNode);
    MICROFLO_RETURN_VAL_IF_FAIL(portId >= 0 && portId < c->outPorts(),
                            MicroFlo::ErrorInvalidPort);

    c->setSubscribed(portId, enable);
    return MicroFlo::ErrorOk;
}

const ExportTable &Network::exports() const {
    return exports_;
}

MicroFlo::PortId Network::inPortIndex(MicroFlo::NodeId nodeId, const char *portName) const {
    MICROFLO_RETURN_VAL_IF_FAIL(MICROFLO_VALID_NODEID(nodeId), -1);
    const Component *c = nodes[nodeId];
    MICROFLO_RETURN_VAL_IF_FAIL(c, -1);
    const MicroFlo::ComponentMeta *m = c->meta();
    MICROFLO_RETURN_VAL_IF_FAIL(m, -1);
    for (int i = 0; i < m->inPortCount; i++) {
        if (MicroFlo::componentIdEquals(m->ports[i].name, portName)) {
            return (MicroFlo::PortId)i;
        }
    }
    return -1;
}

MicroFlo::PortId Network::outPortIndex(MicroFlo::NodeId nodeId, const char *portName) const {
    MICROFLO_RETURN_VAL_IF_FAIL(MICROFLO_VALID_NODEID(nodeId), -1);
    const Component *c = nodes[nodeId];
    MICROFLO_RETURN_VAL_IF_FAIL(c, -1);
    const MicroFlo::ComponentMeta *m = c->meta();
    MICROFLO_RETURN_VAL_IF_FAIL(m, -1);
    for (int i = 0; i < m->outPortCount; i++) {
        if (MicroFlo::componentIdEquals(m->ports[m->inPortCount + i].name, portName)) {
            return (MicroFlo::PortId)i;
        }
    }
    return -1;
}

bool Network::isLatchInport(MicroFlo::NodeId nodeId, MicroFlo::PortId port) const {
    MICROFLO_RETURN_VAL_IF_FAIL(MICROFLO_VALID_NODEID(nodeId), false);
    const Component *c = nodes[nodeId];
    MICROFLO_RETURN_VAL_IF_FAIL(c, false);
    const MicroFlo::ComponentMeta *m = c->meta();
    MICROFLO_RETURN_VAL_IF_FAIL(m, false);
    return port >= 0 && port < m->inPortCount
        && m->ports[port].disposition == MicroFlo::PortDisposition::Latch;
}

int ExportTable::add(const char *name, MicroFlo::NodeId node, MicroFlo::PortId port, bool isOutport)
{
    if (!name || find(name) >= 0 || count_ >= MICROFLO_MAX_EXPORTS) {
        return -1;
    }
    GraphExport &e = exports_[count_];
    memset(e.name, 0, sizeof(e.name));
    strncpy(e.name, name, MICROFLO_MAX_EXPORT_NAME - 1);
    e.node = node;
    e.port = port;
    e.isOutport = isOutport;
    return count_++;
}

int ExportTable::find(const char *name) const
{
    if (!name) {
        return -1;
    }
    for (int i = 0; i < count_; i++) {
        if (strncmp(exports_[i].name, name, MICROFLO_MAX_EXPORT_NAME) == 0) {
            return i;
        }
    }
    return -1;
}

MicroFlo::Error Network::addExport(const char *name, MicroFlo::NodeId nodeId, MicroFlo::PortId port, bool isOutport) {
    MICROFLO_RETURN_VAL_IF_FAIL(MICROFLO_VALID_NODEID(nodeId), MicroFlo::ErrorInvalidNode);
    if (exports_.add(name, nodeId, port, isOutport) < 0) {
        return MicroFlo::ErrorLimitExceeded;
    }
    return MicroFlo::ErrorOk;
}

void FixedMessageQueue::newTick()
{
    // Swap: the queue that accepted last tick's emissions now delivers (its
    // read restarts at the first message of the tick), and the drained
    // delivery queue is reset for the new tick's emissions.
    delivering = 1 - delivering;
    ranges[delivering].read = 0;
    ranges[1 - delivering].read = 0;
    ranges[1 - delivering].write = 0;
}

bool FixedMessageQueue::empty()
{
    const MessageRange &front = ranges[delivering];
    const MessageRange &back = ranges[1 - delivering];
    return front.read == front.write && back.read == back.write;
}

void FixedMessageQueue::clear()
{
    ranges[0] = MessageRange();
    ranges[1] = MessageRange();
    delivering = 0;
}

bool FixedMessageQueue::push(const Message &msg)
{
    const uint8_t accepting = 1 - delivering;
    if (ranges[accepting].write >= maxMessages) {
        return false; // this tick's burst exceeds the queue: dropped
    }
    const MessageId msgIndex = ranges[accepting].write++;
    messages[accepting][msgIndex] = msg;
    return true;
}

bool FixedMessageQueue::pop(Message &msg)
{
    MessageRange &r = ranges[delivering];
    if (r.read == r.write) {
        // no more messages
        return false;
    }
    const MessageId msgIndex = r.read++;
    msg = messages[delivering][msgIndex];
    return true;
}

#endif // MICROFLO_CPP
