/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 * MicroFlo may be freely distributed under the MIT license
 *
 * Text utilities (the text group). Generic, bounded-memory operators on
 * the Str/Bytes value model: splitting, lexical scanning, trimming,
 * prefix matching, joining and formatting. They know nothing about any
 * particular file format or grammar — structural decisions belong to
 * graphs composed from them.
 *
 * Emit-on-latch: where a component's output is a pure function of its
 * latched inputs (no trigger), it emits on latch when the outport is
 * wired. This is the declarative form of "compute as soon as the inputs
 * are complete", and keeps small graphs feedback-free.
 *
 * Errors use the standard error envelope (Bytes MsgPack
 * [code, source, message]).
 */

#ifndef MICROFLO_COMPONENTS_TEXT_H
#define MICROFLO_COMPONENTS_TEXT_H

#include "microflo/component.hpp"
#include "microflo/msgpack.hpp"
#include <string.h>

namespace MicroFlo {
namespace Components {

namespace text_detail {

inline bool isWs(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}
inline bool isIdentStart(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
        || (c >= '0' && c <= '9') || c == '_' || c == '/';
}
inline bool isIdentChar(char c) {
    return isIdentStart(c) || c == '-';
}
inline bool isDigit(char c) {
    return c >= '0' && c <= '9';
}

// One token in the generic lexical vocabulary shared by Scan users.
struct Token {
    const char *kind;
    size_t start; // byte offset into the scanned text
    size_t len;
    bool isBin;   // value carried as raw bytes (string/json literals)
};

// Scans one token at *pos in [buf, buf+len), advancing *pos past it.
// Whitespace between tokens is skipped. Lexical classes are generic and
// format-free: identifiers [A-Za-z_/-] with [0-9A-Za-z_/-] continuation,
// single-character punctuation, single-quoted strings (backslash escapes),
// JSON literals (numbers, {..}, [..], double-quoted strings — balanced
// scanning), with errors reported as an error token so callers can
// surface them.
inline Token scanToken(const char *buf, size_t len, size_t *pos)
{
    Token t;
    t.kind = "end";
    t.start = 0;
    t.len = 0;
    t.isBin = false;
    if (!pos || !buf) {
        return t;
    }
    size_t p = *pos;
    while (p < len && isWs(buf[p])) {
        p++;
    }
    if (p >= len) {
        *pos = p;
        return t; // end
    }
    const char c = buf[p];
    t.start = p;
    if (c == '#') {
        // Shell-style comment: runs to the end of the text
        p = len;
        t.kind = "comment";
        t.len = p - t.start;
        t.isBin = true;
    } else if (isDigit(c) || (c == '-' && p + 1 < len && (isDigit(buf[p + 1]) || buf[p + 1] == '.'))) {
        // JSON number literal (signed decimal, optional fraction and
        // exponent). Scanned with a strict grammar; malformed sequences
        // fall back to the identifier class.
        size_t q = p;
        if (buf[q] == '-') {
            q++;
        }
        while (q < len && isDigit(buf[q])) {
            q++;
        }
        bool ok = q > t.start;
        if (ok && q < len && buf[q] == '.') {
            q++;
            const size_t frac = q;
            while (q < len && isDigit(buf[q])) {
                q++;
            }
            ok = q > frac;
        }
        if (ok && q < len && (buf[q] == 'e' || buf[q] == 'E')) {
            q++;
            if (q < len && (buf[q] == '+' || buf[q] == '-')) {
                q++;
            }
            const size_t exp = q;
            while (q < len && isDigit(buf[q])) {
                q++;
            }
            ok = q > exp;
        }
        if (ok) {
            t.kind = "json";
            t.len = q - t.start;
            t.isBin = true;
            *pos = q;
            return t;
        }
        // not a valid number: scan as identifier
        p = t.start;
        while (p < len && isIdentChar(buf[p])) {
            p++;
        }
        t.kind = "ident";
        t.len = p - t.start;
    } else if (isIdentStart(c)) {
        while (p < len && isIdentChar(buf[p])) {
            p++;
        }
        t.kind = "ident";
        t.len = p - t.start;
    } else if (c == '\'') {
        p++;
        bool closed = false;
        while (p < len) {
            if (buf[p] == '\\') {
                p += (p + 1 < len) ? 2 : 1;
                continue;
            }
            if (buf[p] == '\'') {
                p++;
                closed = true;
                break;
            }
            p++;
        }
        if (!closed) {
            t.kind = "error";
            t.len = len - t.start;
        } else {
            t.kind = "string";
            t.len = p - t.start;
            t.isBin = true;
        }
    } else if (c == '{' || c == '[' || c == '"') {
        const bool object = (c == '{' || c == '[');
        p++;
        int depth = 1;
        while (p < len) {
            const char d = buf[p];
            if (object) {
                if (d == '"' || d == '\'') {
                    const char quote = d;
                    p++;
                    while (p < len && buf[p] != quote) {
                        if (buf[p] == '\\') {
                            p++;
                        }
                        p++;
                    }
                    if (p >= len) {
                        break;
                    }
                } else if (d == '{' || d == '[') {
                    depth++;
                } else if (d == '}' || d == ']') {
                    depth--;
                }
                if (depth == 0) {
                    p++;
                    break;
                }
            } else if (d == '"' || d == '\'') {
                const char quote = d;
                p++;
                while (p < len && buf[p] != quote) {
                    if (buf[p] == '\\') {
                        p++;
                    }
                    p++;
                }
                if (p < len) {
                    p++;
                }
                break;
            }
            p++;
        }
        if (object && depth != 0) {
            t.kind = "error";
            t.len = p - t.start;
        } else {
            t.kind = "json";
            t.len = p - t.start;
            t.isBin = true;
        }
    } else if (strchr(":()[],=.-<>|", c)) {
        p++;
        t.kind = "punct";
        t.len = 1;
    } else {
        p++;
        t.kind = "error";
        t.len = 1;
    }
    *pos = p;
    return t;
}

// Text components treat Bytes packets as their raw payload, so bin token
// values from text/Scan (single-quoted and JSON literals) flow through
// text pipelines without re-encoding.
inline bool textOf(const Packet &in, const char *&s, size_t &len)
{
    if (in.isStr()) {
        s = in.asStr();
        len = in.strLength();
        return true;
    }
    if (in.isBytes()) {
        s = (const char *)in.asBytes();
        len = in.bytesLength();
        return true;
    }
    return false;
}

// Emits the Scan token record {kind, value}
inline Packet tokenRecord(const Token &t, const char *buf)
{
    uint8_t buf_[MICROFLO_MAX_PACKET_BYTES];
    MsgPack::Writer w(buf_, sizeof(buf_));
    w.putMapHeader(3);
    w.putStr("kind", 4);
    w.putStr(t.kind, strlen(t.kind));
    w.putStr("value", 5);
    if (t.isBin) {
        w.putBin((const uint8_t *)buf + t.start, t.len);
    } else {
        w.putStr(buf + t.start, t.len);
    }
    w.putStr("bin", 3);
    w.putBool(t.isBin);
    if (!w.ok()) {
        return Packet::makeError(ErrorCode::ERR_LIMIT, "text/Scan", "token exceeds the packet limit");
    }
    return Packet::makeBytes(buf_, w.size());
}

} // namespace text_detail

// text/Lines: buffers appended text chunks and streams one complete line
// per next trigger. Complete lines accumulate in a 2048-byte queue; a
// trailing partial line is held until the end trigger. A single line over
// the 255-byte Str limit is an error envelope, and the line is dropped
// (scanning resumes at the next newline).
const PortMeta TextLinesPorts[] = {
    { "append", WireType::Str,   PortDisposition::Trigger },
    { "end",    WireType::Bang,  PortDisposition::Trigger },
    { "next",   WireType::Bang,  PortDisposition::Trigger },
    { "line",   WireType::Str,   PortDisposition::Trigger },
    { "done",   WireType::Bool,  PortDisposition::Trigger },
    { "error",  WireType::Bytes, PortDisposition::Trigger },
};
const ComponentMeta TextLinesMeta = {
    "text/Lines", "Buffers text chunks and streams one complete line per next trigger",
    3, 3, TextLinesPorts
};
class TextLines : public TriggeredComponent<3> {
public:
    TextLines() : TriggeredComponent<3>(TextLinesMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        if (port == 2) { // next
            emitNext();
            return;
        }
        if (port == 1) { // end
            endReceived_ = true;
            return;
        }
        // append
        if (!in.isStr()) {
            return;
        }
        compact();
        const char *s = in.asStr();
        const size_t n = in.strLength();
        if (used_ + n > sizeof(buf_)) {
            send(Packet::makeError(ErrorCode::ERR_LIMIT, metaTable().name, "line queue exceeds 2048 bytes"),
                 outPortIndex("error"));
            return;
        }
        memcpy(buf_ + used_, s, n);
        used_ += n;
        doneSent_ = false;
    }

private:
    void compact() {
        if (start_ > 0) {
            memmove(buf_, buf_ + start_, used_ - start_);
            used_ -= start_;
            start_ = 0;
        }
    }
    void emitNext() {
        const char *nl = (const char *)memchr(buf_ + start_, '\n', used_ - start_);
        if (nl) {
            const size_t len = (size_t)(nl - (buf_ + start_));
            if (len > MICROFLO_MAX_STR_BYTES) {
                send(Packet::makeError(ErrorCode::ERR_LIMIT, metaTable().name, "line exceeds 255 bytes"),
                     outPortIndex("error"));
            } else {
                send(Packet::makeStr(buf_ + start_, len), outPortIndex("line"));
            }
            start_ += len + 1;
            return;
        }
        if (!endReceived_) {
            return; // waiting for more text
        }
        const size_t len = used_ - start_;
        if (len > 0) {
            if (len > MICROFLO_MAX_STR_BYTES) {
                send(Packet::makeError(ErrorCode::ERR_LIMIT, metaTable().name, "line exceeds 255 bytes"),
                     outPortIndex("error"));
            } else {
                send(Packet::makeStr(buf_ + start_, len), outPortIndex("line"));
            }
            start_ = used_;
            return; // done fires on the next trigger, after the line is consumed
        }
        // done is one-shot: extra next triggers after end stay silent
        if (!doneSent_) {
            doneSent_ = true;
            send(Packet::makeBool(true), outPortIndex("done"));
        }
    }

