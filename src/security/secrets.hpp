#pragma once
// Secrets in memory and where they come from.
//
//   secure_zero(p, n)   overwrite memory in a way the optimizer may not
//                       remove (a plain memset before free() is a dead store
//                       and compilers delete it).
//   Secret              a move-only byte string that wipes itself, never
//                       prints itself, and compares in constant time.
//   load_secret(NAME)   from the environment ($NAME), or from the file named
//                       by $NAME_FILE (the Docker / Kubernetes / systemd
//                       credentials convention). Files must be private
//                       (Linux: owner-only permissions, owned by us or root)
//                       and must not live inside a git checkout: secrets
//                       never come from the repository.

#include <cstddef>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>

namespace chess::security {

// Overwrites [p, p + n) with zeros. Not optimized away.
void secure_zero(void* p, std::size_t n) noexcept;

class Secret {
public:
    Secret() = default;
    explicit Secret(std::string value) : value_(std::move(value)) {}
    ~Secret() { wipe(); }

    Secret(Secret&& other) noexcept : value_(std::move(other.value_)) { other.wipe(); }
    Secret& operator=(Secret&& other) noexcept {
        if (this != &other) {
            wipe();
            value_ = std::move(other.value_);
            other.wipe();
        }
        return *this;
    }
    Secret(const Secret&) = delete;  // fewer copies = fewer places to wipe
    Secret& operator=(const Secret&) = delete;

    // Deliberately verbose: grep for reveal() to find every use.
    std::string_view reveal() const { return value_; }
    bool empty() const { return value_.empty(); }
    std::size_t size() const { return value_.size(); }

    // Constant-time comparison (no early exit on the first differing byte),
    // for checking a token a client sent.
    bool equals(std::string_view candidate) const noexcept;

    // For logs: never the value.
    std::string redacted() const { return "<secret, " + std::to_string(value_.size()) + " bytes>"; }

    void wipe() noexcept;

private:
    std::string value_;
};

struct SecretOptions {
    std::size_t max_size = 64 * 1024;  // a secret file is small; refuse anything bigger
    bool allow_environment = true;     // $NAME
    bool allow_file = true;            // $NAME_FILE
};

// $NAME, else the contents of the file $NAME_FILE (one trailing newline
// removed). Errors name the variable and the problem, never the value.
std::expected<Secret, std::string> load_secret(std::string_view name, const SecretOptions& options = {});

// The file checks on their own (exposed for tests): regular file, not a
// symlink, size <= max_size, not inside a git checkout and, on Linux, mode
// without group/other bits and owned by the effective user or root.
std::expected<Secret, std::string> read_secret_file(const std::filesystem::path& path, const SecretOptions& options = {});

// True if `path` (or a parent directory) contains a ".git" entry.
bool inside_git_checkout(const std::filesystem::path& path);

}  // namespace chess::security
