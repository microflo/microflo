/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 * MicroFlo may be freely distributed under the MIT license
 *
 * Bounded MsgPack subset codec (header-only, no heap, bounded recursion).
 * Covers the value-model vocabulary the engine carries in Bytes packets:
 * nil, bool, integers, strings, binary, arrays, maps. Plus float32/64
 * INSIDE record payloads (for example the format si fields). Floats are
 * never port-level packet values.
 *
 * Wire formats handled:
 *   nil 0xC0, false 0xC2, true 0xC3
 *   positive fixint 0x00-0x7F, negative fixint 0xE0-0xFF
 *   uint8 0xCC, uint16 0xCD, uint32 0xCE, int8 0xD0, int16 0xD1, int32 0xD2
 *   float32 0xCA, float64 0xCB
 *   fixstr 0xA0-0xBF, str8 0xD9, str16 0xDA
 *   bin8 0xC4, bin16 0xC5
 *   fixarray 0x90-0x9F, array16 0xDC
 *   fixmap 0x80-0x8F, map16 0xDE
 */

#ifndef MICROFLO_MSGPACK_H
#define MICROFLO_MSGPACK_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>

namespace MsgPack {

enum class Type : uint8_t {
    Nil,
    Bool,
    Int,
    Float,
    Str,
    Bin,
    Array,
    Map,
    Invalid // unsupported (ext, over-long) or malformed
};

inline uint32_t swap32(uint32_t v) {
    return ((v & 0xFF) << 24) | ((v & 0xFF00) << 8) | ((v >> 8) & 0xFF00) | ((v >> 24) & 0xFF);
}
inline uint64_t swap64(uint64_t v) {
    return ((uint64_t)swap32((uint32_t)v) << 32) | swap32((uint32_t)(v >> 32));
}

// ---------------------------------------------------------------------------
// Writer: appends into a caller-owned fixed buffer
// ---------------------------------------------------------------------------
class Writer {
public:
    Writer(uint8_t *buf, size_t cap) : buf_(buf), cap_(cap), pos_(0), ok_(true) {}

    bool ok() const { return ok_; }
    size_t size() const { return ok_ ? pos_ : 0; }

    bool putNil() { return byte(0xC0); }
    bool putBool(bool v) { return byte(v ? 0xC3 : 0xC2); }

    bool putInt(int32_t v) {
        if (v >= 0) {
            if (v <= 0x7F) {
                return byte((uint8_t)v);
            }
            if (v <= 0xFF) {
                return byte(0xCC) && byte((uint8_t)v);
            }
            if (v <= 0xFFFF) {
                return byte(0xCD) && byte16((uint16_t)v);
            }
            return byte(0xCE) && byte32((uint32_t)v);
        }
        if (v >= -32) {
            return byte((uint8_t)(0x100 + v)); // negative fixint
        }
        if (v >= -128) {
            return byte(0xD0) && byte((uint8_t)v);
        }
        if (v >= -32768) {
            return byte(0xD1) && byte16((uint16_t)(int16_t)v);
        }
        return byte(0xD2) && byte32((uint32_t)v);
    }

    bool putStr(const char *s, size_t len) {
        if (len <= 31) {
            if (!byte((uint8_t)(0xA0 | len))) {
                return false;
            }
        } else if (len <= 0xFF) {
            if (!byte(0xD9) || !byte((uint8_t)len)) {
                return false;
            }
        } else if (len <= 0xFFFF) {
            if (!byte(0xDA) || !byte16((uint16_t)len)) {
                return false;
            }
        } else {
            return fail();
        }
        return raw((const uint8_t *)s, len);
    }

    bool putBin(const uint8_t *d, size_t len) {
        if (len <= 0xFF) {
            if (!byte(0xC4) || !byte((uint8_t)len)) {
                return false;
            }
        } else if (len <= 0xFFFF) {
            if (!byte(0xC5) || !byte16((uint16_t)len)) {
                return false;
            }
        } else {
            return fail();
        }
        return raw(d, len);
    }

    // @count elements follow
    bool putArrayHeader(size_t count) {
        if (count <= 15) {
            return byte((uint8_t)(0x90 | count));
        }
        if (count <= 0xFFFF) {
            return byte(0xDC) && byte16((uint16_t)count);
        }
        return fail();
    }

    // @count key/value pairs follow
    bool putMapHeader(size_t count) {
        if (count <= 15) {
            return byte((uint8_t)(0x80 | count));
        }
        if (count <= 0xFFFF) {
            return byte(0xDE) && byte16((uint16_t)count);
        }
        return fail();
    }

    // Escapes an inner payload (for example a sub-encode) into this writer
    bool putRaw(const uint8_t *d, size_t len) { return raw(d, len); }