    char buf_[2048];
    size_t used_ = 0;
    size_t start_ = 0;
    bool endReceived_ = false;
    bool doneSent_ = false;
};

// text/Split: streams fields out of the latched text, one per next.
// delim is the field separator; an empty or never-latched delim splits
// on runs of whitespace and drops empty fields. With a delimiter the
// full delimiter string (possibly multi-character) is matched;
// empty fields are dropped. A non-empty nest latch makes separators
// inside quoted spans or brackets inert. Cursor state resets when text
// is re-latched.
const PortMeta TextSplitPorts[] = {
    { "text",  WireType::Str,  PortDisposition::Latch },
    { "delim", WireType::Str,  PortDisposition::Latch },
    { "nest",  WireType::Str,  PortDisposition::Latch },
    { "next",  WireType::Bang, PortDisposition::Trigger },
    { "field", WireType::Str,  PortDisposition::Trigger },
    { "done",  WireType::Bool, PortDisposition::Trigger },
};
const ComponentMeta TextSplitMeta = {
    "text/Split", "Streams fields out of latched text, one per next trigger",
    4, 2, TextSplitPorts
};
class TextSplit : public TriggeredComponent<4> {
public:
    TextSplit() : TriggeredComponent<4>(TextSplitMeta) {}
    virtual void onLatched(MicroFlo::PortId port, Packet in) {
        (void)port;
        (void)in;
        pos_ = 0;
        doneSent_ = false;
    }
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)in;
        if (port != 3) {
            return; // next
        }
        const Packet text = latched(0, Packet());
        if (!text.isStr()) {
            send(Packet::makeBool(true), outPortIndex("done"));
            return;
        }
        const Packet delimPacket = latched(1, Packet());
        const bool whitespaceMode = !delimPacket.isStr() || delimPacket.strLength() == 0;
        const char *t = text.asStr();
        const size_t len = text.strLength();
        const char *d = whitespaceMode ? 0 : delimPacket.asStr();
        const size_t dlen = whitespaceMode ? 0 : delimPacket.strLength();
        // Nest mode: separators inside single/double-quoted spans or
        // bracketed ([({) regions do not split. Enabled by a non-empty
        // nest latch.
        const Packet nestPacket = latched(2, Packet());
        const bool nestMode = nestPacket.isStr() && nestPacket.strLength() > 0;

