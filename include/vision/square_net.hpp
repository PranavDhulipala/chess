/**
 * @file square_net.hpp
 * @brief The square classifier: a small network that tells what stands on
 *        one square of a board picture (empty, or one of the 12 pieces), and
 *        its weights file.
 *
 * Input: the square shrunk to 24x24 grey cells, as two channels: each cell
 * minus the square's own background level (light, dark and highlighted
 * squares all read 0 where nothing stands), and its absolute brightness
 * (which tells a white piece from a black one).
 *
 * Network, built from the NNUE trainer's dense layers with clipped ReLU
 * between them and softmax at the end:
 *   - one dense layer (128 -> 64) applied with the same weights to each of
 *     the 5x5 overlapping 8x8 patches (stride 4): it learns local strokes
 *     wherever they are, so a piece drawn a little bigger, smaller or off
 *     centre still reads the same (a plain MLP on all pixels managed 97.6%
 *     on unseen piece sets, this 99.4%);
 *   - a dense layer 1600 -> 128, and 128 -> 13.
 *
 * The weights file: "CVSN", version, the layer sizes, then per layer each
 * output row as a power-of-two scale and int8 weights, then the float biases;
 * all little-endian. Power-of-two scales make quantising exact and repeatable:
 * a loaded network saves to the same bytes.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

#include "core/types.hpp"
#include "vision/image.hpp"

namespace chess::vision {

inline constexpr int InputSide = 24;                      // a square is shrunk to InputSide x InputSide
inline constexpr int Inputs = 2 * InputSide * InputSide;  // two channels: the network's input size
inline constexpr int Classes = 13;                        // empty, then White P N B R Q K, then Black P N B R Q K

/**
 * @brief The network input for one square of a board picture.
 * @param image The picture.
 * @param board Where the squares are.
 * @param col The square's column in the picture, 0 at the left.
 * @param row The square's row in the picture, 0 at the top.
 * @return Inputs values, row by row, about -2.5 to 2.5.
 */
std::array<float, Inputs> square_input(const Image& image, const BoardRect& board, int col, int row);

/**
 * @brief The class number of what stands on a square.
 * @param piece The piece, or NoPiece.
 * @return 0 for empty, 1..6 White pawn..king, 7..12 Black pawn..king.
 */
int piece_class(Piece piece);

/**
 * @brief The piece a class number stands for.
 * @param cls 0..Classes-1.
 * @return The piece, NoPiece for class 0.
 */
Piece class_piece(int cls);

/**
 * @brief The classifier: all weights and biases in one flat vector (so the
 *        trainer's Adam can update them), its forward and backward pass, and
 *        the weights file.
 */
class SquareNet {
public:
    static constexpr int Patch = 8;     // the first layer sees Patch x Patch cells of both channels
    static constexpr int Stride = 4;    // at every Stride cells, with the same weights everywhere
    static constexpr int Filters = 64;  // the first layer's outputs at each place
    static constexpr int Hidden = 128;  // the hidden layer

    /**
     * @brief A network with every parameter 0.
     */
    SquareNet();

    /**
     * @brief Random starting weights (normal, scaled by 1/sqrt(inputs)), zero biases.
     * @param seed Same seed, same weights.
     */
    void randomize(std::uint64_t seed);

    /**
     * @brief Every parameter, layer by layer: weights [out][in] row-major, then biases.
     * @return The parameters.
     */
    std::span<float> params() { return params_; }

    /**
     * @brief Every parameter (read-only).
     * @return The parameters.
     */
    std::span<const float> params() const { return params_; }

    /**
     * @brief The most likely class of a square.
     * @param input square_input() of the square.
     * @return The class, 0..Classes-1.
     */
    int classify(std::span<const float, Inputs> input) const;

    /**
     * @brief One sample's cross-entropy loss and its gradient.
     * @param input square_input() of the square.
     * @param label The right class.
     * @param grads Gradient to add to, laid out like params().
     * @return The loss, -log p(label).
     */
    float backward(std::span<const float, Inputs> input, int label, std::span<float> grads) const;

    /**
     * @brief Rounds every weight to what the weights file stores, so the
     *        network in memory is the one a load gives back.
     */
    void quantize();

    /**
     * @brief The weights file's bytes (weights quantised as quantize() does).
     * @return The file.
     */
    std::vector<std::byte> save() const;

    /**
     * @brief Reads a weights file's bytes.
     * @param bytes The file.
     * @return The network, or why the bytes are not a weights file for it.
     */
    static std::expected<SquareNet, std::string> load(std::span<const std::byte> bytes);

    /**
     * @brief Reads a weights file.
     * @param path The file.
     * @return The network, or why it could not be read.
     */
    static std::expected<SquareNet, std::string> load_file(const std::filesystem::path& path);

private:
    /** @brief The activations of one forward pass, kept for the backward pass. */
    struct Pass;

    /**
     * @brief The forward pass.
     * @param input square_input() of the square.
     * @param pass Receives every layer's activations.
     */
    void forward(std::span<const float, Inputs> input, Pass& pass) const;

    std::vector<float> params_;
};

}  // namespace chess::vision
