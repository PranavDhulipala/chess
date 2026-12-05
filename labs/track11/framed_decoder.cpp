// LAB (track 11): the planted bug is in here. Find it with the fuzzer first.
#include "framed_decoder.hpp"

#include <cstring>

namespace lab {

bool decode_frames(const std::uint8_t* data, std::size_t size, std::vector<Frame>& out) {
    std::size_t pos = 0;
    while (pos < size) {
        if (size - pos < 3) return false;  // need the header
        const std::size_t len = (std::size_t{data[pos]} << 8) | data[pos + 1];
        Frame f;
        f.type = data[pos + 2];
        f.length = len;
        if (len > size) return false;  // "the length can't be more than we have"
        std::memcpy(f.payload.data(), data + pos + 3, len);
        out.push_back(f);
        pos += 3 + len;
    }
    return true;
}

}  // namespace lab
