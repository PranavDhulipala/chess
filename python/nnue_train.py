#!/usr/bin/env python3
"""Train the ChessCpp NNUE in NumPy and write the weights file C++ loads.

Track 10C. No PyTorch: the network is small enough to train with hand-written
backpropagation, which is also the clearest way to see what the C++ forward
pass computes.

    python python/nnue_train.py --out data/nnue/chesscpp-768.nnue
    python python/nnue_train.py --positions 4000 --stockfish   # labels from $CHESSCPP_STOCKFISH

Pipeline:
  1. positions   random games played with chesscpp (the C++ move generator)
  2. labels      a material + piece-square evaluation (instant), or Stockfish
  3. features    chesscpp.feature_indices -> (N, 2, 32), dense 0/1 (N, 768) per side
  4. training    float32 network, Adam, sigmoid-scaled MSE
  5. quantize    the integer network of src/nnue/layout.hpp, then write the file
  6. check       C++ (chesscpp.Evaluator) must give exactly forward_quantized()

Python 3.8+ (the Windows reference machine runs 3.8).
"""
from __future__ import annotations

import argparse
import os
import struct
import subprocess
import sys
import time
from pathlib import Path
from typing import Dict, List, Optional, Sequence, Tuple

import numpy as np

import chesscpp

INPUTS, HIDDEN, L1 = chesscpp.INPUTS, chesscpp.HIDDEN, chesscpp.L1
QA, QB, OUTPUT_SCALE = chesscpp.QA, chesscpp.QB, chesscpp.OUTPUT_SCALE
MAGIC, VERSION = b"CCNN", 1

# ---------------------------------------------------------------------------
# 1. Positions
# ---------------------------------------------------------------------------


def random_positions(count: int, rng: np.random.Generator, max_plies: int = 80) -> List[chesscpp.Position]:
    """Positions from random games (every position of every game)."""
    out: List[chesscpp.Position] = []
    while len(out) < count:
        pos = chesscpp.Position()
        plies = int(rng.integers(8, max_plies))
        for _ in range(plies):
            moves = pos.legal_moves()
            if not moves:
                break
            pos.make_move(moves[int(rng.integers(len(moves)))])
            out.append(pos.copy())
    return out[:count]


# ---------------------------------------------------------------------------
# 2. Labels
# ---------------------------------------------------------------------------

PIECE_VALUES = np.array([100, 320, 330, 500, 900, 0], dtype=np.float32)  # P N B R Q K
# A gentle "go to the centre" bonus for every piece, and "advance" for pawns.
_centre = np.array([[3.5 - abs(3.5 - f) + 3.5 - abs(3.5 - r) for f in range(8)] for r in range(8)], dtype=np.float32)
PST = np.zeros((6, 8, 8), dtype=np.float32)
PST[0] = np.arange(8, dtype=np.float32)[:, None] * 6.0  # pawns: +6 cp per rank advanced
PST[1] = _centre * 6.0 - 20.0                             # knights love the centre
PST[2] = _centre * 3.0
PST[4] = _centre * 1.0
PST[5] = -_centre * 4.0                                   # king: stay home


def material_pst_eval(planes: np.ndarray, white_to_move: np.ndarray) -> np.ndarray:
    """planes (N, 12, 8, 8) -> centipawns from the side to move's view."""
    white = planes[:, :6]
    black = planes[:, 6:, ::-1, :]  # flip ranks: Black's pawns advance "upwards" too
    score = (white.sum(axis=(2, 3)) - black.sum(axis=(2, 3))) @ PIECE_VALUES
    score += (white * PST).sum(axis=(1, 2, 3)) - (black * PST).sum(axis=(1, 2, 3))
    return np.where(white_to_move, score, -score).astype(np.float32)


