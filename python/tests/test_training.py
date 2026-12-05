"""Track 10C: training in NumPy and loading the weights back in C++."""
import numpy as np
import pytest

import chesscpp
import nnue_train as nt
from conftest import REPO


@pytest.fixture(scope="module")
def dataset():
    rng = np.random.default_rng(123)
    positions, indices, cp = nt.build_dataset(1500, rng)
    xs, xn = nt.dense_features(indices)
    return positions, indices, cp, xs, xn


def test_labels_are_material_from_the_side_to_move():
    pos = chesscpp.Position("rnb1kbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1")  # white queen up
    planes = np.asarray(pos.planes())[None]
    white_view = nt.material_pst_eval(planes, np.array([True]))[0]
    black_view = nt.material_pst_eval(planes, np.array([False]))[0]
    assert 800 < white_view < 1000
    assert black_view == -white_view
    start = np.asarray(chesscpp.Position().planes())[None]
    assert nt.material_pst_eval(start, np.array([True]))[0] == 0


def test_dense_features_match_indices(dataset):
    _, indices, _, xs, xn = dataset
    assert xs.shape == (indices.shape[0], chesscpp.INPUTS)
    np.testing.assert_array_equal(xs.sum(axis=1), (indices[:, 0] >= 0).sum(axis=1))
    i = 7
    assert set(np.flatnonzero(xn[i])) == set(indices[i, 1][indices[i, 1] >= 0])


def test_backprop_matches_numerical_gradient(dataset):
    _, _, cp, xs, xn = dataset
    rng = np.random.default_rng(0)
    params = {k: v.astype(np.float64) for k, v in nt.init_params(rng).items()}
    xs64, xn64 = xs[:16].astype(np.float64), xn[:16].astype(np.float64)
    target = (cp[:16] / chesscpp.OUTPUT_SCALE).astype(np.float64)
    _, grads = nt.loss_and_grads(params, xs64, xn64, target)
    eps = 1e-6
    checked = 0
    for name, index in [("w2", (3,)), ("b2", (0,)), ("W1", (5, 17)), ("b1", (2,)), ("b0", (9,))]:
        p = params[name]
        old = p[index]
        p[index] = old + eps
        up, _ = nt.loss_and_grads(params, xs64, xn64, target)
        p[index] = old - eps
        down, _ = nt.loss_and_grads(params, xs64, xn64, target)
        p[index] = old
        numeric = (up - down) / (2 * eps)
        assert grads[name][index] == pytest.approx(numeric, rel=1e-3, abs=1e-9), name
        checked += 1
    # W0: pick a feature that is active in the batch.
    f = int(np.flatnonzero(xs64.sum(axis=0))[0])
    p = params["W0"]
    old = p[f, 4]
    p[f, 4] = old + eps
    up, _ = nt.loss_and_grads(params, xs64, xn64, target)
    p[f, 4] = old - eps
    down, _ = nt.loss_and_grads(params, xs64, xn64, target)
    p[f, 4] = old
    assert grads["W0"][f, 4] == pytest.approx((up - down) / (2 * eps), rel=1e-3, abs=1e-9)
    assert checked == 5


def test_train_quantize_and_load_in_cpp(dataset, tmp_path):
    positions, indices, cp, xs, xn = dataset
    rng = np.random.default_rng(1)
    params = nt.init_params(rng)
    target = (np.clip(cp, -3000, 3000) / chesscpp.OUTPUT_SCALE).astype(np.float32)
    history = nt.train(params, xs, xn, target, epochs=3, batch=128, lr=2e-3, rng=rng, log=lambda *_: None)
    assert history[-1] < history[0]

    q = nt.quantize(params)
    assert q["ft_weights"].dtype == np.int16 and q["l1_weights"].dtype == np.int8
    path = tmp_path / "trained.nnue"
    nt.write_weights(q, path)

    net = chesscpp.Network.load(str(path))
    assert net.to_bytes() == path.read_bytes()
    for backend in chesscpp.available_backends():
        ev = chesscpp.Evaluator(net, backend=backend)
        cpp = ev.evaluate_batch(positions, raw=True)
        np.testing.assert_array_equal(cpp, nt.forward_quantized(q, indices))
        np.testing.assert_array_equal(ev.evaluate_batch(positions), nt.to_centipawns(cpp))


def test_shipped_network_loads():
    path = REPO / "data" / "nnue" / "chesscpp-768.nnue"
    if not path.exists():
        pytest.skip("no trained network in data/nnue")
    ev = chesscpp.Evaluator(chesscpp.Network.load(str(path)))
    assert ev.evaluate(chesscpp.Position("rnb1kbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1")) > 300
