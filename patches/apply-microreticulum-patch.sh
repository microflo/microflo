#!/bin/sh
# Applies the microReticulum interop fixes to the FetchContent checkout.
# Called from CMakeLists via FetchContent's PATCH_COMMAND.
PKCS7="$1/src/microReticulum/Cryptography/PKCS7.h"
if [ -f "$PKCS7" ] && ! grep -q "standard PKCS7" "$PKCS7"; then
    # -e chaining (not semicolons): BSD sed silently skips a d-command
    # chained after s-commands
    sed -i.bak \
        -e 's|uint8_t pad\[padlen\];|uint8_t pad[padlen];\n\t\t\t// standard PKCS7: every padding byte carries the pad length\n\t\t\t// (matches the Python reference bytes([padlen]) * padlen)|' \
        -e 's|memset(pad, 0, padlen);|memset(pad, padlen, padlen);|' \
        -e '/set last byte of padding array to size of padding/{N;d;}' \
        "$PKCS7"
fi

# Link responses: the RESPONSE envelope's payload element must be a msgpack
# bin (matching the Python reference umsgpack.packb([request_id, bytes])),
# not a verbatim splice (which makes the payload decode as whatever the
# raw bytes happen to start with -- e.g. '{' as fixint 123)
LINK="$1/src/microReticulum/Link.cpp"
if [ -f "$LINK" ] && ! grep -q "raw_payload as msgpack bin" "$LINK"; then
    python3 - "$LINK" <<'PYEOF'
import sys
link = sys.argv[1]
src = open(link).read()
src = src.replace(
    '''    Bytes out(p.data(), p.size());
    out.append(raw_payload);
    return out;
}

// [float64(timestamp), bin(path_hash), <raw_payload>]''',
    '''    Bytes out(p.data(), p.size());
    // pack the raw_payload as msgpack bin
    p.clear();
    p.packBinary(raw_payload.data(), raw_payload.size());
    out.append(Bytes(p.data(), p.size()));
    return out;
}

// [float64(timestamp), bin(path_hash), <raw_payload>]''')
open(link, 'w').write(src)
PYEOF
fi
