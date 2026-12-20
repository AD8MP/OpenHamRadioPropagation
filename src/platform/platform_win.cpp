// Windows implementation: WinHTTP for downloads, ShellExecute for links.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <winhttp.h>
#include "platform/platform.h"
#include "platform/platform_common.inc"
#include <functional>
#include <vector>

namespace ohrp::platform {

static std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}
static std::string narrow(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

namespace {
struct Handle {
    HINTERNET h = nullptr;
    explicit Handle(HINTERNET x) : h(x) {}
    ~Handle() { if (h) WinHttpCloseHandle(h); }
    operator HINTERNET() const { return h; }
};
HINTERNET session() {
    static HINTERNET s = [] {
        HINTERNET h = WinHttpOpen(widen(USER_AGENT).c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!h) h = WinHttpOpen(widen(USER_AGENT).c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        return h;
    }();
    return s;
}
std::string lastErr(const char* what) { return std::string(what) + " failed (error " + std::to_string(GetLastError()) + ")"; }
}

static HttpResult winGet(const std::string& url, int timeoutSec, const std::function<bool(const char*, size_t)>& put,
                         const std::function<bool(uint64_t, uint64_t)>& progress) {
    HttpResult r;
    HINTERNET ses = session();
    if (!ses) { r.error = lastErr("WinHttpOpen"); return r; }
    std::wstring wurl = widen(url);
    URL_COMPONENTS uc{}; uc.dwStructSize = sizeof uc;
    wchar_t host[256], path[4096];
    uc.lpszHostName = host; uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path; uc.dwUrlPathLength = 4096;
    wchar_t extra[4096]; uc.lpszExtraInfo = extra; uc.dwExtraInfoLength = 4096;
    if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &uc)) { r.error = "bad URL: " + url; return r; }
    std::wstring object = std::wstring(path, uc.dwUrlPathLength) + std::wstring(extra, uc.dwExtraInfoLength);
    Handle con(WinHttpConnect(ses, std::wstring(host, uc.dwHostNameLength).c_str(), uc.nPort, 0));
    if (!con) { r.error = lastErr("connect"); return r; }
    DWORD flags = uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0;
    Handle req(WinHttpOpenRequest(con, L"GET", object.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
    if (!req) { r.error = lastErr("request"); return r; }
    int ms = timeoutSec * 1000;
    WinHttpSetTimeouts(req, ms, ms, ms, ms);
    DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &redir, sizeof redir);
    DWORD decomp = WINHTTP_DECOMPRESSION_FLAG_ALL;
    WinHttpSetOption(req, WINHTTP_OPTION_DECOMPRESSION, &decomp, sizeof decomp);   // Windows 8.1+
    if (!WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(req, nullptr)) {
        DWORD e = GetLastError();
        r.error = e == ERROR_WINHTTP_TIMEOUT ? "timed out" : e == ERROR_WINHTTP_NAME_NOT_RESOLVED ? "no internet connection (name not resolved)"
                                                                                                : "download failed (error " + std::to_string(e) + ")";
        return r;
    }
    DWORD status = 0, sz = sizeof status;
    WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
    uint64_t total = 0, got = 0;
    if (status == 200) {
        wchar_t lenBuf[32]; DWORD lsz = sizeof lenBuf;
        if (WinHttpQueryHeaders(req, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, lenBuf, &lsz, WINHTTP_NO_HEADER_INDEX))
            total = _wcstoui64(lenBuf, nullptr, 10);
    }
    std::vector<char> buf(65536);
    for (;;) {
        DWORD avail = 0, n = 0;
        if (!WinHttpQueryDataAvailable(req, &avail)) { r.error = lastErr("read"); return r; }
        if (avail == 0) break;
        if (avail > buf.size()) buf.resize(avail);
        if (!WinHttpReadData(req, buf.data(), avail, &n)) { r.error = lastErr("read"); return r; }
        if (status == 200) {
            if (!put(buf.data(), n)) { r.error = "response too large or not saved"; return r; }
            got += n;
            if (progress && !progress(got, total)) { r.error = "cancelled"; return r; }
        }
    }
    r.status = (int)status;
    if (status != 200) r.error = "HTTP " + std::to_string(status);
    return r;
}

HttpResult httpGet(const std::string& url, int timeoutSec) {
    std::string body;
    HttpResult r = winGet(url, timeoutSec, [&](const char* p, size_t n) { if (body.size() > (64u << 20)) return false; body.append(p, n); return true; }, {});
    r.body = std::move(body);
    return r;
}

HttpResult httpGetToFile(const std::string& url, const std::string& path, const std::function<bool(uint64_t, uint64_t)>& progress) {
    TmpFile tf(path);
    if (!tf.ok()) { HttpResult r; r.error = "cannot write " + path; return r; }
    HttpResult r = winGet(url, 60, [&](const char* p, size_t n) { return tf.write(p, n); }, progress);
    if (r.ok() && !tf.commit()) { r.status = 0; r.error = "cannot write " + path; }
    return r;
}

void openUrl(const std::string& url) {
    if (url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0) return;
    ShellExecuteW(nullptr, L"open", widen(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

std::string exeDir() {
    wchar_t buf[MAX_PATH * 4];
    DWORD n = GetModuleFileNameW(nullptr, buf, (DWORD)(sizeof buf / sizeof buf[0]));
    std::wstring p(buf, n);
    size_t k = p.find_last_of(L"\\/");
    return narrow(k == std::wstring::npos ? L"." : p.substr(0, k));
}

std::string userDataDir() {
    PWSTR p = nullptr;
    std::string base;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &p))) base = narrow(p);
    if (p) CoTaskMemFree(p);
    if (base.empty()) base = exeDir();
    std::string d = joinPath(joinPath(base, "AD8MP"), "OHRP");
    makeDirs(d);
    return d;
}

void showError(const std::string& title, const std::string& msg) {
    MessageBoxW(nullptr, widen(msg).c_str(), widen(title).c_str(), MB_OK | MB_ICONERROR);
}

} // namespace ohrp::platform
