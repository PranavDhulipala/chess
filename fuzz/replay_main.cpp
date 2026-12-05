// A stand-in for libFuzzer's main(): runs LLVMFuzzerTestOneInput once on
// each file named on the command line (directories: every file in them, in
// name order). Lets the fuzz targets build and run with any compiler, as
// regression tests over their corpus:
//
//   fuzz_fen fuzz/corpus/fen            # replay the seeds
//   fuzz_fen crash-1234abcd             # reproduce one crash under a debugger

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size);

namespace fs = std::filesystem;

namespace {

bool run_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        std::fprintf(stderr, "cannot read %s\n", path.string().c_str());
        return false;
    }
    const std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    // Copy into an exactly-sized heap block, as libFuzzer does, so that an
    // over-read lands outside the allocation (and ASan, if on, reports it).
    std::vector<std::uint8_t> data(bytes.begin(), bytes.end());
    LLVMFuzzerTestOneInput(data.empty() ? nullptr : data.data(), data.size());
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s FILE_OR_DIR...\n", argv[0]);
        return 2;
    }
    int runs = 0;
    for (int i = 1; i < argc; ++i) {
        const fs::path arg = argv[i];
        std::vector<fs::path> files;
        if (fs::is_directory(arg)) {
            for (const auto& entry : fs::directory_iterator(arg)) {
                if (entry.is_regular_file()) files.push_back(entry.path());
            }
            std::sort(files.begin(), files.end());
        } else {
            files.push_back(arg);
        }
        for (const auto& f : files) {
            if (!run_file(f)) return 1;
            ++runs;
        }
    }
    std::printf("replayed %d input(s)\n", runs);
    return runs > 0 ? 0 : 1;
}
