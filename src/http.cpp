#ifdef HTTP
// HTTP Client + Server for jdBasic
// Only compiled when HTTP is defined
// Requires: httplib.h (cpp-httplib), OpenSSL for HTTPS

#define CPPHTTPLIB_OPENSSL_SUPPORT
#include "value.h"
#include "vm.h"
#ifdef NET
#include "net.h"
#endif

// httplib.h must come after our headers to avoid conflicts
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#endif
#include "httplib.h"

#include <string>
#include <vector>
#include <mutex>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <atomic>
#include <memory>
#include <iostream>
#include "async_task.h"
#include <unordered_map>

// ── Shared state ─────────────────────────────────────────────

static std::unordered_map<std::string, std::string> g_http_headers;
static std::unordered_map<std::string, std::string> g_http_cookies;
static std::vector<std::pair<std::string, std::string>> g_http_params;
static int g_http_last_status = 0;
static int g_http_timeout_sec = 10;
static bool g_http_follow = true;
static std::mutex g_http_mutex;

// Server state
static std::unique_ptr<httplib::Server> g_server;
static std::thread g_server_thread;
static std::mutex g_server_mutex;
// The thread that called START. Only it may join the listen thread: a
// handler runs on a worker the listen thread waits for, so a STOP from a
// handler signals and leaves the join to WAIT or to process exit.
static std::thread::id g_server_owner;
static bool g_http_exit_hook = false;
// httplib runs each request on a thread of its own. A handler takes the
// VM's exec_lock before it calls in (held across the user handler and the
// auto-JSON-encode call that follows): it runs only while the program waits
// or yields between instructions, and never beside another handler.
static VM* g_server_vm = nullptr;

// The VM this thread runs, whose exec lock a blocking client call lets go
// while it waits on the network: a request to this process's own server is
// answered by a handler that needs the lock.
extern thread_local VM* g_active_vm;
static ExecLock* waiting_exec_lock() { return g_active_vm ? &g_active_vm->exec_lock : nullptr; }
static std::unordered_map<std::string, std::string> g_get_handlers;  // path → func name
static std::unordered_map<std::string, std::string> g_post_handlers;
static std::string g_notfound_handler;  // optional jdBasic func for 404s ("" = none)

// ── Helpers ──────────────────────────────────────────────────

static std::string url_encode(const std::string& s) {
    static const char hex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back((char)c);
        } else {
            out.push_back('%');
            out.push_back(hex[c >> 4]);
            out.push_back(hex[c & 0xF]);
        }
    }
    return out;
}

struct HttpSnapshot {
    httplib::Headers headers;     // custom headers + Cookie
    std::vector<std::pair<std::string,std::string>> params;
    int timeout_sec;
    bool follow;
};

static HttpSnapshot snapshot_client_state() {
    HttpSnapshot s;
    std::lock_guard<std::mutex> lock(g_http_mutex);
    for (auto& [k, v] : g_http_headers) s.headers.emplace(k, v);
    if (!g_http_cookies.empty()) {
        std::string cookie;
        bool first = true;
        for (auto& [k, v] : g_http_cookies) {
            if (!first) cookie += "; ";
            cookie += k + "=" + v;
            first = false;
        }
        s.headers.emplace("Cookie", cookie);
    }
    s.params = g_http_params;
    s.timeout_sec = g_http_timeout_sec;
    s.follow = g_http_follow;
    return s;
}

// The url or path an error message names: a user:password@ before the host
// of a url and everything from '?' on are left out, since both may carry
// keys.
static std::string shown_url(const std::string& u) {
    std::string s = u;
    size_t scheme = s.find("://");
    if (scheme != std::string::npos) {
        size_t host_start = scheme + 3;
        size_t host_end = s.find_first_of("/?#", host_start);
        if (host_end == std::string::npos) host_end = s.size();
        size_t at = s.find_last_of('@', host_end);
        if (at != std::string::npos && at >= host_start && at < host_end)
            s.erase(host_start, at + 1 - host_start);
    }
    size_t q = s.find('?');
    return q == std::string::npos ? s : s.substr(0, q) + "?...";
}

// Append g_http_params as a query string to path (combining with any existing ?).
static std::string apply_query_params(const std::string& path,
                                      const std::vector<std::pair<std::string,std::string>>& params) {
    if (params.empty()) return path;
    std::string out = path;
    bool has_q = (out.find('?') != std::string::npos);
    for (auto& [k, v] : params) {
        out += (has_q ? '&' : '?');
        out += url_encode(k) + "=" + url_encode(v);
        has_q = true;
    }
    return out;
}

// A request that got no response leaves 0 as the status HTTP.STATUSCODE answers.
static void clear_last_status() {
    std::lock_guard<std::mutex> lock(g_http_mutex);
    g_http_last_status = 0;
}

