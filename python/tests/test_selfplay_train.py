"""Track 10D: the PyTorch trainer reads self-play records and exports a network C++ evaluates identically."""
import numpy as np
import pytest

import chesscpp

# A skip marker, not pytest.importorskip: a module-level skip stopped collection
# of the other test files under ROS's pytest plugins (Ubuntu with ROS sourced).
try:
    import torch
    import nnue_selfplay_train as st
except ImportError:
    torch = None
pytestmark = pytest.mark.skipif(torch is None, reason="needs PyTorch")


def records_from(fens, scores, results):
    """Records as chess_selfplay writes them (selfplay.hpp), built in Python."""
    out = np.zeros(len(fens), dtype=st.RECORD)
    for r, fen, score, result in zip(out, fens, scores, results):
        placement, side = fen.split()[:2]
        s = 56
        for ch in placement:
            if ch == "/":
                s -= 16
            elif ch.isdigit():
                s += int(ch)
            else:
                code = "PNBRQK".index(ch.upper()) + 1 + (8 if ch.islower() else 0)
                r["board"][s // 2] |= code << (4 * (s & 1))
                s += 1
        r["stm"], r["score"], r["result"] = side == "b", score, result
    return out


FENS = [
    "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w - - 0 1",
    "r1bqk2r/pppp1ppp/2n2n2/2b1p3/2B1P3/5N2/PPPP1PPP/RNBQ1RK1 b - - 0 1",
    "8/5k2/8/3K4/8/8/1P6/8 w - - 0 1",
]


def test_records_round_trip_to_fen():
    recs = records_from(FENS, [0, 10, 300], [1, 1, 2])
    assert [st.fen(r) for r in recs] == FENS


def test_features_match_the_cpp_feature_indices():
    recs = records_from(FENS, [0, 0, 0], [1, 1, 1])
    xs, xn = st.features(torch.from_numpy(np.ascontiguousarray(recs["board"])), torch.from_numpy(recs["stm"].astype(np.int64)))
    idx = chesscpp.feature_indices([chesscpp.Position(f) for f in FENS])  # (N, 2, 32): [stm, other], -1 padded
    for i in range(len(FENS)):
        for x, p in ((xs, 0), (xn, 1)):
            want = sorted(int(k) for k in idx[i, p] if k >= 0)
            assert sorted(torch.nonzero(x[i]).flatten().tolist()) == want


def test_train_and_export_agree_with_cpp(tmp_path):
    rng = np.random.default_rng(1)
    fens = FENS * 40
    recs = records_from(fens, rng.integers(-500, 500, len(fens)), rng.integers(0, 3, len(fens)))
    net = st.Net(seed=1)
    history = st.train(net, recs, epochs=3, batch=32, lr=1e-3, lam=0.7, device=torch.device("cpu"), seed=1,
                       log=lambda *_: None)
    assert len(history) == 3
    q = st.base.quantize(net.numpy_params())
    out = tmp_path / "t.nnue"
    st.base.write_weights(q, out)
    st.check_export(q, out, recs[:20])  # raises if C++ and the integer model differ
    # Quantization-aware: the float forward pass already is the integer network (up to the >> 6 rounding).
    xs, xn = st.features(torch.from_numpy(np.ascontiguousarray(recs["board"][:20])), torch.from_numpy(recs["stm"][:20].astype(np.int64)))
    float_cp = net(xs, xn).detach().numpy() * st.OUTPUT_SCALE
    positions = [chesscpp.Position.from_fen(st.fen(r)) for r in recs[:20]]
    int_cp = st.base.to_centipawns(st.base.forward_quantized(q, chesscpp.feature_indices(positions)))
    assert np.max(np.abs(float_cp - int_cp)) < 10
