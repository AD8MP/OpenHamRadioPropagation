// The only operating-system-specific code in OHRP lives behind this header:
// platform_win.cpp (Windows: WinHTTP, Shell) and platform_posix.cpp
// (Linux and other Unix: libcurl, xdg-open).
#pragma once
#include <cstdint>
#include <functional>
#include <string>

namespace ohrp::platform {

struct HttpResult {
    int status = 0;          // HTTP status, 0 if the request failed
    std::string body;
    std::string error;       // set when status != 200
    bool ok() const { return status == 200; }
};

// Blocking HTTPS GET. Safe to call from worker threads.
HttpResult httpGet(const std::string& url, int timeoutSec = 20);
// Blocking download streamed into a file (for large files). The file only appears
// when the whole download succeeded. progress(bytes, total or 0) returns false to cancel.
HttpResult httpGetToFile(const std::string& url, const std::string& path,
                         const std::function<bool(uint64_t, uint64_t)>& progress = {});

void openUrl(const std::string& url);           // in the user's web browser
std::string exeDir();                           // folder holding the program
std::string userDataDir();                      // per-user settings folder (created)
void showError(const std::string& title, const std::string& msg);

// File helpers (UTF-8 paths).
bool readFile(const std::string& path, std::string& out);
bool writeFile(const std::string& path, const std::string& data);
bool makeDirs(const std::string& path);
std::string joinPath(const std::string& a, const std::string& b);

constexpr const char* USER_AGENT = "OHRP/1.9 (Open Ham Radio Propagation; +https://github.com/AD8MP/OpenHamRadioPropagation)";

} // namespace ohrp::platform
