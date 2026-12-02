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

