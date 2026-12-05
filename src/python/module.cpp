// Python bindings for ChessCpp (track 10C): module `chesscpp`.
//
//   import chesscpp, numpy as np
//   pos = chesscpp.Position()                      # the start position
//   pos.make_move("e2e4")
//   planes = np.asarray(pos.planes())              # (12, 8, 8) float32, no copy
//   net = chesscpp.Network.load("data/nnue/chesscpp-768.nnue")
//   ev = chesscpp.Evaluator(net)
//   ev.evaluate(pos)                               # centipawns, side to move
//   ev.evaluate_batch([pos, ...])                  # numpy int32, GIL released
//
// What this file shows:
//   - ownership: Network is shared (std::shared_ptr) between Python objects
//     and every Evaluator using it; Position is a value (copied in and out).
//   - exceptions: C++ errors become specific Python exceptions (FenError is a
//     ValueError, NetworkFileError an OSError, ...).
//   - the GIL: long C++ loops release it, so other Python threads run.
//   - the buffer protocol: Planes exposes C++ memory to NumPy without a copy.

#include <pybind11/numpy.h>
#include <pybind11/pybind11.h>
#include <pybind11/stl.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "core/notation.hpp"
#include "core/perft.hpp"
#include "core/position.hpp"
#include "nnue/batch.hpp"
#include "nnue/cpu.hpp"
#include "nnue/evaluator.hpp"
#include "nnue/features.hpp"
#include "nnue/network.hpp"

namespace py = pybind11;
using namespace chess;

namespace {

struct FenError : std::runtime_error {
    using std::runtime_error::runtime_error;
};
struct IllegalMoveError : std::runtime_error {
    using std::runtime_error::runtime_error;
};
struct NetworkFileError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

Position position_from_fen(const std::string& fen) {
    auto pos = Position::from_fen(fen);
    if (!pos) throw FenError(pos.error());
    return *pos;
}

void make_uci_move(Position& pos, const std::string& uci) {
    const auto move = parse_uci(pos, uci);
    if (!move) throw IllegalMoveError("illegal move '" + uci + "' in " + pos.fen());
    pos.make_move(*move);
}

std::vector<std::string> legal_uci_moves(const Position& pos) {
    std::vector<std::string> out;
    for (const Move& m : pos.legal_moves()) out.push_back(to_uci(m));
    return out;
}

// 12 piece planes (white P N B R Q K, black p n b r q k) x 8 ranks x 8 files,
// rank 0 = rank 1. Owned by C++; NumPy views it through the buffer protocol.
struct Planes {
    std::array<float, 12 * 64> data{};
};

Planes planes_of(const Position& pos) {
    Planes p;
    for (Square s = 0; s < 64; ++s) {
        const Piece piece = pos.at(s);
        if (piece.empty()) continue;
        const int plane = (piece.color == Color::White ? 0 : 6) + static_cast<int>(piece.type) - 1;
        p.data[static_cast<std::size_t>(plane * 64 + s)] = 1.0f;
    }
    return p;
}

// Feature indices of many positions: int32 array (N, 2, 32), perspective 0 =
// side to move, padded with -1. The input of python/nnue_train.py.
py::array_t<std::int32_t> feature_indices(const std::vector<Position>& positions) {
    py::array_t<std::int32_t> out({static_cast<py::ssize_t>(positions.size()), py::ssize_t{2}, py::ssize_t{nnue::MaxActive}});
    auto view = out.mutable_unchecked<3>();  // raw access without bounds checks; take it while holding the GIL
    {
        py::gil_scoped_release release;  // pure C++ from here: let other Python threads run
        for (std::size_t i = 0; i < positions.size(); ++i) {
            const Color stm = positions[i].side_to_move();
            for (int p = 0; p < 2; ++p) {
                const nnue::FeatureList f = nnue::active_features(positions[i], p == 0 ? stm : ~stm);
                for (int k = 0; k < nnue::MaxActive; ++k)
                    view(static_cast<py::ssize_t>(i), p, k) = k < f.size ? f.indices[static_cast<std::size_t>(k)] : -1;
            }
        }
    }
    return out;
}

// A Python-side handle to an immutable, shared network.
struct PyNetwork {
    std::shared_ptr<const nnue::Network> net;
};

PyNetwork network_from_bytes(const py::bytes& data) {
    const std::string s = data;  // copies; a network is only ~400 KB
    auto parsed = nnue::parse_network(std::as_bytes(std::span(s.data(), s.size())));
    if (!parsed) throw NetworkFileError(std::string(nnue::to_string(parsed.error())));
    return {std::move(*parsed)};
}

nnue::Backend parse_backend(const std::string& name) {
    if (name == "auto") return nnue::Backend::Auto;
    if (name == "scalar") return nnue::Backend::Scalar;
    if (name == "avx2") return nnue::Backend::Avx2;
    throw std::invalid_argument("unknown backend '" + name + "' (auto, scalar, avx2)");
}

}  // namespace

