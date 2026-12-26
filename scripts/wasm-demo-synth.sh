#!/bin/sh
# Generate a small, copyright-free (CC0) synthetic demo library for public WASM
# builds (CI and online demos).
#
#   scripts/wasm-demo-synth.sh
#
# Produces 3 short harmonic/ambient 128k AAC tracks with metadata tags and a
# generated album cover under player/platform/wasm/demo-media/Music/.
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
DEST="$ROOT/player/platform/wasm/demo-media/Music/musicOS Demo/Demo Session"
BITRATE=${BITRATE:-128k}

command -v ffmpeg >/dev/null 2>&1 || { echo "ffmpeg not found" >&2; exit 1; }

rm -rf "$ROOT/player/platform/wasm/demo-media/Music"
mkdir -p "$DEST"

# Generate a clean 512x512 dark gradient cover art with subtle warm glow.
ffmpeg -v error -nostdin -y \
    -f lavfi -i "nullsrc=s=512x512:d=1,geq=r='clip(18+120*exp(-((X-256)^2+(Y-220)^2)/42000),0,255)':g='clip(18+88*exp(-((X-256)^2+(Y-220)^2)/48000),0,255)':b='clip(24+56*exp(-((X-256)^2+(Y-260)^2)/62000),0,255)'" \
    -frames:v 1 -q:v 3 "$DEST/cover.jpg"

make_track() {
    num=$1
    file=$2
    title=$3
    dur=$4
    expr_l=$5
    expr_r=$6
    out="$DEST/$file"

    echo "synthesizing $file ($title, ${dur}s)"
    ffmpeg -v error -nostdin -y \
        -f lavfi -i "aevalsrc='${expr_l}|${expr_r}':s=44100:d=${dur}" \
        -af "afade=t=in:st=0:d=1.5,afade=t=out:st=$((dur - 2)):d=2,alimiter=limit=0.85" \
        -c:a aac -b:a "$BITRATE" -movflags +faststart \
        -metadata title="$title" \
        -metadata artist="musicOS Demo" \
        -metadata album_artist="musicOS Demo" \
        -metadata album="Demo Session" \
        -metadata track="$num/3" \
        -metadata date="2026" \
        -metadata genre="Ambient" \
        -f ipod "$out"
}

# Track 1: Warm Cmaj9 ambient pad with gentle stereo shimmer (32s)
make_track 1 "01 - Warm Horizon.m4a" "Warm Horizon" 32 \
    "0.22*sin(2*PI*261.63*t)*(0.7+0.3*sin(2*PI*0.18*t))+0.16*sin(2*PI*329.63*t)+0.13*sin(2*PI*392.00*t)*(0.6+0.4*sin(2*PI*0.25*t))+0.10*sin(2*PI*493.88*t)+0.07*sin(2*PI*587.33*t)*(0.5+0.5*sin(2*PI*0.12*t))" \
    "0.22*sin(2*PI*262.10*t)*(0.7+0.3*cos(2*PI*0.18*t))+0.16*sin(2*PI*329.10*t)+0.13*sin(2*PI*392.40*t)*(0.6+0.4*cos(2*PI*0.25*t))+0.10*sin(2*PI*493.30*t)+0.07*sin(2*PI*587.90*t)*(0.5+0.5*cos(2*PI*0.12*t))"

# Track 2: Rhythmic pentatonic pulse (32s)
make_track 2 "02 - Glass Pulse.m4a" "Glass Pulse" 32 \
    "0.20*sin(2*PI*220.00*t)*exp(-2.2*mod(t,1.0))+0.15*sin(2*PI*329.63*t)*exp(-2.6*mod(t+0.5,1.0))+0.14*sin(2*PI*440.00*t)*exp(-3.0*mod(t+0.25,0.5))+0.10*sin(2*PI*523.25*t)*(0.5+0.5*sin(2*PI*0.25*t))" \
    "0.20*sin(2*PI*220.30*t)*exp(-2.2*mod(t,1.0))+0.15*sin(2*PI*329.20*t)*exp(-2.6*mod(t+0.5,1.0))+0.14*sin(2*PI*440.40*t)*exp(-3.0*mod(t+0.75,0.5))+0.10*sin(2*PI*523.80*t)*(0.5+0.5*cos(2*PI*0.25*t))"

# Track 3: Deep Fmaj7 resonance for EQ / spectrum testing (32s)
make_track 3 "03 - Midnight Tape.m4a" "Midnight Tape" 32 \
    "0.24*sin(2*PI*174.61*t)*(0.8+0.2*sin(2*PI*0.15*t))+0.16*sin(2*PI*261.63*t)+0.14*sin(2*PI*329.63*t)*(0.6+0.4*sin(2*PI*0.30*t))+0.09*sin(2*PI*440.00*t)+0.06*sin(2*PI*659.25*t)*exp(-1.8*mod(t,2.0))" \
    "0.24*sin(2*PI*174.90*t)*(0.8+0.2*cos(2*PI*0.15*t))+0.16*sin(2*PI*261.20*t)+0.14*sin(2*PI*330.10*t)*(0.6+0.4*cos(2*PI*0.30*t))+0.09*sin(2*PI*440.50*t)+0.06*sin(2*PI*658.70*t)*exp(-1.8*mod(t+1.0,2.0))"

echo
echo "synthetic demo library:"
ls -lh "$DEST"
du -sh "$ROOT/player/platform/wasm/demo-media/Music"
