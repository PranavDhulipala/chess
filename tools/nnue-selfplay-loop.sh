#!/usr/bin/env bash
# One generation of NNUE self-play retraining (track 10D):
#   generate -> train -> SPRT against the champion -> promote only on H1.
#
#   tools/nnue-selfplay-loop.sh 1          # generation 1 (plays with PeSTO: no champion network yet)
#   tools/nnue-selfplay-loop.sh 2          # plays with the champion, trains on gen1 + gen2 data
#
# Environment (defaults in brackets):
#   BUILD [build/linux-gcc]   PYTHON [.venv/bin/python]
#   GAMES [20000] NODES [5000] THREADS [nproc-2]    self-play (SEED [gen * 1000003])
#   EPOCHS [40] LAM [0.7]                           training
#   MOVETIME [40] CONCURRENCY [6] MAX_GAMES [3000]  the SPRT [0, 10] match
#
# Data and candidates go to data/selfplay/ (gitignored). Every generation,
# promoted or not, is appended to data/nnue/generations.tsv (committed). On H1
# the candidate becomes data/nnue/chesscpp-768.nnue, the bundled network.
set -euo pipefail
cd "$(dirname "$0")/.."

GEN=${1:?usage: $0 <generation number>}
BUILD=${BUILD:-build/linux-gcc}
PYTHON=${PYTHON:-.venv/bin/python}
GAMES=${GAMES:-20000} NODES=${NODES:-5000} THREADS=${THREADS:-$(($(nproc) - 2))}
EPOCHS=${EPOCHS:-40} LAM=${LAM:-0.7}
MOVETIME=${MOVETIME:-40} CONCURRENCY=${CONCURRENCY:-6} MAX_GAMES=${MAX_GAMES:-3000}

DIR=data/selfplay
LEDGER=data/nnue/generations.tsv
DEFAULT_NET=data/nnue/chesscpp-768.nnue
mkdir -p "$DIR"
[[ -f $LEDGER ]] || printf 'gen\tdate\tcommit\tgames\tnodes\tpositions\tdata\tseed\tepochs\tlam\tval_loss\tchampion\tmovetime\tW\tD\tL\telo\tllr\tdecision\n' > "$LEDGER"

# The champion: the last promoted generation's network, else PeSTO.
champion=$(awk -F'\t' '$19 == "H1" { g = $1 } END { print g }' "$LEDGER")
if [[ -n $champion ]]; then
    champ_spec="own,nnue=$PWD/$DEFAULT_NET" champ_name="gen$champion"
    play_with=(--nnue "$PWD/$DEFAULT_NET")
else
    champ_spec="own,nnue=0" champ_name="PeSTO"
    play_with=()
fi
echo "== generation $GEN: champion $champ_name"

seed=${SEED:-$((GEN * 1000003))}
data="$DIR/gen$GEN.bin"
if [[ ! -s $data ]]; then
    "$BUILD/chess_selfplay" --games "$GAMES" --nodes "$NODES" --threads "$THREADS" --seed "$seed" \
        --out "$data.part" "${play_with[@]}"
    mv "$data.part" "$data"
fi

# Train on every generation's data so far.
files=$(ls "$DIR"/gen*.bin | sort -V)
cand="$DIR/gen$GEN.nnue"
env -u PYTHONPATH "$PYTHON" python/nnue_selfplay_train.py $files --out "$cand" --epochs "$EPOCHS" --lam "$LAM" \
    --seed "$GEN" | tee "$DIR/gen$GEN.train.log"
val=$(awk '/^epoch/ { v = $6 } END { print v }' "$DIR/gen$GEN.train.log")
positions=$(( $(cat $files | wc -c) / 36 ))

"$BUILD/chess_match" --a "own,nnue=$PWD/$cand" --b "$champ_spec" --sprt 0 10 --games "$MAX_GAMES" \
    --movetime "$MOVETIME" --concurrency "$CONCURRENCY" | tee "$DIR/gen$GEN.match.log"
read -r W D L < <(sed -n 's/^Result of .*: W \([0-9]*\) D \([0-9]*\) L \([0-9]*\) .*/\1 \2 \3/p' "$DIR/gen$GEN.match.log")
elo=$(awk '/^Elo difference/ { print $3 }' "$DIR/gen$GEN.match.log")
llr=$(awk '/^SPRT/ { print $5 }' "$DIR/gen$GEN.match.log")
decision=$(grep -q 'H1 accepted' "$DIR/gen$GEN.match.log" && echo H1 || (grep -q 'H0 accepted' "$DIR/gen$GEN.match.log" && echo H0 || echo none))

printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n' \
    "$GEN" "$(date -u +%F)" "$(git rev-parse --short HEAD)" "$GAMES" "$NODES" "$positions" \
    "$(echo $files | xargs -n1 basename | paste -sd+)" "$seed" "$EPOCHS" "$LAM" "$val" "$champ_name" "$MOVETIME" \
    "$W" "$D" "$L" "$elo" "$llr" "$decision" >> "$LEDGER"

if [[ $decision == H1 ]]; then
    cp "$cand" "$DEFAULT_NET"
    echo "== generation $GEN promoted: $DEFAULT_NET (Elo $elo vs $champ_name)"
else
    echo "== generation $GEN not promoted ($decision, Elo $elo vs $champ_name)"
fi
