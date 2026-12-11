/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2013-2018 Jon Nordby <jononor@gmail.com>
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 * MicroFlo may be freely distributed under the MIT license
 */

#include "packet.hpp"
#include <string.h>

size_t utf8TruncateTo(char *dst, size_t cap, const char *src, size_t srcLength)
{
    if (cap == 0) {
        return 0;
    }
    const size_t safe = cap - 1; // leave room for NUL
    size_t cut = 0;
    while (cut < srcLength && cut < safe) {
        // Length of the UTF-8 code point starting at cut. Invalid lead
        // patterns are treated as single bytes: garbage in, no crash out.
        const uint8_t b = (uint8_t)src[cut];
        size_t len = 1;
        if ((b & 0xE0) == 0xC0) {
            len = 2;
        } else if ((b & 0xF0) == 0xE0) {
            len = 3;
        } else if ((b & 0xF8) == 0xF0) {
            len = 4;
        }
        if (cut + len > safe) {
            break; // code point would exceed the cap
        }
        cut += len;
    }
    memcpy(dst, src, cut);
    dst[cut] = '\0';
    return cut;
}

const char *Packet::typeName(Type t)
{
    switch (t) {
    case Type::Bang: return "bang";
    case Type::Bool: return "bool";
    case Type::Int: return "int";
    case Type::Str: return "string";
    case Type::Bytes: return "buffer";
    case Type::BracketStart:
    case Type::BracketEnd: return "bracket";
    default: return "void";
    }
}

void Packet::clear()
{
    type_ = Type::Void;
    length_ = 0;
    payload_.i = 0;
    memset(&buffer_, 0, sizeof(buffer_));
}

Packet::Packet()
{
    clear();
}

Packet Packet::bang()
{
    Packet p;
    p.type_ = Type::Bang;
    return p;
}

Packet Packet::makeBool(bool v)
{
    Packet p;
    p.type_ = Type::Bool;
    p.payload_.b = v;
    return p;
}

Packet Packet::makeInt(int32_t v)
{
    Packet p;
    p.type_ = Type::Int;
    p.payload_.i = v;
    return p;
}

Packet Packet::makeStr(const char *s, size_t length)
{
    Packet p;
    if (!s) {
        length = 0;
    } else if (length > MICROFLO_MAX_STR_BYTES) {
        length = utf8TruncateTo(p.buffer_.str, MICROFLO_MAX_STR_BYTES + 1, s, length);
        p.type_ = Type::Str;
        p.length_ = (uint16_t)length;
        return p;
    }
    p.type_ = Type::Str;
    if (length > 0) {
        memcpy(p.buffer_.str, s, length);
    }
    p.buffer_.str[length] = '\0';
    p.length_ = (uint16_t)length;
    return p;
}

Packet Packet::makeStr(const char *s)
{
    return makeStr(s, s ? strlen(s) : 0);
}

Packet Packet::makeBytes(const uint8_t *data, size_t length)
{
    Packet p;
    if (length > MICROFLO_MAX_PACKET_BYTES) {
        length = MICROFLO_MAX_PACKET_BYTES;
    }
    p.type_ = Type::Bytes;
    if (length > 0 && data) {
        memcpy(p.buffer_.bytes, data, length);
    }
    p.length_ = (uint16_t)length;
    return p;
}

Packet Packet::bracketStart()
{
    Packet p;
    p.type_ = Type::BracketStart;
    return p;
}

Packet Packet::bracketEnd()
{
    Packet p;
    p.type_ = Type::BracketEnd;
    return p;
}

Packet Packet::tick()
{
    Packet p;
    p.type_ = Type::Tick;
    return p;
}

// --- Error envelope -------------------------------------------------------
// Wire format: MsgPack array [ uint8 code, str source, str message ]

namespace {

size_t msgpackWriteStr(uint8_t *out, size_t cap, size_t pos, const char *s, size_t len)
{
    if (pos + 1 + len > cap) {
        return cap + 1; // overflow signal
    }
    if (len <= 31) {
        out[pos++] = (uint8_t)(0xA0 | len);            // fixstr
    } else {
        out[pos++] = 0xD9;                              // str8
        out[pos++] = (uint8_t)len;
    }
    memcpy(out + pos, s, len);
    return pos + len;
}

size_t msgpackReadStr(const uint8_t *in, size_t len, size_t pos,
                      char *out, size_t outCap, size_t &strLen, bool &ok)
{
    strLen = 0;
    if (pos >= len) {
        ok = false;
        return pos;
    }
    const uint8_t b = in[pos++];
    size_t n = 0;
    if ((b & 0xE0) == 0xA0) {
        n = b & 0x1F;                                   // fixstr
    } else if (b == 0xD9) {
        if (pos >= len) {
            ok = false;
            return pos;
        }
        n = in[pos++];
    } else {
        ok = false;
        return pos;
    }
    if (pos + n > len) {
        ok = false;
        return pos;
    }
    strLen = utf8TruncateTo(out, outCap, (const char *)in + pos, n);
    return pos + n;
}

} // namespace

Packet Packet::makeError(uint8_t code, const char *source, const char *message)
{
    // Bounded slots: worst-case envelope 3 + (1+23) + (2+63) = 92 bytes,
    // always within the 96-byte limit.
    char srcBuf[24];
    char msgBuf[64];
    utf8TruncateTo(srcBuf, sizeof(srcBuf), source ? source : "", source ? strlen(source) : 0);
    utf8TruncateTo(msgBuf, sizeof(msgBuf), message ? message : "", message ? strlen(message) : 0);

    uint8_t buf[MICROFLO_MAX_ERROR_BYTES];
    size_t pos = 0;
    buf[pos++] = 0x93;                                  // fixarray(3)
    buf[pos++] = 0xCC;                                  // uint8
    buf[pos++] = code;
    pos = msgpackWriteStr(buf, sizeof(buf), pos, srcBuf, strlen(srcBuf));
    pos = msgpackWriteStr(buf, sizeof(buf), pos, msgBuf, strlen(msgBuf));
    return makeBytes(buf, pos);
}

bool Packet::errorEnvelope(const Packet &p, uint8_t &code,
                           char *source, size_t sourceCap,
                           char *message, size_t messageCap)
{
    if (!p.isBytes() || p.bytesLength() < 4 || p.bytesLength() > MICROFLO_MAX_ERROR_BYTES) {
        return false;
    }
    const uint8_t *in = p.asBytes();
    const size_t len = p.bytesLength();
    bool ok = true;
    size_t pos = 0;
    if (in[pos++] != 0x93) {
        return false;
    }
    if (in[pos++] != 0xCC) {
        return false;
    }
    code = in[pos++];
    size_t strLen = 0;
    pos = msgpackReadStr(in, len, pos, source, sourceCap, strLen, ok);
    if (!ok) {
        return false;
    }
    pos = msgpackReadStr(in, len, pos, message, messageCap, strLen, ok);
    return ok;
}

bool Packet::operator==(const Packet &rhs) const
{
    return type_ == rhs.type_
        && length_ == rhs.length_
        && payload_.i == rhs.payload_.i
        && memcmp(&buffer_, &rhs.buffer_, sizeof(buffer_)) == 0;
}
