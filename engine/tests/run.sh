#!/bin/sh
# Tests of security keys and phones, without any: platelet-key talks to some in software, and what reads the
# answers of both and the headers of pages is fed nonsense under AddressSanitizer for the seconds given, or 10.
#   engine/tests/run.sh [SECONDS]        with WEBKIT_ROOT and gcc as for build.sh, Python's `cryptography` and `gi`,
#   the zbar library and dbus-daemon
set -eu
here=$(dirname "$(readlink -f "$0")")
secs=${1:-10}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
if [ -n "${WEBKIT_ROOT:-}" ]; then
    r=$WEBKIT_ROOT; l=$r/lib/x86_64-linux-gnu
    set -- -isystem "$r/include" -isystem "$r/include/glib-2.0" -isystem "$r/include/libsoup-3.0" -isystem "$l/glib-2.0/include" -isystem "$r/include/x86_64-linux-gnu" \
        -L"$l" -Wl,-rpath,"$l" -Wl,--allow-shlib-undefined -Wl,--as-needed -lcrypto -lsoup-3.0 -lgio-2.0 -lgobject-2.0 -lglib-2.0
else
    # shellcheck disable=SC2046
    set -- $(pkg-config --cflags --libs libsoup-3.0 gio-2.0 libcrypto)
fi
watch="-g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined"
e=$here/..
# shellcheck disable=SC2086
{
    gcc -std=gnu17 -O1 "$e/key.c" "$e/ctap.c" "$e/usb.c" "$e/phone.c" "$e/hybrid.c" "$e/qr.c" "$e/names.c" "$e/lists.c" "$here/keys/devices_fake.c" -o "$tmp/platelet-key" "$@"
    gcc -std=gnu17 $watch "$here/keys/ctap_fuzz.c" -o "$tmp/ctap-fuzz" "$@"
    gcc -std=gnu17 $watch "$here/keys/hybrid_fuzz.c" -o "$tmp/hybrid-fuzz" "$@"
    gcc -std=gnu17 $watch "$here/keys/bluez_test.c" "$e/usb.c" -o "$tmp/bluez-test" "$@"
    gcc -std=gnu17 $watch "$here/policy_test.c" -o "$tmp/policy-test" "$@"
}
mkdir "$tmp/notes"
SOFTKEY_NOTES=$tmp/notes python3 "$here/keys/key_test.py" "$tmp/platelet-key"
python3 "$here/keys/phone_test.py" "$tmp/platelet-key"
export ASAN_OPTIONS=detect_leaks=0
python3 "$here/keys/bluez_test.py" "$tmp/bluez-test"
"$tmp/ctap-fuzz" "$here/keys/vectors.txt" "$tmp/notes" "$secs"
"$tmp/hybrid-fuzz" "$secs"
"$tmp/policy-test" "$secs"
