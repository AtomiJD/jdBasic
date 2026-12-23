// Browser networking for the Emscripten build: HTTP.GET$ / HTTP.POST$ /
// HTTP.STATUSCODE on top of the fetch API. httplib needs raw sockets, which
// the browser does not have; fetch is the only road. Asyncify suspends the
// VM while the promise resolves, so these natives block exactly like the
// desktop httplib ones and game code runs unchanged on both targets.
#ifdef __EMSCRIPTEN__
#include "vm.h"
#include <emscripten.h>
#include <cstdlib>
#include <stdexcept>
#include <string>

// Runs one fetch. Returns a malloc'd UTF-8 body (caller frees) or 0 on a
// network-level failure (DNS, refused, CORS, timeout). The HTTP status and
// any error text are parked on Module for the sync getters below.
EM_ASYNC_JS(char*, jdb_fetch_run,
            (const char* url, const char* method, const char* body,
             const char* ctype), {
    try {
        // Network policy: only http(s), and private addresses (localhost,
        // RFC1918, link-local, .local) are allowed ONLY when they are the
        // host the page itself came from. A shared ?prog= link must not be
        // able to probe the visitor's machine or LAN. (Node test harness
        // has no `location` and skips the check.)
        if (typeof location !== 'undefined') {
            const u = new URL(UTF8ToString(url), location.href);
            if (u.protocol !== 'http:' && u.protocol !== 'https:')
                throw new Error('blocked scheme ' + u.protocol);
            const h = u.hostname;
            const priv = h === 'localhost' || h === '[::1]' || h === '0.0.0.0'
                || /^127\./.test(h) || /^10\./.test(h) || /^192\.168\./.test(h)
                || /^172\.(1[6-9]|2[0-9]|3[01])\./.test(h)
                || /^169\.254\./.test(h) || h.endsWith('.local');
            if (priv && h !== location.hostname)
                throw new Error('blocked private address ' + h);
        }
        const opts = { method: UTF8ToString(method) };
        // A program from a link runs with the rights of its author, not with
        // those of the visitor: no cookies go out and none are kept.
        if (Module.jdbGuest && Module.jdbGuest()) opts.credentials = 'omit';
        if (opts.method !== 'GET') {
            opts.body = UTF8ToString(body);
            opts.headers = { 'Content-Type': UTF8ToString(ctype) };
        }
        // The page calls Module.jdbAbort when the visitor stops the program.
        const ctl = new AbortController();
        const timer = setTimeout(() => ctl.abort('no answer within 15 seconds'), 15000);
        Module.jdbAbort = () => ctl.abort('stopped');
        opts.signal = ctl.signal;
        let resp, text;
        try {
            resp = await fetch(UTF8ToString(url), opts);
            text = await resp.text();
        } finally {
            clearTimeout(timer);
            Module.jdbAbort = null;
        }
        Module.jdbHttpStatus = resp.status;
        Module.jdbHttpError = '';
        const n = lengthBytesUTF8(text) + 1;
        const p = _malloc(n);
        stringToUTF8(text, p, n);
        return p;
    } catch (e) {
        Module.jdbHttpStatus = 0;
        Module.jdbHttpError = '' + e;
        return 0;
    }
});

EM_JS(int, jdb_fetch_status, (), {
    return Module.jdbHttpStatus | 0;
});

EM_JS(char*, jdb_fetch_error, (), {
    const t = Module.jdbHttpError ? '' + Module.jdbHttpError : '';
    const n = lengthBytesUTF8(t) + 1;
    const p = _malloc(n);
    stringToUTF8(t, p, n);
    return p;
});

static std::string wasm_fetch(const std::string& url, const char* method,
                              const std::string& body,
                              const std::string& ctype) {
    char* p = jdb_fetch_run(url.c_str(), method, body.c_str(), ctype.c_str());
    if (!p) {
        char* e = jdb_fetch_error();
        std::string msg = e ? e : "";
        std::free(e);
        msg = msg.substr(0, msg.find('?'));
        throw std::runtime_error(std::string("HTTP ") + method + " failed: " +
                                 url.substr(0, url.find('?')) + " (" + msg + ")");
    }
    std::string out(p);
    std::free(p);
    return out;
}

void register_wasm_net(VM& vm) {
    vm.register_native("HTTP.GET$", 1, 1,
                       [](const std::vector<Value>& args) -> Value {
        return Value::make_string(
            wasm_fetch(args[0].as_string()->data, "GET", "", ""));
    });

    vm.register_native("HTTP.POST$", 2, 3,
                       [](const std::vector<Value>& args) -> Value {
        std::string ctype = (args.size() >= 3) ? args[2].as_string()->data
                                               : "application/json";
        return Value::make_string(
            wasm_fetch(args[0].as_string()->data, "POST",
                       args[1].as_string()->data, ctype));
    });

    vm.register_native("HTTP.STATUSCODE", 0, 0,
                       [](const std::vector<Value>& args) -> Value {
        (void)args;
        return Value::make_i64(jdb_fetch_status());
    });
}
#endif  // __EMSCRIPTEN__
