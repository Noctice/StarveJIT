#include "transport.hpp"
#include <algorithm>
#include <chrono>
#include <cerrno>
#include <cstdio>
#include <fstream>
#include <random>
#include <regex>
#include <sstream>
#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>
#else
#include <arpa/inet.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <unistd.h>
#if __has_include(<curl/curl.h>)
#include <curl/curl.h>
#else
// Stable libcurl 4 C ABI, for builders without development headers.
struct curl_slist;
using CURL = void;
using CURLcode = int;
constexpr int CURLINFO_RESPONSE_CODE = 0x200002;
constexpr int CURLOPT_URL = 10002, CURLOPT_HTTPHEADER = 10023, CURLOPT_POSTFIELDS = 10015,
              CURLOPT_POSTFIELDSIZE = 60, CURLOPT_WRITEFUNCTION = 20011,
              CURLOPT_NOSIGNAL = 99, CURLOPT_TIMEOUT = 13, CURLOPT_NOPROXY = 10177;
#endif
#endif

using namespace std;
namespace {
struct Endpoint {
    string dsn, host, key, path, url;
    int port = 443;
    bool local = false;
};
Endpoint endpoint;
fs::path directory;
string environment;
constexpr uintmax_t cache_limit = 32u << 20;
const char content_type[] = "Content-Type: application/x-sentry-envelope";

string auth()
{
    return "X-Sentry-Auth: Sentry sentry_version=7, sentry_key=" + endpoint.key +
           ", sentry_client=starvejit-reporter/" SJ_RELEASE;
}

#ifdef _WIN32
struct Internet {
    HINTERNET h;
    ~Internet() { if (h) WinHttpCloseHandle(h); }
};

long post(const string &wire)
{
    auto wide = [](const string &s) { return wstring(s.begin(), s.end()); };
    Internet session{WinHttpOpen(L"starvejit-reporter/" SJ_RELEASE,
        endpoint.local ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
    if (!session.h)
        session.h = WinHttpOpen(L"starvejit-reporter/" SJ_RELEASE, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session.h || !WinHttpSetTimeouts(session.h, 15000, 15000, 15000, 15000)) return 0;
    Internet connection{WinHttpConnect(session.h, wide(endpoint.host).c_str(),
                                         static_cast<INTERNET_PORT>(endpoint.port), 0)};
    if (!connection.h) return 0;
    Internet request{WinHttpOpenRequest(connection.h, L"POST", wide(endpoint.path).c_str(),
        nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, endpoint.local ? 0 : WINHTTP_FLAG_SECURE)};
    if (!request.h) return 0;
    DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (!WinHttpSetOption(request.h, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy))) return 0;
    auto headers = wide(auth() + "\r\n" + content_type + "\r\n");
    DWORD len = static_cast<DWORD>(wire.size());
    if (!WinHttpSendRequest(request.h, headers.c_str(), DWORD(headers.size()),
                             const_cast<char *>(wire.data()), len, len, 0)
        || !WinHttpReceiveResponse(request.h, nullptr)) return 0;
    DWORD code = 0, bytes = sizeof(code);
    if (!WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &code, &bytes, WINHTTP_NO_HEADER_INDEX)) return 0;
    return long(code);
}
#else
// Development receiver only. Never downgrade the production transport.
long local_post(const string &wire)
{
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return 0;
    struct Close { int fd; ~Close() { close(fd); } } guard{fd};
    timeval timeout{15, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(endpoint.port));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr))) return 0;
    string head = "POST " + endpoint.path + " HTTP/1.1\r\nHost: 127.0.0.1:" + to_string(endpoint.port)
                + "\r\n" + auth() + "\r\n" + content_type + "\r\nConnection: close\r\nContent-Length: "
                + to_string(wire.size()) + "\r\n\r\n";
    for (const string *part : {static_cast<const string *>(&head), &wire}) {
        size_t pos = 0;
        while (pos < part->size()) {
            auto n = send(fd, part->data()+pos, part->size()-pos, MSG_NOSIGNAL);
            if (n <= 0) return 0;
            pos += size_t(n);
        }
    }
    char response[13]{};
    if (recv(fd, response, 12, MSG_WAITALL) != 12) return 0;
    long status = 0;
    return sscanf(response, "HTTP/%*s %ld", &status) == 1 ? status : 0;
}