// A port after the host, "[v6]:port" or "name:port", is a run of digits
// from 1 to 65535; any other text after the colon raises. A host without a
// colon keeps the port of its scheme.
static void check_port(const std::string& host) {
    size_t colon;
    if (!host.empty() && host[0] == '[') {
        size_t close = host.find(']');
        if (close == std::string::npos || close + 1 >= host.size() || host[close + 1] != ':') return;
        colon = close + 1;
    } else {
        colon = host.find(':');
        if (colon == std::string::npos) return;
    }
    long value = 0;
    bool ok = colon + 1 < host.size();
    for (size_t i = colon + 1; ok && i < host.size(); i++) {
        const char c = host[i];
        ok = c >= '0' && c <= '9';
        if (ok) value = value * 10 + (c - '0');
        if (value > 65535) ok = false;
    }
    if (!ok || value < 1) {
        clear_last_status();
        throw std::runtime_error("HTTP: invalid host or port in url: " + host);
    }
}

// Parse a URL into (use_ssl, host, path). Throws on malformed input.
static void parse_url(const std::string& url, bool& use_ssl,
                      std::string& host, std::string& path) {
    use_ssl = (url.substr(0, 6) == "https:");
    size_t scheme_end = url.find("://");
    if (scheme_end == std::string::npos) throw std::runtime_error("HTTP: Invalid URL");
    std::string host_part = url.substr(scheme_end + 3);
    // A #fragment is for the client only and is never sent.
    host_part = host_part.substr(0, host_part.find('#'));
    // The host ends at the first '/' or '?'. A query that follows the host
    // directly belongs to the path "/".
    size_t path_start = host_part.find_first_of("/?");
    if (path_start == std::string::npos) {
        host = host_part;
        path = "/";
    } else {
        host = host_part.substr(0, path_start);
        path = host_part.substr(path_start);
    }
    // Credentials go in a header, never in the url: the message leaves the
    // url out, so the secret does not reach an error text or a log.
    if (host.find('@') != std::string::npos)
        throw std::runtime_error("HTTP: a url with user:password@ before the host is not supported; "
                                 "send the credentials with HTTP.SETHEADER(\"Authorization\", ...)");
    check_port(host);
    if (path_start == std::string::npos) return;
    if (path[0] == '?') path.insert(0, "/");
}

// httplib::Client parses host:port itself and holds no connection when the
// port is not a number from 1 to 65535; every call on it would then
// dereference nothing.
template <typename ClientT>
static void configure_client(ClientT& cli, const HttpSnapshot& s, const std::string& host) {
    if constexpr (std::is_same_v<ClientT, httplib::Client>) {
        if (!cli.is_valid()) {
            clear_last_status();
            throw std::runtime_error("HTTP: invalid host or port in url: " + host);
        }
    }
    cli.set_follow_location(s.follow);
    cli.set_connection_timeout(s.timeout_sec, 0);
    cli.set_read_timeout(s.timeout_sec, 0);
    cli.set_write_timeout(s.timeout_sec, 0);
}

// If the handler returned a map carrying __http_status, copy its
// status / __http_body / __http_headers / __http_content_type fields onto
// the outgoing response and return true. Otherwise return false so the
// caller can fall back to the legacy auto-JSON / auto-HTML path.
template <typename RespT>
static bool apply_rich_response(const Value& result, RespT& res) {
    if (result.type != ValueType::OBJECT || !result.as_object()) return false;
    auto* obj = result.as_object();
    Value* status_v = obj->get("__http_status");
    if (!status_v) return false;

    res.status = (int)status_v->to_int();

    if (Value* headers_v = obj->get("__http_headers")) {
        if (headers_v->type == ValueType::OBJECT && headers_v->as_object()) {
            auto text_of = [](const Value& v) {
                return v.type == ValueType::STRING ? v.as_string()->data : v.to_string();
            };
            // An array value sends one header line per element (several Set-Cookie).
            for (auto& [k, v] : headers_v->as_object()->fields) {
                if (v.type == ValueType::ARRAY && v.as_array()) {
                    for (auto& each : v.as_array()->elements) res.set_header(k, text_of(each));
                } else {
                    res.set_header(k, text_of(v));
                }
            }
        }
    }

    Value* body_v = obj->get("__http_body");
    Value* ct_v   = obj->get("__http_content_type");
    std::string content_type = (ct_v && ct_v->type == ValueType::STRING)
                                   ? ct_v->as_string()->data
                                   : "application/json";
    if (body_v) {
        const std::string body_str = (body_v->type == ValueType::STRING)
                                         ? body_v->as_string()->data
                                         : body_v->to_string();
        res.set_content(body_str, content_type.c_str());
    } else if (ct_v) {
        res.set_content("", content_type.c_str());
    }
    return true;
}

// Compact one-line console log for an incoming request - body is clipped to
// keep the server console scannable. Pulls Mcp-Session-Id out separately
// because that's the header we care about most for MCP debugging.
// Whether requests are logged: HTTP.SERVER.LOG(TRUE) or JDBASIC_HTTP_LOG=1.
static std::atomic<bool> g_log_requests{ std::getenv("JDBASIC_HTTP_LOG") != nullptr &&
                                         std::string(std::getenv("JDBASIC_HTTP_LOG")) == "1" };

