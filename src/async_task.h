#pragma once
#include "value.h"
#include "errors.h"
#include <thread>
#include <atomic>
#include <map>
#include <mutex>
#include <memory>
#include <string>

// A task ends either with a result or with a failure: the error its
// function raised, kept as message and code next to the result. AWAIT and
// THREAD.GETRESULT raise that error again instead of answering a value.
struct AsyncTask {
    std::thread thread;
    Value result;
    bool failed = false;
    std::string error_msg;
    int error_code = 0;
    std::atomic<bool> done{false};

    void fail(const std::string& msg, int code) {
        failed = true;
        error_msg = msg;
        error_code = code;
        result = Value::make_none();
    }
};

// The error of a failed task, raised again by AWAIT or THREAD.GETRESULT.
// Its code is the one the task's function raised, which the bridge hands
// to a compiled program as ERR.
class AsyncTaskError : public jdError {
public:
    AsyncTaskError(int c, const std::string& msg) : jdError((ErrCode)c, msg) {}
};

extern std::map<int, std::shared_ptr<AsyncTask>> g_async_tasks;
extern std::mutex g_async_mutex;
extern std::atomic<int> g_async_next_id;
