#!/usr/bin/env bash
# Download lichess's SVG piece sets for vision_train (the screenshot reader's
# training data). They go into a cache directory and are never committed:
# their licences vary.
#
#   bash scripts/fetch-piece-sets.sh                 # into ~/.cache/chess-vision/pieces
#   bash scripts/fetch-piece-sets.sh /some/dir
#
# Each set becomes <dir>/<set>/{wK,wQ,...,bP}.svg. Files already there are kept.
set -euo pipefail

dir="${1:-$HOME/.cache/chess-vision/pieces}"
base="https://raw.githubusercontent.com/lichess-org/lila/master/public/piece"
# Every lichess set that draws real chess pieces (not letters, blank or
# abstract shapes, and not the same shape for both colours).
sets="alpha anarcandy caliente california cardinal cburnett celtic chess7 chessnut companion cooke
dubrovny fantasy firi fresca gioco governor horsey icpieces kosal leipzig maestro merida
minimal-warmth mpchess papercut pirouetti pixel reillycraig rhosgfx riohacha
shahi-ivory-brown spatial staunty tatiana totoy xkcd"

for set in $sets; do
    mkdir -p "$dir/$set"
    for piece in wK wQ wR wB wN wP bK bQ bR bB bN bP; do
        out="$dir/$set/$piece.svg"
        [[ -s "$out" ]] && continue
        curl -fsSL --retry 3 -o "$out" "$base/$set/$piece.svg" || { echo "missing: $set/$piece"; rm -f "$out"; }
    done
done
echo "piece sets in $dir"
