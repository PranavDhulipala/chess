"""Track 10C: the chesscpp module (Position, Network, Evaluator, NumPy, GIL)."""
import copy
import gc
import threading
import time

import numpy as np
import pytest

import chesscpp

KIWIPETE = "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1"


# --- Position --------------------------------------------------------------


def test_start_position_and_moves():
    pos = chesscpp.Position()
    assert pos.fen() == chesscpp.START_FEN
    assert len(pos.legal_moves()) == 20
    assert "e2e4" in pos.legal_moves()
    pos.make_move("e2e4")
    assert pos.side_to_move == "b"
    assert pos.fen() == "rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq - 0 1"


def test_fen_round_trip_and_value_semantics():
    pos = chesscpp.Position(KIWIPETE)
    assert pos.fen() == KIWIPETE
    assert len(pos.legal_moves()) == 48
    other = pos.copy()
    other.make_move("e1g1")
    assert pos.fen() == KIWIPETE  # copies are independent
    assert copy.deepcopy(pos) == pos
    assert pos.after("e1g1") == other
    assert hash(pos) == hash(chesscpp.Position.from_fen(KIWIPETE))


def test_exceptions_are_translated():
    with pytest.raises(chesscpp.FenError):
        chesscpp.Position("not a fen")
    with pytest.raises(ValueError):  # FenError is a ValueError
        chesscpp.Position.from_fen("8/8/8/8 w - - 0 1")
    pos = chesscpp.Position()
    with pytest.raises(chesscpp.IllegalMoveError) as info:
        pos.make_move("e2e5")
    assert "e2e5" in str(info.value)
    assert issubclass(chesscpp.IllegalMoveError, ValueError)
    with pytest.raises(chesscpp.NetworkFileError):
        chesscpp.Network.load("this/file/does/not/exist.nnue")
    assert issubclass(chesscpp.NetworkFileError, OSError)
    with pytest.raises(chesscpp.NetworkFileError, match="magic"):
        chesscpp.Network.from_bytes(b"XXXX" + b"\0" * 100)
    with pytest.raises(ValueError):
        chesscpp.Evaluator(chesscpp.Network.random(1), backend="gpu-of-the-future")


def test_perft():
    assert chesscpp.Position().perft(3) == 8902
    assert chesscpp.Position(KIWIPETE).perft(2) == 2039


# --- NumPy and the buffer protocol ------------------------------------------


def test_planes_are_a_zero_copy_numpy_view():
    pos = chesscpp.Position()
    planes = pos.planes()
    a = np.asarray(planes)
    b = np.asarray(planes)
    assert a.shape == (12, 8, 8) and a.dtype == np.float32
    assert a.sum() == 32
    assert a[0, 1].sum() == 8           # white pawns on rank 2
    assert a[6 + 5, 7, 4] == 1          # black king on e8
    a[0, 0, 0] = 42                     # same memory: b sees the write
    assert b[0, 0, 0] == 42
    assert np.shares_memory(a, b)


def test_numpy_view_keeps_the_buffer_alive():
    a = np.asarray(chesscpp.Position().planes())  # the Planes temporary has no other reference
    gc.collect()
    junk = [chesscpp.Position().planes() for _ in range(1000)]  # reuse freed memory, if any
    assert a.sum() == 32 and a[5, 0, 4] == 1  # white king still on e1: the array kept Planes alive
    del junk


def test_feature_indices():
    idx = chesscpp.feature_indices([chesscpp.Position(), chesscpp.Position("4k3/8/8/8/8/8/8/4K3 b - - 0 1")])
    assert idx.shape == (2, 2, 32) and idx.dtype == np.int32
    assert (idx[0] >= 0).all()                       # 32 pieces, no padding
    assert (idx[1, :, 2:] == -1).all()               # 2 pieces, then padding
    # Black to move: its own king (from its flipped view: e1 = 4) is feature 5*64 + 4.
    assert 5 * 64 + 4 in idx[1, 0]


# --- Network and Evaluator ----------------------------------------------------


def test_network_bytes_round_trip(tmp_path):
    net = chesscpp.Network.random(3)
    data = net.to_bytes()
    assert data[:4] == b"CCNN"
    path = tmp_path / "net.nnue"
    net.save(str(path))
    assert path.read_bytes() == data
    ev1, ev2 = chesscpp.Evaluator(net), chesscpp.Evaluator(chesscpp.Network.load(str(path)))
    pos = chesscpp.Position(KIWIPETE)
    assert ev1.evaluate_raw(pos) == ev2.evaluate_raw(pos)


def test_evaluator_keeps_the_network_alive():
    net = chesscpp.Network.random(4)
    ev = chesscpp.Evaluator(net)
    expected = ev.evaluate_raw(chesscpp.Position())
    del net
    gc.collect()
    assert ev.evaluate_raw(chesscpp.Position()) == expected  # shared_ptr ownership


def test_backends_agree_and_batch_matches():
    net = chesscpp.Network.random(5)
    rng = np.random.default_rng(0)
    positions = []
    pos = chesscpp.Position()
    for _ in range(300):
        moves = pos.legal_moves()
        if not moves:
            pos = chesscpp.Position()
            continue
        pos.make_move(moves[rng.integers(len(moves))])
        positions.append(pos.copy())
    results = {}
    for backend in chesscpp.available_backends():
        ev = chesscpp.Evaluator(net, backend=backend)
        assert ev.backend == backend
        single = np.array([ev.evaluate_raw(p) for p in positions], dtype=np.int32)
        np.testing.assert_array_equal(ev.evaluate_batch(positions, raw=True), single)
        np.testing.assert_array_equal(ev.evaluate_batch(positions, raw=True, batched=True), single)
        results[backend] = single
    first = next(iter(results.values()))
    for r in results.values():
        np.testing.assert_array_equal(r, first)
    assert "scalar" in results
    assert ("avx2" in results) == chesscpp.cpu_has_avx2()


def test_long_calls_release_the_gil():
    """While perft runs in C++ (GIL released), a Python thread keeps counting."""
    ticks = []
    done = threading.Event()

    def ticker():
        while not done.is_set():
            ticks.append(time.perf_counter())
            time.sleep(0.001)

    t = threading.Thread(target=ticker)
    t.start()
    try:
        start = time.perf_counter()
        chesscpp.Position(KIWIPETE).perft(4)  # ~4M nodes: tens to hundreds of ms
        end = time.perf_counter()
    finally:
        done.set()
        t.join()
    during = [x for x in ticks if start < x < end]
    # With the GIL held for the whole call, the ticker could not run at all.
    assert len(during) >= 3, "perft held the GIL (%d ticks in %.3fs)" % (len(during), end - start)
