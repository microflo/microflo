/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 * MicroFlo may be freely distributed under the MIT license
 *
 * MsgPack record codecs (volvelle components.md §3, the msg group).
 * Records are MsgPack maps carried in Bytes packets; only the msg group (and the
 * mailbox group in the volvelle repo) encode or decode them. Errors use
 * the standard error envelope (code 2 ERR_BAD_INPUT, code 4 ERR_LIMIT).
 */

#ifndef MICROFLO_COMPONENTS_MSG_H
#define MICROFLO_COMPONENTS_MSG_H

#include "microflo/component.hpp"
#include "microflo/msgpack.hpp"
#include <string.h>

namespace MicroFlo {
namespace Components {

namespace msg_detail {

enum class WantKind : uint8_t {
    Int,
    Str,
    Bool,
    Bytes
};

const uint8_t EMPTY_MAP[] = { 0x80 };

} // namespace msg_detail

// Shared Get* machinery: extract a typed field from a MsgPack map record.
class MsgGetBase : public TriggeredComponent<2> {
protected:
    MsgGetBase(const ComponentMeta &meta) : TriggeredComponent<2>(meta) {}

    // Bytes extraction carries the field's raw MsgPack encoding whatever
    // its type (the decoded-value graph-port representation). Bin fields
    // unwrap to their payload so the wire shape matches the NoFlo variant
    // (a Uint8Array of the bin contents, not its envelope).
    void runRaw(const Packet &keyPacket, const Packet &record)
    {
        const char *key = keyPacket.isStr() ? keyPacket.asStr() : "";
        const size_t keyLen = keyPacket.isStr() ? keyPacket.strLength() : 0;
        const MicroFlo::PortId valuePort = outPortIndex("value");
        const MicroFlo::PortId missingPort = outPortIndex("missing");
        const MicroFlo::PortId errorPort = outPortIndex("error");
        const char *name = metaTable().name;

        if (!record.isBytes()) {
            send(Packet::makeError(ErrorCode::ERR_BAD_INPUT, name, "record is not a Bytes packet"), errorPort);
            return;
        }
        MsgPack::Reader r(record.asBytes(), record.bytesLength());
        size_t pairs = 0;
        if (!r.readMapHeader(pairs)) {
            send(Packet::makeError(ErrorCode::ERR_BAD_INPUT, name, "record is not a MsgPack map"), errorPort);
            return;
        }
        for (size_t i = 0; i < pairs; i++) {
            const char *k = 0;
            size_t klen = 0;
            if (!r.readStr(k, klen)) {
                send(Packet::makeError(ErrorCode::ERR_BAD_INPUT, name, "record key is not a string"), errorPort);
                return;
            }
            if (klen == keyLen && (keyLen == 0 || memcmp(k, key, klen) == 0)) {
                const size_t start = r.position();
                if (!r.skip()) {
                    send(Packet::makeError(ErrorCode::ERR_PARSE, name, "malformed record value"), errorPort);
                    return;
                }
                size_t spanStart = start;
                size_t spanLen = r.position() - start;
                const uint8_t first = record.asBytes()[start];
                if (first == 0xC4 && spanLen >= 2) {
                    spanStart = start + 2;
                    spanLen -= 2;
                } else if (first == 0xC5 && spanLen >= 3) {
                    spanStart = start + 3;
                    spanLen -= 3;
                }
                send(Packet::makeBytes(record.asBytes() + spanStart, spanLen), valuePort);
                return;
            }
            if (!r.skip()) {
                send(Packet::makeError(ErrorCode::ERR_PARSE, name, "malformed record value"), errorPort);
                return;
            }
        }
        send(Packet::makeBool(true), missingPort);
    }