size_t discard(char *, size_t size, size_t n, void *) { return size * n; }

struct Curl {
    void *lib = nullptr;
    CURL *(*init)() = nullptr;
    CURLcode (*perform)(CURL *) = nullptr;
    void (*cleanup)(CURL *) = nullptr;
    CURLcode (*setopt)(CURL *, int, ...) = nullptr;
    CURLcode (*getinfo)(CURL *, int, ...) = nullptr;
    curl_slist *(*append)(curl_slist *, const char *) = nullptr;
    void (*free_all)(curl_slist *) = nullptr;
    bool ready = false;

    Curl() {
        for (const char *name : {"libcurl.so.4", "libcurl-gnutls.so.4"}) {
            lib = dlopen(name, RTLD_NOW | RTLD_LOCAL);
            if (lib) break;
        }
        if (!lib) return;
#define RESOLVE(fn, name) fn = reinterpret_cast<decltype(fn)>(dlsym(lib, name)); if (!fn) return
        RESOLVE(init, "curl_easy_init");
        RESOLVE(perform, "curl_easy_perform");
        RESOLVE(cleanup, "curl_easy_cleanup");
        RESOLVE(setopt, "curl_easy_setopt");
        RESOLVE(getinfo, "curl_easy_getinfo");
        RESOLVE(append, "curl_slist_append");
        RESOLVE(free_all, "curl_slist_free_all");
#undef RESOLVE
        ready = true;
    }
    ~Curl() { if (lib) dlclose(lib); }
};

long post(const string &wire)
{
#ifdef SJ_TEST_FIXTURES
    if (endpoint.local && getenv("SJ_TEST_SOCKET")) return local_post(wire);
#endif
    static Curl api;
    if (!api.ready) return endpoint.local ? local_post(wire) : 0;
    CURL *c = api.init();
    if (!c) return 0;
    curl_slist *headers = nullptr;
    bool ok = true;
    const string authorization = auth();
    for (const char *h : {authorization.c_str(), content_type, "Expect:"}) {
        auto list = api.append(headers, h);
        if (!list) { ok = false; break; }
        headers = list;
    }
    long status = 0;
    if (ok && !api.setopt(c, CURLOPT_URL, endpoint.url.c_str())
        && !api.setopt(c, CURLOPT_NOSIGNAL, 1L)
        && !api.setopt(c, CURLOPT_TIMEOUT, 15L)
        && (!endpoint.local || !api.setopt(c, CURLOPT_NOPROXY, "*"))
        && !api.setopt(c, CURLOPT_HTTPHEADER, headers)
        && !api.setopt(c, CURLOPT_POSTFIELDSIZE, static_cast<long>(wire.size()))
        && !api.setopt(c, CURLOPT_POSTFIELDS, wire.data())
        && !api.setopt(c, CURLOPT_WRITEFUNCTION, discard)
        && !api.perform(c)) api.getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    api.cleanup(c);
    api.free_all(headers);
    return status;
}
#endif

string event_id()
{
    // Draw the UUID directly from the system-backed source. A PRNG
    // seeded with a single word repeats across processes after seed collisions.
    static random_device source;
    uniform_int_distribution<unsigned> byte(0,255);
    constexpr char hex[]="0123456789abcdef";
    string id;
    id.reserve(32);
    for (unsigned i=0; i<16; ++i) {
        unsigned value=byte(source);
        if (i==6) value=(value & 0x0f) | 0x40;
        if (i==8) value=(value & 0x3f) | 0x80;
        id+=hex[value>>4];
        id+=hex[value&15];
    }
    return id;
}

