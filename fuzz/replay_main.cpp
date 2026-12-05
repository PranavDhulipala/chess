// chess_fuzz_replay <file-or-directory>...
//
// Runs LLVMFuzzerTestOneInput on saved inputs: the seed corpus, and every
// crash the fuzzer ever found (keep those forever as regression tests). It
// needs no libFuzzer, so it builds with MSVC and GCC too and runs in CTest
// everywhere; the real fuzzer (chess_fuzz, Clang only) finds new inputs.
//
// Exit code 0 if every input ran. A broken invariant aborts (CHESS_CHECK),
// which CTest reports as a failure; the last "running" line names the input.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size);

namespace fs = std::filesystem;

namespace {

bool run_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        std::cerr << "cannot read " << path.string() << '\n';
        return false;
    }
    const std::vector<char> bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    std::cout << "running " << path.filename().string() << std::endl;  // flushed: visible even if we abort
    LLVMFuzzerTestOneInput(reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size());
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "usage: chess_fuzz_replay <file-or-directory>...\n";
        return 2;
    }
    int ran = 0;
    for (int i = 1; i < argc; ++i) {
        const fs::path arg = argv[i];
        std::error_code ec;
        if (fs::is_directory(arg, ec)) {
            std::vector<fs::path> files;
            for (const auto& entry : fs::recursive_directory_iterator(arg))
                if (entry.is_regular_file() && !entry.path().filename().string().starts_with('.'))
                    files.push_back(entry.path());  // skip dot files such as .gitattributes
            std::ranges::sort(files);               // deterministic order
            for (const auto& f : files) ran += run_file(f) ? 1 : 0;
        } else if (fs::is_regular_file(arg, ec)) {
            ran += run_file(arg) ? 1 : 0;
        } else {
            std::cerr << "no such file or directory: " << arg.string() << '\n';
            return 2;
        }
    }
    std::cout << "replayed " << ran << " input(s), no failures\n";
    return ran > 0 ? 0 : 1;
}
