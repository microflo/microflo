/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 * MicroFlo may be freely distributed under the MIT license
 *
 * Display formatting (volvelle components.md §4, the format group): schema-driven
 * rendering of MsgPack records into display strings for the 256-glyph
 * renderer. Field types: s (sanitized string), i (plain decimal), si
 * (3 significant digits, SI prefixes k/M/G), t (unix-seconds age cue
 * against the latched now). Errors use the standard error envelope.
 */

#ifndef MICROFLO_COMPONENTS_FORMAT_H
#define MICROFLO_COMPONENTS_FORMAT_H

#include "microflo/component.hpp"
#include "microflo/msgpack.hpp"
#include <stdio.h>
#include <string.h>

namespace MicroFlo {
namespace Components {

namespace format_detail {

const int MAX_FIELDS = 16;

enum class FieldType : uint8_t {
    Str,     // 's' and type-less: ASCII-sanitized string
    Int,     // 'i': plain decimal
    Si,      // 'si': 3 significant digits, SI prefixes
    Age      // 't': unix-seconds age cue
};

struct Field {
    char key[24];
    FieldType type;
};

// Parses "key|key:type|..." into fields. Returns false on unparseable schema.
inline bool parseSchema(const Packet &schemaPacket, Field *fields, int &count)
{
    count = 0;
    if (!schemaPacket.isStr()) {
        return false;
    }
    const char *s = schemaPacket.asStr();
    const size_t len = schemaPacket.strLength();
    if (len == 0) {
        return false;
    }
    size_t pos = 0;
    while (pos <= len) {
        if (count >= MAX_FIELDS) {
            return false;
        }
        // Field text runs to the next '|' or end
        size_t end = pos;
        while (end < len && s[end] != '|') {
            end++;
        }
        const size_t flen = end - pos;
        if (flen == 0) {
            return false;
        }
        // "key" or "key:type"
        const char *f = s + pos;
        const void *colon = memchr(f, ':', flen);
        size_t keyLen = colon ? (size_t)((const char *)colon - f) : flen;
        FieldType type = FieldType::Str;
        if (colon) {
            const size_t typeLen = flen - keyLen - 1;
            const char *t = (const char *)colon + 1;
            if (typeLen == 1 && t[0] == 's') {
                type = FieldType::Str;
            } else if (typeLen == 1 && t[0] == 'i') {
                type = FieldType::Int;
            } else if (typeLen == 2 && t[0] == 's' && t[1] == 'i') {
                type = FieldType::Si;
            } else if (typeLen == 1 && t[0] == 't') {
                type = FieldType::Age;
            } else {
                return false; // unparseable schema
            }
        }
        if (keyLen == 0 || keyLen >= sizeof(fields[count].key)) {
            return false;
        }
        memcpy(fields[count].key, f, keyLen);
        fields[count].key[keyLen] = '\0';
        fields[count].type = type;
        count++;
        if (end >= len) {
            break;
        }
        pos = end + 1;
    }
    return count > 0;
}

// ASCII-sanitizes into @out (for the 256-glyph renderer): control
// characters dropped, tab folded to space, non-ASCII code points rendered
// as one '?' each (multi-byte UTF-8 sequences collapse to a single '?')
inline size_t sanitize(char *out, size_t cap, const char *s, size_t len)
{
    size_t n = 0;
    size_t i = 0;
    while (i < len && n + 1 < cap) {
        const unsigned char c = (unsigned char)s[i];
        if (c == '\t') {
            out[n++] = ' ';
            i++;
        } else if (c < 0x20 || c == 0x7F) {
            i++; // control characters dropped
        } else if (c < 0x80) {
            out[n++] = (char)c;
            i++;
        } else {
            // Consume the whole UTF-8 code point, emit one '?'
            size_t seq = 1;
            if ((c & 0xE0) == 0xC0) {
                seq = 2;
            } else if ((c & 0xF0) == 0xE0) {
                seq = 3;
            } else if ((c & 0xF8) == 0xF0) {
                seq = 4;
            }
            out[n++] = '?';
            i += seq;
        }
    }
    out[n] = '\0';
    return n;
}

inline void formatInt(char *out, size_t cap, int32_t v)
{
    snprintf(out, cap, "%d", (int)v);
}

// 3 significant digits with SI prefixes k/M/G
inline void formatSi(char *out, size_t cap, double value)
{
    const char *prefixes[] = { "", "k", "M", "G" };
    const bool negative = value < 0;
    double mag = negative ? -value : value;
    int idx = 0;
    while (mag >= 1000.0 && idx < 3) {
        mag /= 1000.0;
        idx++;
    }
    char mantissa[24];
    snprintf(mantissa, sizeof(mantissa), "%.3g", mag);
    // Guard against rounding up to the next magnitude (for example 999.999k)
    while (mag >= 1000.0 && idx < 3) {
        mag /= 1000.0;
        idx++;
        snprintf(mantissa, sizeof(mantissa), "%.3g", mag);
    }
    snprintf(out, cap, "%s%s%s", negative ? "-" : "", mantissa, prefixes[idx]);
}

// Age cue against the latched now (unix seconds). now == 0 means no clock
inline void formatAge(char *out, size_t cap, int32_t seconds, int32_t now)
{
    if (now == 0) {
        snprintf(out, cap, "--");
        return;
    }
    const int32_t diff = now - seconds;
    if (diff < 60) {
        snprintf(out, cap, "now");
    } else if (diff < 3600) {
        snprintf(out, cap, "%d min", (int)(diff / 60));
    } else if (diff < 86400) {
        snprintf(out, cap, "%d h", (int)(diff / 3600));
    } else {
        snprintf(out, cap, "%d d", (int)(diff / 86400));
    }
}

// Renders one MsgPack value per the field type. Returns false when the
// value type is incompatible with the field (rendered as "--").
inline bool renderField(const Field &field, MsgPack::Reader &r, int32_t now,
                        char *out, size_t cap)
{
    switch (field.type) {
    case FieldType::Str: {
        switch (r.peek()) {
        case MsgPack::Type::Str: {
            const char *s = 0;
            size_t len = 0;
            if (!r.readStr(s, len)) {
                return false;
            }
            sanitize(out, cap, s, len);
            return true;
        }
        case MsgPack::Type::Int: {
            int32_t v = 0;
            if (!r.readInt(v)) {
                return false;
            }
            formatInt(out, cap, v);
            return true;
        }
        case MsgPack::Type::Bool: {
            bool b = false;
            if (!r.readBool(b)) {
                return false;
            }
            snprintf(out, cap, b ? "true" : "false");
            return true;
        }
        default:
            return false;
        }
    }
    case FieldType::Int: {
        int32_t v = 0;
        if (r.peek() == MsgPack::Type::Int && r.readInt(v)) {
            formatInt(out, cap, v);
            return true;
        }
        return false;
    }
    case FieldType::Si: {
        if (r.peek() == MsgPack::Type::Int) {
            int32_t v = 0;
            if (!r.readInt(v)) {
                return false;
            }
            formatSi(out, cap, (double)v);
            return true;
        }
        if (r.peek() == MsgPack::Type::Float) {
            double d = 0;
            if (!r.readFloat(d)) {
                return false;
            }
            formatSi(out, cap, d);
            return true;
        }
        return false;
    }
    case FieldType::Age: {
        int32_t v = 0;
        if (r.peek() == MsgPack::Type::Int && r.readInt(v)) {
            formatAge(out, cap, v, now);
            return true;
        }
        return false;
    }
    }
    return false;
}

} // namespace format_detail

// format/Record: schema-driven display formatting of one record
const PortMeta RecordPorts[] = {
    { "schema",    WireType::Str,   PortDisposition::Latch },
    { "now",       WireType::Int,   PortDisposition::Latch },
    { "raw",       WireType::Bytes, PortDisposition::Trigger },
    { "formatted", WireType::Bytes, PortDisposition::Trigger },
    { "error",     WireType::Bytes, PortDisposition::Trigger },
};
const ComponentMeta RecordMeta = {
    "format/Record", "Applies SI prefixes, 3-sig-digit precision, age cues and ASCII sanitization",
    3, 2, RecordPorts
};
class Record : public TriggeredComponent<3> {
public:
    Record() : TriggeredComponent<3>(RecordMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        format_detail::Field fields[format_detail::MAX_FIELDS];
        int fieldCount = 0;
        if (!format_detail::parseSchema(latched(0, Packet()), fields, fieldCount)) {
            emitError(ErrorCode::ERR_BAD_INPUT, "unparseable schema");
            return;
        }
        if (!in.isBytes()) {
            emitError(ErrorCode::ERR_BAD_INPUT, "record is not a Bytes packet");
            return;
        }
        MsgPack::Reader r(in.asBytes(), in.bytesLength());
        size_t pairs = 0;
        if (!r.readMapHeader(pairs)) {
            emitError(ErrorCode::ERR_BAD_INPUT, "record is not a MsgPack map");
            return;
        }

        // Collect the record's fields into a lookup (bounded by the map's
        // own size, capped to keep static memory bounded)
        struct Entry {
            char key[24];
            MsgPack::Type type;
            size_t offset; // value byte offset within the record payload
        };
        Entry entries[format_detail::MAX_FIELDS];
        int entryCount = 0;
        for (size_t i = 0; i < pairs; i++) {
            const char *k = 0;
            size_t klen = 0;
            const bool keyOk = r.readStr(k, klen);
            if (!keyOk || !r.skip()) {
                emitError(ErrorCode::ERR_BAD_INPUT, "record is malformed");
                return;
            }
            if (entryCount < format_detail::MAX_FIELDS) {
                Entry &e = entries[entryCount];
                const size_t copyLen = klen < sizeof(e.key) - 1 ? klen : sizeof(e.key) - 1;
                memcpy(e.key, k, copyLen);
                e.key[copyLen] = '\0';
                e.type = MsgPack::Type::Invalid;
                e.offset = 0;
                entryCount++;
            }
            // Fields outside the schema are dropped by the lookup below
        }

        // Re-walk to capture value types/offsets for schema keys
        MsgPack::Reader r2(in.asBytes(), in.bytesLength());
        size_t pairs2 = 0;
        r2.readMapHeader(pairs2);
        for (size_t i = 0; i < pairs2; i++) {
            const char *k = 0;
            size_t klen = 0;
            r2.readStr(k, klen);
            const size_t valueAt = r2.position();
            // Which entry?
            for (int e = 0; e < entryCount; e++) {
                if (strlen(entries[e].key) == klen && memcmp(entries[e].key, k, klen) == 0) {
                    entries[e].type = r2.peek();
                    entries[e].offset = valueAt;
                    break;
                }
            }
            r2.skip();
        }

        // Render the schema fields
        MsgPack::Writer w(outBuf_, sizeof(outBuf_));
        w.putMapHeader((size_t)fieldCount);
        const Packet nowPacket = latched(1, Packet::makeInt(0));
        const int32_t now = nowPacket.isInt() ? nowPacket.asInt() : 0;
        for (int f = 0; f < fieldCount; f++) {
            w.putStr(fields[f].key, strlen(fields[f].key));
            char display[32];
            bool rendered = false;
            for (int e = 0; e < entryCount; e++) {
                if (strcmp(entries[e].key, fields[f].key) != 0 || entries[e].type == MsgPack::Type::Invalid) {
                    continue;
                }
                MsgPack::Reader vr(in.asBytes() + entries[e].offset, in.bytesLength() - entries[e].offset);
                rendered = format_detail::renderField(fields[f], vr, now, display, sizeof(display));
                break;
            }
            if (!rendered) {
                snprintf(display, sizeof(display), "--");
            }
            w.putStr(display, strlen(display));
        }
        if (!w.ok()) {
            emitError(ErrorCode::ERR_LIMIT, "formatted record exceeds the packet limit");
            return;
        }
        send(Packet::makeBytes(outBuf_, w.size()), outPortIndex("formatted"));
    }

private:
    void emitError(uint8_t code, const char *message) {
        send(Packet::makeError(code, metaTable().name, message), outPortIndex("error"));
    }

