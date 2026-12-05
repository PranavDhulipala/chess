// LAB (track 11): the fuzz target for the framed decoder.
//
//   cmake --build build/fuzz --target lab_fuzz_framed_decoder
//   mkdir -p /tmp/frames
//   build/fuzz/fuzz/lab_fuzz_framed_decoder /tmp/frames labs/track11/corpus
//
// Without ASan the overflow usually goes unnoticed: it writes past
// Frame::payload into the stack and the program carries on. With ASan (the
// fuzz build) it stops at the first bad byte.

#include <cstddef>
#include <cstdint>
#include <vector>

#include "framed_decoder.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    std::vector<lab::Frame> frames;
    lab::decode_frames(data, size, frames);
    return 0;
}