        while (pos_ < len) {
            // Find the field start: skip separators (runs of whitespace,
            // or top-level delimiters)
            size_t start = pos_;
            while (start < len) {
                if (whitespaceMode) {
                    if (!text_detail::isWs(t[start])) {
                        break;
                    }
                    start++;
                } else if (nestMode) {
                    if (t[start] != d[0]
                        || !(dlen == 1 || (start + dlen <= len && memcmp(t + start, d, dlen) == 0))) {
                        break;
                    }
                    start += dlen;
                } else {
                    break;
                }
            }
            if (start >= len) {
                break;
            }
            // Find the field end: the next separator, skipping quoted and
            // bracketed spans in nest mode
            size_t end = len;
            int depth = 0;
            char quote = 0;
            for (size_t i = start; i < len; i++) {
                const char c = t[i];
                if (nestMode) {
                    if (quote) {
                        if (c == '\\' && i + 1 < len) {
                            i++;
                        } else if (c == quote) {
                            quote = 0;
                        }
                        continue;
                    }
                    if (c == '\'' || c == '"') {
                        quote = c;
                        continue;
                    }
                    if (c == '(' || c == '[' || c == '{') {
                        depth++;
                        continue;
                    }
                    if (c == ')' || c == ']' || c == '}') {
                        if (depth > 0) {
                            depth--;
                        }
                        continue;
                    }
                    if (depth > 0) {
                        continue;
                    }
                }
                if (whitespaceMode) {
                    if (text_detail::isWs(c)) {
                        end = i;
                        break;
                    }
                } else if (c == d[0] && (dlen == 1 || (i + dlen <= len && memcmp(t + i, d, dlen) == 0))) {
                    end = i;
                    break;
                }
            }
            // Advance past the delimiter; empty fields are dropped
            pos_ = end < len ? end + dlen : len;
            if (end > start) {
                send(Packet::makeStr(t + start, end - start), outPortIndex("field"));
                return;
            }
        }
        // done is one-shot per latched text: extra next triggers stay
        // silent so spurious pacing triggers cannot cascade
        if (!doneSent_) {
            doneSent_ = true;
            send(Packet::makeBool(true), outPortIndex("done"));
        }
    }

private:
    size_t pos_ = 0;
    bool doneSent_ = false;
};

// text/Scan: a lexical cursor over latched text. Each next trigger
// produces one token as a {kind, value} MsgPack record: "ident"
// ([A-Za-z_/-] start, [0-9A-Za-z_/-] body, value Str), "punct" (single
// character, value Str), "string" (single-quoted literal incl. quotes,
// value Bytes) or "json" (numbers and balanced JSON literals, value
// Bytes). Whitespace between tokens is skipped. Exhaustion yields kind
// "end"; a malformed token yields kind "error" with a message and the
// scan continues past it.
const PortMeta TextScanPorts[] = {
    { "text", WireType::Str,  PortDisposition::Latch },
    { "next", WireType::Bang, PortDisposition::Trigger },
    { "out",  WireType::Bytes, PortDisposition::Trigger },
};
const ComponentMeta TextScanMeta = {
    "text/Scan", "Streams lexical tokens out of latched text as {kind, value} records",
    2, 1, TextScanPorts
};
class TextScan : public TriggeredComponent<2> {
public:
    TextScan() : TriggeredComponent<2>(TextScanMeta) {}
    virtual void onLatched(MicroFlo::PortId port, Packet in) {
        (void)port;
        (void)in;
        pos_ = 0;
    }
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)in;
        if (port != 1) {
            return; // next
        }
        const Packet text = latched(0, Packet());
        if (!text.isStr()) {
            send(text_detail::tokenRecord(text_detail::Token(), 0), outPortIndex("out"));
            return;
        }
        const char *t = text.asStr();
        const size_t len = text.strLength();
        text_detail::Token tok = text_detail::scanToken(t, len, &pos_);
        send(text_detail::tokenRecord(tok, t), outPortIndex("out"));
    }

private:
    size_t pos_ = 0;
};

// text/Trim: strips latched trim characters from both ends. chars
// default to the whitespace set when empty or never latched.
const PortMeta TextTrimPorts[] = {
    { "chars", WireType::Str,  PortDisposition::Latch },
    { "in",    WireType::Str,  PortDisposition::Trigger },
    { "out",   WireType::Str,  PortDisposition::Trigger },
};
const ComponentMeta TextTrimMeta = {
    "text/Trim", "Strips latched trim characters from both ends of in",
    2, 1, TextTrimPorts
};
class TextTrim : public TriggeredComponent<2> {
public:
    TextTrim() : TriggeredComponent<2>(TextTrimMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        if (!in.isStr()) {
            return;
        }
        const Packet chars = latched(0, Packet());
        const char *set = chars.isStr() ? chars.asStr() : " \t\r\n";
        const size_t setLen = chars.isStr() ? chars.strLength() : 4;
        const char *s = in.asStr();
        size_t start = 0;
        size_t end = in.strLength();
        while (start < end && memchr(set, s[start], setLen)) {
            start++;
        }
        while (end > start && memchr(set, s[end - 1], setLen)) {
            end--;
        }
        send(Packet::makeStr(s + start, end - start), outPortIndex("out"));
    }
};