bool transient(long status) {
    return status == 0 || status == 408 || status == 429 || (status >= 500 && status <= 599);
}

// A separate nonblocking retry lock elects a single uploader. The queue
// lock protects only local disk operations, never a network request.
struct QueueLock {
    bool locked = false;
    QueueLock(const QueueLock &) = delete;
    QueueLock &operator=(const QueueLock &) = delete;
#ifdef _WIN32
    HANDLE file;
    OVERLAPPED position{};
    explicit QueueLock(const char *name=".lock", bool wait=true) {
        file=CreateFileW((directory/name).c_str(),GENERIC_READ | GENERIC_WRITE,
                         FILE_SHARE_READ | FILE_SHARE_WRITE,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
        if (file==INVALID_HANDLE_VALUE) return;
        DWORD flags=LOCKFILE_EXCLUSIVE_LOCK | (wait ? 0 : LOCKFILE_FAIL_IMMEDIATELY);
        locked=LockFileEx(file,flags,0,1,0,&position)!=FALSE;
    }
    ~QueueLock() {
        if (locked) UnlockFileEx(file,0,1,0,&position);
        if (file!=INVALID_HANDLE_VALUE) CloseHandle(file);
    }
#else
    int fd;
    explicit QueueLock(const char *name=".lock", bool wait=true) {
        fd=open((directory/name).c_str(),O_RDWR | O_CLOEXEC | O_CREAT | O_NOFOLLOW,0600);
        if (fd<0) return;
        int result;
        do { result=flock(fd,LOCK_EX | (wait ? 0 : LOCK_NB)); } while (result<0 && errno==EINTR);
        locked=result==0;
    }
    ~QueueLock() { if (fd>=0) close(fd); }
#endif
};

vector<fs::path> prune(const QueueLock &guard)
{
    if (!guard.locked) return {};
    vector<pair<fs::path,uintmax_t>> files;
    error_code ec;
    auto oldest=fs::file_time_type::clock::now()-chrono::hours(7*24);
    fs::directory_iterator it(directory,ec), end;
    for (; !ec && it!=end; it.increment(ec)) {
        const auto &file=*it;
        if (file.path().extension()!=".envelope" ||
            !fs::is_regular_file(file.symlink_status(ec)) || ec) continue;
        auto modified=file.last_write_time(ec);
        if (ec) continue;
        auto bytes=file.file_size(ec);
        if (ec) continue;
        if (modified<oldest || bytes>cache_limit) fs::remove(file.path(),ec);
        else files.emplace_back(file.path(),bytes);
    }
    sort(files.rbegin(), files.rend());
    vector<fs::path> kept;
    uintmax_t total=0;
    for (const auto &[path,bytes] : files) {
        if (kept.size()>=20 || bytes>cache_limit-total) fs::remove(path,ec);
        else { kept.push_back(path); total+=bytes; }
    }
    reverse(kept.begin(),kept.end()); // Retry oldest first.
    return kept;
}

void save(const string &id, const string &wire)
{
    if (wire.size() > cache_limit || !reporting_enabled()) return;
    auto now = chrono::duration_cast<chrono::milliseconds>(
        chrono::system_clock::now().time_since_epoch()).count();
    auto path = directory / (to_string(now) + "_" + id + ".envelope");
    auto tmp = path;
    tmp += ".tmp";
    ofstream file(tmp, ios::binary);
    file.write(wire.data(), static_cast<streamsize>(wire.size()));
    file.close();
    error_code ec;
    // Each producer owns its unique temporary file until publication.
    QueueLock guard;
    if (!file || !guard.locked || !reporting_enabled()) {
        fs::remove(tmp,ec);
        return;
    }
    fs::rename(tmp,path,ec);
    if (ec) fs::remove(tmp,ec);
    else prune(guard);
}
} // namespace