    bool putFloat(double v) {
        uint64_t bits = 0;
        memcpy(&bits, &v, sizeof(bits));
        // msgpack float64 is big-endian IEEE754: byte64 writes the u64
        // in network order
        return byte(0xCB) && byte64(bits);
    }

private:
    bool byte(uint8_t b) {
        if (!ok_ || pos_ + 1 > cap_) {
            return fail();
        }
        buf_[pos_++] = b;
        return true;
    }
    bool byte16(uint16_t v) {
        return byte((uint8_t)(v >> 8)) && byte((uint8_t)v);
    }
    bool byte32(uint32_t v) {
        return byte((uint8_t)(v >> 24)) && byte((uint8_t)(v >> 16))
            && byte((uint8_t)(v >> 8)) && byte((uint8_t)v);
    }
    bool byte64(uint64_t v) {
        return byte32((uint32_t)(v >> 32)) && byte32((uint32_t)v);
    }
    bool raw(const uint8_t *d, size_t len) {
        if (!ok_ || pos_ + len > cap_) {
            return fail();
        }
        memcpy(buf_ + pos_, d, len);
        pos_ += len;
        return true;
    }
    bool fail() {
        ok_ = false;
        return false;
    }

    uint8_t *buf_;
    size_t cap_;
    size_t pos_;
    bool ok_;
};

// ---------------------------------------------------------------------------
// Reader: walks a buffer. Zero-copy string/binary access
// ---------------------------------------------------------------------------
class Reader {
public:
    Reader(const uint8_t *buf, size_t len) : buf_(buf), len_(len), pos_(0), ok_(true) {}

    bool ok() const { return ok_; }
    bool done() const { return !ok_ || pos_ >= len_; }

    // Byte offset of the next unread byte (for raw value re-encoding:
    // capture before/after skip())
    size_t position() const { return pos_; }
    // The underlying buffer (value-span copies need contiguous bytes)
    const uint8_t *base() const { return buf_; }
    // Reposition within the buffer (frames are walked in passes)
    void seekTo(size_t pos) { pos_ = pos; }

    Type peek() {
        if (!ok_ || pos_ >= len_) {
            return Type::Invalid;
        }
        const uint8_t b = buf_[pos_];
        if (b <= 0x7F || b >= 0xE0) {
            return Type::Int;
        }
        switch (b) {
        case 0xC0: return Type::Nil;
        case 0xC2: case 0xC3: return Type::Bool;
        case 0xCC: case 0xCD: case 0xCE: case 0xD0: case 0xD1: case 0xD2: return Type::Int;
        case 0xCA: case 0xCB: return Type::Float;
        case 0xC4: case 0xC5: return Type::Bin;
        case 0xD9: case 0xDA: return Type::Str;
        case 0xDC: return Type::Array;
        case 0xDE: return Type::Map;
        default: break;
        }
        if ((b & 0xE0) == 0xA0) {
            return Type::Str;
        }
        if ((b & 0xF0) == 0x90) {
            return Type::Array;
        }
        if ((b & 0xF0) == 0x80) {
            return Type::Map;
        }
        return failType();
    }

    bool readNil() {
        if (peek() != Type::Nil) {
            return fail();
        }
        pos_++;
        return true;
    }

    bool readBool(bool &v) {
        if (peek() != Type::Bool) {
            return fail();
        }
        v = buf_[pos_++] == 0xC3;
        return true;
    }

    bool readInt(int32_t &v) {
        if (!ok_ || pos_ >= len_) {
            return fail();
        }
        const uint8_t b = buf_[pos_];
        if (b <= 0x7F) {
            v = b;
            pos_++;
            return true;
        }
        if (b >= 0xE0) {
            v = (int8_t)b;
            pos_++;
            return true;
        }
        pos_++;
        switch (b) {
        case 0xCC: {
            uint32_t u = 0;
            if (!readU8(u)) return fail();
            v = (int32_t)u;
            return true;
        }
        case 0xCD: {
            uint32_t u = 0;
            if (!readU16(u)) return fail();
            v = (u <= 0x7FFFFFFF) ? (int32_t)u : (int32_t)-1;
            return u <= 0x7FFFFFFF;
        }
        case 0xD0: {
            uint32_t u = 0;
            if (!readU8(u)) return fail();
            v = (int8_t)u;
            return true;
        }
        case 0xD1: {
            uint32_t u = 0;
            if (!readU16(u)) return fail();
            v = (int16_t)u;
            return true;
        }
        case 0xD2: {
            uint32_t u = 0;
            if (!readU32(u)) return fail();
            v = (int32_t)u; // bit pattern preserves the value
            return true;
        }
        case 0xCE: {
            uint32_t u = 0;
            if (!readU32(u)) return fail();
            if (u > (uint32_t)0x7FFFFFFF) {
                return fail(); // outside the signed value model
            }
            v = (int32_t)u;
            return true;
        }
        default:
            return fail();
        }
    }