PYBIND11_MODULE(chesscpp, m) {
    m.doc() = "ChessCpp: chess rules and the NNUE evaluator, from C++";

    // BEGIN SOLUTION(track10): Exception translation: register FenError (a ValueError), IllegalMoveError (a ValueError) and NetworkFileError (an OSError).
    py::register_exception<FenError>(m, "FenError", PyExc_ValueError);
    py::register_exception<IllegalMoveError>(m, "IllegalMoveError", PyExc_ValueError);
    py::register_exception<NetworkFileError>(m, "NetworkFileError", PyExc_OSError);
    // STUB (void)m;
    // END SOLUTION

    m.attr("START_FEN") = std::string(StartFen);
    m.attr("INPUTS") = nnue::Inputs;
    m.attr("HIDDEN") = nnue::Hidden;
    m.attr("L1") = nnue::L1;
    m.attr("QA") = nnue::QA;
    m.attr("QB") = nnue::QB;
    m.attr("OUTPUT_SCALE") = nnue::OutputScale;

    py::class_<Planes>(m, "Planes", py::buffer_protocol(),
                       "12x8x8 float32 piece planes. np.asarray(planes) shares this memory; "
                       "the array keeps the Planes object alive.")
        // BEGIN SOLUTION(track10): The buffer protocol: describe the 12x8x8 float32 array (pointer, item size, format, shape, strides in bytes).
        .def_buffer([](Planes& p) -> py::buffer_info {
            constexpr auto f = static_cast<py::ssize_t>(sizeof(float));
            return py::buffer_info(p.data.data(), f, py::format_descriptor<float>::format(), 3, {12, 8, 8},
                                   {64 * f, 8 * f, f});
        })
        // STUB .def_buffer([](Planes& p) -> py::buffer_info { return py::buffer_info(p.data.data(), 0); })
        // END SOLUTION
        ;

    py::class_<Position>(m, "Position", "A chess position (a value: copies are independent).")
        .def(py::init([] { return Position::start(); }), "The start position.")
        .def(py::init(&position_from_fen), py::arg("fen"), "From FEN; raises FenError.")
        .def_static("from_fen", &position_from_fen, py::arg("fen"))
        .def("fen", &Position::fen)
        .def("legal_moves", &legal_uci_moves, "Legal moves in UCI notation (e2e4, e7e8q).")
        .def("make_move", &make_uci_move, py::arg("uci"), "Plays a UCI move; raises IllegalMoveError.")
        .def("after", [](const Position& p, const std::string& uci) {
            Position copy = p;
            make_uci_move(copy, uci);
            return copy;
        }, py::arg("uci"), "A new position after the move; this one is unchanged.")
        .def_property_readonly("side_to_move", [](const Position& p) { return p.side_to_move() == Color::White ? "w" : "b"; })
        .def("in_check", &Position::in_check)
        .def("planes", &planes_of, "The board as a Planes buffer: np.asarray(pos.planes()) -> (12, 8, 8).")
        .def("perft", [](const Position& p, int depth) {
            if (depth < 0) throw std::invalid_argument("depth must be >= 0");
            py::gil_scoped_release release;  // can take seconds: let other threads run
            return perft(p, depth);
        }, py::arg("depth"), "Counts leaf nodes (releases the GIL).")
        .def("copy", [](const Position& p) { return p; })
        .def("__copy__", [](const Position& p) { return p; })
        .def("__deepcopy__", [](const Position& p, py::dict) { return p; }, py::arg("memo"))
        .def("__eq__", [](const Position& a, const Position& b) { return a == b; })
        .def("__hash__", [](const Position& p) { return static_cast<py::ssize_t>(p.hash() >> 1); })
        .def("__repr__", [](const Position& p) { return "chesscpp.Position('" + p.fen() + "')"; })
        .def("__str__", [](const Position& p) { return ascii_board(p); });

    m.def("feature_indices", &feature_indices, py::arg("positions"),
          "int32 array (N, 2, 32): NNUE feature indices, [side to move, other], padded with -1.");

    py::class_<PyNetwork>(m, "Network", "Quantized NNUE weights (immutable, shared).")
        .def_static("load", [](const std::string& path) {
            auto net = nnue::load_network(path);
            if (!net) throw NetworkFileError(path + ": " + std::string(nnue::to_string(net.error())));
            return PyNetwork{std::move(*net)};
        }, py::arg("path"))
        .def_static("from_bytes", &network_from_bytes, py::arg("data"))
        .def_static("random", [](std::uint64_t seed) { return PyNetwork{nnue::random_network(seed)}; }, py::arg("seed"))
        .def("to_bytes", [](const PyNetwork& n) {
            const auto bytes = nnue::serialize(*n.net);
            return py::bytes(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        })
        .def("save", [](const PyNetwork& n, const std::string& path) {
            if (!nnue::save_network(*n.net, path)) throw NetworkFileError("cannot write " + path);
        }, py::arg("path"));

    py::class_<nnue::Evaluator>(m, "Evaluator")
        // The Evaluator copies the shared_ptr: the network lives as long as
        // any Evaluator uses it, even if the Python Network object is deleted.
        .def(py::init([](const PyNetwork& n, const std::string& backend) {
            return nnue::Evaluator(n.net, parse_backend(backend));
        }), py::arg("network"), py::arg("backend") = "auto")
        .def_property_readonly("backend", [](const nnue::Evaluator& e) { return std::string(nnue::to_string(e.backend())); })
        .def("evaluate", &nnue::Evaluator::evaluate, py::arg("position"), "Centipawns, side to move's view.")
        .def("evaluate_raw", &nnue::Evaluator::evaluate_raw, py::arg("position"))
        // BEGIN SOLUTION(track10): evaluate_batch: copy the Python list into C++ while holding the GIL, then release it for the C++ loop.
        .def("evaluate_batch", [](const nnue::Evaluator& e, const std::vector<Position>& positions, bool raw, bool batched) {
            // `positions` was converted (copied) from the Python list by
            // pybind11 while we hold the GIL. After this point we touch no
            // Python object, so other threads may run.
            std::vector<std::int32_t> out(positions.size());
            {
                py::gil_scoped_release release;
                if (batched) {
                    nnue::PositionBatch batch(std::max<std::size_t>(positions.size(), 1));
                    for (const Position& p : positions) batch.add(p);
                    nnue::evaluate_batch_cpu(e.network(), batch, out);
                } else {
                    for (std::size_t i = 0; i < positions.size(); ++i) out[i] = e.evaluate_raw(positions[i]);
                }
                if (!raw)
                    for (auto& v : out) v = nnue::to_centipawns(v);
            }
            return py::array_t<std::int32_t>(static_cast<py::ssize_t>(out.size()), out.data());  // copies into NumPy
        }, py::arg("positions"), py::arg("raw") = false, py::arg("batched") = false,
           "int32 array of evaluations (centipawns, or raw network outputs). Releases the GIL.");
        // STUB .def("evaluate_batch", [](const nnue::Evaluator&, const std::vector<Position>&, bool, bool) {
        // STUB     return py::array_t<std::int32_t>(0);
        // STUB }, py::arg("positions"), py::arg("raw") = false, py::arg("batched") = false);
        // END SOLUTION

    m.def("available_backends", [] {
        std::vector<std::string> out;
        for (auto b : nnue::available_backends()) out.emplace_back(nnue::to_string(b));
        return out;
    });
    m.def("cpu_has_avx2", [] { return nnue::cpu_features().avx2; });
}
