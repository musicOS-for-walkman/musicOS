#!/bin/sh
# Build the wasm-side third-party libraries (FFmpeg + TagLib) with Emscripten.
#
#   scripts/wasm-deps.sh            build into .tools/wasm-deps
#   scripts/wasm-deps.sh --clean    wipe the source/build trees first
#
# The rest of the wasm dependencies come from Emscripten ports
# (-sUSE_SDL=2 / FREETYPE / SQLITE3 / LIBJPEG / ZLIB), so only these two need a
# real cross build.  See docs/decisions/0059-wasm-experience-build.md.
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
EM_BIN=${EM_BIN:-/usr/lib/emscripten}
PREFIX=${WASM_DEPS:-$ROOT/.tools/wasm-deps}
SRC=${WASM_SRC:-$ROOT/.tools/wasm-src}
JOBS=${JOBS:-$(nproc 2>/dev/null || echo 4)}

FFMPEG_VER=6.1.5
TAGLIB_VER=2.1.1

export PATH="$EM_BIN:$PATH"
export EM_CACHE=${EM_CACHE:-$ROOT/.tmp/emcache}
mkdir -p "$EM_CACHE" "$PREFIX" "$SRC"

if [ "${1:-}" = "--clean" ]; then
    rm -rf "$SRC/ffmpeg-$FFMPEG_VER" "$SRC/taglib-$TAGLIB_VER" \
           "$SRC/taglib-$TAGLIB_VER-build"
    rm -rf "$PREFIX"
    mkdir -p "$PREFIX"
fi

command -v emcc >/dev/null 2>&1 || {
    echo "emcc not found (looked in $EM_BIN); install emscripten or set EM_BIN" >&2
    exit 1
}

fetch() { # fetch <out> <url...>
    out=$1; shift
    [ -f "$out" ] && return 0
    for url in "$@"; do
        echo "downloading $url"
        if curl -L --fail --retry 2 --connect-timeout 20 -o "$out.part" "$url"; then
            mv "$out.part" "$out"
            return 0
        fi
        rm -f "$out.part"
    done
    echo "all mirrors failed for $out" >&2
    return 1
}

# --- FFmpeg ---------------------------------------------------------------
# Trimmed hard: only the demuxers/decoders the player can actually reach.
# Audio-only, no network, no filters, no encoders.
#
# Album-art PNG is NOT decoded here: core/artwork.c uses the small zlib-based
# decoder in core/png_decode.c, because this build has neither zlib nor the
# `png`/`image2` components (review P1-01).
if [ ! -f "$PREFIX/lib/libavformat.a" ]; then
    fetch "$SRC/ffmpeg-$FFMPEG_VER.tar.gz" \
          "https://github.com/FFmpeg/FFmpeg/archive/refs/tags/n$FFMPEG_VER.tar.gz" \
          "https://ffmpeg.org/releases/ffmpeg-$FFMPEG_VER.tar.xz"
    rm -rf "$SRC/ffmpeg-$FFMPEG_VER"
    tar xf "$SRC/ffmpeg-$FFMPEG_VER.tar.gz" -C "$SRC"
    mv "$SRC/FFmpeg-n$FFMPEG_VER" "$SRC/ffmpeg-$FFMPEG_VER" 2>/dev/null || true
    cd "$SRC/ffmpeg-$FFMPEG_VER"
    emconfigure ./configure \
        --prefix="$PREFIX" \
        --target-os=none --arch=x86_32 --enable-cross-compile \
        --disable-asm --disable-x86asm --disable-inline-asm \
        --cc=emcc --cxx=em++ --ar=emar --ranlib=emranlib \
        --disable-everything --disable-programs --disable-doc \
        --disable-network --disable-autodetect --disable-debug \
        --disable-avdevice --disable-avfilter --disable-postproc \
        --disable-swscale --disable-encoders --disable-muxers \
        --enable-avformat --enable-avcodec --enable-swresample \
        --enable-protocol=file \
        --enable-demuxer=flac,mp3,mov,aac,wav,ogg,oggflac,opus,asf \
        --enable-decoder=flac,mp3,aac,alac,mp3float,vorbis,opus,pcm_s16le,pcm_s24le,pcm_s32le,pcm_f32le,pcm_u8,wmav1,wmav2 \
        --enable-parser=aac,flac,mpegaudio,vorbis,opus \
        --extra-cflags="-O2 -pthread -fno-strict-aliasing" \
        --extra-ldflags="-O2 -pthread"
    emmake make -j"$JOBS"
    emmake make install
else
    echo "ffmpeg already installed in $PREFIX"
fi

# --- TagLib ----------------------------------------------------------------
if [ ! -f "$PREFIX/lib/libtag.a" ]; then
    fetch "$SRC/taglib-$TAGLIB_VER.tar.gz" \
          "https://github.com/taglib/taglib/releases/download/v$TAGLIB_VER/taglib-$TAGLIB_VER.tar.gz" \
          "https://github.com/taglib/taglib/archive/refs/tags/v$TAGLIB_VER.tar.gz"
    rm -rf "$SRC/taglib-$TAGLIB_VER" "$SRC/taglib-$TAGLIB_VER-build"
    tar xf "$SRC/taglib-$TAGLIB_VER.tar.gz" -C "$SRC"
    # TagLib 2.1.1 streams a bare `char` into an std::ostream; newer libc++
    # (the emscripten sysroot) reports that as ambiguous against TagLib's own
    # operator<<(std::ostream &, const String &).  ostream::put() is the same
    # output with no overload set to resolve.  Upstream-format patch kept in
    # scripts/patches/ so the build stays reproducible.
    patch -p1 -N -s -d "$SRC/taglib-$TAGLIB_VER" \
          < "$ROOT/scripts/patches/taglib-2.1.1-tvariant-ostream.patch"
    emcmake cmake -S "$SRC/taglib-$TAGLIB_VER" -B "$SRC/taglib-$TAGLIB_VER-build" \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX="$PREFIX" \
        -DBUILD_SHARED_LIBS=OFF \
        -DBUILD_TESTING=OFF \
        -DWITH_UTILITIES=OFF \
        -DWITH_ZLIB=OFF \
        -DCMAKE_CXX_FLAGS="-O2 -pthread" \
        -DCMAKE_C_FLAGS="-O2 -pthread"
    cmake --build "$SRC/taglib-$TAGLIB_VER-build" -j"$JOBS"
    cmake --install "$SRC/taglib-$TAGLIB_VER-build"
else
    echo "taglib already installed in $PREFIX"
fi

echo
echo "wasm deps ready in $PREFIX"
ls -la "$PREFIX/lib" 2>/dev/null | head -20
