#!/usr/bin/env python3
"""Train the ChessCpp NNUE on self-play data with PyTorch (track 10D).

    chess_selfplay --games 20000 --nodes 5000 --threads 14 --out data/selfplay/gen1.bin
    python python/nnue_selfplay_train.py data/selfplay/gen1.bin --out gen1.nnue

Same network as track 10C (768 -> 2x256 -> 32 -> 1, src/nnue/layout.hpp) and
the same file format: the C++ loader and the AVX2/CUDA kernels don't change.
What changes is the data: positions from our engine's own games, labelled
with its search score *and* the game's result (python/nnue_train.py imitated
PeSTO on random positions and lost ~540 Elo to it).

  loss  = (sigmoid(y) - target)^2,  y in units of 400 cp
  target = lam * sigmoid(score / 400) + (1 - lam) * result / 2

Quantization-aware: the forward pass rounds weights and activations to the
integer grid (straight-through gradients), so the exported integer network
computes what was trained. Runs on the GPU when there is one.
"""
from __future__ import annotations

import argparse
import sys
import time
from pathlib import Path
from typing import List, Optional, Sequence

import numpy as np
import torch

import chesscpp
import nnue_train as base  # quantize, write_weights, forward_quantized: one export path for 10C and 10D

INPUTS, HIDDEN, L1 = base.INPUTS, base.HIDDEN, base.L1
QA, QB, OUTPUT_SCALE = base.QA, base.QB, base.OUTPUT_SCALE

RECORD = np.dtype([("board", "u1", 32), ("stm", "u1"), ("result", "u1"), ("score", "<i2")])  # selfplay.hpp
assert RECORD.itemsize == 36


def load(paths: Sequence[Path]) -> np.ndarray:
    return np.concatenate([np.fromfile(p, dtype=RECORD) for p in paths])


# ---------------------------------------------------------------------------
# Features, on the device, a batch at a time
# ---------------------------------------------------------------------------


def features(board: torch.Tensor, stm: torch.Tensor):
    """board (B, 32) uint8, stm (B,) -> dense (B, 768) inputs for the side to move and the other side."""
    # BEGIN SOLUTION(track10): Unpack the nibbles and build both perspectives' one-hot features (src/nnue/features.hpp).
    b = board.long()
    codes = torch.stack([b & 15, b >> 4], dim=2).reshape(-1, 64)  # square 2k low nibble, 2k+1 high
    kind, black = codes & 7, codes >> 3
    sq = torch.arange(64, device=board.device)
    present = kind > 0
    white_view = (black * 6 + kind - 1) * 64 + sq               # White's pieces are "ours" (relation 0)
    black_view = ((1 - black) * 6 + kind - 1) * 64 + (sq ^ 56)  # flipped board, Black's pieces are "ours"

    def dense(idx: torch.Tensor) -> torch.Tensor:
        x = torch.zeros(idx.shape[0], INPUTS + 1, device=board.device)
        x.scatter_(1, torch.where(present, idx, INPUTS), 1.0)  # column 768 takes the empty squares
        return x[:, :INPUTS]

    xw, xb = dense(white_view), dense(black_view)
    white = (stm == 0).unsqueeze(1)
    return torch.where(white, xw, xb), torch.where(white, xb, xw)
    # STUB raise NotImplementedError("features")
    # END SOLUTION


# ---------------------------------------------------------------------------
# The network
# ---------------------------------------------------------------------------


def fake_quant(x: torch.Tensor, scale: float) -> torch.Tensor:
    """Round to the integer grid in the forward pass; pass the gradient straight through."""
    return x + (torch.round(x * scale) / scale - x).detach()


class Net(torch.nn.Module):
    def __init__(self, seed: int):
        super().__init__()
        p = base.init_params(np.random.default_rng(seed))  # the 10C initialisation
        self.W0, self.b0 = torch.nn.Parameter(torch.from_numpy(p["W0"])), torch.nn.Parameter(torch.from_numpy(p["b0"]))
        self.W1, self.b1 = torch.nn.Parameter(torch.from_numpy(p["W1"])), torch.nn.Parameter(torch.from_numpy(p["b1"]))
        self.w2, self.b2 = torch.nn.Parameter(torch.from_numpy(p["w2"])), torch.nn.Parameter(torch.from_numpy(p["b2"]))

    def forward(self, xs: torch.Tensor, xn: torch.Tensor) -> torch.Tensor:
        # BEGIN SOLUTION(track10): The quantization-aware forward pass: the integer network of layout.hpp, in float.
        W0, b0 = fake_quant(self.W0, QA), fake_quant(self.b0, QA)
        a = torch.cat([xs @ W0 + b0, xn @ W0 + b0], dim=1)
        a = fake_quant(a.clamp(0, 1), QA)
        z1 = a @ fake_quant(self.W1, QB).T + fake_quant(self.b1, QA * QB)
        h = fake_quant(z1.clamp(0, 1), QA)
        return h @ fake_quant(self.w2, QB) + fake_quant(self.b2, QA * QB)[0]
        # STUB raise NotImplementedError("forward")
        # END SOLUTION

    def clamp_(self) -> None:
        limit = 127.0 / QB  # int8 weights
        with torch.no_grad():
            self.W1.clamp_(-limit, limit)
            self.w2.clamp_(-limit, limit)

    def numpy_params(self) -> base.Params:
        return {k: v.detach().cpu().numpy().astype(np.float32) for k, v in self.named_parameters()}


