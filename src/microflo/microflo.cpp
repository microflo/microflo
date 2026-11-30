/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2013 Jon Nordby <jononor@gmail.com>
 * MicroFlo may be freely distributed under the MIT license
 */

#ifndef MICROFLO_CPP
#define MICROFLO_CPP

#include "microflo.h"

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

void Component::connect(MicroFlo::PortId outPort, Component *target, MicroFlo::PortId targetPort) {
    connections[outPort].target = target;
    connections[outPort].targetPort = targetPort;
}

void Component::disconnect(MicroFlo::PortId outPort, Component *target, MicroFlo::PortId targetPort) {
    connections[outPort].target = NULL;
    connections[outPort].targetPort = -2;
    connections[outPort].subscribed = false;
}

void Component::setNetwork(Network *net, int n, IO *i) {
    network = net;
    nodeId = n;
    io = i;
    for(int i=0; i<nPorts; i++) {
        connections[i].target = 0;
        connections[i].targetPort = -1;
        connections[i].subscribed = false;
    }
}

Network::Network(IO *io, MessageQueue *m)
    : lastAddedNodeIndex(Network::firstNodeId)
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
        Component *sender = 0;
        MicroFlo::PortId senderPort = resolveMessageTarget(msg, &sender);

        // send notification first, so we can listen also to ports for which there is no connections. For testing/MQTT etc
        const bool sendNotification = sender ? sender->connections[senderPort].subscribed : false;
        if (sendNotification && notificationHandler) {
            notificationHandler->packetSent(msg, sender, senderPort);
        }

        if (!msg.targetReferred) {
            continue; // could not resolve target, no-one connected on this port
        }
        Component *target = nodes[msg.node];
        if (!target) {
            continue; // node was removed after the message was queued
        }

        target->process(msg.pkg, msg.port);
    }
}

MicroFlo::PortId
Network::resolveMessageTarget(Message &msg, Component **out_sender)
{
    MicroFlo::PortId senderPort = -1;
    if (!msg.targetReferred) {
        *out_sender = nodes[msg.node];
        senderPort = msg.port;
        Connection &conn = (*out_sender)->connections[msg.port];
        if (conn.target) {
            msg.node = conn.target->id();
            msg.port = conn.targetPort;
            msg.targetReferred = true;
        }
    }
    return senderPort;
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
    src->connect(srcPort, target, targetPort);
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
    src->disconnect(srcPort, target, targetPort);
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

MicroFlo::Error Network::removeNode(MicroFlo::NodeId nodeId) {
    MICROFLO_RETURN_VAL_IF_FAIL(nodeId <= lastAddedNodeIndex, MicroFlo::ErrorInvalidNode);
    Component *node = nodes[nodeId];
    MICROFLO_RETURN_VAL_IF_FAIL(node, MicroFlo::ErrorInvalidNode);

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
    MICROFLO_RETURN_VAL_IF_FAIL(portId >= 0 && portId < c->nPorts,
                            MicroFlo::ErrorInvalidPort);

    c->connections[portId].subscribed = enable;
    return MicroFlo::ErrorOk;
}

void FixedMessageQueue::newTick()
{
    // Messages may be emitted during delivery, so copy the range we intend to deliver
    previous = current;
}

void FixedMessageQueue::clear()
{
    previous = MessageRange();
    current = MessageRange();
}

bool FixedMessageQueue::push(const Message &msg)
{
    if (current.write >= maxMessages-1) {
        current.write = 0;
    }
    const MessageId msgIndex = current.write++;
    // FIXME: prevent overwriting
    messages[msgIndex] = msg;
    return true;
}

bool FixedMessageQueue::pop(Message &msg)
{
    if (previous.read == previous.write) {
        // no more messages
        current.read = previous.write;
        return false;
    }
    if (previous.read >= maxMessages-1) {
        previous.read = 0;
    }
    const MessageId msgIndex = previous.read++;
    msg = messages[msgIndex];
    return true;
}

#endif // MICROFLO_CPP
