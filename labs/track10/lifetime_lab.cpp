// Track 10 lab: Python keeps a pointer into a dead C++ object.
//
// Module `lifetime_lab` (built next to `chesscpp` when pybind11 is found).
// A Game owns its positions (a std::vector) and a planes buffer. Python asks
// for "the current position" and for "the board as a NumPy array". Each is
// bound twice: once wrong (the bug) and once right (the fix).
//
//   bug 1  current_unsafe():  return_value_policy::reference
//          Python gets a Position object that *points into* game.history_ but
//          does not keep `game` alive. `del game` frees the vector: the
//          Python object now reads freed memory. (play() can also reallocate
//          the vector under it, the same bug as the track-2 lab.)
//   fix 1  current():         the default policy for a const& return is
//          `copy`: Python gets its own Position. Safe, always.
//          current_view():    return_value_policy::reference_internal
//          (= reference + py::keep_alive<0, 1>): no copy, and the returned
//          object keeps `game` alive. Still invalidated by play(), which
//          reallocates the vector: keep_alive fixes lifetime, not aliasing.
//
//   bug 2  planes_unsafe():   a NumPy array over game.planes_ whose "base"
//          is a capsule that owns nothing. NumPy believes the memory lives
//          forever; `del game` frees it under the array.
//   fix 2  planes():          the array's base is the Game itself, so the
//          Game lives as long as any array viewing it.
//
// Run labs/track10/lifetime_demo.py to see both bugs, and docs/labs/track10.md
// for the write-up.

#include <pybind11/numpy.h>
#include <pybind11/pybind11.h>

#include <array>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/notation.hpp"
#include "core/position.hpp"

namespace py = pybind11;
using chess::Position;

namespace {

class Game {
public:
    Game() { history_.push_back(Position::start()); refresh_planes(); }

    const Position& current() const { return history_.back(); }
    void play(const std::string& uci) {
        const auto m = chess::parse_uci(history_.back(), uci);
        if (!m) throw std::invalid_argument("illegal move " + uci);
        history_.push_back(history_.back().after(*m));  // may reallocate: references into history_ dangle
        refresh_planes();
    }
    float* planes_data() { return planes_.data(); }

private:
    void refresh_planes() {
        planes_.fill(0.0f);
        for (chess::Square s = 0; s < 64; ++s) {
            const chess::Piece p = history_.back().at(s);
            if (!p.empty())
                planes_[static_cast<std::size_t>(((p.color == chess::Color::White ? 0 : 6) + static_cast<int>(p.type) - 1) * 64 + s)] = 1.0f;
        }
    }

    std::vector<Position> history_;
    std::array<float, 12 * 64> planes_{};
};

py::array_t<float> planes_array(Game& g, py::handle base) {
    constexpr auto f = static_cast<py::ssize_t>(sizeof(float));
    return py::array_t<float>({12, 8, 8}, {64 * f, 8 * f, f}, g.planes_data(), base);
}

}  // namespace

PYBIND11_MODULE(lifetime_lab, m) {
    m.doc() = "Track 10 lab: lifetimes across the Python/C++ boundary (bugs on purpose)";

    // module_local: this module's Position is separate from chesscpp.Position.
    py::class_<Position>(m, "Position", py::module_local())
        .def("fen", [](const Position& p) { return p.fen(); });

    py::class_<Game>(m, "Game")
        .def(py::init<>())
        .def("play", &Game::play)

        // BUG 1: Python holds a raw pointer into the Game, and nothing keeps the Game alive.
        .def("current_unsafe", &Game::current, py::return_value_policy::reference)
        // FIX 1a: a copy (the default policy for `const Position&`).
        .def("current", &Game::current)
        // FIX 1b: no copy, but the result keeps the Game alive (keep_alive<0, 1>).
        .def("current_view", &Game::current, py::return_value_policy::reference_internal)

        // BUG 2: a NumPy view whose base owns nothing.
        .def("planes_unsafe", [](Game& g) {
            return planes_array(g, py::capsule(g.planes_data(), [](void*) {}));
        })
        // FIX 2: the Game is the array's base: NumPy holds a reference to it.
        .def("planes", [](py::object self) {
            return planes_array(self.cast<Game&>(), self);
        });
}
