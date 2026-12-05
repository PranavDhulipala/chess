#include "security/secrets.hpp"

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <system_error>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace chess::security {

void secure_zero(void* p, std::size_t n) noexcept {
    // BEGIN SOLUTION(track11): Zero the bytes so that the compiler cannot prove the stores dead (SecureZeroMemory, explicit_bzero, or volatile stores plus a compiler barrier).
#if defined(_WIN32)
    SecureZeroMemory(p, n);
#elif defined(__GLIBC__) || defined(__OpenBSD__) || defined(__FreeBSD__)
    explicit_bzero(p, n);
#else
    // Portable fallback: every store goes through a volatile pointer, which
    // the compiler must perform; the asm barrier says "memory is read here".
    volatile unsigned char* v = static_cast<volatile unsigned char*>(p);
    while (n--) *v++ = 0;
#if defined(__GNUC__) || defined(__clang__)
    __asm__ __volatile__("" : : "r"(p) : "memory");
#endif
#endif
    // STUB std::memset(p, 0, n);  // a dead store: the optimizer may delete it
    // END SOLUTION
}

void Secret::wipe() noexcept {
    // Zero the whole buffer, not just size(): after a move or a shrink, old
    // bytes can still sit between size() and capacity() (and in the
    // small-string buffer inside the object itself).
    value_.resize(value_.capacity());
    secure_zero(value_.data(), value_.size());
    value_.clear();
}

bool Secret::equals(std::string_view candidate) const noexcept {
    // The length is not secret; the bytes are. Touch every byte either way.
    if (candidate.size() != value_.size()) return false;
    unsigned char diff = 0;
    for (std::size_t i = 0; i < value_.size(); ++i)
        diff |= static_cast<unsigned char>(value_[i] ^ candidate[i]);
    return diff == 0;
}

bool inside_git_checkout(const std::filesystem::path& path) {
    std::error_code ec;
    auto dir = std::filesystem::weakly_canonical(std::filesystem::absolute(path, ec), ec);
    if (ec) return false;
    for (dir = dir.parent_path();; dir = dir.parent_path()) {
        if (std::filesystem::exists(dir / ".git", ec)) return true;
        if (dir == dir.root_path() || dir.empty()) return false;
    }
}

std::expected<Secret, std::string> read_secret_file(const std::filesystem::path& path, const SecretOptions& options) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const auto link_status = fs::symlink_status(path, ec);
    if (ec) return std::unexpected("cannot read " + path.string() + ": " + ec.message());
    // A symlink could point anywhere the attacker likes (e.g. into the repo).
    if (fs::is_symlink(link_status)) return std::unexpected(path.string() + " is a symbolic link");
    if (!fs::is_regular_file(link_status)) return std::unexpected(path.string() + " is not a regular file");
    if (inside_git_checkout(path))
        return std::unexpected(path.string() + " is inside a git checkout: keep secrets out of the repository");

    // BEGIN SOLUTION(track11): Linux: open with O_NOFOLLOW, fstat the open file (not the path: no TOCTOU), refuse group/other permission bits and owners other than us or root, then read at most max_size bytes.
#ifdef _WIN32
    // Windows: permissions are ACLs. We check size and location; protect the
    // file with an ACL that grants only the service account.
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::unexpected("cannot open " + path.string());
    std::string data(options.max_size + 1, '\0');
    in.read(data.data(), static_cast<std::streamsize>(data.size()));
    data.resize(static_cast<std::size_t>(in.gcount()));
#else
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return std::unexpected("cannot open " + path.string() + ": " + std::strerror(errno));
    struct stat st{};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        ::close(fd);
        return std::unexpected(path.string() + " is not a regular file");
    }
    if ((st.st_mode & (S_IRWXG | S_IRWXO)) != 0) {
        ::close(fd);
        return std::unexpected(path.string() + " is readable by others: chmod 600 it");
    }
    if (st.st_uid != ::geteuid() && st.st_uid != 0) {
        ::close(fd);
        return std::unexpected(path.string() + " is owned by another user");
    }
    std::string data(options.max_size + 1, '\0');
    std::size_t got = 0;
    while (got < data.size()) {
        const ssize_t n = ::read(fd, data.data() + got, data.size() - got);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        got += static_cast<std::size_t>(n);
    }
    ::close(fd);
    data.resize(got);
#endif
    if (data.size() > options.max_size) {
        Secret discard(std::move(data));  // wipes it
        return std::unexpected(path.string() + " is larger than " + std::to_string(options.max_size) + " bytes");
    }
    // STUB (void)options;
    // STUB std::ifstream in(path, std::ios::binary);
    // STUB std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    // END SOLUTION
    if (!data.empty() && data.back() == '\n') data.pop_back();
    if (!data.empty() && data.back() == '\r') data.pop_back();
    return Secret(std::move(data));
}

std::expected<Secret, std::string> load_secret(std::string_view name, const SecretOptions& options) {
    const std::string var(name);
    if (options.allow_environment) {
        if (const char* v = std::getenv(var.c_str()); v && *v) {
            const std::string_view value(v);
            if (value.size() > options.max_size) return std::unexpected("$" + var + " is too long");
            return Secret(std::string(value));
        }
    }
    if (options.allow_file) {
        const std::string file_var = var + "_FILE";
        if (const char* f = std::getenv(file_var.c_str()); f && *f) {
            auto secret = read_secret_file(f, options);
            if (!secret) return std::unexpected("$" + file_var + ": " + secret.error());
            return secret;
        }
    }
    return std::unexpected("secret " + var + " is not set (set $" + var + " or $" + var + "_FILE)");
}

}  // namespace chess::security
