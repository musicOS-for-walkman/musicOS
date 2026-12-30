#!/bin/sh
#
# Generate link-only libc.so.6 and libdl.so.2 for musicos-fx.
#
# That helper runs under the player's stock glibc 2.23, which is not shipped in
# the musicOS repository or images.  Linking against the toolchain's own, newer
# glibc would record symbol versions the stock one does not have.  At link time
# only the names, SONAMEs and versions matter, so these stand-ins are enough.
# They are never included in an image.
#
# Usage:
#   gen-stock-libc-stub.sh --cc "arm-linux-gnueabihf-gcc" --out DIR HEADER
#
# HEADER declares every libc function the helper calls, one `extern` per line.
# A call that is missing there still fails at link time.

set -eu

CC=cc
OUT=
while [ $# -gt 0 ]; do
	case "$1" in
		--cc) CC=$2; shift 2 ;;
		--out) OUT=$2; shift 2 ;;
		-*) echo "gen-stock-libc-stub.sh: unknown option: $1" >&2; exit 2 ;;
		*) break ;;
	esac
done

[ -n "$OUT" ] || { echo "gen-stock-libc-stub.sh: --out DIR is required" >&2; exit 2; }
[ $# -eq 1 ] || { echo "gen-stock-libc-stub.sh: one header is required" >&2; exit 2; }

mkdir -p "$OUT"
# GLIBC_2.4 is the base version of the 32-bit ARM EABI port.
echo 'GLIBC_2.4 { global: *; };' >"$OUT/version.map"

names=$(sed -n 's/^extern [^(]*[ *]\([a-z_][a-z0-9_]*\)(.*/\1/p' "$1")
[ -n "$names" ] || { echo "gen-stock-libc-stub.sh: no functions in $1" >&2; exit 1; }

for lib in libdl.so.2 libc.so.6; do
	src="$OUT/${lib%%.*}_stub.c"
	: >"$src"
	for name in $names; do
		case "$name" in dl*) owner=libdl.so.2 ;; *) owner=libc.so.6 ;; esac
		[ "$owner" != "$lib" ] || echo "void $name(void) {}" >>"$src"
	done
	# shellcheck disable=SC2086  # CC may carry arguments
	$CC -shared -fPIC -nostdlib -fno-builtin -w -Wl,-soname,"$lib" \
		-Wl,--version-script,"$OUT/version.map" -o "$OUT/$lib" "$src"
done
