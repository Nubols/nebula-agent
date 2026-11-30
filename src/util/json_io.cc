#include "util/json_io.hpp"

#include <array>
#include <atomic>
#include <cerrno>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <ostream>
#include <streambuf>
#include <string>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace nebula::json_io {
namespace {

std::atomic<unsigned long> g_tmp_counter{0};

bool parse_file(const std::string& path, json& out) {
    std::ifstream f(path);
    if (!f.is_open())
        return false;
    try {
        out = json::parse(f, nullptr, false);
    } catch (const std::ios_base::failure&) {
        return false;
    }
    return !out.is_discarded();
}

void backup_valid_json(const std::string& path) {
    std::error_code ec;
    if (!fs::exists(path, ec))
        return;
    json existing;
    if (!parse_file(path, existing))
        return;
    fs::copy_file(path, path + ".bak", fs::copy_options::overwrite_existing, ec);
}

bool write_all(int fd, const char* ptr, size_t left) {
    while (left > 0) {
        ssize_t n = write(fd, ptr, left);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return false;
        }
        ptr += n;
        left -= static_cast<size_t>(n);
    }
    return true;
}

// Serialize into a small buffered fd sink instead of building a second
// history-sized string. The same descriptor is fsynced before atomic rename.
class FdBuffer final : public std::streambuf {
public:
    explicit FdBuffer(int fd)
        : fd_(fd) {
        setp(buffer_.data(), buffer_.data() + buffer_.size());
    }

protected:
    int sync() override {
        const auto size = static_cast<size_t>(pptr() - pbase());
        if (size && !write_all(fd_, pbase(), size))
            return -1;
        setp(buffer_.data(), buffer_.data() + buffer_.size());
        return 0;
    }
    int_type overflow(int_type ch) override {
        if (sync() != 0)
            return traits_type::eof();
        if (!traits_type::eq_int_type(ch, traits_type::eof())) {
            *pptr() = traits_type::to_char_type(ch);
            pbump(1);
        }
        return traits_type::not_eof(ch);
    }

private:
    int fd_;
    std::array<char, 16 * 1024> buffer_;
};

void fsync_parent_dir(const fs::path& target) {
    fs::path parent = target.parent_path().empty() ? fs::path(".") : target.parent_path();
    int dfd = open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dfd < 0)
        return;
    fsync(dfd);
    close(dfd);
}

} // namespace

json load_json(const std::string& path, const json& fallback) {
    std::error_code ec;
    if (!fs::exists(path, ec))
        return fallback;

    json doc;
    if (parse_file(path, doc))
        return doc;

    if (parse_file(path + ".bak", doc)) {
        std::cerr << "[state] invalid JSON in " << path << "; recovered from " << path << ".bak\n";
        return doc;
    }

    std::cerr << "[state] invalid JSON in " << path << "; no valid backup, using a safe empty value\n";

    return fallback;
}

json load_object(const std::string& path) {
    json doc = load_json(path, json::object());
    return doc.is_object() ? doc : json::object();
}

json load_array(const std::string& path) {
    json doc = load_json(path, json::array());
    return doc.is_array() ? doc : json::array();
}

bool atomic_write_json(const std::string& path, const json& value, int indent, int permissions) {
    fs::path target(path);
    std::error_code ec;
    if (!target.parent_path().empty())
        fs::create_directories(target.parent_path(), ec);

    std::string tmp = path + ".tmp." + std::to_string(getpid()) + "." + std::to_string(++g_tmp_counter);

    if (permissions >= 0)
        permissions &= 0777;

    int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, permissions >= 0 ? static_cast<mode_t>(permissions) : 0600);
    if (fd < 0)
        return false;

    bool ok = false;
    try {
        FdBuffer buffer(fd);
        std::ostream output(&buffer);
        // operator<< uses strict UTF-8 handling; retain atomic_write_json's
        // existing replacement policy via the bundled serializer adapter.
        nlohmann::detail::serializer<json> serializer(nlohmann::detail::output_adapter<char>(output), ' ',
                                                      json::error_handler_t::replace);
        serializer.dump(value, indent >= 0, false, indent >= 0 ? static_cast<unsigned>(indent) : 0);
        output.put('\n');
        output.flush();
        ok = output.good();
    } catch (...) {
        close(fd);
        fs::remove(tmp, ec);
        throw;
    }
    if (ok && fsync(fd) != 0)
        ok = false;
    if (close(fd) != 0)
        ok = false;
    if (!ok) {
        fs::remove(tmp, ec);
        return false;
    }

    backup_valid_json(path);

    fs::rename(tmp, path, ec);
    if (ec) {
        fs::remove(tmp, ec);
        return false;
    }
    fsync_parent_dir(target);
    return true;
}

} // namespace nebula::json_io