// text/StartsWith: prefix matching with the remainder. rest carries the
// original value when the prefix does not match, so dispatchers can
// always take rest.
const PortMeta TextStartsWithPorts[] = {
    { "prefix", WireType::Str,  PortDisposition::Latch },
    { "value",  WireType::Str,  PortDisposition::Trigger },
    { "match",  WireType::Bool, PortDisposition::Trigger },
    { "rest",   WireType::Str,  PortDisposition::Trigger },
};
const ComponentMeta TextStartsWithMeta = {
    "text/StartsWith", "Emits match when value starts with the latched prefix, rest carries the remainder",
    2, 2, TextStartsWithPorts
};
class TextStartsWith : public TriggeredComponent<2> {
public:
    TextStartsWith() : TriggeredComponent<2>(TextStartsWithMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        if (!in.isStr()) {
            return;
        }
        const Packet prefix = latched(0, Packet());
        const char *pfx = prefix.isStr() ? prefix.asStr() : "";
        const size_t plen = prefix.isStr() ? prefix.strLength() : 0;
        const char *s = in.asStr();
        const size_t slen = in.strLength();
        const bool matched = slen >= plen && (plen == 0 || memcmp(s, pfx, plen) == 0);
        send(Packet::makeBool(matched), outPortIndex("match"));
        if (matched) {
            send(Packet::makeStr(s + plen, slen - plen), outPortIndex("rest"));
        } else {
            send(Packet::makeStr(s, slen), outPortIndex("rest"));
        }
    }
};

// text/Concat: left + right. Overflow of the 255-byte Str limit is an
// error envelope with code 4 (ERR_LIMIT).
const PortMeta TextConcatPorts[] = {
    { "left",  WireType::Str,  PortDisposition::Latch },
    { "right", WireType::Str,  PortDisposition::Trigger },
    { "out",   WireType::Str,  PortDisposition::Trigger },
    { "error", WireType::Bytes, PortDisposition::Trigger },
};
const ComponentMeta TextConcatMeta = {
    "text/Concat", "Emits left + right as one string",
    2, 2, TextConcatPorts
};
class TextConcat : public TriggeredComponent<2> {
public:
    TextConcat() : TriggeredComponent<2>(TextConcatMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        if (!in.isStr()) {
            return;
        }
        const Packet left = latched(0, Packet());
        const char *l = left.isStr() ? left.asStr() : "";
        const size_t llen = left.isStr() ? left.strLength() : 0;
        const size_t rlen = in.strLength();
        if (llen + rlen > MICROFLO_MAX_STR_BYTES) {
            send(Packet::makeError(ErrorCode::ERR_LIMIT, metaTable().name, "concatenated string exceeds 255 bytes"),
                 outPortIndex("error"));
            return;
        }
        char out[MICROFLO_MAX_STR_BYTES + 1];
        memcpy(out, l, llen);
        memcpy(out + llen, in.asStr(), rlen);
        send(Packet::makeStr(out, llen + rlen), outPortIndex("out"));
    }
};

// text/ToInt: parses a signed decimal integer. Emits the value on out
// and whether the whole (trimmed) input was consumed on valid; invalid
// input emits valid=false and no out.
const PortMeta TextToIntPorts[] = {
    { "in",    WireType::Str,  PortDisposition::Trigger },
    { "out",   WireType::Int,  PortDisposition::Trigger },
    { "valid", WireType::Bool, PortDisposition::Trigger },
};
const ComponentMeta TextToIntMeta = {
    "text/ToInt", "Parses a signed decimal integer, emitting the value and validity",
    1, 2, TextToIntPorts
};
class TextToInt : public TriggeredComponent<1> {
public:
    TextToInt() : TriggeredComponent<1>(TextToIntMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        if (!in.isStr()) {
            send(Packet::makeBool(false), outPortIndex("valid"));
            return;
        }
        const char *s = in.asStr();
        const size_t len = in.strLength();
        size_t i = 0;
        while (i < len && text_detail::isWs(s[i])) {
            i++;
        }
        bool negative = false;
        if (i < len && (s[i] == '-' || s[i] == '+')) {
            negative = s[i] == '-';
            i++;
        }
        if (i >= len || s[i] < '0' || s[i] > '9') {
            send(Packet::makeBool(false), outPortIndex("valid"));
            return;
        }
        int64_t value = 0;
        while (i < len && s[i] >= '0' && s[i] <= '9') {
            value = value * 10 + (s[i] - '0');
            if (value > 2147483647) {
                value = 2147483647;
            }
            i++;
        }
        while (i < len && text_detail::isWs(s[i])) {
            i++;
        }
        if (i != len) {
            send(Packet::makeBool(false), outPortIndex("valid"));
            return;
        }
        if (negative) {
            value = -value;
        }
        send(Packet::makeInt((int32_t)value), outPortIndex("out"));
        send(Packet::makeBool(true), outPortIndex("valid"));
    }
};

// text/FromInt: decimal rendering of a signed 32-bit integer.
const PortMeta TextFromIntPorts[] = {
    { "in",  WireType::Int, PortDisposition::Trigger },
    { "out", WireType::Str, PortDisposition::Trigger },
};
const ComponentMeta TextFromIntMeta = {
    "text/FromInt", "Renders a signed 32-bit integer as a decimal string",
    1, 1, TextFromIntPorts
};
class TextFromInt : public TriggeredComponent<1> {
public:
    TextFromInt() : TriggeredComponent<1>(TextFromIntMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        char buf[12];
        const int32_t v = in.asInt();
        snprintf(buf, sizeof(buf), "%d", (int)v);
        send(Packet::makeStr(buf), outPortIndex("out"));
    }
};

