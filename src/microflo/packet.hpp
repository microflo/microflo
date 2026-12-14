/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2013-2018 Jon Nordby <jononor@gmail.com>
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 * MicroFlo may be freely distributed under the MIT license
 *
 * 2.0 value model (doc/modernization.md §6.1, volvelle components.md §1):
 * five wire-safe payload types — bang, bool, int, str, bytes — plus bracket
 * framing and an internal tick. Float and pointer packets are gone.
 * The standard error envelope ([u8 code, str source, str message]) travels
 * as a Bytes packet, encoded as MsgPack, bounded to 96 bytes.
 */

#ifndef MICROFLO_PACKET_H
#define MICROFLO_PACKET_H

#include <stdint.h>
#include <stddef.h>

// Compile-time buffer sizes so Tier 2 boards can trade down
#ifndef MICROFLO_MAX_STR_BYTES
// The shared value-model contract: Str is a bounded UTF-8 string, max 255
// bytes (a uint8 length prefix bounds the static slot)
#define MICROFLO_MAX_STR_BYTES 255
#endif
#ifndef MICROFLO_MAX_PACKET_BYTES
#define MICROFLO_MAX_PACKET_BYTES 512
#endif
// Error envelope: [uint8 code, str source, str message], max 96 bytes
#ifndef MICROFLO_MAX_ERROR_BYTES
#define MICROFLO_MAX_ERROR_BYTES 96
#endif

// Shared error code constants across variants (volvelle components.md §1),
// so graphs can branch on them identically. Used in error envelopes.
namespace ErrorCode {
    const uint8_t ERR_UNKNOWN = 1;
    const uint8_t ERR_BAD_INPUT = 2;
    const uint8_t ERR_NOT_FOUND = 3;
    const uint8_t ERR_LIMIT = 4;
    const uint8_t ERR_PARSE = 5;
}

// Truncate a UTF-8 string to at most @cap bytes, never splitting a code
// point. Returns the number of bytes written (dst is NUL-terminated when
// @cap > 0). Shared by Str slots, GetStr and error envelopes.
size_t utf8TruncateTo(char *dst, size_t cap, const char *src, size_t srcLength);

class Packet {
public:
    enum class Type : uint8_t {
        Void = 0,        // unset/empty slot, carries no payload
        Bang,            // stateless pulse/trigger
        Bool,
        Int,             // signed 32-bit
        Str,             // bounded UTF-8, NUL-terminated in the slot
        Bytes,           // length-delimited binary slice
        BracketStart,    // stream framing
        BracketEnd,
        Tick,            // internal scheduling packet, never on the wire
    };

    // Wire type strings ("bang", "bool", ...) for metadata/validation
    static const char *typeName(Type t);

    Packet();                              // Void
    static Packet bang();
    static Packet makeBool(bool v);
    static Packet makeInt(int32_t v);
    static Packet makeStr(const char *s);  // NUL-terminated source
    static Packet makeStr(const char *s, size_t length);
    static Packet makeBytes(const uint8_t *data, size_t length);
    static Packet bracketStart();
    static Packet bracketEnd();
    static Packet tick();

    // Builds the standard error envelope as a Bytes packet.
    // Returns a Void packet if the encoded form would exceed 96 bytes.
    static Packet makeError(uint8_t code, const char *source, const char *message);

    // Parses an error envelope. @source/@message are filled with
    // NUL-terminated strings truncated to their capacities.
    static bool errorEnvelope(const Packet &p, uint8_t &code,
                              char *source, size_t sourceCap,
                              char *message, size_t messageCap);

    Type type() const { return type_; }
    bool isVoid() const { return type_ == Type::Void; }
    bool isBang() const { return type_ == Type::Bang; }
    bool isBool() const { return type_ == Type::Bool; }
    bool isInt() const { return type_ == Type::Int; }
    bool isStr() const { return type_ == Type::Str; }
    bool isBytes() const { return type_ == Type::Bytes; }
    bool isBracketStart() const { return type_ == Type::BracketStart; }
    bool isBracketEnd() const { return type_ == Type::BracketEnd; }
    bool isTick() const { return type_ == Type::Tick; }
    bool isData() const { return type_ != Type::Void && type_ != Type::Tick; }

    // Typed accessors. Callers validate with isX() first; payloads of the
    // wrong type are ERR_BAD_INPUT per the component contract.
    bool asBool() const { return payload_.b; }
    int32_t asInt() const { return payload_.i; }
    const char *asStr() const { return buffer_.str; }   // NUL-terminated
    size_t strLength() const { return length_; }
    const uint8_t *asBytes() const { return buffer_.bytes; }
    size_t bytesLength() const { return length_; }

    bool operator==(const Packet &rhs) const;
    bool operator!=(const Packet &rhs) const { return !(*this == rhs); }

private:
    void clear();

    enum Type type_;
    uint16_t length_;
    union {
        bool b;
        int32_t i;
    } payload_;
    union {
        char str[MICROFLO_MAX_STR_BYTES + 1];
        uint8_t bytes[MICROFLO_MAX_PACKET_BYTES];
    } buffer_;
};

#endif // MICROFLO_PACKET_H
