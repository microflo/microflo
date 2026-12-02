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
#include <map>
#include <string>
#include <vector>

namespace MicroFlo {
namespace Runtime {

class RnsTransport : public FbpTransport {
public:
    // @appName/@aspect form the fbp.runtime destination aspect
    RnsTransport(FbpRuntime &runtime, const char *nodeName,
                 const char *appName = "fbp", const char *aspect = "runtime")
        : runtime_(runtime)
        , transport_(0)
        , destination_({RNS::Type::NONE})
        , linkCount_(0)
    {
        (void)appName;
        (void)aspect;
        runtime_.setNodeName(nodeName);
        strncpy(nodeName_, nodeName, sizeof(nodeName_) - 1);
        nodeName_[sizeof(nodeName_) - 1] = '\0';
    }

    // Creates the serving destination and announces. Call after the
    // Reticulum instance is started: destinations registered before
    // Reticulum::start() never join Transport's local-destination table,
    // so inbound link requests would find no target.
    void setup() {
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
        w.putStr(nodeName_, strlen(nodeName_));
        appData_ = RNS::Bytes(buf, w.size());
        instance_ = this;
    }

    // (Re)announce under the fbp.runtime aspect. Call once after
    // Reticulum::start(), then periodically per the caller's policy.
    void announce() {
        destination_.announce(appData_);
    }

    // The served destination hash (hex), for logs and client wiring
    std::string destinationHash() const {
        return destination_.hash().toHex();
    }

    // FbpTransport: send a protocol frame over an established link
    virtual void sendFrame(uintptr_t peer, const uint8_t *data, size_t len) {
        const RNS::Link link = findLink(peer);
        if (!link) {
            return;
        }
        // Frames can exceed the RNS packet MTU (registry manifests do);
        // chunk into MTU-sized link packets with a small reassembly header:
        // msgpack [chunk_index, chunk_count, bytes]
        const size_t chunkPayload = 420; // leaves room for link crypto overhead
        const size_t chunks = (len + chunkPayload - 1) / chunkPayload;
        if (chunks <= 1) {
            RNS::Bytes payload(data, len);
            RNS::Packet(link, payload).send();
            return;
        }
        for (size_t i = 0; i < chunks; i++) {
            const size_t offset = i * chunkPayload;
            const size_t part = (offset + chunkPayload <= len) ? chunkPayload : len - offset;
            uint8_t buf[512];
            MsgPack::Writer w(buf, sizeof(buf));
            w.putArrayHeader(3);
            w.putInt((int32_t)i);
            w.putInt((int32_t)chunks);
            w.putBin(data + offset, part);
            if (!w.ok()) {
                return;
            }
            RNS::Bytes payload(buf, w.size());
            RNS::Packet(link, payload).send();
        }
    }

    // FbpTransport: baselines travel as Reticulum Resources (§5); the
    // Resource constructor initiates the transfer over the link
    virtual void sendResource(uintptr_t peer, const char *hash, const uint8_t *data, size_t len) {
        const RNS::Link link = findLink(peer);
        if (!link) {
            return;
        }
        // Remember the baseline so REQUESTs from OTHER links can be served
        // too (the requesting link may not be the one that got the 0x12)
        rememberBaseline(hash, data, len);
        // §5: the client requests the path named by the 0x12's
        // rns_resource_hash — the SHA-256 hex string. register_request_handler
        // applies truncated_hash(utf8(path)) itself, which is exactly the
        // path hash the client's request carries.
        const RNS::Bytes pathBytes(hash, strlen(hash));
        destination_.register_request_handler(
            pathBytes, baselineRequestHandler,
            RNS::Type::Destination::ALLOW_ALL, {}, true);
        const RNS::Bytes payload(data, len);
        RNS::Resource resource(payload, link);
    }

    // Link plumbing: the destination callbacks deliver here
    void handleLinkEstablished(RNS::Link &link) {
        const RNS::Bytes linkHash = link.hash();
        const int slot = linkCount_ % MICROFLO_MAX_PEERS;
        links_[slot] = link;
        memcpy(linkHashes_[slot], linkHash.data(),
               linkHash.size() < 8 ? linkHash.size() : 8);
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
        link.set_remote_identified_callback(onRemoteIdentifiedEntry);
        linkHashToPeer_[linkHash.toString()] = peerIdOf(linkHash);
        runtime_.onLinkEstablished(peerIdOf(linkHash), identity);
    }

