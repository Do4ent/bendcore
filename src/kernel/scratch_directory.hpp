#pragma once

// Private helper of bendcore_kernel_xcaf: a directory in the temporary area for the files an
// OCCT reader or writer wants by name (MEMFS in WebAssembly); removed with everything in it.

#include <atomic>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <system_error>

namespace bendcore::kernel::detail {

class ScratchDirectory {
public:
    ScratchDirectory() {
        static std::atomic<unsigned long> counter{0};
        std::error_code ec;
        const std::filesystem::path base = std::filesystem::temp_directory_path(ec);
        if (ec) {
            error_ = "no temporary directory: " + ec.message();
            return;
        }
        std::random_device rd;
        for (int attempt = 0; attempt < 8 && path_.empty(); ++attempt) {
            const std::filesystem::path candidate =
                base / ("bendcore-scratch-" + std::to_string(rd()) + "-" + std::to_string(++counter));
            if (std::filesystem::create_directory(candidate, ec)) path_ = candidate;
        }
        if (path_.empty()) error_ = "cannot create a temporary directory";
    }
    ~ScratchDirectory() {
        if (!path_.empty()) {
            std::error_code ec;
            std::filesystem::remove_all(path_, ec);
        }
    }
    ScratchDirectory(const ScratchDirectory&) = delete;
    ScratchDirectory& operator=(const ScratchDirectory&) = delete;

    bool ok() const { return !path_.empty(); }
    const std::string& error() const { return error_; }
    const std::filesystem::path& path() const { return path_; }
    std::string file(const std::string& name) const { return (path_ / name).string(); }
    // Whole content of a file of the directory; false when it cannot be read.
    bool read(const std::string& name, std::string& out) const {
        std::ifstream in(path_ / name, std::ios::binary);
        if (!in) return false;
        out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        return static_cast<bool>(in) || in.eof();
    }

private:
    std::filesystem::path path_;
    std::string error_;
};

}  // namespace bendcore::kernel::detail
