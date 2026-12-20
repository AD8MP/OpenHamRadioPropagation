// Linux / Unix implementation: libcurl for downloads, xdg-open for links.
#include "platform/platform.h"
#include "platform/platform_common.inc"
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <curl/curl.h>
#include <mutex>
#include <thread>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace ohrp::platform {

namespace {
struct Sink {
    std::function<bool(const char*, size_t)> put;
    std::function<bool(uint64_t, uint64_t)> progress;
};
size_t onData(char* p, size_t sz, size_t n, void* ud) {
    auto* s = static_cast<Sink*>(ud);
    return s->put(p, sz * n) ? sz * n : 0;
}
int onProgress(void* ud, curl_off_t total, curl_off_t now, curl_off_t, curl_off_t) {
    auto* s = static_cast<Sink*>(ud);
    return s->progress && !s->progress((uint64_t)now, (uint64_t)total) ? 1 : 0;
}
HttpResult get(const std::string& url, int timeoutSec, bool big, Sink& sink) {
    static std::once_flag once;
    std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
    HttpResult r;
    CURL* c = curl_easy_init();
    if (!c) { r.error = "curl init failed"; return r; }
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_USERAGENT, USER_AGENT);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    if (big) {   // no overall limit; give up only if it stalls
        curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 30L);
        curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 100L);
        curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 60L);
    } else curl_easy_setopt(c, CURLOPT_TIMEOUT, (long)timeoutSec);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, onData);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &sink);
    if (sink.progress) {
        curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, onProgress);
        curl_easy_setopt(c, CURLOPT_XFERINFODATA, &sink);
        curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    }
    CURLcode rc = curl_easy_perform(c);
    long st = 0; curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &st);
    if (rc != CURLE_OK) {
        r.error = rc == CURLE_ABORTED_BY_CALLBACK ? "cancelled" : curl_easy_strerror(rc);
        if (rc == CURLE_WRITE_ERROR && st != 200 && st != 0) { r.status = (int)st; r.error = "HTTP " + std::to_string(st); }
    } else {
        r.status = (int)st;
        if (st != 200) r.error = "HTTP " + std::to_string(st);
    }
    curl_easy_cleanup(c);
    return r;
}
} // namespace

HttpResult httpGet(const std::string& url, int timeoutSec) {
    std::string body;
    Sink s{[&](const char* p, size_t n) { if (body.size() > (64u << 20)) return false; body.append(p, n); return true; }, {}};
    HttpResult r = get(url, timeoutSec, false, s);
    r.body = std::move(body);
    return r;
}

HttpResult httpGetToFile(const std::string& url, const std::string& path, const std::function<bool(uint64_t, uint64_t)>& progress) {
    TmpFile tf(path);
    if (!tf.ok()) { HttpResult r; r.error = "cannot write " + path; return r; }
    Sink s{[&](const char* p, size_t n) { return tf.write(p, n); }, progress};
    HttpResult r = get(url, 0, true, s);
    if (r.ok() && !tf.commit()) { r.status = 0; r.error = "cannot write " + path; }
    return r;
}

void openUrl(const std::string& url) {
    if (url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0) return;
#ifdef __APPLE__
    const char* tool = "open";
#else
    const char* tool = "xdg-open";
#endif
    pid_t pid;
    char* argv[] = {const_cast<char*>(tool), const_cast<char*>(url.c_str()), nullptr};
    if (posix_spawnp(&pid, tool, nullptr, nullptr, argv, environ) == 0) {
        // reap it in the background so it does not linger as a zombie
        std::thread([pid] { int st; waitpid(pid, &st, 0); }).detach();
    }
}

std::string exeDir() {
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof buf - 1);
    if (n <= 0) return ".";
    std::string p(buf, (size_t)n);
    size_t k = p.find_last_of('/');
    return k == std::string::npos ? "." : p.substr(0, k);
}

std::string userDataDir() {
    std::string base;
    if (const char* x = std::getenv("XDG_CONFIG_HOME"); x && *x) base = x;
    else if (const char* h = std::getenv("HOME"); h && *h) base = std::string(h) + "/.config";
    else base = exeDir();
    std::string d = base + "/ohrp";
    makeDirs(d);
    return d;
}

void showError(const std::string& title, const std::string& msg) {
    std::fprintf(stderr, "%s: %s\n", title.c_str(), msg.c_str());
}

} // namespace ohrp::platform
