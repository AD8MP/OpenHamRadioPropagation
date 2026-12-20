// Shared by both platform files: file helpers built on std::filesystem.
#include <filesystem>
#include <fstream>
#include <sstream>

namespace ohrp::platform {
namespace fs = std::filesystem;
static fs::path u8path(const std::string& s) {
#if defined(__cpp_char8_t)
    return fs::path(std::u8string(s.begin(), s.end()));
#else
    return fs::u8path(s);
#endif
}
static std::string pathStr(const fs::path& p) {
#if defined(__cpp_char8_t)
    auto u = p.u8string(); return std::string(u.begin(), u.end());
#else
    return p.u8string();
#endif
}
bool readFile(const std::string& path, std::string& out) {
    std::ifstream f(u8path(path), std::ios::binary);
    if (!f) return false;
    std::ostringstream ss; ss << f.rdbuf(); out = ss.str();
    return true;
}
bool writeFile(const std::string& path, const std::string& data) {
    std::error_code ec;
    fs::path p = u8path(path);
    if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
    fs::path tmp = p; tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f.write(data.data(), (std::streamsize)data.size());
        if (!f) return false;
    }
    fs::rename(tmp, p, ec);
    if (ec) { fs::remove(p, ec); fs::rename(tmp, p, ec); }
    return !ec;
}
bool makeDirs(const std::string& path) { std::error_code ec; fs::create_directories(u8path(path), ec); return fs::is_directory(u8path(path), ec); }
// Used by httpGetToFile: a temporary file beside 'path', renamed into place on success.
struct TmpFile {
    fs::path final_, tmp_;
    std::ofstream f;
    explicit TmpFile(const std::string& path) : final_(u8path(path)), tmp_(u8path(path + ".part")) {
        std::error_code ec;
        if (final_.has_parent_path()) fs::create_directories(final_.parent_path(), ec);
        f.open(tmp_, std::ios::binary | std::ios::trunc);
    }
    bool ok() const { return (bool)f; }
    bool write(const char* p, size_t n) { f.write(p, (std::streamsize)n); return (bool)f; }
    bool commit() {
        f.close();
        std::error_code ec;
        fs::rename(tmp_, final_, ec);
        if (ec) { fs::remove(final_, ec); fs::rename(tmp_, final_, ec); }
        return !ec;
    }
    ~TmpFile() { if (f.is_open()) f.close(); std::error_code ec; fs::remove(tmp_, ec); }
};
std::string joinPath(const std::string& a, const std::string& b) { return pathStr(u8path(a) / u8path(b)); }
} // namespace ohrp::platform