def targets(score: torch.Tensor, result: torch.Tensor, lam: float) -> torch.Tensor:
    return lam * torch.sigmoid(score.float() / OUTPUT_SCALE) + (1 - lam) * result.float() / 2


# ---------------------------------------------------------------------------
# Training
# ---------------------------------------------------------------------------


def train(net: Net, data: np.ndarray, epochs: int, batch: int, lr: float, lam: float, device: torch.device,
          seed: int, log=print) -> List[float]:
    gen = torch.Generator(device="cpu").manual_seed(seed)
    board = torch.from_numpy(np.ascontiguousarray(data["board"])).to(device)
    stm = torch.from_numpy(data["stm"].astype(np.int64)).to(device)
    target = targets(torch.from_numpy(data["score"].astype(np.int64)), torch.from_numpy(data["result"].astype(np.int64)),
                     lam).to(device)
    n = len(data)
    n_val = max(1, n // 50)  # the last 2% for validation
    opt = torch.optim.Adam(net.parameters(), lr=lr)
    sched = torch.optim.lr_scheduler.CosineAnnealingLR(opt, T_max=epochs)

    def loss_on(idx: torch.Tensor) -> torch.Tensor:
        xs, xn = features(board[idx], stm[idx])
        return torch.mean((torch.sigmoid(net(xs, xn)) - target[idx]) ** 2)

    history = []
    for epoch in range(epochs):
        t0 = time.perf_counter()
        order = torch.randperm(n - n_val, generator=gen).to(device)
        total = 0.0
        for start in range(0, len(order), batch):
            idx = order[start:start + batch]
            loss = loss_on(idx)
            opt.zero_grad(set_to_none=True)
            loss.backward()
            opt.step()
            net.clamp_()
            total += loss.item() * len(idx)
        sched.step()
        with torch.no_grad():
            val = float(np.mean([loss_on(torch.arange(s, min(s + batch, n), device=device)).item()
                                 for s in range(n - n_val, n, batch)]))
        history.append(val)
        log("epoch %2d  train %.6f  val %.6f  (%.1fs)" % (epoch + 1, total / len(order), val, time.perf_counter() - t0))
    return history


# ---------------------------------------------------------------------------
# Export check: C++ must compute exactly the NumPy integer model
# ---------------------------------------------------------------------------


def fen(r: np.void) -> str:
    rows = []
    for rank in range(7, -1, -1):
        row, empty = "", 0
        for file in range(8):
            s = rank * 8 + file
            code = (int(r["board"][s // 2]) >> (4 * (s & 1))) & 15
            if not code:
                empty += 1
                continue
            if empty:
                row, empty = row + str(empty), 0
            row += "PNBRQK"[(code & 7) - 1].lower() if code & 8 else "PNBRQK"[(code & 7) - 1]
        rows.append(row + (str(empty) if empty else ""))
    return "/".join(rows) + (" b" if r["stm"] else " w") + " - - 0 1"


def check_export(q, path: Path, sample: np.ndarray) -> float:
    positions = [chesscpp.Position.from_fen(fen(r)) for r in sample]
    cpp = chesscpp.Evaluator(chesscpp.Network.load(str(path))).evaluate_batch(positions, raw=True)
    ref = base.forward_quantized(q, chesscpp.feature_indices(positions))
    if not np.array_equal(cpp, ref):
        raise RuntimeError("C++ and the NumPy integer model disagree")
    return float(np.mean(np.abs(sample["score"] - base.to_centipawns(cpp))))


def main(argv: Optional[Sequence[str]] = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("data", type=Path, nargs="+", help="chess_selfplay output files")
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--epochs", type=int, default=20)
    ap.add_argument("--batch", type=int, default=16384)
    ap.add_argument("--lr", type=float, default=2e-3)
    ap.add_argument("--lam", type=float, default=0.7, help="weight of the search score against the game result")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--device", default="cuda" if torch.cuda.is_available() else "cpu")
    args = ap.parse_args(argv)

    torch.manual_seed(args.seed)
    data = load(args.data)
    data = data[np.random.default_rng(args.seed).permutation(len(data))]
    device = torch.device(args.device)
    print("%d positions from %s; device %s" % (len(data), ", ".join(map(str, args.data)), device))

    net = Net(args.seed).to(device)
    train(net, data, args.epochs, args.batch, args.lr, args.lam, device, args.seed)

    q = base.quantize(net.numpy_params())
    base.write_weights(q, args.out)
    err = check_export(q, args.out, data[-2000:])
    print("wrote %s; C++ == NumPy integer model; mean |search score - net| = %.1f cp (validation)" % (args.out, err))
    return 0


if __name__ == "__main__":
    sys.exit(main())