    void handlePacket(const RNS::Bytes &message, const RNS::Packet &packet) {
        const uintptr_t peer = peerForPacket(packet);
        runtime_.onFrame(peer, message.data(), message.size());
    }

    // The 0x02 handshake waits for the client's LINKIDENTIFY (§4 zero-trust:
    // the identity must be verified before the granted mask is disclosed)
    virtual bool handshakeOnIdentify() const { return true; }

    // §5: serves graph baselines over RNS request/response. Registered as a
    // request handler on the serving destination; the response is the
    // canonical graph JSON (or an empty payload when the hash is unknown).
    static RNS::Bytes baselineRequestHandler(const RNS::Bytes &path, const RNS::Bytes &data,
                                             const RNS::Bytes &request_id, const RNS::Bytes &link_id,
                                             const RNS::Identity &remote_identity, double requested_at) {
        (void)data;
        (void)request_id;
        (void)link_id;
        (void)remote_identity;
        (void)requested_at;
        if (!instance_ || instance_->lastBaselineLen_ == 0) {
            return RNS::Bytes();
        }
        // The response value here is the raw baseline bytes: per the mR
        // callback contract (byte-identical to Python RNS's
        // packb([request_id, response])), the callback returns the msgpack
        // ENCODING of the value — a bin wrapping of the raw bytes. Encoded
        // with the engine's bounded writer (the same putBin the frame
        // chunking uses)
        uint8_t wrapped[MICROFLO_MAX_FRAME_BYTES];
        MsgPack::Writer w(wrapped, sizeof(wrapped));
        w.putBin(instance_->lastBaseline_.data(), instance_->lastBaselineLen_);
        if (!w.ok()) {
            return RNS::Bytes();
        }
        return RNS::Bytes(wrapped, w.size());
    }

    void rememberBaseline(const char *hash, const uint8_t *data, size_t len) {
        lastBaseline_.assign(data, data + len);
        lastBaselineLen_ = len;
    }

    std::vector<uint8_t> lastBaseline_;
    size_t lastBaselineLen_ = 0;

    void handleLinkClosed(RNS::Link &link) {
        runtime_.onLinkDropped(peerIdOf(link.hash()));
    }

    // §4: the handshake rides on a VERIFIED identity — reticulum-js sends
    // identify() right after the link activates, so the 0x02 frame goes out
    // when the client's identify arrives (its own listener is attached by
    // then; the established-time send races the client's listener attach)
    void handleRemoteIdentified(RNS::Link &link) {
        const uintptr_t peer = peerIdOf(link.hash());
        runtime_.sendPendingHandshake(peer);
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
    static void onRemoteIdentifiedEntry(const RNS::Link &link, const RNS::Identity &identity) {
        (void)identity;
        if (instance_) {
            instance_->handleRemoteIdentified(const_cast<RNS::Link &>(link));
        }
    }

    RNS::Link findLink(uintptr_t peer) {
        for (int i = 0; i < MICROFLO_MAX_PEERS; i++) {
            if (links_[i] && linkHashToPeer_.count(links_[i].hash().toString())
                    && linkHashToPeer_[links_[i].hash().toString()] == peer) {
                return links_[i];
            }
        }
        return RNS::Link({RNS::Type::NONE});
    }

    // The first 8 bytes of the link hash serve as the peer handle
    static uintptr_t peerIdOf(const RNS::Bytes &linkHash) {
        uintptr_t id = 0;
        const size_t n = linkHash.size() < sizeof(id) ? linkHash.size() : sizeof(id);
        memcpy(&id, linkHash.data(), n);
        return id;
    }

    uintptr_t peerForPacket(const RNS::Packet &packet) {
        // Packets carry their link; resolve through the map
        const RNS::Link link = packet.link();
        return peerIdOf(link.hash());
    }

    FbpRuntime &runtime_;
    RNS::Reticulum *transport_;
    RNS::Identity identity_;
    RNS::Destination destination_{RNS::Type::NONE};
    RNS::Bytes appData_;
    char nodeName_[64];
    RNS::Link links_[MICROFLO_MAX_PEERS] = {};

    uint8_t linkHashes_[MICROFLO_MAX_PEERS][8];
    int linkCount_;
    std::map<std::string, uintptr_t> linkHashToPeer_;

    static RnsTransport *instance_;
};

} // namespace Runtime
} // namespace MicroFlo

#endif // MICROFLO_FBP_RNS_TRANSPORT_H