    void run(const Packet &keyPacket, const Packet &record, msg_detail::WantKind want)
    {
        const char *key = keyPacket.isStr() ? keyPacket.asStr() : "";
        const size_t keyLen = keyPacket.isStr() ? keyPacket.strLength() : 0;
        const MicroFlo::PortId valuePort = outPortIndex("value");
        const MicroFlo::PortId missingPort = outPortIndex("missing");
        const MicroFlo::PortId errorPort = outPortIndex("error");
        const char *name = metaTable().name;

        if (!record.isBytes()) {
            send(Packet::makeError(ErrorCode::ERR_BAD_INPUT, name, "record is not a Bytes packet"), errorPort);
            return;
        }
        MsgPack::Reader r(record.asBytes(), record.bytesLength());
        size_t pairs = 0;
        if (!r.readMapHeader(pairs)) {
            send(Packet::makeError(ErrorCode::ERR_BAD_INPUT, name, "record is not a MsgPack map"), errorPort);
            return;
        }
        for (size_t i = 0; i < pairs; i++) {
            const char *k = 0;
            size_t klen = 0;
            if (!r.readStr(k, klen)) {
                send(Packet::makeError(ErrorCode::ERR_BAD_INPUT, name, "record key is not a string"), errorPort);
                return;
            }
            if (klen == keyLen && (keyLen == 0 || memcmp(k, key, klen) == 0)) {
                switch (want) {
                case msg_detail::WantKind::Int: {
                    int32_t v = 0;
                    if (r.peek() != MsgPack::Type::Int || !r.readInt(v)) {
                        send(Packet::makeError(ErrorCode::ERR_BAD_INPUT, name, "field has the wrong type"), errorPort);
                        return;
                    }
                    send(Packet::makeInt(v), valuePort);
                    return;
                }
                case msg_detail::WantKind::Str: {
                    const char *s = 0;
                    size_t slen = 0;
                    if (r.peek() != MsgPack::Type::Str || !r.readStr(s, slen)) {
                        send(Packet::makeError(ErrorCode::ERR_BAD_INPUT, name, "field has the wrong type"), errorPort);
                        return;
                    }
                    // The GetStr field-value cap is 64 bytes (the
                    // component's tighter bound over the 255-byte Str
                    // wire limit; pinned by the shared conformance suite)
                    char capped[MICROFLO_MAX_STR_BYTES + 1];
                    const size_t cut = utf8TruncateTo(capped, 65, s, slen);
                    send(Packet::makeStr(capped, cut), valuePort);
                    return;
                }
                case msg_detail::WantKind::Bool: {
                    bool b = false;
                    if (r.peek() != MsgPack::Type::Bool || !r.readBool(b)) {
                        send(Packet::makeError(ErrorCode::ERR_BAD_INPUT, name, "field has the wrong type"), errorPort);
                        return;
                    }
                    send(Packet::makeBool(b), valuePort);
                    return;
                }
                case msg_detail::WantKind::Bytes: {
                    const uint8_t *d = 0;
                    size_t blen = 0;
                    if (r.peek() != MsgPack::Type::Bin || !r.readBin(d, blen)) {
                        send(Packet::makeError(ErrorCode::ERR_BAD_INPUT, name, "field has the wrong type"), errorPort);
                        return;
                    }
                    send(Packet::makeBytes(d, blen), valuePort);
                    return;
                }
                }
            }
            if (!r.skip()) {
                send(Packet::makeError(ErrorCode::ERR_PARSE, name, "malformed record value"), errorPort);
                return;
            }
        }
        send(Packet::makeBool(true), missingPort);
    }
};

// msg/GetInt: extracts a signed integer field from a MsgPack map
const PortMeta GetIntPorts[] = {
    { "key",     WireType::Str,   PortDisposition::Latch },
    { "record",  WireType::Bytes, PortDisposition::Trigger },
    { "value",   WireType::Int,   PortDisposition::Trigger },
    { "missing", WireType::Bool,  PortDisposition::Trigger },
    { "error",   WireType::Bytes, PortDisposition::Trigger },
};
const ComponentMeta GetIntMeta = {
    "msg/GetInt", "Extracts a signed integer field from a MsgPack map record",
    2, 3, GetIntPorts
};
class GetInt : public MsgGetBase {
public:
    GetInt() : MsgGetBase(GetIntMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        run(latched(0, Packet()), in, msg_detail::WantKind::Int);
    }
};

// msg/GetStr: extracts a UTF-8 string field (truncated safely to 64 B)
const PortMeta GetStrPorts[] = {
    { "key",     WireType::Str,   PortDisposition::Latch },
    { "record",  WireType::Bytes, PortDisposition::Trigger },
    { "value",   WireType::Str,   PortDisposition::Trigger },
    { "missing", WireType::Bool,  PortDisposition::Trigger },
    { "error",   WireType::Bytes, PortDisposition::Trigger },
};
const ComponentMeta GetStrMeta = {
    "msg/GetStr", "Extracts a UTF-8 string field from a MsgPack map record",
    2, 3, GetStrPorts
};
class GetStr : public MsgGetBase {
public:
    GetStr() : MsgGetBase(GetStrMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        run(latched(0, Packet()), in, msg_detail::WantKind::Str);
    }
};

// msg/GetBool: extracts a boolean field
const PortMeta GetBoolPorts[] = {
    { "key",     WireType::Str,   PortDisposition::Latch },
    { "record",  WireType::Bytes, PortDisposition::Trigger },
    { "value",   WireType::Bool,  PortDisposition::Trigger },
    { "missing", WireType::Bool,  PortDisposition::Trigger },
    { "error",   WireType::Bytes, PortDisposition::Trigger },
};
const ComponentMeta GetBoolMeta = {
    "msg/GetBool", "Extracts a boolean field from a MsgPack map record",
    2, 3, GetBoolPorts
};
class GetBool : public MsgGetBase {
public:
    GetBool() : MsgGetBase(GetBoolMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        run(latched(0, Packet()), in, msg_detail::WantKind::Bool);
    }
};

// msg/GetBytes: extracts a binary field
const PortMeta GetBytesPorts[] = {
    { "key",     WireType::Str,   PortDisposition::Latch },
    { "record",  WireType::Bytes, PortDisposition::Trigger },
    { "value",   WireType::Bytes, PortDisposition::Trigger },
    { "missing", WireType::Bool,  PortDisposition::Trigger },
    { "error",   WireType::Bytes, PortDisposition::Trigger },
};
const ComponentMeta GetBytesMeta = {
    "msg/GetBytes", "Extracts a binary field from a MsgPack map record",
    2, 3, GetBytesPorts
};
class GetBytes : public MsgGetBase {
public:
    GetBytes() : MsgGetBase(GetBytesMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        runRaw(latched(0, Packet()), in);
    }
};

// msg/SetField: sets or replaces a key in a MsgPack map record
const PortMeta SetFieldPorts[] = {
    { "record",    WireType::Bytes, PortDisposition::Latch },
    { "key",       WireType::Str,   PortDisposition::Latch },
    { "value",     WireType::Any,   PortDisposition::Trigger },
    { "record",  WireType::Bytes, PortDisposition::Trigger },
    { "error",     WireType::Bytes, PortDisposition::Trigger },
};
const ComponentMeta SetFieldMeta = {
    "msg/SetField", "Sets or replaces key in record and emits the updated MsgPack map",
    3, 2, SetFieldPorts
};
class SetField : public TriggeredComponent<3> {
public:
    SetField() : TriggeredComponent<3>(SetFieldMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        if (port != 2) {
            return; // value is the only trigger
        }
        const Packet keyPacket = latched(1, Packet());
        if (!keyPacket.isStr() || keyPacket.strLength() == 0) {
            emitError(ErrorCode::ERR_BAD_INPUT, "key must be a non-empty string");
            return;
        }
        const char *key = keyPacket.asStr();
        const size_t keyLen = keyPacket.strLength();

        // Encode the new value
        uint8_t valBuf[MICROFLO_MAX_PACKET_BYTES];
        MsgPack::Writer wv(valBuf, sizeof(valBuf));
        switch (in.type()) {
        case Packet::Type::Bool:
            wv.putBool(in.asBool());
            break;
        case Packet::Type::Int:
            wv.putInt(in.asInt());
            break;
        case Packet::Type::Str:
            wv.putStr(in.asStr(), in.strLength());
            break;
        case Packet::Type::Bytes: {
            // Graph-port Bytes carry decoded MsgPack values: re-emit the
            // payload's own encoding when it parses as a complete value,
            // wrapping genuinely opaque binary as a bin.
            MsgPack::Reader probe(in.asBytes(), in.bytesLength());
            if (probe.peek() != MsgPack::Type::Invalid && probe.skip() && probe.done()) {
                wv.putRaw(in.asBytes(), in.bytesLength());
            } else {
                wv.putBin(in.asBytes(), in.bytesLength());
            }
            break;
        }
        default:
            emitError(ErrorCode::ERR_BAD_INPUT, "value type not supported");
            return;
        }
        if (!wv.ok()) {
            emitError(ErrorCode::ERR_LIMIT, "value does not fit the packet limit");
            return;
        }

        // Old record (defaults to an empty map)
        static const uint8_t EMPTY[] = { 0x80 };
        Packet record = latched(0, Packet::makeBytes(EMPTY, sizeof(EMPTY)));
        if (!record.isBytes()) {
            emitError(ErrorCode::ERR_BAD_INPUT, "record is not a Bytes packet");
            return;
        }

        // Pass 1: count pairs, detect an existing key
        MsgPack::Reader r(record.asBytes(), record.bytesLength());
        size_t pairs = 0;
        bool found = false;
        if (!r.readMapHeader(pairs)) {
            emitError(ErrorCode::ERR_BAD_INPUT, "record is not a MsgPack map");
            return;
        }
        for (size_t i = 0; i < pairs; i++) {
            const char *k = 0;
            size_t klen = 0;
            if (!r.readStr(k, klen) || !r.skip()) {
                emitError(ErrorCode::ERR_BAD_INPUT, "record is malformed");
                return;
            }
            if (klen == keyLen && memcmp(k, key, klen) == 0) {
                found = true;
            }
        }

        // Pass 2: rebuild the map
        MsgPack::Writer w(outBuf_, sizeof(outBuf_));
        if (!w.putMapHeader(found ? pairs : pairs + 1)) {
            emitError(ErrorCode::ERR_LIMIT, "record exceeds the packet limit");
            return;
        }
        MsgPack::Reader r2(record.asBytes(), record.bytesLength());
        size_t pairs2 = 0;
        r2.readMapHeader(pairs2);
        bool replaced = false;
        for (size_t i = 0; i < pairs2; i++) {
            const char *k = 0;
            size_t klen = 0;
            r2.readStr(k, klen);
            w.putStr(k, klen);
            if (!replaced && klen == keyLen && memcmp(k, key, klen) == 0) {
                w.putRaw(valBuf, wv.size());
                r2.skip();
                replaced = true;
            } else {
                const size_t start = r2.position();
                r2.skip();
                w.putRaw(record.asBytes() + start, r2.position() - start);
            }
        }
        if (!replaced) {
            w.putStr(key, keyLen);
            w.putRaw(valBuf, wv.size());
        }
        if (!w.ok()) {
            emitError(ErrorCode::ERR_LIMIT, "record exceeds the packet limit");
            return;
        }
        send(Packet::makeBytes(outBuf_, w.size()), outPortIndex("record"));
    }

private:
    void emitError(uint8_t code, const char *message) {
        send(Packet::makeError(code, metaTable().name, message), outPortIndex("error"));
    }