    uint8_t outBuf_[MICROFLO_MAX_PACKET_BYTES];
};

// format/Table: paged tab-separated rendering of a row array
const PortMeta TablePorts[] = {
    { "schema",   WireType::Str,   PortDisposition::Latch },
    { "offset",   WireType::Int,   PortDisposition::Latch },
    { "count",    WireType::Int,   PortDisposition::Latch },
    { "rows",     WireType::Bytes, PortDisposition::Trigger },
    { "snapshot", WireType::Bytes, PortDisposition::Trigger },
    { "error",    WireType::Bytes, PortDisposition::Trigger },
};
const ComponentMeta TableMeta = {
    "format/Table", "Renders paged tab-separated rows from a MsgPack row array",
    4, 2, TablePorts
};
class Table : public TriggeredComponent<4> {
public:
    Table() : TriggeredComponent<4>(TableMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        format_detail::Field fields[format_detail::MAX_FIELDS];
        int fieldCount = 0;
        if (!format_detail::parseSchema(latched(0, Packet()), fields, fieldCount)) {
            emitError(ErrorCode::ERR_BAD_INPUT, "unparseable schema");
            return;
        }
        if (!in.isBytes()) {
            emitError(ErrorCode::ERR_BAD_INPUT, "rows is not a Bytes packet");
            return;
        }
        MsgPack::Reader r(in.asBytes(), in.bytesLength());
        size_t total = 0;
        if (!r.readArrayHeader(total)) {
            emitError(ErrorCode::ERR_BAD_INPUT, "rows is not a MsgPack array");
            return;
        }
        const Packet offsetPacket = latched(1, Packet::makeInt(0));
        const Packet countPacket = latched(2, Packet::makeInt(10));
        const int32_t offset = offsetPacket.isInt() ? offsetPacket.asInt() : 0;
        const int32_t count = countPacket.isInt() ? countPacket.asInt() : 10;

        MsgPack::Writer w(outBuf_, sizeof(outBuf_));
        w.putMapHeader(3);
        w.putStr("rows", 4);

        // Page through the rows. The first pass sizes the page, then each row
        // is rendered. Page row count needs to be known for the array header.
        size_t pageStart = offset > 0 ? (size_t)offset : 0;
        if (pageStart > total) {
            pageStart = total;
        }
        const size_t pageEnd = (count < 0) ? total : (pageStart + (size_t)count < total ? pageStart + (size_t)count : total);
        const size_t pageRows = pageEnd > pageStart ? pageEnd - pageStart : 0;
        w.putArrayHeader(pageRows);

        // Skip to the page start, then render each row tab-separated
        for (size_t i = 0; i < total; i++) {
            const size_t rowAt = r.position();
            if (!r.skip()) {
                emitError(ErrorCode::ERR_BAD_INPUT, "rows are malformed");
                return;
            }
            if (i < pageStart || i >= pageEnd) {
                continue;
            }
            MsgPack::Reader row(in.asBytes() + rowAt, in.bytesLength() - rowAt);
            size_t pairs = 0;
            if (!row.readMapHeader(pairs)) {
                emitError(ErrorCode::ERR_BAD_INPUT, "row is not a MsgPack map");
                return;
            }
            char line[MICROFLO_MAX_STR_BYTES * format_detail::MAX_FIELDS];
            size_t used = 0;
            for (int f = 0; f < fieldCount; f++) {
                if (f > 0 && used + 1 < sizeof(line)) {
                    line[used++] = '\t';
                }
                char cell[32];
                if (!renderRowCell(fields[f], row, pairs, cell, sizeof(cell))) {
                    snprintf(cell, sizeof(cell), "--");
                }
                const size_t cellLen = strlen(cell);
                if (used + cellLen < sizeof(line)) {
                    memcpy(line + used, cell, cellLen);
                    used += cellLen;
                }
            }
            line[used] = '\0';
            w.putStr(line, used);
        }

        w.putStr("offset", 6);
        w.putInt(offset);
        w.putStr("total", 5);
        w.putInt((int32_t)total);
        if (!w.ok()) {
            emitError(ErrorCode::ERR_LIMIT, "snapshot exceeds the packet limit");
            return;
        }
        send(Packet::makeBytes(outBuf_, w.size()), outPortIndex("snapshot"));
    }

private:
    // Renders one cell from a row map positioned at its first pair
    bool renderRowCell(const format_detail::Field &field, MsgPack::Reader row,
                       size_t pairs, char *out, size_t cap)
    {
        for (size_t i = 0; i < pairs; i++) {
            const char *k = 0;
            size_t klen = 0;
            if (!row.readStr(k, klen)) {
                return false;
            }
            if (klen == strlen(field.key) && memcmp(k, field.key, klen) == 0) {
                // Age cues in tables render against offset 0 (no clock wired)
                return format_detail::renderField(field, row, 0, out, cap);
            }
            if (!row.skip()) {
                return false;
            }
        }
        return false; // key absent
    }

    void emitError(uint8_t code, const char *message) {
        send(Packet::makeError(code, metaTable().name, message), outPortIndex("error"));
    }

    uint8_t outBuf_[MICROFLO_MAX_PACKET_BYTES];
};

} // namespace Components
} // namespace MicroFlo

#endif // MICROFLO_COMPONENTS_FORMAT_H
