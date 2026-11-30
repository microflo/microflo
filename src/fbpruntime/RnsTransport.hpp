/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 * MicroFlo may be freely distributed under the MIT license
 *
 * Reticulum transport for the FBP 2.0 runtime (doc/modernization.md §7.2):
 * announces under the fbp.runtime aspect with the protocol version and
 * connection coordinates as flat positional MsgPack, serves link
 * establishment with the 0x02 handshake, and carries protocol frames as
 * link packets. One Reticulum instance per firmware, shared with
 * application-level rns/* components (the volvelle firmware wires both).
 */

#ifndef MICROFLO_FBP_RNS_TRANSPORT_H
#define MICROFLO_FBP_RNS_TRANSPORT_H

#include "Runtime.hpp"

#include <microReticulum.h>

namespace MicroFlo {
namespace Runtime {

class RnsTransport : public FbpTransport {
public:
    // @appName/@aspect form the fbp.runtime destination aspect
    RnsTransport(FbpRuntime &runtime, const char *nodeName,
                 const char *appName = "fbp", const char *aspect = "runtime")
        : runtime_(runtime)
        , transport_(0)
    {
        (void)appName;
        (void)aspect;
        runtime_.setNodeName(nodeName);
        identity_ = RNS::Identity();
        destination_ = RNS::Destination(
            identity_,
            RNS::Type::Destination::IN,
            RNS::Type::Destination::SINGLE,
            "fbp", "runtime");
        destination_.set_link_established_callback(onLinkEstablishedEntry);

        // §3: app_data = msgpack([protocol_version, destination_hash_raw16,
        // node_name]) — receivers reject any other length
        uint8_t buf[128];
        MsgPack::Writer w(buf, sizeof(buf));
        w.putArrayHeader(3);
        w.putInt(PROTOCOL_VERSION);
        w.putBin(destination_.hash().data(), destination_.hash().size());
        w.putStr(nodeName, strlen(nodeName));
        appData_ = RNS::Bytes(buf, w.size());
    }

    // Brings the transport up: attach the Reticulum instance and announce
    void begin(RNS::Reticulum &reticulum) {
        transport_ = &reticulum;
        destination_.announce(appData_);
    }

    // Periodic announce (jittered interval policy is the caller's)
    void announce() {
        destination_.announce(appData_);
    }

    // FbpTransport: send a protocol frame over an established link
    virtual void sendFrame(uintptr_t peer, const uint8_t *data, size_t len) {
        const RNS::Link link = findLink(peer);
        if (!link) {
            return;
        }
        RNS::Bytes payload(data, len);
        RNS::Packet(link, payload).send();
    }

    // FbpTransport: baselines travel as Reticulum Resources (§5)
    virtual void sendResource(uintptr_t peer, const char *hash, const uint8_t *data, size_t len) {
        const RNS::Link link = findLink(peer);
        if (!link) {
            return;
        }
        const RNS::Bytes payload(data, len);
        RNS::Resource resource(payload, link);
        resource.set_name(hash);
        resource.send();
    }

    // Link plumbing: the destination callbacks deliver here
    void handleLinkEstablished(RNS::Link &link) {
        links_[linkCount_ % MICROFLO_MAX_PEERS] = link;
        linkCount_++;

        MicroFlo::Runtime::PeerIdentity identity;
        const RNS::Identity remote = link.get_remote_identity();
        if (remote) {
            const RNS::Bytes hash = remote.hash();
            const size_t n = hash.size() < sizeof(identity.hash) ? hash.size() : sizeof(identity.hash);
            memcpy(identity.hash, hash.data(), n);
        }
        link.set_packet_callback(onPacketEntry);
        link.set_link_closed_callback(onLinkClosedEntry);
        runtime_.onLinkEstablished((uintptr_t)(RNS::uint16_t)link.getLink().get(), identity);
    }

    void handlePacket(const RNS::Bytes &message, const RNS::Packet &) {
        runtime_.onFrame(currentPeer_, message.data(), message.size());
    }

    void handleLinkClosed(RNS::Link &link) {
        runtime_.onLinkDropped((uintptr_t)(RNS::uint16_t)link.getLink().get());
    }

private:
    static void onLinkEstablishedEntry(RNS::Link &link) {
        if (instance_) {
            instance_->handleLinkEstablished(link);
        }
    }
    static void onPacketEntry(const RNS::Bytes &message, const RNS::Packet &packet) {
        if (instance_) {
            instance_->handlePacket(message, packet);
        }
    }
    static void onLinkClosedEntry(RNS::Link &link) {
        if (instance_) {
            instance_->handleLinkClosed(link);
        }
    }

    RNS::Link findLink(uintptr_t peer) {
        for (int i = 0; i < MICROFLO_MAX_PEERS; i++) {
            if (links_[i] && (uintptr_t)(RNS::uint16_t)links_[i].getLink().get() == peer) {
                return links_[i];
            }
        }
        return RNS::Link({RNS::Type::NONE});
    }

    FbpRuntime &runtime_;
    RNS::Reticulum *transport_;
    RNS::Identity identity_;
    RNS::Destination destination_;
    RNS::Bytes appData_;
    RNS::Link links_[MICROFLO_MAX_PEERS];
    int linkCount_ = 0;
    uintptr_t currentPeer_ = 0;

    static RnsTransport *instance_;
};

} // namespace Runtime
} // namespace MicroFlo

#endif // MICROFLO_FBP_RNS_TRANSPORT_H