    uint8_t outBuf_[MICROFLO_MAX_PACKET_BYTES];
};

// msg/PackList: accumulates MsgPack maps into a MsgPack array
const PortMeta PackListPorts[] = {
    { "maxItems", WireType::Int,   PortDisposition::Latch },
    { "flush",    WireType::Bang,  PortDisposition::Trigger },
    { "item",     WireType::Bytes, PortDisposition::Trigger },
    { "list",     WireType::Bytes, PortDisposition::Trigger },
    { "error",    WireType::Bytes, PortDisposition::Trigger },
};
const ComponentMeta PackListMeta = {
    "msg/PackList", "Accumulates up to maxItems MsgPack records into a MsgPack array",
    3, 2, PackListPorts
};
class PackList : public TriggeredComponent<3> {
public:
    PackList() : TriggeredComponent<3>(PackListMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        if (port == 1) { // flush
            emitList();
            return;
        }
        if (port != 2) {
            return; // item
        }
        MsgPack::Reader r(in.asBytes(), in.bytesLength());
        size_t pairs = 0;
        if (!in.isBytes() || !r.readMapHeader(pairs)) {
            emitError(ErrorCode::ERR_BAD_INPUT, "item is not a MsgPack map");
            return;
        }
        const size_t itemLen = in.bytesLength();
        if (3 + used_ + itemLen > MICROFLO_MAX_PACKET_BYTES) {
            emitError(ErrorCode::ERR_LIMIT, "accumulated list exceeds the packet limit");
            used_ = 0;
            count_ = 0;
            return;
        }
        memcpy(buf_ + 3 + used_, in.asBytes(), itemLen);
        used_ += itemLen;
        count_++;
        const Packet maxItems = latched(0, Packet::makeInt(16));
        if (maxItems.isInt() && (int64_t)count_ >= maxItems.asInt()) {
            emitList();
        }
    }
    virtual void onLatched(MicroFlo::PortId port, Packet in) {
        if (port == 0 && in.isInt() && (in.asInt() < 1 || in.asInt() > 255)) {
            emitError(ErrorCode::ERR_BAD_INPUT, "maxItems must be within 1..255");
        }
    }

private:
    void emitList() {
        if (count_ == 0) {
            const uint8_t empty[] = { 0x90 }; // fixarray(0)
            send(Packet::makeBytes(empty, sizeof(empty)), outPortIndex("list"));
            return;
        }
        buf_[0] = 0xDC; // array16
        buf_[1] = (uint8_t)(count_ >> 8);
        buf_[2] = (uint8_t)count_;
        send(Packet::makeBytes(buf_, 3 + used_), outPortIndex("list"));
        used_ = 0;
        count_ = 0;
    }
    void emitError(uint8_t code, const char *message) {
        send(Packet::makeError(code, metaTable().name, message), outPortIndex("error"));
    }