    // Floats live inside record payloads (for example format/* si fields).
    // They are never port-level packet values.
    bool readFloat(double &v) {
        if (!ok_ || pos_ >= len_) {
            return fail();
        }
        const uint8_t b = buf_[pos_++];
        if (b == 0xCA) { // float32
            uint32_t u = 0;
            // readU32 assembles big-endian: the value is the bit pattern
            if (!readU32(u)) return fail();
            float f = 0.0f;
            memcpy(&f, &u, sizeof(f));
            v = (double)f;
            return true;
        }
        if (b == 0xCB) { // float64
            uint64_t u = 0;
            if (!readU64(u)) return fail();
            memcpy(&v, &u, sizeof(v));
            return true;
        }
        return fail();
    }

    bool readStr(const char *&s, size_t &len) {
        if (peek() != Type::Str) {
            return fail();
        }
        const uint8_t b = buf_[pos_++];
        if ((b & 0xE0) == 0xA0) {
            len = b & 0x1F;
        } else if (b == 0xD9) {
            uint32_t u = 0;
            if (!readU8(u)) return fail();
            len = u;
        } else { // 0xDA
            uint32_t u = 0;
            if (!readU16(u)) return fail();
            len = u;
        }
        if (pos_ + len > len_) {
            return fail();
        }
        s = (const char *)(buf_ + pos_);
        pos_ += len;
        return true;
    }

    bool readBin(const uint8_t *&d, size_t &len) {
        if (peek() != Type::Bin) {
            return fail();
        }
        const uint8_t b = buf_[pos_++];
        uint32_t u = 0;
        if (b == 0xC4) {
            if (!readU8(u)) return fail();
        } else { // 0xC5
            if (!readU16(u)) return fail();
        }
        len = u;
        if (pos_ + len > len_) {
            return fail();
        }
        d = buf_ + pos_;
        pos_ += len;
        return true;
    }

    bool readArrayHeader(size_t &count) {
        if (!ok_ || pos_ >= len_) {
            return fail();
        }
        const uint8_t b = buf_[pos_];
        if ((b & 0xF0) == 0x90) {
            count = b & 0x0F;
            pos_++;
            return true;
        }
        if (b == 0xDC) {
            pos_++;
            uint32_t u = 0;
            if (!readU16(u)) return fail();
            count = u;
            return true;
        }
        return fail();
    }

    bool readMapHeader(size_t &count) {
        if (!ok_ || pos_ >= len_) {
            return fail();
        }
        const uint8_t b = buf_[pos_];
        if ((b & 0xF0) == 0x80) {
            count = b & 0x0F;
            pos_++;
            return true;
        }
        if (b == 0xDE) {
            pos_++;
            uint32_t u = 0;
            if (!readU16(u)) return fail();
            count = u;
            return true;
        }
        return fail();
    }

    // Skips one complete value (recursion depth is bounded by nesting,
    // which bounded buffers keep tiny)
    bool skip() {
        const Type t = peek();
        switch (t) {
        case Type::Nil: return readNil();
        case Type::Bool: { bool b; return readBool(b); }
        case Type::Int: { int32_t i; return readInt(i); }
        case Type::Float: { double d; return readFloat(d); }
        case Type::Str: { const char *s; size_t l; return readStr(s, l); }
        case Type::Bin: { const uint8_t *d; size_t l; return readBin(d, l); }
        case Type::Array: {
            size_t n = 0;
            if (!readArrayHeader(n)) return fail();
            for (size_t i = 0; i < n; i++) {
                if (!skip()) return fail();
            }
            return true;
        }
        case Type::Map: {
            size_t n = 0;
            if (!readMapHeader(n)) return fail();
            for (size_t i = 0; i < n; i++) {
                if (!skip() || !skip()) return fail();
            }
            return true;
        }
        default:
            return fail();
        }
    }

private:
    bool readU8(uint32_t &v) {
        if (!ok_ || pos_ >= len_) return fail();
        v = buf_[pos_++];
        return true;
    }
    bool readU16(uint32_t &v) {
        uint32_t hi = 0, lo = 0;
        if (!readU8(hi) || !readU8(lo)) return fail();
        v = (hi << 8) | lo;
        return true;
    }
    bool readU32(uint32_t &v) {
        uint32_t a = 0, b = 0, c = 0, d = 0;
        if (!readU8(a) || !readU8(b) || !readU8(c) || !readU8(d)) return fail();
        v = (a << 24) | (b << 16) | (c << 8) | d;
        return true;
    }
    bool readU64(uint64_t &v) {
        uint32_t hi = 0, lo = 0;
        if (!readU32(hi) || !readU32(lo)) return fail();
        v = ((uint64_t)hi << 32) | lo;
        return true;
    }
    bool fail() {
        ok_ = false;
        return false;
    }
    Type failType() {
        ok_ = false;
        return Type::Invalid;
    }

    const uint8_t *buf_;
    size_t len_;
    size_t pos_;
    bool ok_;
};

} // namespace MsgPack

#endif // MICROFLO_MSGPACK_H