bool init_reporting(const string &dsn, const fs::path &cache, bool development)
{
    static const regex pattern(R"(^(https?)://([a-zA-Z0-9]+)@([a-zA-Z0-9.-]+)(?::([0-9]{1,5}))?/([0-9]+)$)");
    smatch m;
    if (dsn.size() > 512 || !regex_match(dsn, m, pattern)) return false;
    bool local = m[1] == "http";
    if (local && (!development || m[3] != "127.0.0.1" || !m[4].matched)) return false;
#ifdef SJ_TEST_FIXTURES
    if (!local) return false; // A test build cannot send real telemetry.
#endif
    int port = m[4].matched ? stoi(m[4].str()) : 443;
    if (!port || port > 65535) return false;
    endpoint = {dsn, m[3], m[2], "/api/" + m[5].str() + "/envelope/", "", port, local};
    endpoint.url = m[1].str() + "://" + endpoint.host +
        (m[4].matched ? ":" + m[4].str() : "") + endpoint.path;
    environment = development ? "development" : "production";
    directory = cache;
    error_code ec;
    fs::create_directories(directory,ec); // A read-only cache must not block live reports.
    return true;
}

static void flush_cached_reports()
{
    if (!reporting_enabled()) return;
    QueueLock retry(".retry.lock",false);
    if (!retry.locked) return;
    vector<fs::path> paths;
    {
        QueueLock guard(".lock",false);
        paths=prune(guard);
    }
    for (const auto &path : paths) {
        if (!reporting_enabled()) break;
        string wire;
        {
            QueueLock guard;
            error_code ec;
            if (!guard.locked || !fs::is_regular_file(fs::symlink_status(path,ec)) || ec) continue;
            ifstream file(path,ios::binary);
            if (!file) continue;
            wire.assign(istreambuf_iterator<char>(file), {});
        }
        // Never replay a report to a different project after a DSN change.
        auto nl = wire.find('\n');
        if (nl == string::npos || wire.substr(0,nl).find("\"dsn\":\""+endpoint.dsn+"\"") == string::npos)
            continue;
        if (!reporting_enabled() || transient(post(wire))) break;
        QueueLock guard;
        error_code ec;
        if (guard.locked) fs::remove(path,ec);
    }
}

Delivery::Delivery() : worker(&Delivery::run, this) {}

Delivery::~Delivery()
{
    {
        lock_guard<mutex> guard(lock);
        closing=true;
    }
    changed.notify_one();
    worker.join();
}

bool Delivery::send(const Diagnostics &s, const string &kind, const string &reason,
                    const string &key, unsigned uptime, const LuaFault *lua)
{
    if (!reporting_enabled()) return false;
    string id = event_id();
    auto wire = envelope(s, kind, reason, key, uptime, lua, id, environment, endpoint.dsn);
    {
        lock_guard<mutex> guard(lock);
        queue.push_back({move(id),kind,move(wire)});
    }
    changed.notify_one();
    return true;
}

void Delivery::run()
{
    try {
        flush_cached_reports();
    } catch (const exception &e) {
        fprintf(stderr,"StarveJIT retry: %s\n",e.what());
    }
    for (;;) {
        Pending report;
        {
            unique_lock<mutex> guard(lock);
            changed.wait(guard,[this] { return closing || !queue.empty(); });
            if (queue.empty()) return;
            report=move(queue.front());
            queue.pop_front();
        }
        try {
            if (!reporting_enabled()) continue;
            long result = post(report.wire);
            if (transient(result)) save(report.id, report.wire);
            printf("StarveJIT reporter: %s %s HTTP %ld\n", report.kind.c_str(),report.id.c_str(),result);
            fflush(stdout);
        } catch (const exception &e) {
            fprintf(stderr,"StarveJIT delivery: %s\n",e.what());
        }
    }
}
