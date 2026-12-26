#!/bin/sh
#
# Generate link-only EGL/GLESv2 shared objects for the initramfs and player.
#
# The Mali userspace (libEGL/libGLESv2 -> libMali_linux.so) is proprietary and
# is not shipped in the musicOS repository or images.  At runtime it is loaded
# from the stock /system partition (p19); at link time the ELF only needs the
# symbol names and SONAMEs.  The stubs below satisfy the linker, are never
# included in an image, and are replaced by the real libs by the dynamic loader.
#
# Usage:
#   gen-egl-stub.sh --cc "zig cc -target arm-linux-gnueabihf.2.23" \
#                   --out build/egl-stub SOURCE...
#
# The source files are scanned for egl*/gl* call names.  If a new GL entry point
# is added to a source file, rerunning this script picks it up; a missing entry
# still fails at link time, which is the desired early warning.

set -eu

CC=cc
OUT=
while [ $# -gt 0 ]; do
	case "$1" in
		--cc) CC=$2; shift 2 ;;
		--out) OUT=$2; shift 2 ;;
		--) shift; break ;;
		-*) echo "gen-egl-stub.sh: unknown option: $1" >&2; exit 2 ;;
		*) break ;;
	esac
done

[ -n "$OUT" ] || { echo "gen-egl-stub.sh: --out DIR is required" >&2; exit 2; }
[ $# -gt 0 ] || { echo "gen-egl-stub.sh: at least one source file is required" >&2; exit 2; }

mkdir -p "$OUT"

SYMS="$OUT/.symbols.$$"
trap 'rm -f "$SYMS"' EXIT HUP INT TERM
: >"$SYMS"
for src in "$@"; do
	[ -f "$src" ] || { echo "gen-egl-stub.sh: no such source: $src" >&2; exit 2; }
	# Match call-site names such as eglGetDisplay / glTexImage2D.  GL constants
	# (GL_*) and types are uppercase and are intentionally not matched.
	grep -oE '\b(egl|gl)[A-Z][A-Za-z0-9_]*' "$src" >>"$SYMS" || true
done
sort -u "$SYMS" -o "$SYMS"

awk '/^egl/ { print "void " $1 "(void) {}" }' "$SYMS" >"$OUT/egl_stub.c"
awk '/^gl/  { print "void " $1 "(void) {}" }' "$SYMS" >"$OUT/gles_stub.c"

egl_count=$(grep -c '^egl' "$SYMS" || true)
gl_count=$(grep -c '^gl' "$SYMS" || true)
[ "$egl_count" -gt 0 ] || { echo "gen-egl-stub.sh: no egl* symbols found" >&2; exit 1; }
[ "$gl_count" -gt 0 ] || { echo "gen-egl-stub.sh: no gl* symbols found" >&2; exit 1; }

# Unquoted $CC is deliberate: callers pass a compiler plus target flags.
$CC -shared -fPIC -Wl,-soname,libEGL.so \
	-o "$OUT/libEGL.so" "$OUT/egl_stub.c"
$CC -shared -fPIC -Wl,-soname,libGLESv2.so \
	-o "$OUT/libGLESv2.so" "$OUT/gles_stub.c"

echo "==> EGL/GLES link stubs: $egl_count egl + $gl_count gl symbols -> $OUT"