// text/Join: streams the separator-joined concatenation of Str packets as
// 255-byte chunks. Filling the internal buffer emits the accumulated bytes
// as full chunks (no done bang) and keeps appending, so arbitrarily long
// streams pass through in order; flush emits the remainder followed by
// done. Buffer capacity is MICROFLO_TEXT_JOIN_CAPACITY (2048 default;
// host tools that assemble whole documents can raise it at compile time).
#ifndef MICROFLO_TEXT_JOIN_CAPACITY
#define MICROFLO_TEXT_JOIN_CAPACITY 2048
#endif
const PortMeta TextJoinPorts[] = {
    { "sep",    WireType::Str,   PortDisposition::Latch },
    { "in",     WireType::Str,   PortDisposition::Trigger },
    { "flush",  WireType::Bang,  PortDisposition::Trigger },
    { "out",    WireType::Str,   PortDisposition::Trigger },
    { "done",   WireType::Bool,  PortDisposition::Trigger },
};
const ComponentMeta TextJoinMeta = {
    "text/Join", "Streams the separator-joined concatenation of strings in 255-byte chunks",
    3, 2, TextJoinPorts
};
class TextJoin : public TriggeredComponent<3> {
public:
    TextJoin() : TriggeredComponent<3>(TextJoinMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        if (port == 2) { // flush
            emit();
            return;
        }
        if (port != 1) {
            return; // in
        }
        if (!in.isStr()) {
            return;
        }
        const size_t n = in.strLength();
        const size_t sep = count_ > 0 ? sepLen_ : 0;
        if (used_ + sep + n > sizeof(buf_)) {
            streamOut(); // buffer full: emit what we have, then keep going
        }
        if (count_ > 0) {
            memcpy(buf_ + used_, sep_, sep);
            used_ += sep;
        }
        memcpy(buf_ + used_, in.asStr(), n);
        used_ += n;
        count_++;
    }
    virtual void onLatched(MicroFlo::PortId port, Packet in) {
        if (port == 0 && in.isStr()) {
            sepLen_ = in.strLength() < sizeof(sep_) - 1 ? in.strLength() : sizeof(sep_) - 1;
            memcpy(sep_, in.asStr(), sepLen_);
            sep_[sepLen_] = '\0';
        }
    }

private:
    // Emits the accumulated bytes as full 255-byte chunks without resetting
    void streamOut() {
        size_t pos = 0;
        while (pos < used_) {
            const size_t n = used_ - pos < MICROFLO_MAX_STR_BYTES ? used_ - pos : MICROFLO_MAX_STR_BYTES;
            send(Packet::makeStr(buf_ + pos, n), outPortIndex("out"));
            pos += n;
        }
        used_ = 0;
    }
    void emit() {
        size_t pos = 0;
        while (pos < used_) {
            const size_t n = used_ - pos < MICROFLO_MAX_STR_BYTES ? used_ - pos : MICROFLO_MAX_STR_BYTES;
            send(Packet::makeStr(buf_ + pos, n), outPortIndex("out"));
            pos += n;
        }
        send(Packet::makeBool(true), outPortIndex("done"));
        used_ = 0;
        count_ = 0;
    }

    char sep_[MICROFLO_MAX_STR_BYTES + 1];
    size_t sepLen_ = 0;
    char buf_[MICROFLO_TEXT_JOIN_CAPACITY];
    size_t used_ = 0;
    size_t count_ = 0;
};

// text/Cut: positional field access. Cuts the latched text at the
// latched single-character delimiter and emits field index (0-based,
// empty fields preserved). Index beyond the field count emits missing.
// A Bytes packet carries its raw payload as text, so token values from
// text/Scan (bin token text) can be cut without re-encoding.
const PortMeta TextCutPorts[] = {
    { "text",    WireType::Str,  PortDisposition::Latch },
    { "delim",   WireType::Str,  PortDisposition::Latch },
    { "index",   WireType::Int,  PortDisposition::Latch },
    { "cut",     WireType::Bang, PortDisposition::Trigger },
    { "out",     WireType::Str,  PortDisposition::Trigger },
    { "missing", WireType::Bool, PortDisposition::Trigger },
};
const ComponentMeta TextCutMeta = {
    "text/Cut", "Emits the index-th field of text split at delim; missing when absent",
    4, 2, TextCutPorts
};
class TextCut : public TriggeredComponent<4> {
public:
    TextCut() : TriggeredComponent<4>(TextCutMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)in;
        if (port != 3) {
            return; // cut
        }
        const Packet text = latched(0, Packet());
        const Packet delim = latched(1, Packet());
        const Packet index = latched(2, Packet::makeInt(0));
        const char *t = 0;
        size_t len = 0;
        const char *d0 = 0;
        size_t d0len = 0;
        text_detail::textOf(text, t, len);
        text_detail::textOf(delim, d0, d0len);
        if (!t || !d0 || d0len != 1) {
            send(Packet::makeBool(true), outPortIndex("missing"));
            return;
        }
        const char d = d0[0];
        const int32_t want = index.asInt();
        size_t start = 0;
        int32_t field = 0;
        while (true) {
            const char *hit = (const char *)memchr(t + start, d, len - start);
            const size_t end = hit ? (size_t)(hit - t) : len;
            if (field == want) {
                send(Packet::makeStr(t + start, end - start), outPortIndex("out"));
                return;
            }
            if (!hit) {
                break;
            }
            start = end + 1;
            field++;
        }
        send(Packet::makeBool(true), outPortIndex("missing"));
    }
};

// text/Dispatch: matches a value against a latched prefix table and
// routes by the first match. The table is a pipe-separated Str
// ("p1|p2|..."), the same convention as format/* schemas. rest carries
// the remainder after the matched prefix; on no match it carries the
// original value. index is the 0-based match position (emitted only on
// match); none fires on no match. Generic command/route dispatching.
const PortMeta DispatchPorts[] = {
    { "table", WireType::Str,  PortDisposition::Latch },
    { "value", WireType::Str,  PortDisposition::Trigger },
    { "rest",  WireType::Str,  PortDisposition::Trigger },
    { "index", WireType::Int,  PortDisposition::Trigger },
    { "none",  WireType::Bool, PortDisposition::Trigger },
};
const ComponentMeta DispatchMeta = {
    "text/Dispatch", "Matches value against a pipe-separated prefix table; rest carries the remainder, index the first match",
    2, 3, DispatchPorts
};
class TextDispatch : public TriggeredComponent<2> {
public:
    TextDispatch() : TriggeredComponent<2>(DispatchMeta) {}
    virtual void onLatched(MicroFlo::PortId port, Packet in) {
        if (port == 0 && in.isStr()) {
            const size_t n = in.strLength() < sizeof(table_) - 1 ? in.strLength() : sizeof(table_) - 1;
            memcpy(table_, in.asStr(), n);
            table_[n] = '\0';
            tableLen_ = n;
            // Fill entry offsets/lengths
            size_t e = 0;
            size_t start = 0;
            for (size_t i = 0; i <= n; i++) {
                if (i == n || table_[i] == '|') {
                    if (e < MAX_ENTRIES) {
                        entries_[e].start = start;
                        entries_[e].len = i - start;
                        e++;
                    }
                    start = i + 1;
                }
            }
            count_ = (int)e;
        }
    }
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        if (!in.isStr()) {
            return;
        }
        const char *s = in.asStr();
        const size_t slen = in.strLength();
        for (int i = 0; i < count_; i++) {
            if (entries_[i].len <= slen && memcmp(s, table_ + entries_[i].start, entries_[i].len) == 0) {
                // index before rest: latch consumers settle before the value
                send(Packet::makeInt(i), outPortIndex("index"));
                send(Packet::makeStr(s + entries_[i].len, slen - entries_[i].len), outPortIndex("rest"));
                return;
            }
        }
        // none before rest for the same reason
        send(Packet::makeBool(true), outPortIndex("none"));
        send(Packet::makeStr(s, slen), outPortIndex("rest"));
    }