static void log_request(const httplib::Request& req) {
    if (!g_log_requests) return;
    constexpr size_t kMax = 240;
    std::string body_short = req.body.size() <= kMax
                                 ? req.body
                                 : req.body.substr(0, kMax) + "...";
    for (auto& c : body_short) if (c == '\n' || c == '\r') c = ' ';
    std::string sid;
    auto it = req.headers.find("Mcp-Session-Id");
    if (it != req.headers.end()) sid = it->second;
    std::cerr << "[" << req.method << " " << req.path << "]"
              << (sid.empty() ? "" : (" sid=" + sid))
              << " body=" << body_short << std::endl;
}

// Build a rich response map: { status, body, headers }.
template <typename RespT>
static Value response_to_map(const RespT& res) {
    Value m = Value::make_object();
    m.as_object()->set("status", Value::make_i64(res->status));
    m.as_object()->set("body", Value::make_string(res->body));
    // A header name that arrives more than once (Set-Cookie) maps to an
    // array of its values in arrival order.
    Value hdrs = Value::make_object();
    for (auto& [k, v] : res->headers) {
        Value* have = hdrs.as_object()->get(k);
        if (!have) {
            hdrs.as_object()->set(k, Value::make_string(v));
        } else if (have->type == ValueType::ARRAY) {
            have->as_array()->elements.push_back(Value::make_string(v));
        } else {
            Value both = Value::make_array();
            both.as_array()->elements.push_back(*have);
            both.as_array()->elements.push_back(Value::make_string(v));
            hdrs.as_object()->set(k, std::move(both));
        }
    }
    m.as_object()->set("headers", std::move(hdrs));
    return m;
}

static Value request_to_map(const httplib::Request& req) {
    Value m = Value::make_object();
    m.as_object()->lower_keys = true;
    m.as_object()->set("path", Value::make_string(req.path));
    m.as_object()->set("method", Value::make_string(req.method));
    m.as_object()->set("body", Value::make_string(req.body));

    // Headers as map - normalised to lowercase keys. HTTP header names are
    // case-insensitive (RFC 7230), but jdBasic maps are case-sensitive, so
    // handlers should look up `req.HEADERS{"mcp-session-id"}` regardless of
    // what the client sent on the wire.
    Value hdrs = Value::make_object();
    for (auto& [k, v] : req.headers) {
        std::string lower = k;
        for (auto& c : lower) c = (char)std::tolower((unsigned char)c);
        hdrs.as_object()->set(lower, Value::make_string(v));
    }
    m.as_object()->set("headers", std::move(hdrs));

    // Query params
    Value params = Value::make_object();
    for (auto& [k, v] : req.params)
        params.as_object()->set(k, Value::make_string(v));
    m.as_object()->set("params", std::move(params));

    return m;
}

// Stops the server and, when called on the thread that started it, joins
// the listen thread before the Server object is released. A handler
// thread only signals; the release then happens in HTTP.SERVER.WAIT or
// at process exit. g_server_mutex must be held by the caller.
static void shutdown_server_locked() {
    if (g_server) g_server->stop();
    if (g_server_thread.joinable()) {
        if (std::this_thread::get_id() == g_server_thread.get_id()) return;
        if (std::this_thread::get_id() != g_server_owner) return;
        g_server_thread.join();
    }
    g_server.reset();
}

// ── Register HTTP natives ────────────────────────────────────

static bool is_wildcard_addr(const addrinfo* ai) {
    if (ai->ai_family == AF_INET)
        return reinterpret_cast<const sockaddr_in*>(ai->ai_addr)->sin_addr.s_addr == htonl(INADDR_ANY);
    if (ai->ai_family == AF_INET6) {
        static const unsigned char zero[16] = {};
        return std::memcmp(&reinterpret_cast<const sockaddr_in6*>(ai->ai_addr)->sin6_addr, zero, 16) == 0;
    }
    return false;
}

// Whether a TCP socket of the family of ai can be opened (opened) and bound
// to its address (the result), with the options the server socket gets.
static bool can_bind(const addrinfo* ai, bool& opened) {
    socket_t s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
    opened = s != INVALID_SOCKET;
    if (!opened) return false;
    int on = 1;
#ifdef _WIN32
    setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&on), sizeof(on));
#else
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&on), sizeof(on));
#endif
    bool ok = bind(s, ai->ai_addr, static_cast<socklen_t>(ai->ai_addrlen)) == 0 &&
              listen(s, 1) == 0;
    httplib::detail::close_socket(s);
    return ok;
}

// The address START hands httplib: the numeric form of the first address of
// host this system can open a TCP socket for, so httplib binds that one and
// does not move on to the next address when it is taken. Empty when another
// address of a name such as "localhost" (::1 and 127.0.0.1) is taken on the
// port; host itself when it does not resolve.
static std::string bind_address(const std::string& host, int port) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;
    addrinfo* res = nullptr;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res) != 0 || !res)
        return host;
    std::string out = host;
    addrinfo* ai = res;
    bool opened = false;
    for (; ai; ai = ai->ai_next) {
        socket_t s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s == INVALID_SOCKET) continue;
        httplib::detail::close_socket(s);
        char text[NI_MAXHOST] = {};
        if (getnameinfo(ai->ai_addr, static_cast<socklen_t>(ai->ai_addrlen), text, sizeof(text),
                        nullptr, 0, NI_NUMERICHOST) == 0)
            out = text;
        ai = ai->ai_next;
        break;
    }
    for (; port != 0 && ai; ai = ai->ai_next) {
        if (is_wildcard_addr(ai)) continue;
        if (!can_bind(ai, opened) && opened) {
            out.clear();
            break;
        }
    }
    freeaddrinfo(res);
    return out;
}

