#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# KAWA's factory presets on this computer (tests/presets_test.c). Exits non-zero on a failure.
set -e
cd "$(dirname "$0")/.."
mkdir -p build/presets
cc -O2 -Wall -Wextra -Wno-unused-function -Wno-unused-parameter -DDINGHY_HOST -DAPP_VER="\"${APP_VER:-dev}\"" \
   -Ifirmware/src -Ifirmware/gen "$@" -o build/presets/presets_test tests/presets_test.c -lm
build/presets/presets_test

# the generator: the committed header is what presets/ makes now, and the limits are kept
python3 -c "import numpy" 2>/dev/null || { echo "presets generator check: skipped (needs numpy: pip install numpy)"; exit 0; }
tmp=$(mktemp -d)
python3 tools/gen_presets.py --out "$tmp/h.h" >/dev/null
cmp -s "$tmp/h.h" firmware/gen/kawa_presets.h || { echo "firmware/gen/kawa_presets.h is not what presets/ makes: run tools/gen_presets.py"; exit 1; }
cp presets/*.wav "$tmp/"
total=$(sed -n 's/^#define PRE_BYTES \([0-9]*\)u.*/\1/p' firmware/gen/kawa_presets.h)
sed "s/^budget .*/budget $((total - 1000))/" presets/presets.txt > "$tmp/presets.txt"
if python3 tools/gen_presets.py --dir "$tmp" --out "$tmp/x.h" >/dev/null 2>"$tmp/err"; then echo "over the budget, and accepted"; exit 1; fi
grep -q "over the budget by 1000 bytes" "$tmp/err" || { cat "$tmp/err"; exit 1; }
sed 's/^max .*/max 5/' presets/presets.txt > "$tmp/presets.txt"
if python3 tools/gen_presets.py --dir "$tmp" --out "$tmp/x.h" >/dev/null 2>"$tmp/err"; then echo "over the count, and accepted"; exit 1; fi
grep -q "limit (max) is 5" "$tmp/err" || { cat "$tmp/err"; exit 1; }
rm -rf "$tmp"
echo "presets generator: ok (committed header current; budget and count limits refuse)"
