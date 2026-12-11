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
#include <SHA256.h>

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
        // §7: the upload path — over-MDU client payloads ride
        // link.request(MICROFLO_UPLOAD_PATH, bytes) and buffer here
        destination_.register_request_handler(
            RNS::Bytes(MICROFLO_UPLOAD_PATH, strlen(MICROFLO_UPLOAD_PATH)),
            uploadRequestHandler,
            RNS::Type::Destination::ALLOW_ALL, {}, true);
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

    // §7 frame carriage: the peer's usable payload from its negotiated
    // link MTU — the Link MDU formula, as the negotiated MTU may exceed
    // the 500-byte protocol floor. The protocol floor is the honest
    // answer when a link cannot be found
    static size_t mduFromMtu(uint16_t mtu) {
        const uint16_t ifacMin = RNS::Type::Reticulum::IFAC_MIN_SIZE;
        const uint16_t headerMin = RNS::Type::Reticulum::HEADER_MINSIZE;
        const uint16_t fernet = RNS::Type::Cryptography::Fernet::FERNET_OVERHEAD;
        const uint16_t block = 16;
        return (size_t)(((mtu - ifacMin - headerMin - fernet) / block) * block) - 1;
    }

    virtual size_t mdu(uintptr_t peer) const {
        RNS::Link link = const_cast<RnsTransport *>(this)->findLink(peer);
        if (!link) {
            return MICROFLO_DEFAULT_MDU;
        }
        const uint16_t mtu = link.mtu();
        return mtu > 0 ? mduFromMtu(mtu) : MICROFLO_DEFAULT_MDU;
    }

    // FbpTransport: send a protocol frame over an established link. Frames
    // over the peer MDU never go out this path: the runtime's sendCarried
    // routes them to serveResource + the [0x33] carrier (§7)
    virtual void sendFrame(uintptr_t peer, const uint8_t *data, size_t len) {
        const RNS::Link link = findLink(peer);
        if (!link) {
            return;
        }
        RNS::Bytes payload(data, len);
        RNS::Packet(link, payload).send();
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

    // §7: serve an over-MDU frame as a content-addressed Resource. The
    // token is the truncated SHA-256 hex of the frame bytes (the same
    // content addressing as the 0x12 baseline); every fetch is
    // capability-gated per the referenced command family
    virtual bool serveResource(uintptr_t peer, const uint8_t *data, size_t len,
                               uint8_t capability, char *outToken, size_t outTokenCap) {
        (void)peer;
        char hash[65];
        truncatedHashHex(data, len, hash);
        ServedResource *slot = 0;
        for (int i = 0; i < MICROFLO_MAX_SERVED_RESOURCES; i++) {
            if (served_[i].used && strcmp(served_[i].token, hash) == 0) {
                slot = &served_[i];
                break;
            }
            if (!slot && !served_[i].used) {
                slot = &served_[i];
            }
        }
        if (!slot) {
            // Evict the oldest and reuse: bounded state, churn-safe
            slot = &served_[evictIndex_];
            evictIndex_ = (evictIndex_ + 1) % MICROFLO_MAX_SERVED_RESOURCES;
        }
        if (slot->used && strcmp(slot->token, hash) != 0) {
            const RNS::Bytes oldPath(slot->token, strlen(slot->token));
            destination_.deregister_request_handler(oldPath);
        }
        slot->used = true;
        slot->bytes.assign(data, data + len);
        slot->capability = capability;
        strncpy(slot->token, hash, sizeof(slot->token) - 1);
        slot->token[sizeof(slot->token) - 1] = '\0';
        const RNS::Bytes pathBytes(hash, strlen(hash));
        destination_.register_request_handler(
            pathBytes, servedResourceHandler,
            RNS::Type::Destination::ALLOW_ALL, {}, true);
        strncpy(outToken, hash, outTokenCap - 1);
        outToken[outTokenCap - 1] = '\0';
        return true;
    }

    // §7: consume one buffered upload for a peer's link (single-use)
    virtual bool takeUpload(uintptr_t peer, const char *token, uint8_t *out, size_t outCap, size_t &outLen) {
        RNS::Link link = findLink(peer);
        if (!link) {
            return false;
        }
        const RNS::Bytes linkId = link.hash();
        for (int i = 0; i < MICROFLO_MAX_UPLOADS; i++) {
            if (uploads_[i].used && strcmp(uploads_[i].token, token) == 0
                    && memcmp(uploads_[i].linkId, linkId.data(),
                              linkId.size() < 8 ? linkId.size() : 8) == 0) {
                if (uploads_[i].len > outCap) {
                    return false;
                }
                memcpy(out, uploads_[i].bytes.data(), uploads_[i].len);
                outLen = uploads_[i].len;
                uploads_[i].used = false;
                uploads_[i].token[0] = '\0';
                return true;
            }
        }
        return false;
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

    // The shared response form: the response value is raw bytes, so per the
    // mR callback contract (byte-identical to Python RNS's
    // packb([request_id, response])), the handler returns the msgpack
    // ENCODING of the value — a bin wrapping of the raw bytes. Encoded with
    // the engine's bounded writer
    static RNS::Bytes binWrappedResponse(const uint8_t *data, size_t len) {
        uint8_t wrapped[MICROFLO_MAX_FRAME_BYTES];
        MsgPack::Writer w(wrapped, sizeof(wrapped));
        w.putBin(data, len);
        if (!w.ok()) {
            return RNS::Bytes();
        }
        return RNS::Bytes(wrapped, w.size());
    }

    // §5: serves graph baselines over RNS request/response
    static RNS::Bytes baselineRequestHandler(const RNS::Bytes &path, const RNS::Bytes &data,
                                             const RNS::Bytes &request_id, const RNS::Bytes &link_id,
                                             const RNS::Identity &remote_identity, double requested_at) {
        (void)path;
        (void)data;
        (void)request_id;
        (void)link_id;
        (void)remote_identity;
        (void)requested_at;
        if (!instance_ || instance_->lastBaselineLen_ == 0) {
            return RNS::Bytes();
        }
        return binWrappedResponse(instance_->lastBaseline_.data(), instance_->lastBaselineLen_);
    }

    // §7: serves 0x33-carried frames — the token is addressing and
    // integrity, not authorization; every fetch re-checks the requester's
    // capability for the referenced command family (the reference
    // suppresses the response for ungranted requesters)
    static RNS::Bytes servedResourceHandler(const RNS::Bytes &path, const RNS::Bytes &data,
                                            const RNS::Bytes &request_id, const RNS::Bytes &link_id,
                                            const RNS::Identity &remote_identity, double requested_at) {
        (void)data;
        (void)request_id;
        (void)remote_identity;
        (void)requested_at;
        if (!instance_ || link_id.size() < 8) {
            return RNS::Bytes();
        }
        for (int i = 0; i < MICROFLO_MAX_SERVED_RESOURCES; i++) {
            if (!instance_->served_[i].used) {
                continue;
            }
            if (strncmp(instance_->served_[i].token, (const char *)path.data(),
                        path.size() > sizeof(instance_->served_[i].token) - 1
                            ? sizeof(instance_->served_[i].token) - 1
                            : path.size()) != 0) {
                continue;
            }
            // Capability gate: the peer's granted mask must cover the
            // referenced command family
            const uintptr_t peer = instance_->peerIdOf(link_id);
            if (!instance_->runtime_.hasCapability(peer, instance_->served_[i].capability)) {
                return RNS::Bytes(); // suppress: same as the reference's denial
            }
            return binWrappedResponse(instance_->served_[i].bytes.data(), instance_->served_[i].bytes.size());
        }
        return RNS::Bytes();
    }

    // §7: the upload path ("noflo/upload"): over-MDU client payloads ride
    // the request body; buffered content-addressed per link, inert until a
    // referencing frame consumes them. The reply is the msgpack {token} map
    static RNS::Bytes uploadRequestHandler(const RNS::Bytes &path, const RNS::Bytes &data,
                                           const RNS::Bytes &request_id, const RNS::Bytes &link_id,
                                           const RNS::Identity &remote_identity, double requested_at) {
        (void)path;
        (void)request_id;
        (void)remote_identity;
        (void)requested_at;
        if (!instance_ || link_id.size() < 8 || data.size() == 0
                || data.size() > MICROFLO_MAX_UPLOAD_BYTES) {
            return RNS::Bytes();
        }
        char token[65];
        truncatedHashHex(data.data(), data.size(), token);
        // Content-addressed: re-uploading the same bytes is idempotent.
        // Bounded: evict the oldest entry when the table is full (one
        // oversized legitimate upload is never displaced by its own push)
        int slot = -1;
        for (int i = 0; i < MICROFLO_MAX_UPLOADS; i++) {
            if (instance_->uploads_[i].used
                    && strcmp(instance_->uploads_[i].token, token) == 0
                    && memcmp(instance_->uploads_[i].linkId, link_id.data(), 8) == 0) {
                slot = i; // same bytes on the same link: refresh in place
                break;
            }
            if (slot < 0 && !instance_->uploads_[i].used) {
                slot = i;
            }
        }
        if (slot < 0) {
            slot = instance_->uploadEvictIndex_;
            instance_->uploadEvictIndex_ =
                (instance_->uploadEvictIndex_ + 1) % MICROFLO_MAX_UPLOADS;
        }
        instance_->uploads_[slot].used = true;
        memcpy(instance_->uploads_[slot].linkId, link_id.data(), 8);
        instance_->uploads_[slot].bytes.assign(data.data(), data.data() + data.size());
        instance_->uploads_[slot].len = data.size();
        strncpy(instance_->uploads_[slot].token, token, sizeof(instance_->uploads_[slot].token) - 1);
        instance_->uploads_[slot].token[sizeof(instance_->uploads_[slot].token) - 1] = '\0';
        // Reply: the msgpack {token} map, bin-wrapped — the reference
        // server's packb([request_id, {token}]) carries the encoded map as
        // a bytes value, so the client's decode yields the encoded bytes
        // for its own {token} unpack
        uint8_t map[80];
        MsgPack::Writer mw(map, sizeof(map));
        mw.putMapHeader(1);
        mw.putStr("token", 5);
        mw.putStr(token, strlen(token));
        if (!mw.ok()) {
            return RNS::Bytes();
        }
        return binWrappedResponse(map, mw.size());
    }

    // The truncated SHA-256 hex of the bytes (the content-addressing token)
    static void truncatedHashHex(const uint8_t *data, size_t len, char out[65]) {
        SHA256 hash;
        uint8_t digest[SHA256::HASH_SIZE];
        hash.reset();
        hash.update(data, len);
        hash.finalize(digest, sizeof(digest));
        static const char hexDigits[] = "0123456789abcdef";
        for (int i = 0; i < 16; i++) {
            out[i * 2] = hexDigits[digest[i] >> 4];
            out[i * 2 + 1] = hexDigits[digest[i] & 0x0F];
        }
        out[32] = '\0';
    }

    void rememberBaseline(const char *hash, const uint8_t *data, size_t len) {
        lastBaseline_.assign(data, data + len);
        lastBaselineLen_ = len;
    }

    std::vector<uint8_t> lastBaseline_;
    size_t lastBaselineLen_ = 0;

    struct ServedResource {
        bool used = false;
        char token[33];
        uint8_t capability = 0;
        std::vector<uint8_t> bytes;
    };
    ServedResource served_[MICROFLO_MAX_SERVED_RESOURCES];
    int evictIndex_ = 0;

    struct Upload {
        bool used = false;
        char token[33];
        uint8_t linkId[8];
        std::vector<uint8_t> bytes;
        size_t len = 0;
    };
    Upload uploads_[MICROFLO_MAX_UPLOADS];
    int uploadEvictIndex_ = 0;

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