    // Array16 header (3 bytes) reserved, then item encodings
    uint8_t buf_[MICROFLO_MAX_PACKET_BYTES];
    size_t used_ = 0;
    size_t count_ = 0;
};

// msg/Count: per-key running counter. Each key packet increments the
// count stored for that key and emits the new value on count (the first
// occurrence of a key emits 1). reset clears every key. Keyed entries
// are bounded; exceeding the table is an error envelope with code 4.
const PortMeta KeyCountPorts[] = {
    { "key",   WireType::Str,   PortDisposition::Trigger },
    { "reset", WireType::Bang,  PortDisposition::Trigger },
    { "count", WireType::Int,   PortDisposition::Trigger },
    { "error", WireType::Bytes, PortDisposition::Trigger },
};
const ComponentMeta KeyCountMeta = {
    "msg/Count", "Per-key running counter; each key packet emits the incremented count",
    2, 2, KeyCountPorts
};
class KeyCount : public TriggeredComponent<2> {
public:
    KeyCount() : TriggeredComponent<2>(KeyCountMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        if (port == 1) { // reset
            entries_ = 0;
            return;
        }
        if (!in.isStr() || in.strLength() == 0) {
            return;
        }
        const char *key = in.asStr();
        const size_t keyLen = in.strLength() >= sizeof(table_[0].key)
            ? sizeof(table_[0].key) - 1 : in.strLength();
        for (size_t i = 0; i < entries_; i++) {
            if (table_[i].keyLen == keyLen && memcmp(table_[i].key, key, keyLen) == 0) {
                table_[i].count++;
                send(Packet::makeInt((int32_t)table_[i].count), outPortIndex("count"));
                return;
            }
        }
        if (entries_ >= MAX_ENTRIES) {
            send(Packet::makeError(ErrorCode::ERR_LIMIT, metaTable().name, "key table is full"),
                 outPortIndex("error"));
            return;
        }
        Entry &e = table_[entries_++];
        memcpy(e.key, key, keyLen);
        e.key[keyLen] = '\0';
        e.keyLen = keyLen;
        e.count = 1;
        send(Packet::makeInt(1), outPortIndex("count"));
    }

private:
    static const size_t MAX_ENTRIES = 32;
    struct Entry {
        char key[64];
        size_t keyLen;
        uint32_t count;
    };
    Entry table_[MAX_ENTRIES];
    size_t entries_ = 0;
};

// msg/Record: emits an empty MsgPack map — the assembly-message constructor
// (the source type of the assembly-line convention): pipeline stages carry
// the parser state in one record and mutate it with msg/SetField.
const PortMeta MsgRecordPorts[] = {
    { "trigger", WireType::Bang,  PortDisposition::Trigger },
    { "out",     WireType::Bytes, PortDisposition::Trigger },
};
const ComponentMeta MsgRecordMeta = {
    "msg/Record", "Emits an empty MsgPack map record",
    1, 1, MsgRecordPorts
};
class MsgRecord : public TriggeredComponent<1> {
public:
    MsgRecord() : TriggeredComponent<1>(MsgRecordMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)in;
        (void)port;
        uint8_t empty[] = { 0x80 }; // fixmap(0)
        send(Packet::makeBytes(empty, sizeof(empty)), outPortIndex("out"));
    }
};

} // namespace Components
} // namespace MicroFlo

#endif // MICROFLO_COMPONENTS_MSG_H