private:
    static const int MAX_ENTRIES = 16;
    struct Entry {
        size_t start;
        size_t len;
    };
    Entry entries_[MAX_ENTRIES];
    char table_[MICROFLO_MAX_STR_BYTES + 1];
    size_t tableLen_ = 0;
    int count_ = 0;
};

// text/Pair: emits each input together with the previous one as a
// {prev, cur} MsgPack record. The first input produces only the first
// bang (there is no previous value to pair with), so consumers can skip
// the pair record entirely for it.
const PortMeta PairPorts[] = {
    { "in",    WireType::Any,   PortDisposition::Trigger },
    { "reset", WireType::Bang,  PortDisposition::Trigger },
    { "out",   WireType::Bytes, PortDisposition::Trigger },
    { "first", WireType::Bool,  PortDisposition::Trigger },
};
const ComponentMeta PairMeta = {
    "text/Pair", "Emits each input paired with the previous one as {prev, cur}; the first input emits only first; reset clears the previous value",
    2, 2, PairPorts
};
class TextPair : public TriggeredComponent<2> {
public:
    TextPair() : TriggeredComponent<2>(PairMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        if (port == 1) { // reset
            hasPrev_ = false;
            return;
        }
        if (!hasPrev_) {
            send(Packet::makeBool(true), outPortIndex("first"));
            prev_ = in;
            hasPrev_ = true;
            return;
        }
        uint8_t buf[MICROFLO_MAX_PACKET_BYTES];
        MsgPack::Writer w(buf, sizeof(buf));
        w.putMapHeader(2);
        w.putStr("prev", 4);
        if (!putValue(w, prev_)) {
            send(Packet::makeError(ErrorCode::ERR_LIMIT, metaTable().name, "pair exceeds the packet limit"),
                 outPortIndex("out"));
            return;
        }
        w.putStr("cur", 3);
        if (!putValue(w, in)) {
            send(Packet::makeError(ErrorCode::ERR_LIMIT, metaTable().name, "pair exceeds the packet limit"),
                 outPortIndex("out"));
            return;
        }
        send(Packet::makeBytes(buf, w.size()), outPortIndex("out"));
        prev_ = in;
    }

private:
    static bool putValue(MsgPack::Writer &w, const Packet &p) {
        switch (p.type()) {
        case Packet::Type::Void:
            return w.putNil();
        case Packet::Type::Bang:
            return w.putNil();
        case Packet::Type::Bool:
            return w.putBool(p.asBool());
        case Packet::Type::Int:
            return w.putInt(p.asInt());
        case Packet::Type::Str:
            return w.putStr(p.asStr(), p.strLength());
        case Packet::Type::Bytes:
            return w.putBin(p.asBytes(), p.bytesLength());
        default:
            return w.putNil();
        }
    }

    Packet prev_;
    bool hasPrev_ = false;
};

// text/Fields: extracts the first three whitespace-delimited fields of
// the latched text in one activation (runs of whitespace collapse; empty
// fields when absent). count carries the field count. Generic positional
// access without cursor loops.
const PortMeta FieldsPorts[] = {
    { "text",  WireType::Str,  PortDisposition::Latch },
    { "cut",   WireType::Bang, PortDisposition::Trigger },
    { "f0",    WireType::Str,  PortDisposition::Trigger },
    { "f1",    WireType::Str,  PortDisposition::Trigger },
    { "f2",    WireType::Str,  PortDisposition::Trigger },
    { "count", WireType::Int,  PortDisposition::Trigger },
};
const ComponentMeta FieldsMeta = {
    "text/Fields", "Extracts the first three whitespace-delimited fields of latched text at once",
    2, 4, FieldsPorts
};
class TextFields : public TriggeredComponent<2> {
public:
    TextFields() : TriggeredComponent<2>(FieldsMeta) {}
    virtual void onLatched(MicroFlo::PortId port, Packet in) {
        (void)port;
        (void)in;
        pos_ = 0;
    }
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)in;
        if (port != 1) {
            return; // cut
        }
        const Packet text = latched(0, Packet());
        const char *t = text.isStr() ? text.asStr() : 0;
        const size_t len = text.isStr() ? text.strLength() : 0;
        int field = 0;
        // All three fields always emit (empty when absent): downstream
        // value latches settle on every cut regardless of the token count
        for (int f = 0; f < 3; f++) {
            while (pos_ < len && text_detail::isWs(t[pos_])) {
                pos_++;
            }
            Packet value;
            if (pos_ < len) {
                const size_t start = pos_;
                while (pos_ < len && !text_detail::isWs(t[pos_])) {
                    pos_++;
                }
                value = Packet::makeStr(t + start, pos_ - start);
                field++;
            }
            const MicroFlo::PortId p = outPortIndex(f == 0 ? "f0" : f == 1 ? "f1" : "f2");
            send(value.isData() ? value : Packet::makeStr(""), p);
        }
        send(Packet::makeInt(field), outPortIndex("count"));
    }

private:
    size_t pos_ = 0;
};