void register_http_builtins(VM& vm) {
    if (!g_http_exit_hook) {
        g_http_exit_hook = true;
        std::atexit([]() {
            std::lock_guard<std::mutex> lock(g_server_mutex);
            shutdown_server_locked();
        });
    }

    // ── Client functions ─────────────────────────────────────

    vm.register_native("HTTP.GET$", [](const std::vector<Value>& args) -> Value {
        std::string url = args[0].as_string()->data;
        bool use_ssl; std::string host, path;
        parse_url(url, use_ssl, host, path);
        HttpSnapshot s = snapshot_client_state();
        path = apply_query_params(path, s.params);

        auto run = [&](auto& cli) -> Value {
            configure_client(cli, s, host);
            const auto hdrs = s.headers;   // read before the lock is let go
            auto res = [&] { ExecYield net_wait(waiting_exec_lock()); return cli.Get(path, hdrs); }();
            if (res) {
                std::lock_guard<std::mutex> lock(g_http_mutex);
                g_http_last_status = res->status;
                return Value::make_string(res->body);
            }
            clear_last_status();
            throw std::runtime_error("HTTP GET failed: " + host + shown_url(path));
        };
        if (use_ssl) { httplib::SSLClient cli(host); return run(cli); }
        else         { httplib::Client    cli(host); return run(cli); }
    });

    vm.register_native("HTTP.POST$", [](const std::vector<Value>& args) -> Value {
        std::string url = args[0].as_string()->data;
        std::string data = args[1].as_string()->data;
        std::string content_type = (args.size() >= 3) ? args[2].as_string()->data : "application/json";
        bool use_ssl; std::string host, path;
        parse_url(url, use_ssl, host, path);
        HttpSnapshot s = snapshot_client_state();
        path = apply_query_params(path, s.params);
        // Content-Type is passed as an explicit argument to httplib::Post; strip any
        // duplicate from the custom header set.
        for (auto it = s.headers.begin(); it != s.headers.end(); ) {
            if (it->first == "Content-Type" || it->first == "content-type")
                it = s.headers.erase(it);
            else ++it;
        }

        auto run = [&](auto& cli) -> Value {
            configure_client(cli, s, host);
            const auto hdrs = s.headers;   // read before the lock is let go
            auto res = [&] { ExecYield net_wait(waiting_exec_lock()); return cli.Post(path, hdrs, data, content_type); }();
            if (res) {
                std::lock_guard<std::mutex> lock(g_http_mutex);
                g_http_last_status = res->status;
                return Value::make_string(res->body);
            }
            clear_last_status();
            throw std::runtime_error("HTTP POST failed: " + host + shown_url(path));
        };
        if (use_ssl) { httplib::SSLClient cli(host); return run(cli); }
        else         { httplib::Client    cli(host); return run(cli); }
    });

    vm.register_native("HTTP.PUT$", [](const std::vector<Value>& args) -> Value {
        std::string url = args[0].as_string()->data;
        std::string data = args[1].as_string()->data;
        std::string content_type = (args.size() >= 3) ? args[2].as_string()->data : "application/json";
        bool use_ssl; std::string host, path;
        parse_url(url, use_ssl, host, path);
        HttpSnapshot s = snapshot_client_state();
        path = apply_query_params(path, s.params);

        auto run = [&](auto& cli) -> Value {
            configure_client(cli, s, host);
            const auto hdrs = s.headers;   // read before the lock is let go
            auto res = [&] { ExecYield net_wait(waiting_exec_lock()); return cli.Put(path, hdrs, data, content_type); }();
            if (res) {
                std::lock_guard<std::mutex> lock(g_http_mutex);
                g_http_last_status = res->status;
                return Value::make_string(res->body);
            }
            clear_last_status();
            throw std::runtime_error("HTTP PUT failed: " + host + shown_url(path));
        };
        if (use_ssl) { httplib::SSLClient cli(host); return run(cli); }
        else         { httplib::Client    cli(host); return run(cli); }
    });

    vm.register_native("HTTP.SETHEADER", 2, 2, [](const std::vector<Value>& args) -> Value {
        std::lock_guard<std::mutex> lock(g_http_mutex);
        const std::string& name = args[0].as_string()->data;
        for (auto it = g_http_headers.begin(); it != g_http_headers.end();) {
            const std::string& k = it->first;
            bool same = k.size() == name.size();
            for (size_t i = 0; same && i < k.size(); i++)
                same = std::tolower((unsigned char)k[i]) == std::tolower((unsigned char)name[i]);
            if (same) it = g_http_headers.erase(it); else ++it;
        }
        g_http_headers[name] = args[1].as_string()->data;
        return Value::make_none();
    });

    vm.register_native("HTTP.CLEARHEADERS", [](const std::vector<Value>& args) -> Value {
        (void)args;
        std::lock_guard<std::mutex> lock(g_http_mutex);
        g_http_headers.clear();
        return Value::make_none();
    });

    vm.register_native("HTTP.STATUSCODE", [](const std::vector<Value>& args) -> Value {
        (void)args;
        std::lock_guard<std::mutex> lock(g_http_mutex);
        return Value::make_i64(g_http_last_status);
    });

    // ── Client configuration ─────────────────────────────────

    vm.register_native("HTTP.SETTIMEOUT", [](const std::vector<Value>& args) -> Value {
        double sec = args[0].to_double();
        if (sec < 0) sec = 0;
        std::lock_guard<std::mutex> lock(g_http_mutex);
        g_http_timeout_sec = (int)sec;
        return Value::make_none();
    });

    vm.register_native("HTTP.FOLLOWREDIRECTS", [](const std::vector<Value>& args) -> Value {
        std::lock_guard<std::mutex> lock(g_http_mutex);
        g_http_follow = args[0].to_bool();
        return Value::make_none();
    });

    vm.register_native("HTTP.SETPARAM", 2, 2, [](const std::vector<Value>& args) -> Value {
        std::string name = args[0].as_string()->data;
        std::string value = args[1].as_string()->data;
        std::lock_guard<std::mutex> lock(g_http_mutex);
        for (auto& [k, v] : g_http_params) {
            if (k == name) { v = value; return Value::make_none(); }
        }
        g_http_params.emplace_back(name, value);
        return Value::make_none();
    });

    vm.register_native("HTTP.CLEARPARAMS", [](const std::vector<Value>& args) -> Value {
        (void)args;
        std::lock_guard<std::mutex> lock(g_http_mutex);
        g_http_params.clear();
        return Value::make_none();
    });

    vm.register_native("HTTP.SETCOOKIE", 2, 2, [](const std::vector<Value>& args) -> Value {
        std::lock_guard<std::mutex> lock(g_http_mutex);
        g_http_cookies[args[0].as_string()->data] = args[1].as_string()->data;
        return Value::make_none();
    });

    vm.register_native("HTTP.CLEARCOOKIES", [](const std::vector<Value>& args) -> Value {
        (void)args;
        std::lock_guard<std::mutex> lock(g_http_mutex);
        g_http_cookies.clear();
        return Value::make_none();
    });

    vm.register_native("HTTP.GETCOOKIE$", [](const std::vector<Value>& args) -> Value {
        std::lock_guard<std::mutex> lock(g_http_mutex);
        auto it = g_http_cookies.find(args[0].as_string()->data);
        return Value::make_string(it != g_http_cookies.end() ? it->second : std::string());
    });

    // HTTP.REQUEST(method$, url$ [, body$ [, content_type$]]) -> object
    // Rich response: { status, body, headers }. Never throws on HTTP-level
    // errors (4xx/5xx) - those are surfaced via the `status` field. Transport
    // failures still throw.
    vm.register_native("HTTP.REQUEST", [](const std::vector<Value>& args) -> Value {
        std::string method = args[0].as_string()->data;
        std::string url    = args[1].as_string()->data;
        std::string body   = (args.size() >= 3) ? args[2].as_string()->data : std::string();
        std::string ct     = (args.size() >= 4) ? args[3].as_string()->data : std::string("application/json");
        for (auto& c : method) c = (char)toupper((unsigned char)c);

        bool use_ssl; std::string host, path;
        parse_url(url, use_ssl, host, path);
        HttpSnapshot s = snapshot_client_state();
        path = apply_query_params(path, s.params);
        for (auto it = s.headers.begin(); it != s.headers.end(); ) {
            if (method != "GET" && method != "DELETE" && method != "HEAD" &&
                (it->first == "Content-Type" || it->first == "content-type"))
                it = s.headers.erase(it);
            else ++it;
        }

        auto run = [&](auto& cli) -> Value {
            configure_client(cli, s, host);
            httplib::Result res(nullptr, httplib::Error::Unknown);
            const auto hdrs = s.headers;   // read before the lock is let go
            if (method != "GET" && method != "DELETE" && method != "HEAD" &&
                method != "POST" && method != "PUT" && method != "PATCH")
                throw std::runtime_error("HTTP.REQUEST: unknown method " + method);
            {
                ExecYield net_wait(waiting_exec_lock());
                if (method == "GET")          res = cli.Get(path, hdrs);
                else if (method == "DELETE")  res = cli.Delete(path, hdrs);
                else if (method == "HEAD")    res = cli.Head(path, hdrs);
                else if (method == "POST")    res = cli.Post(path, hdrs, body, ct.c_str());
                else if (method == "PUT")     res = cli.Put(path, hdrs, body, ct.c_str());
                else                          res = cli.Patch(path, hdrs, body, ct.c_str());
            }
            if (!res) {
                clear_last_status();
                throw std::runtime_error("HTTP.REQUEST transport failure: " + shown_url(url));
            }
            { std::lock_guard<std::mutex> lock(g_http_mutex); g_http_last_status = res->status; }
            return response_to_map(res);
        };
        if (use_ssl) { httplib::SSLClient cli(host); return run(cli); }
        else         { httplib::Client    cli(host); return run(cli); }
    });

    vm.register_native("HTTP.DELETE$", [](const std::vector<Value>& args) -> Value {
        std::string url = args[0].as_string()->data;
        bool use_ssl; std::string host, path;
        parse_url(url, use_ssl, host, path);
        HttpSnapshot s = snapshot_client_state();
        path = apply_query_params(path, s.params);

        auto run = [&](auto& cli) -> Value {
            configure_client(cli, s, host);
            const auto hdrs = s.headers;   // read before the lock is let go
            auto res = [&] { ExecYield net_wait(waiting_exec_lock()); return cli.Delete(path, hdrs); }();
            if (res) {
                std::lock_guard<std::mutex> lock(g_http_mutex);
                g_http_last_status = res->status;
                return Value::make_string(res->body);
            }
            clear_last_status();
            throw std::runtime_error("HTTP DELETE failed: " + host + shown_url(path));
        };
        if (use_ssl) { httplib::SSLClient cli(host); return run(cli); }
        else         { httplib::Client    cli(host); return run(cli); }
    });

    // ── Async Client functions ──────────────────────────────
    // These use the same AsyncTask system as ASYNC FUNC / AWAIT

    // Use the async task infrastructure from vm.cpp (declared extern at file scope below)

    auto launch_async = [](std::function<Value()> work) -> Value {
        int task_id = g_async_next_id++;
        auto task = std::make_shared<AsyncTask>();
        task->thread = std::thread([task, work]() {
            // A failed request fails the task, so AWAIT and THREAD.GETRESULT
            // raise its error instead of answering a text.
            try { task->result = work(); }
            catch (const jdError& e) { task->fail(e.what(), (int)e.code); }
            catch (const std::exception& e) { task->fail(e.what(), (int)ErrCode::RUNTIME_ERROR); }
            catch (...) { task->fail("Internal error in the runtime", (int)ErrCode::RUNTIME_ERROR); }
            task->finish();
        });
        task->thread.detach();
        { std::lock_guard<std::mutex> lock(g_async_mutex);
          g_async_tasks[task_id] = task; }
        return Value::make_i64(task_id);
    };

    vm.register_native("HTTP.GET_ASYNC$", [launch_async](const std::vector<Value>& args) -> Value {
        std::string url = args[0].as_string()->data;
        HttpSnapshot s = snapshot_client_state();
        return launch_async([url, s]() -> Value {
            bool use_ssl; std::string host, path;
            parse_url(url, use_ssl, host, path);
            std::string full_path = apply_query_params(path, s.params);
            auto run = [&](auto& cli) -> Value {
                configure_client(cli, s, host);
                auto res = cli.Get(full_path, s.headers);
                if (res) {
                    { std::lock_guard<std::mutex> lock(g_http_mutex); g_http_last_status = res->status; }
                    return Value::make_string(res->body);
                }
                clear_last_status();
                throw std::runtime_error("HTTP GET failed: " + shown_url(url));
            };
            if (use_ssl) { httplib::SSLClient cli(host); return run(cli); }
            else         { httplib::Client    cli(host); return run(cli); }
        });
    });

    vm.register_native("HTTP.POST_ASYNC$", [launch_async](const std::vector<Value>& args) -> Value {
        std::string url = args[0].as_string()->data;
        std::string data = args[1].as_string()->data;
        std::string ct = (args.size() >= 3) ? args[2].as_string()->data : "application/json";
        HttpSnapshot s = snapshot_client_state();
        for (auto it = s.headers.begin(); it != s.headers.end(); ) {
            if (it->first == "Content-Type" || it->first == "content-type")
                it = s.headers.erase(it);
            else ++it;
        }
        return launch_async([url, data, ct, s]() -> Value {
            bool use_ssl; std::string host, path;
            parse_url(url, use_ssl, host, path);
            std::string full_path = apply_query_params(path, s.params);
            auto run = [&](auto& cli) -> Value {
                configure_client(cli, s, host);
                auto res = cli.Post(full_path, s.headers, data, ct);
                if (res) {
                    { std::lock_guard<std::mutex> lock(g_http_mutex); g_http_last_status = res->status; }
                    return Value::make_string(res->body);
                }
                clear_last_status();
                throw std::runtime_error("HTTP POST failed: " + shown_url(url));
            };
            if (use_ssl) { httplib::SSLClient cli(host); return run(cli); }
            else         { httplib::Client    cli(host); return run(cli); }
        });
    });

    vm.register_native("HTTP.PUT_ASYNC$", [launch_async](const std::vector<Value>& args) -> Value {
        std::string url = args[0].as_string()->data;
        std::string data = args[1].as_string()->data;
        std::string ct = (args.size() >= 3) ? args[2].as_string()->data : "application/json";
        HttpSnapshot s = snapshot_client_state();
        return launch_async([url, data, ct, s]() -> Value {
            bool use_ssl; std::string host, path;
            parse_url(url, use_ssl, host, path);
            std::string full_path = apply_query_params(path, s.params);
            auto run = [&](auto& cli) -> Value {
                configure_client(cli, s, host);
                auto res = cli.Put(full_path, s.headers, data, ct);
                if (res) {
                    { std::lock_guard<std::mutex> lock(g_http_mutex); g_http_last_status = res->status; }
                    return Value::make_string(res->body);
                }
                clear_last_status();
                throw std::runtime_error("HTTP PUT failed: " + shown_url(url));
            };
            if (use_ssl) { httplib::SSLClient cli(host); return run(cli); }
            else         { httplib::Client    cli(host); return run(cli); }
        });
    });

    // ── Server functions ─────────────────────────────────────

    // Handler names are case-insensitive like every jdBasic name.
    auto handler_name = [](const Value& v) {
        std::string s = v.as_string()->data;
        for (auto& c : s) c = (char)std::toupper((unsigned char)c);
        return s;
    };

    // The routes are handed to the server when it starts, so ON_GET and
    // ON_POST raise while a server exists.
    vm.register_native("HTTP.SERVER.ON_GET", 2, 2, [handler_name](const std::vector<Value>& args) -> Value {
        std::lock_guard<std::mutex> lock(g_server_mutex);
        if (g_server)
            throw std::runtime_error("HTTP.SERVER.ON_GET: the server is running; register handlers before HTTP.SERVER.START");
        g_get_handlers[args[0].as_string()->data] = handler_name(args[1]);
        return Value::make_none();
    });

    vm.register_native("HTTP.SERVER.ON_POST", 2, 2, [handler_name](const std::vector<Value>& args) -> Value {
        std::lock_guard<std::mutex> lock(g_server_mutex);
        if (g_server)
            throw std::runtime_error("HTTP.SERVER.ON_POST: the server is running; register handlers before HTTP.SERVER.START");
        g_post_handlers[args[0].as_string()->data] = handler_name(args[1]);
        return Value::make_none();
    });

    // Register a jdBasic function to render unmatched routes (HTTP 404). The
    // handler receives the request map and may return HTML or a rich-response
    // map ({__http_status, __http_body, ...}); it is wired via set_error_handler
    // and only fires for 404 (other error statuses keep their handler output).
    vm.register_native("HTTP.SERVER.ON_NOTFOUND", [handler_name](const std::vector<Value>& args) -> Value {
        std::lock_guard<std::mutex> lock(g_server_mutex);
        if (g_server)
            throw std::runtime_error("HTTP.SERVER.ON_NOTFOUND: the server is running; register handlers before HTTP.SERVER.START");
        g_notfound_handler = handler_name(args[0]);
        return Value::make_none();
    });

    vm.register_native("HTTP.SERVER.START", [&vm](const std::vector<Value>& args) -> Value {
        if (args.empty())
            throw std::runtime_error("HTTP.SERVER.START: port required");
        if (vm.runs_task)
            throw std::runtime_error("HTTP.SERVER.START: cannot run in an ASYNC FUNC, as the server outlives the task; start it in the program");
        // A port outside 0..65535 answers FALSE; NET.ERROR$ names the range
        // in a build with sockets.
        double port_number = args[0].to_double();
        if (!(port_number > -1.0 && port_number < 65536.0)) {
#ifdef NET
            net_set_error("HTTP.SERVER.START: port " + args[0].to_string() + " is outside 0..65535");
#endif
            return Value::make_bool(false);
        }
        int port = (int)port_number;
        // Default bind: localhost only. Pass "0.0.0.0" explicitly to expose
        // the server to the LAN. The default is loopback because anything
        // less is a foot-gun for tools like the MCP server (was 0.0.0.0
        // before - security-relevant default change).
        std::string host = "127.0.0.1";
        if (args.size() >= 2 && args[1].type == ValueType::STRING) {
            host = args[1].as_string()->data;
            if (host.empty()) host = "127.0.0.1";
        }

        std::lock_guard<std::mutex> lock(g_server_mutex);
        if (g_server) throw std::runtime_error("Server already running");

        // The handlers run on the VM that started the server, the one that
        // holds their FUNCs, also when several workspace VMs or task VMs
        // carry the HTTP builtins.
        g_server_vm = &vm;

        g_server = std::make_unique<httplib::Server>();

        // Close each connection after one request. Reverse proxies (ngrok,
        // cloudflared) pool upstream sockets; cpp-httplib drops idle keep-alive
        // sockets after a few seconds, so a proxy reusing a just-closed socket
        // reads an incomplete response (ngrok 3004). One request per connection
        // emits a clean `Connection: close` with no Keep-Alive header.
        g_server->set_keep_alive_max_count(1);
        // A port another process listens on makes START answer FALSE.
        // httplib's default options set SO_REUSEPORT on POSIX, which lets a
        // second process bind the same port and share its connections;
        // SO_REUSEADDR alone still allows a restart over TIME_WAIT sockets
        // but refuses a port that is being listened on.
        g_server->set_socket_options([](socket_t sock) {
            int on = 1;
#ifdef _WIN32
            setsockopt(sock, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                       reinterpret_cast<const char*>(&on), sizeof(on));
#else
            setsockopt(sock, SOL_SOCKET, SO_REUSEADDR,
                       reinterpret_cast<const char*>(&on), sizeof(on));
#endif
        });

        // Register all GET handlers
        for (auto& [path, func_name] : g_get_handlers) {
            std::string fn = func_name;
            g_server->Get(path, [fn](const httplib::Request& req, httplib::Response& res) {
                log_request(req);
                try {
                    ExecHold vm_lock(g_server_vm->exec_lock);
                    Value req_map = request_to_map(req);
                    Value result = g_server_vm->call_function(fn, {req_map});

                    if (apply_rich_response(result, res)) {
                        // Handler controlled status/headers/body.
                    } else if (result.type == ValueType::OBJECT) {
                        // Map → JSON
                        Value json = g_server_vm->call_function("JSON.STRINGIFY$", {result});
                        res.set_content(json.as_string()->data, "application/json");
                    } else {
                        res.set_content(result.to_string(), "text/html");
                    }
                } catch (const std::exception& e) {
                    std::cerr << "[" << req.method << " " << req.path
                              << "] ERROR: " << e.what() << std::endl;
                    res.status = 500;
                    res.set_content("Internal Server Error", "text/plain");
                }
            });
        }

        // Register all POST handlers
        for (auto& [path, func_name] : g_post_handlers) {
            std::string fn = func_name;
            g_server->Post(path, [fn](const httplib::Request& req, httplib::Response& res) {
                log_request(req);
                try {
                    ExecHold vm_lock(g_server_vm->exec_lock);
                    Value req_map = request_to_map(req);
                    Value result = g_server_vm->call_function(fn, {req_map});

                    if (apply_rich_response(result, res)) {
                        // Handler controlled status/headers/body.
                    } else if (result.type == ValueType::OBJECT) {
                        Value json = g_server_vm->call_function("JSON.STRINGIFY$", {result});
                        res.set_content(json.as_string()->data, "application/json");
                    } else {
                        res.set_content(result.to_string(), "text/html");
                    }
                } catch (const std::exception& e) {
                    std::cerr << "[" << req.method << " " << req.path
                              << "] ERROR: " << e.what() << std::endl;
                    res.status = 500;
                    res.set_content("Internal Server Error", "text/plain");
                }
            });
        }

        // Custom 404: render unmatched routes through the jdBasic handler.
        if (!g_notfound_handler.empty()) {
            g_server->set_error_handler([notfound = g_notfound_handler](const httplib::Request& req, httplib::Response& res) {
                if (res.status != 404) return;  // only customize not-found
                try {
                    ExecHold vm_lock(g_server_vm->exec_lock);
                    Value req_map = request_to_map(req);
                    Value result = g_server_vm->call_function(notfound, {req_map});
                    if (!apply_rich_response(result, res)) {
                        res.set_content(result.to_string(), "text/html");
                        res.status = 404;
                    }
                } catch (const std::exception& e) {
                    std::cerr << "[404 " << req.path << "] handler error: " << e.what() << std::endl;
                }
            });
        }

        // Bind and listen on the calling thread, so a port that is taken
        // answers FALSE here and leaves no server behind.
        std::string bind_host = bind_address(host, port);
        if (bind_host.empty() || !g_server->bind_to_port(bind_host, port)) {
            g_server.reset();
            return Value::make_bool(false);
        }

        // Accept in a background thread. The thread stays joinable:
        // stop() returns while listen() is still unwinding inside the
        // Server, so the object may only go away after the join.
        // wait_until_ready() returns once the accept loop runs, so a STOP
        // right after START closes the socket the loop waits on.
        auto* srv = g_server.get();
        g_server_thread = std::thread([srv]() {
            srv->listen_after_bind();
        });
        g_server_owner = std::this_thread::get_id();
        g_server->wait_until_ready();
        return Value::make_bool(g_server->is_running());
    });

    vm.register_native("HTTP.SERVER.STOP", [](const std::vector<Value>& args) -> Value {
        (void)args;
        std::lock_guard<std::mutex> lock(g_server_mutex);
        shutdown_server_locked();
        return Value::make_none();
    });

    // Turns the one-line console log of each request on or off.
    vm.register_native("HTTP.SERVER.LOG", 1, 1, [](const std::vector<Value>& args) -> Value {
        g_log_requests = args[0].to_bool();
        return Value::make_none();
    });

    // Block the calling thread until the server stops, without stepping the
    // VM. Handlers run on httplib worker threads sharing this single VM; a
    // jdBasic `DO ... SLEEP ... LOOP` keep-alive on the main thread would step
    // the VM concurrently with a handler and corrupt it (fatal for handlers
    // that run for seconds, e.g. an LLM query). Parking here in C++ leaves the
    // serialized handlers as the only VM users. Returns when the server is
    // stopped (HTTP.SERVER.STOP from a handler, or process exit).
    vm.register_native("HTTP.SERVER.WAIT", [&vm](const std::vector<Value>& args) -> Value {
        (void)args;
        // The handlers run while the program waits here.
        ExecYield wait(&vm.exec_lock);
        for (;;) {
            {
                std::lock_guard<std::mutex> lock(g_server_mutex);
                if (!g_server || !g_server->is_running()) {
                    shutdown_server_locked();
                    break;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
        }
        return Value::make_none();
    });
}

#endif // HTTP