def stockfish_eval(fens: Sequence[str], engine: str, depth: int = 8) -> np.ndarray:
    """Centipawns (side to move) from Stockfish over UCI. Slow: use few positions."""
    proc = subprocess.Popen([engine], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
    assert proc.stdin is not None and proc.stdout is not None

    def send(cmd: str) -> None:
        proc.stdin.write(cmd + "\n")  # type: ignore[union-attr]

    def wait_for(prefix: str) -> str:
        while True:
            line = proc.stdout.readline()  # type: ignore[union-attr]
            if not line:
                raise RuntimeError("stockfish exited")
            if line.startswith(prefix):
                return line

    send("uci")
    wait_for("uciok")
    out = np.zeros(len(fens), dtype=np.float32)
    for i, fen in enumerate(fens):
        send("position fen " + fen)
        send("go depth %d" % depth)
        score = 0.0
        while True:
            line = proc.stdout.readline()
            if line.startswith("info") and " score " in line:
                words = line.split()
                kind, value = words[words.index("score") + 1], int(words[words.index("score") + 2])
                score = float(value) if kind == "cp" else (3000.0 if value > 0 else -3000.0)
            elif line.startswith("bestmove") or not line:
                break
        out[i] = score
    send("quit")
    proc.wait(timeout=10)
    return out


# ---------------------------------------------------------------------------
# 3. Features
# ---------------------------------------------------------------------------


def dense_features(indices: np.ndarray) -> Tuple[np.ndarray, np.ndarray]:
    """(N, 2, 32) indices padded with -1 -> two dense (N, 768) float32 matrices."""
    n = indices.shape[0]
    dense = np.zeros((2, n, INPUTS + 1), dtype=np.float32)  # column 768 absorbs the padding
    rows = np.repeat(np.arange(n), indices.shape[2])
    for p in range(2):
        cols = indices[:, p, :].reshape(-1).copy()
        cols[cols < 0] = INPUTS
        dense[p, rows, cols] = 1.0
    return dense[0, :, :INPUTS], dense[1, :, :INPUTS]


# ---------------------------------------------------------------------------
# 4. The float network and its training
# ---------------------------------------------------------------------------

Params = Dict[str, np.ndarray]


def init_params(rng: np.random.Generator) -> Params:
    return {
        "W0": rng.normal(0.0, 0.05, (INPUTS, HIDDEN)).astype(np.float32),
        "b0": np.full(HIDDEN, 0.3, dtype=np.float32),
        "W1": rng.normal(0.0, 1.0 / np.sqrt(2 * HIDDEN), (L1, 2 * HIDDEN)).astype(np.float32),
        "b1": np.zeros(L1, dtype=np.float32),
        "w2": rng.normal(0.0, 1.0 / np.sqrt(L1), L1).astype(np.float32),
        "b2": np.zeros(1, dtype=np.float32),
    }


def forward(p: Params, xs: np.ndarray, xn: np.ndarray):
    """Float forward pass. Returns y (in units of OUTPUT_SCALE cp) and the cache for backprop."""
    z0s = xs @ p["W0"] + p["b0"]
    z0n = xn @ p["W0"] + p["b0"]
    a = np.concatenate([np.clip(z0s, 0, 1), np.clip(z0n, 0, 1)], axis=1)
    z1 = a @ p["W1"].T + p["b1"]
    h = np.clip(z1, 0, 1)
    y = h @ p["w2"] + p["b2"][0]
    return y, (z0s, z0n, a, z1, h)


def sigmoid(x: np.ndarray) -> np.ndarray:
    return 1.0 / (1.0 + np.exp(-x))


def loss_and_grads(p: Params, xs: np.ndarray, xn: np.ndarray, target: np.ndarray):
    """Loss = mean (sigmoid(y) - sigmoid(t))^2, with y and t in units of 400 cp."""
    y, (z0s, z0n, a, z1, h) = forward(p, xs, xn)
    sy, st = sigmoid(y), sigmoid(target)
    loss = float(np.mean((sy - st) ** 2))
    n = xs.shape[0]
    # BEGIN SOLUTION(track10): Backpropagation through output layer, clipped ReLU, layer 1, clipped ReLU and the shared feature transformer.
    dy = 2.0 * (sy - st) * sy * (1.0 - sy) / n          # dL/dy
    g: Params = {}
    g["w2"] = h.T @ dy
    g["b2"] = np.array([dy.sum()], dtype=dy.dtype)
    dz1 = np.outer(dy, p["w2"]) * ((z1 > 0) & (z1 < 1))  # clipped ReLU passes gradient only inside (0, 1)
    g["W1"] = dz1.T @ a
    g["b1"] = dz1.sum(axis=0)
    da = dz1 @ p["W1"]
    dz0s = da[:, :HIDDEN] * ((z0s > 0) & (z0s < 1))
    dz0n = da[:, HIDDEN:] * ((z0n > 0) & (z0n < 1))
    g["W0"] = xs.T @ dz0s + xn.T @ dz0n                  # both perspectives share W0
    g["b0"] = dz0s.sum(axis=0) + dz0n.sum(axis=0)
    # STUB g = {k: np.zeros_like(v) for k, v in p.items()}
    # END SOLUTION
    return loss, g


def clamp_for_quantization(p: Params) -> None:
    """Keep the float weights inside what the integer formats can hold."""
    limit = 127.0 / QB  # int8 weights scaled by QB
    np.clip(p["W1"], -limit, limit, out=p["W1"])
    np.clip(p["w2"], -limit, limit, out=p["w2"])


def train(p: Params, xs: np.ndarray, xn: np.ndarray, target: np.ndarray, epochs: int, batch: int,
          lr: float, rng: np.random.Generator, log=print) -> List[float]:
    m = {k: np.zeros_like(v) for k, v in p.items()}
    v = {k: np.zeros_like(v) for k, v in p.items()}
    beta1, beta2, eps, step = 0.9, 0.999, 1e-8, 0
    history = []
    for epoch in range(epochs):
        order = rng.permutation(xs.shape[0])
        total = 0.0
        for start in range(0, len(order), batch):
            idx = order[start:start + batch]
            loss, g = loss_and_grads(p, xs[idx], xn[idx], target[idx])
            total += loss * len(idx)
            step += 1
            for k in p:  # Adam
                m[k] = beta1 * m[k] + (1 - beta1) * g[k]
                v[k] = beta2 * v[k] + (1 - beta2) * g[k] ** 2
                mhat = m[k] / (1 - beta1 ** step)
                vhat = v[k] / (1 - beta2 ** step)
                p[k] -= (lr * mhat / (np.sqrt(vhat) + eps)).astype(np.float32)
            clamp_for_quantization(p)
        history.append(total / len(order))
        log("epoch %2d  loss %.6f" % (epoch + 1, history[-1]))
    return history


# ---------------------------------------------------------------------------
# 5. Quantization and the weights file (format: src/nnue/network.hpp)
# ---------------------------------------------------------------------------

QParams = Dict[str, np.ndarray]


def quantize(p: Params) -> QParams:
    # BEGIN SOLUTION(track10): Quantize: activations x QA, layer weights x QB, biases x QA*QB; round and clip to the integer types.
    def q(x: np.ndarray, scale: float, dtype) -> np.ndarray:
        info = np.iinfo(dtype)
        return np.clip(np.round(x * scale), info.min, info.max).astype(dtype)

    return {
        "ft_bias": q(p["b0"], QA, np.int16),
        "ft_weights": q(p["W0"], QA, np.int16),        # [768][256]
        "l1_bias": q(p["b1"], QA * QB, np.int32),
        "l1_weights": q(p["W1"], QB, np.int8),         # [32][512]
        "out_bias": q(p["b2"], QA * QB, np.int32),     # one value
        "out_weights": q(p["w2"], QB, np.int8),
    }
    # STUB raise NotImplementedError("quantize")
    # END SOLUTION


def fnv1a(data: bytes) -> int:
    h = 2166136261
    for b in data:
        h = ((h ^ b) * 16777619) & 0xFFFFFFFF
    return h


def to_bytes(q: QParams) -> bytes:
    payload = b"".join([
        q["ft_bias"].astype("<i2").tobytes(),
        q["ft_weights"].astype("<i2").tobytes(),
        q["l1_bias"].astype("<i4").tobytes(),
        q["l1_weights"].astype("i1").tobytes(),
        q["out_bias"].astype("<i4").tobytes(),
        q["out_weights"].astype("i1").tobytes(),
    ])
    header = MAGIC + struct.pack("<6I", VERSION, INPUTS, HIDDEN, L1, len(payload), fnv1a(payload))
    return header + payload


def write_weights(q: QParams, path: Path) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(to_bytes(q))


def forward_quantized(q: QParams, indices: np.ndarray) -> np.ndarray:
    """The integer forward pass, exactly as the C++ kernels compute it (raw outputs)."""
    n = indices.shape[0]
    ft = np.vstack([q["ft_weights"].astype(np.int32), np.zeros((1, HIDDEN), np.int32)])  # row 768: padding
    acts = []
    for p in range(2):
        idx = np.where(indices[:, p, :] < 0, INPUTS, indices[:, p, :])
        acc = q["ft_bias"].astype(np.int32) + ft[idx].sum(axis=1)
        acc = acc.astype(np.int16)  # wraps modulo 2^16 like the C++ int16 accumulator
        acts.append(np.clip(acc.astype(np.int32), 0, QA))
    a = np.concatenate(acts, axis=1)                                   # (n, 512)
    z1 = a @ q["l1_weights"].astype(np.int32).T + q["l1_bias"]          # (n, 32)
    h = np.clip(z1 >> int(np.log2(QB)), 0, QA)
    return (h @ q["out_weights"].astype(np.int32) + q["out_bias"][0]).astype(np.int32).reshape(n)


def to_centipawns(raw: np.ndarray) -> np.ndarray:
    # C++ integer division truncates toward zero; so must we.
    return np.trunc(raw.astype(np.int64) * OUTPUT_SCALE / (QA * QB)).astype(np.int32)


# ---------------------------------------------------------------------------
# Main
# ---------------------------------------------------------------------------


def build_dataset(count: int, rng: np.random.Generator, stockfish: Optional[str] = None):
    positions = random_positions(count, rng)
    planes = np.stack([np.asarray(p.planes()) for p in positions])
    white = np.array([p.side_to_move == "w" for p in positions])
    if stockfish:
        cp = stockfish_eval([p.fen() for p in positions], stockfish)
    else:
        cp = material_pst_eval(planes, white)
    indices = chesscpp.feature_indices(positions)
    return positions, indices, cp


def main(argv: Optional[Sequence[str]] = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", type=Path, default=Path(__file__).resolve().parent.parent / "data/nnue/chesscpp-768.nnue")
    ap.add_argument("--positions", type=int, default=30000)
    ap.add_argument("--epochs", type=int, default=12)
    ap.add_argument("--batch", type=int, default=256)
    ap.add_argument("--lr", type=float, default=2e-3)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--stockfish", action="store_true", help="label with $CHESSCPP_STOCKFISH (slow)")
    args = ap.parse_args(argv)

    engine = os.environ.get("CHESSCPP_STOCKFISH") if args.stockfish else None
    if args.stockfish and not engine:
        print("--stockfish needs CHESSCPP_STOCKFISH set to a Stockfish executable", file=sys.stderr)
        return 2

    rng = np.random.default_rng(args.seed)
    t0 = time.perf_counter()
    positions, indices, cp = build_dataset(args.positions, rng, engine)
    print("%d positions, labels by %s (%.1fs)" % (len(positions), "Stockfish" if engine else "material+PST",
                                                 time.perf_counter() - t0))
    xs, xn = dense_features(indices)
    target = np.clip(cp, -3000, 3000) / OUTPUT_SCALE

    params = init_params(rng)
    t0 = time.perf_counter()
    train(params, xs, xn, target.astype(np.float32), args.epochs, args.batch, args.lr, rng)
    print("trained in %.1fs" % (time.perf_counter() - t0))

    q = quantize(params)
    write_weights(q, args.out)
    print("wrote", args.out)

    # The C++ evaluator must compute exactly what the NumPy integer model does.
    evaluator = chesscpp.Evaluator(chesscpp.Network.load(str(args.out)))
    sample = positions[:500]
    cpp = evaluator.evaluate_batch(sample, raw=True)
    ref = forward_quantized(q, indices[:500])
    if not np.array_equal(cpp, ref):
        print("MISMATCH between C++ and the NumPy integer model", file=sys.stderr)
        return 1
    float_cp = forward(params, xs[:500], xn[:500])[0] * OUTPUT_SCALE
    print("C++ == NumPy integer model on 500 positions; mean |label - C++| = %.1f cp, "
          "mean |float - quantized| = %.1f cp" % (np.mean(np.abs(cp[:500] - to_centipawns(cpp))),
                                                 np.mean(np.abs(float_cp - to_centipawns(cpp)))))
    return 0


if __name__ == "__main__":
    sys.exit(main())