// text/Dequote: decodes a single-quoted literal to its content. Only
// backslash-quote is an escape (matching the .fbp IIP convention); every
// other backslash sequence passes through unchanged. Emits missing when
// the input is not a balanced single-quoted literal. A Bytes packet
// carries its raw payload as text, so bin token values from text/Scan
// can be dequoted directly.
const PortMeta DequotePorts[] = {
    { "in",      WireType::Str,  PortDisposition::Trigger },
    { "out",     WireType::Str,  PortDisposition::Trigger },
    { "missing", WireType::Bool, PortDisposition::Trigger },
};
const ComponentMeta DequoteMeta = {
    "text/Dequote", "Decodes a single-quoted literal (\\' escapes) to its content; missing when unquoted",
    1, 2, DequotePorts
};
class TextDequote : public TriggeredComponent<1> {
public:
    TextDequote() : TriggeredComponent<1>(DequoteMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        const char *s0 = 0;
        size_t len0 = 0;
        if (!text_detail::textOf(in, s0, len0) || len0 < 2 || s0[0] != '\''
            || s0[len0 - 1] != '\'') {
            send(Packet::makeBool(true), outPortIndex("missing"));
            return;
        }
        const char *s = s0 + 1;
        const size_t len = len0 - 2;
        char out[MICROFLO_MAX_STR_BYTES + 1];
        size_t used = 0;
        for (size_t i = 0; i < len && used < MICROFLO_MAX_STR_BYTES; i++) {
            if (s[i] == '\\' && i + 1 < len && s[i + 1] == '\'') {
                i++; // \' -> '
            }
            out[used++] = s[i];
        }
        send(Packet::makeStr(out, used), outPortIndex("out"));
    }
};

// text/JsonQuote: encodes text as a JSON string literal (the quotes
// included), escaping backslash, double quote and control characters.
// A Bytes packet carries its raw payload as text.
const PortMeta JsonQuotePorts[] = {
    { "in",  WireType::Str, PortDisposition::Trigger },
    { "out", WireType::Str, PortDisposition::Trigger },
    { "error", WireType::Bytes, PortDisposition::Trigger },
};
const ComponentMeta JsonQuoteMeta = {
    "text/JsonQuote", "Encodes text as a JSON string literal, escaping quotes, backslashes and control characters",
    1, 2, JsonQuotePorts
};
class TextJsonQuote : public TriggeredComponent<1> {
public:
    TextJsonQuote() : TriggeredComponent<1>(JsonQuoteMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        const char *s = 0;
        size_t len = 0;
        if (!text_detail::textOf(in, s, len)) {
            send(Packet::makeError(ErrorCode::ERR_BAD_INPUT, metaTable().name, "input is not text"),
                 outPortIndex("error"));
            return;
        }
        char out[MICROFLO_MAX_STR_BYTES + 1];
        size_t used = 0;
        out[used++] = '"';
        for (size_t i = 0; i < len && used + 7 < MICROFLO_MAX_STR_BYTES; i++) {
            const unsigned char c = (unsigned char)s[i];
            if (c == '"' || c == '\\') {
                out[used++] = '\\';
                out[used++] = (char)c;
            } else if (c == '\n') {
                out[used++] = '\\';
                out[used++] = 'n';
            } else if (c == '\t') {
                out[used++] = '\\';
                out[used++] = 't';
            } else if (c == '\r') {
                out[used++] = '\\';
                out[used++] = 'r';
            } else if (c < 0x20) {
                static const char hex[] = "0123456789abcdef";
                out[used++] = '\\';
                out[used++] = 'u';
                out[used++] = '0';
                out[used++] = '0';
                out[used++] = hex[(c >> 4) & 0xf];
                out[used++] = hex[c & 0xf];
            } else {
                out[used++] = (char)c;
            }
        }
        if (used + 1 >= MICROFLO_MAX_STR_BYTES) {
            send(Packet::makeError(ErrorCode::ERR_LIMIT, metaTable().name, "quoted literal exceeds the string limit"),
                 outPortIndex("error"));
            return;
        }
        out[used++] = '"';
        send(Packet::makeStr(out, used), outPortIndex("out"));
    }
};

// text/Pick: three-way select. go emits test when non-empty, else the
// fallback. Used for defaulting/fallback chains in text pipelines.
const PortMeta PickPorts[] = {
    { "test", WireType::Str,  PortDisposition::Latch },
    { "a",    WireType::Str,  PortDisposition::Latch },
    { "b",    WireType::Str,  PortDisposition::Latch },
    { "go",   WireType::Bang, PortDisposition::Trigger },
    { "out",  WireType::Str,  PortDisposition::Trigger },
};
const ComponentMeta PickMeta = {
    "text/Pick", "Emits a when test is non-empty, else b; fired by go",
    4, 1, PickPorts
};
class TextPick : public TriggeredComponent<4> {
public:
    TextPick() : TriggeredComponent<4>(PickMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)in;
        if (port != 3) {
            return; // go
        }
        const Packet test = latched(0, Packet());
        const bool haveTest = test.isStr() && test.strLength() > 0;
        send(haveTest ? latched(1, Packet()) : latched(2, Packet()), outPortIndex("out"));
    }
};

