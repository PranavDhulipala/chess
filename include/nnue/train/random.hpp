/**
 * @file random.hpp
 * @brief A small deterministic random number generator (splitmix64) with
 *        uniform, normal and shuffle helpers that give the same numbers with
 *        every compiler and standard library.
 *
 * Why not <random>: the engines (std::mt19937_64) are specified bit for bit,
 * but the distributions (std::normal_distribution, std::uniform_int_distribution)
 * and std::shuffle are not, so MSVC and libstdc++ produce different streams
 * from the same seed. Everything here is spelled out, so a seed means the same
 * thing everywhere (up to the last bits of std::log/std::cos in normal()).
 */
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

namespace chess::nnue::train {

/**
 * @brief splitmix64: a 64-bit state advanced by a constant and scrambled.
 *        Tiny, fast, passes the usual statistical tests, and any seed
 *        (including 0) is fine.
 */
class Rng {
public:
    /**
     * @brief Starts the stream.
     * @param seed Any value.
     */
    explicit Rng(std::uint64_t seed) : state_(seed) {}

    /**
     * @brief The next 64 random bits.
     * @return A uniformly distributed 64-bit value.
     */
    std::uint64_t next() {
        std::uint64_t z = (state_ += 0x9E3779B97F4A7C15ULL);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        return z ^ (z >> 31);
    }

    /**
     * @brief A uniform double in [0, 1).
     * @return The top 53 bits of next() scaled by 2^-53: every value is exact.
     */
    double uniform() { return static_cast<double>(next() >> 11) * 0x1.0p-53; }

    /**
     * @brief A uniform integer in [0, n).
     * @param n The bound, n > 0.
     * @return next() mod n. The modulo bias is below n / 2^64: irrelevant here.
     */
    std::uint64_t below(std::uint64_t n) { return next() % n; }

    /**
     * @brief A uniform integer in [lo, hi).
     * @param lo The smallest value.
     * @param hi One past the largest value, hi > lo.
     * @return The value.
     */
    int range(int lo, int hi) { return lo + static_cast<int>(below(static_cast<std::uint64_t>(hi - lo))); }

    /**
     * @brief A normally distributed double (Box-Muller transform).
     * @param mean The mean.
     * @param stddev The standard deviation.
     * @return mean + stddev * z with z ~ N(0, 1).
     * @note Box-Muller: for independent u1 in (0, 1] and u2 in [0, 1),
     *       z = sqrt(-2 ln u1) * cos(2 pi u2) is standard normal. (The twin
     *       value with sin is thrown away to keep the generator stateless
     *       apart from its 64-bit state.)
     */
    double normal(double mean, double stddev) {
        const double u1 = 1.0 - uniform();  // (0, 1]: log(0) is never taken
        const double u2 = uniform();
        constexpr double TwoPi = 6.283185307179586476925286766559;
        return mean + stddev * std::sqrt(-2.0 * std::log(u1)) * std::cos(TwoPi * u2);
    }

    /**
     * @brief Shuffles a sequence in place (Fisher-Yates): every permutation
     *        is equally likely.
     * @param items The elements to permute.
     */
    template <class T>
    void shuffle(std::span<T> items) {
        for (std::size_t i = items.size(); i > 1; --i) {
            const auto j = static_cast<std::size_t>(below(i));  // j in [0, i)
            std::swap(items[i - 1], items[j]);
        }
    }

private:
    std::uint64_t state_;
};

}  // namespace chess::nnue::train