// text/Format: schema-free text templating. go emits the template with
// ~1..~9 replaced by the latched values (Str/Bytes verbatim, Int as
// decimal, Bool as true/false, unset as empty), and the same values as a
// {"1": v1, ...} MsgPack record on record. Overflow of the 255-byte Str
// limit is an error envelope with code 4.
const PortMeta FormatPorts[] = {
    { "template", WireType::Str,   PortDisposition::Latch },
    { "v1",       WireType::Any,   PortDisposition::Latch },
    { "v2",       WireType::Any,   PortDisposition::Latch },
    { "v3",       WireType::Any,   PortDisposition::Latch },
    { "v4",       WireType::Any,   PortDisposition::Latch },
    { "v5",       WireType::Any,   PortDisposition::Latch },
    { "v6",       WireType::Any,   PortDisposition::Latch },
    { "v7",       WireType::Any,   PortDisposition::Latch },
    { "v8",       WireType::Any,   PortDisposition::Latch },
    { "v9",       WireType::Any,   PortDisposition::Latch },
    { "go",       WireType::Bang,  PortDisposition::Trigger },
    { "out",      WireType::Str,   PortDisposition::Trigger },
    { "record",   WireType::Bytes, PortDisposition::Trigger },
    { "error",    WireType::Bytes, PortDisposition::Trigger },
};
const ComponentMeta FormatMeta = {
    "text/Format", "Fills a ~1..~9 template from latched values; also emits them as a record",
    11, 3, FormatPorts
};
class TextFormat : public TriggeredComponent<11> {
public:
    TextFormat() : TriggeredComponent<11>(FormatMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)in;
        if (port != 10) {
            return; // go
        }
        // Record: keys "1".."6"
        uint8_t recBuf[MICROFLO_MAX_PACKET_BYTES];
        MsgPack::Writer w(recBuf, sizeof(recBuf));
        w.putMapHeader(9);
        char key[2] = { '0', 0 };
        for (int i = 0; i < 9; i++) {
            key[0] = (char)('1' + i);
            w.putStr(key, 1);
            putValue(w, latched(i + 1, Packet()));
        }
        if (!w.ok()) {
            send(Packet::makeError(ErrorCode::ERR_LIMIT, metaTable().name, "record exceeds the packet limit"),
                 outPortIndex("error"));
            return;
        }
        send(Packet::makeBytes(recBuf, w.size()), outPortIndex("record"));

        // Substituted text
        const Packet tpl = latched(0, Packet());
        const char *t = tpl.isStr() ? tpl.asStr() : 0;
        const size_t len = tpl.isStr() ? tpl.strLength() : 0;
        char out[MICROFLO_MAX_STR_BYTES + 1];
        size_t used = 0;
        size_t pos = 0;
        while (t && pos < len && used < MICROFLO_MAX_STR_BYTES) {
            if (t[pos] == '~' && pos + 1 < len && t[pos + 1] >= '1' && t[pos + 1] <= '9') {
                const int idx = t[pos + 1] - '1';
                pos += 2;
                const Packet v = latched(idx + 1, Packet());
                const char *s = 0;
                size_t slen = 0;
                char num[12];
                switch (v.type()) {
                case Packet::Type::Str:
                    s = v.asStr();
                    slen = v.strLength();
                    break;
                case Packet::Type::Bytes:
                    s = (const char *)v.asBytes();
                    slen = v.bytesLength();
                    break;
                case Packet::Type::Int: {
                    snprintf(num, sizeof(num), "%d", (int)v.asInt());
                    s = num;
                    slen = strlen(num);
                    break;
                }
                case Packet::Type::Bool:
                    s = v.asBool() ? "true" : "false";
                    slen = v.asBool() ? 4 : 5;
                    break;
                default:
                    s = "";
                    slen = 0;
                    break;
                }
                if (used + slen > MICROFLO_MAX_STR_BYTES) {
                    send(Packet::makeError(ErrorCode::ERR_LIMIT, metaTable().name, "formatted text exceeds 255 bytes"),
                         outPortIndex("error"));
                    return;
                }
                memcpy(out + used, s, slen);
                used += slen;
            } else {
                out[used++] = t[pos++];
            }
        }
        send(Packet::makeStr(out, used), outPortIndex("out"));
    }

private:
    static bool putValue(MsgPack::Writer &w, const Packet &p) {
        switch (p.type()) {
        case Packet::Type::Bool:
            return w.putBool(p.asBool());
        case Packet::Type::Int:
            return w.putInt(p.asInt());
        case Packet::Type::Str:
            return w.putStr(p.asStr(), p.strLength());
        case Packet::Type::Bytes:
            return w.putBin(p.asBytes(), p.bytesLength());
        default:
            return w.putStr("", 0);
        }
    }
};

// text/Replace: replaces every character drawn from the latched `from`
// set with the latched `to` string. Empty `from` passes text through.
const PortMeta ReplacePorts[] = {
    { "from", WireType::Str,  PortDisposition::Latch },
    { "to",   WireType::Str,  PortDisposition::Latch },
    { "in",   WireType::Str,  PortDisposition::Trigger },
    { "out",  WireType::Str,  PortDisposition::Trigger },
    { "error", WireType::Bytes, PortDisposition::Trigger },
};
const ComponentMeta ReplaceMeta = {
    "text/Replace", "Replaces every character from the latched set with the latched string",
    3, 2, ReplacePorts
};
class TextReplace : public TriggeredComponent<3> {
public:
    TextReplace() : TriggeredComponent<3>(ReplaceMeta) {}
    virtual void onTrigger(Packet in, MicroFlo::PortId port) {
        (void)port;
        const char *s = 0;
        size_t len = 0;
        if (!text_detail::textOf(in, s, len)) {
            send(Packet::makeError(ErrorCode::ERR_BAD_INPUT, metaTable().name, "input is not text"),
                 outPortIndex("error"));
            return;
        }
        const Packet from = latched(0, Packet());
        const Packet to = latched(1, Packet());
        const char *set = from.isStr() ? from.asStr() : "";
        const size_t setLen = from.isStr() ? from.strLength() : 0;
        const char *rep = to.isStr() ? to.asStr() : "";
        const size_t repLen = to.isStr() ? to.strLength() : 0;
        char out[MICROFLO_MAX_STR_BYTES + 1];
        size_t used = 0;
        for (size_t i = 0; i < len; i++) {
            const char *hit = setLen ? (const char *)memchr(set, s[i], setLen) : 0;
            const size_t n = hit ? repLen : 1;
            if (used + n > MICROFLO_MAX_STR_BYTES) {
                send(Packet::makeError(ErrorCode::ERR_LIMIT, metaTable().name, "replaced text exceeds the string limit"),
                     outPortIndex("error"));
                return;
            }
            if (hit) {
                memcpy(out + used, rep, repLen);
                used += repLen;
            } else {
                out[used++] = s[i];
            }
        }
        send(Packet::makeStr(out, used), outPortIndex("out"));
    }
};

} // namespace Components
} // namespace MicroFlo

#endif // MICROFLO_COMPONENTS_TEXT_H
