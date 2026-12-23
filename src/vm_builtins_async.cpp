// VM builtins: AWAIT, THREAD.*, CHAN.* and streamed file reading.

#include "vm_internal.h"
#include "jdb_path.h"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

// What CHAN.SEND puts into the channel: an array or a map is a copy of what
// the sender holds, down through the arrays and maps inside it, so a write
// the sender makes afterwards does not reach the receiver. An array or a map
// that occurs twice does so in the copy as well; one that holds itself is
// refused, as JSON.STRINGIFY$ and the compiled send refuse it. A closure, an
// instance of a TYPE and any other object travel as they are. open holds the
// arrays and maps the walk is inside of.
static Value sent_copy(const Value& v, std::unordered_map<const HeapObject*, Value>& made,
                       std::unordered_set<const HeapObject*>& open) {
    check_walk_depth();
    if ((v.type == ValueType::ARRAY || v.type == ValueType::OBJECT) && v.obj && open.count(v.obj))
        throw std::runtime_error("CHAN.SEND: a map or an array that holds itself cannot be sent");
    if (v.type == ValueType::ARRAY && v.obj) {
        const ArrayObj* src = v.as_array();
        if (src->is_closure) return v;
        auto seen = made.find(v.obj);
        if (seen != made.end()) return seen->second;
        Value r = Value::make_array();
        made.emplace(v.obj, r);
        open.insert(v.obj);
        ArrayObj* dst = r.as_array();
        dst->elem_type = src->elem_type;
        dst->elements.reserve(src->elements.size());
        for (const Value& e : src->elements) dst->elements.push_back(sent_copy(e, made, open));
        open.erase(v.obj);
        return r;
    }
    if (v.type == ValueType::OBJECT && v.obj) {
        ObjectObj* src = dynamic_cast<ObjectObj*>(v.obj);
        if (!src || src->get("__TYPE__")) return v;
        auto seen = made.find(v.obj);
        if (seen != made.end()) return seen->second;
        Value r = Value::make_object();
        made.emplace(v.obj, r);
        open.insert(v.obj);
        ObjectObj* dst = r.as_object();
        dst->lower_keys = src->lower_keys;
        dst->fields.reserve(src->fields.size());
        for (const auto& field : src->fields)
            dst->fields.emplace_back(field.first, sent_copy(field.second, made, open));
        open.erase(v.obj);
        return r;
    }
    return v;
}

// The answer of a finished task, which leaves the registry with it. A task
// whose function failed raises that function's error, message and code.
static Value collect_task(int task_id, const std::shared_ptr<AsyncTask>& task) {
    { std::lock_guard<std::mutex> lock(g_async_mutex);
      g_async_tasks.erase(task_id); }
    if (task->failed)
        throw AsyncTaskError(task->error_code, task->error_msg);
    return task->result;
}

void VM::register_async_builtins() {
    // ── Async / Thread ────────────────────────────────────────

    register_native("AWAIT", [](const std::vector<Value>& args) -> Value {
        int task_id = (int)args[0].to_int();
        std::shared_ptr<AsyncTask> task;
        { std::lock_guard<std::mutex> lock(g_async_mutex);
          auto it = g_async_tasks.find(task_id);
          if (it == g_async_tasks.end()) throw std::runtime_error("Invalid async task ID: " + std::to_string(task_id));
          task = it->second; }
        // The wait lets go of the VM, as an HTTP handler may run on it
        // meanwhile, and ends when the task finishes.
        {
            ExecYield wait(g_active_vm ? &g_active_vm->exec_lock : nullptr);
            task->wait();
        }
        return collect_task(task_id, task);
    });

#ifndef JDB_LEAN
    register_native("THREAD.ISDONE", [](const std::vector<Value>& args) -> Value {
        int task_id = (int)args[0].to_int();
        std::lock_guard<std::mutex> lock(g_async_mutex);
        auto it = g_async_tasks.find(task_id);
        if (it == g_async_tasks.end()) return Value::make_bool(true);
        return Value::make_bool(it->second->done.load());
    });
#endif

#ifndef JDB_LEAN
    register_native("THREAD.GETRESULT", [](const std::vector<Value>& args) -> Value {
        int task_id = (int)args[0].to_int();
        std::shared_ptr<AsyncTask> task;
        { std::lock_guard<std::mutex> lock(g_async_mutex);
          auto it = g_async_tasks.find(task_id);
          if (it == g_async_tasks.end()) throw std::runtime_error("Invalid task ID");
          task = it->second; }
        // Waits like AWAIT: the VM is let go, so an HTTP handler can run.
        {
            ExecYield wait(g_active_vm ? &g_active_vm->exec_lock : nullptr);
            task->wait();
        }
        return collect_task(task_id, task);
    });
#endif

    // ── Channels ──────────────────────────────────────────────
    //
    // Bounded MP/MC queue between ASYNC tasks (each ASYNC FUNC = its own
    // OS thread + VM, see CALL dispatch above). Channels live in a global
    // registry indexed by an i64 handle; the handle survives the per-VM
    // globals copy that happens when ASYNC spawns, so worker tasks can
    // look up the same Channel as the spawner.

    // CHAN.OPEN(capacity, [policy$]) → handle. Capacity 0 → unbuffered
    // rendezvous. "latest" keeps the newest value only, "ring" the newest
    // `capacity` values; both let SEND drop the oldest instead of waiting.
    register_native("CHAN.OPEN", 1, 2, [](const std::vector<Value>& args) -> Value {
        int64_t cap = args[0].to_int();
        if (cap < 0) {
            throw std::runtime_error("CHAN.OPEN: capacity must be >= 0");
        }
        ChanPolicy policy = ChanPolicy::Block;
        if (args.size() >= 2) {
            std::string p = args[1].as_string()->data;
            for (char& c : p) c = (char)std::toupper((unsigned char)c);
            if (p == "LATEST") policy = ChanPolicy::Latest;
            else if (p == "RING") policy = ChanPolicy::Ring;
            else if (p != "BLOCK")
                throw std::runtime_error("CHAN.OPEN: policy must be \"block\", \"latest\" or \"ring\", not \"" +
                                         args[1].as_string()->data + "\"");
        }
        if (policy == ChanPolicy::Latest) cap = 1;
        if (policy == ChanPolicy::Ring && cap < 1)
            throw std::runtime_error("CHAN.OPEN: a ring channel needs a capacity of at least 1");
        auto ch = std::make_shared<Channel>();
        ch->capacity = cap;
        ch->policy = policy;
        int64_t id = chan_register(ch);
        return Value::make_i64(id);
    });

    // CHAN.SEND(ch, value) - blocks the calling thread when buffer is full.
    // Throws on a closed channel.
    register_native("CHAN.SEND", 2, 2, [](const std::vector<Value>& args) -> Value {
        int64_t handle = args[0].to_int();
        auto ch = chan_lookup(handle);
        if (!ch) {
            throw std::runtime_error("CHAN.SEND: invalid channel handle " + std::to_string(handle));
        }
        std::unordered_map<const HeapObject*, Value> made;
        std::unordered_set<const HeapObject*> open;
        Value v = sent_copy(args[1], made, open);
        made.clear();
        if (ch->forward) {
            if (ch->closed.load()) throw std::runtime_error("CHAN.SEND: channel is closed");
            ch->forward(v);
            return Value::make_none();
        }

        std::unique_lock<std::mutex> lock(ch->mtx);
        if (ch->policy != ChanPolicy::Block) {
            if (ch->closed.load()) throw std::runtime_error("CHAN.SEND: channel is closed");
            while (ch->buffer.size() >= (size_t)ch->capacity) {
                ch->buffer.pop_front();
                ++ch->dropped;
            }
            ch->buffer.push_back(std::move(v));
            ch->cv_recv.notify_one();
            chan_wake_selectors(*ch);
            return Value::make_none();
        }
        if (ch->capacity == 0) {
            // Unbuffered rendezvous: park until a RECV is waiting, then
            // hand the value through and wake exactly one receiver.
            ++ch->waiting_send;
            ch->buffer.push_back(std::move(v));
            ch->cv_recv.notify_one();
            chan_wake_selectors(*ch);
            // Wait for the receiver to drain our slot or the channel to close.
            ch->cv_send.wait(lock, [&]() {
                return ch->buffer.empty() || ch->closed.load();
            });
            --ch->waiting_send;
            if (ch->closed.load() && !ch->buffer.empty()) {
                // RECV never came + we got closed mid-flight → drop the
                // value and report.
                ch->buffer.pop_back();
                throw std::runtime_error("CHAN.SEND: channel closed before delivery");
            }
            return Value::make_none();
        }

        // Bounded buffer: wait until there's room or we're closed.
        ++ch->waiting_send;
        ch->cv_send.wait(lock, [&]() {
            return ch->buffer.size() < (size_t)ch->capacity || ch->closed.load();
        });
        --ch->waiting_send;
        if (ch->closed.load()) {
            throw std::runtime_error("CHAN.SEND: channel is closed");
        }
        ch->buffer.push_back(std::move(v));
        ch->cv_recv.notify_one();
        chan_wake_selectors(*ch);
        return Value::make_none();
    });

    // CHAN.RECV(ch, [timeout_ms]) → value. Blocks while empty, at most
    // timeout_ms when given, then returns the timeout marker. Returns the
    // EOF marker when the channel is closed AND the buffer is drained.
    // A negative timeout_ms raises.
    register_native("CHAN.RECV", 1, 2, [](const std::vector<Value>& args) -> Value {
        int64_t handle = args[0].to_int();
        auto ch = chan_lookup(handle);
        if (!ch) {
            throw std::runtime_error("CHAN.RECV: invalid channel handle " + std::to_string(handle));
        }
        // -1 stands for no timeout given: the receive waits until a value
        // comes or the channel closes.
        int64_t timeout_ms = -1;
        if (args.size() >= 2) {
            timeout_ms = args[1].to_int();
            if (timeout_ms < 0)
                throw std::runtime_error("CHAN.RECV: timeout_ms must be 0 or more, not " +
                                         std::to_string(timeout_ms));
        }
        // An HTTP handler may run on this VM while the receive waits.
        ExecYield wait(g_active_vm ? &g_active_vm->exec_lock : nullptr);
        std::unique_lock<std::mutex> lock(ch->mtx);
        ++ch->waiting_recv;
        auto ready = [&]() {
            return !ch->buffer.empty() || ch->closed.load();
        };
        if (timeout_ms < 0) {
            ch->cv_recv.wait(lock, ready);
        } else if (!ch->cv_recv.wait_for(lock, std::chrono::milliseconds(timeout_ms), ready)) {
            --ch->waiting_recv;
            return chan_make_timeout();
        }
        --ch->waiting_recv;
        if (ch->buffer.empty()) {
            // Drained + closed → EOF.
            return chan_make_eof();
        }
        Value out = std::move(ch->buffer.front());
        ch->buffer.pop_front();
        // For unbuffered rendezvous, the SENDer is parked on cv_send
        // waiting for buffer.empty(); wake them now that we've taken
        // their slot. Buffered case wakes a sender slot too.
        if (ch->capacity == 0) ch->cv_send.notify_one();
        else                    ch->cv_send.notify_one();
        return out;
    });

    // CHAN.CLOSE(ch) - wake everyone, idempotent.
    register_native("CHAN.CLOSE", 1, 1, [](const std::vector<Value>& args) -> Value {
        int64_t handle = args[0].to_int();
        auto ch = chan_lookup(handle);
        if (!ch) {
            throw std::runtime_error("CHAN.CLOSE: invalid channel handle " + std::to_string(handle));
        }
        chan_close(*ch);
        return Value::make_none();
    });

    // CHAN.IS_EOF(value) → BOOLEAN. Inspects the marker map returned by
    // RECV on a closed+empty channel.
    register_native("CHAN.IS_EOF", 1, 1, [](const std::vector<Value>& args) -> Value {
        return Value::make_bool(chan_value_is_eof(args[0]));
    });

    // CHAN.TRY_RECV(ch) → a waiting value, the EOF marker on a closed and
    // drained channel, or the timeout marker. Never blocks.
    register_native("CHAN.TRY_RECV", 1, 1, [](const std::vector<Value>& args) -> Value {
        int64_t handle = args[0].to_int();
        auto ch = chan_lookup(handle);
        if (!ch) {
            throw std::runtime_error("CHAN.TRY_RECV: invalid channel handle " + std::to_string(handle));
        }
        std::lock_guard<std::mutex> lock(ch->mtx);
        if (ch->buffer.empty()) return ch->closed.load() ? chan_make_eof() : chan_make_timeout();
        Value out = std::move(ch->buffer.front());
        ch->buffer.pop_front();
        ch->cv_send.notify_one();
        return out;
    });

    // CHAN.SELECT(channels, [timeout_ms]) → the index of the first channel
    // with a value waiting or closed, -1 when none is ready in time. A
    // negative or missing timeout waits for as long as it takes.
    register_native("CHAN.SELECT", 1, 2, [](const std::vector<Value>& args) -> Value {
        auto* arr = args[0].as_array();
        if (!arr || arr->elements.empty())
            throw std::runtime_error("CHAN.SELECT: expects a non-empty array of channel handles");
        std::vector<std::shared_ptr<Channel>> chans;
        chans.reserve(arr->elements.size());
        for (auto& e : arr->elements) {
            int64_t handle = e.to_int();
            auto ch = chan_lookup(handle);
            if (!ch) throw std::runtime_error("CHAN.SELECT: invalid channel handle " + std::to_string(handle));
            chans.push_back(ch);
        }
        int64_t timeout_ms = args.size() >= 2 ? args[1].to_int() : -1;
        auto deadline = std::chrono::steady_clock::now() +
                        std::chrono::milliseconds(timeout_ms < 0 ? 0 : timeout_ms);
        // The select registers a waiter on every channel it looks at, under
        // that channel's lock, so a value or a close that comes after the
        // look wakes it; the waiter leaves every channel before the answer.
        auto waiter = std::make_shared<ChanSelectWaiter>();
        struct Leave {
            std::vector<std::shared_ptr<Channel>>& chans;
            std::shared_ptr<ChanSelectWaiter>& waiter;
            ~Leave() {
                for (auto& ch : chans) {
                    std::lock_guard<std::mutex> lock(ch->mtx);
                    auto& list = ch->selectors;
                    list.erase(std::remove(list.begin(), list.end(), waiter), list.end());
                }
            }
        } leave{chans, waiter};
        // An HTTP handler may run on this VM while the select waits.
        ExecYield wait(g_active_vm ? &g_active_vm->exec_lock : nullptr);
        for (;;) {
            { std::lock_guard<std::mutex> lock(waiter->mtx);
              waiter->fired = false; }
            for (size_t i = 0; i < chans.size(); i++) {
                std::lock_guard<std::mutex> lock(chans[i]->mtx);
                if (!chans[i]->buffer.empty() || chans[i]->closed.load())
                    return Value::make_i64((int64_t)i);
                auto& list = chans[i]->selectors;
                if (std::find(list.begin(), list.end(), waiter) == list.end())
                    list.push_back(waiter);
            }
            if (timeout_ms >= 0 && std::chrono::steady_clock::now() >= deadline)
                return Value::make_i64(-1);
            std::unique_lock<std::mutex> lock(waiter->mtx);
            if (timeout_ms < 0) waiter->cv.wait(lock, [&] { return waiter->fired; });
            else waiter->cv.wait_until(lock, deadline, [&] { return waiter->fired; });
        }
    });

    // CHAN.IS_TIMEOUT(value) → BOOLEAN for the marker a timed RECV,
    // TRY_RECV answer when no value came.
    register_native("CHAN.IS_TIMEOUT", 1, 1, [](const std::vector<Value>& args) -> Value {
        return Value::make_bool(chan_value_is_timeout(args[0]));
    });

    // CHAN.IS_CLOSED(ch) → BOOLEAN. Raises for a handle that was never opened.
    register_native("CHAN.IS_CLOSED", 1, 1, [](const std::vector<Value>& args) -> Value {
        int64_t handle = args[0].to_int();
        auto ch = chan_lookup(handle);
        if (!ch) throw std::runtime_error("CHAN.IS_CLOSED: invalid channel handle " + std::to_string(handle));
        return Value::make_bool(ch->closed.load());
    });

    // CHAN.LEN(ch) → INTEGER. Current buffer depth (0 for unbuffered).
    register_native("CHAN.LEN", 1, 1, [](const std::vector<Value>& args) -> Value {
        int64_t handle = args[0].to_int();
        auto ch = chan_lookup(handle);
        if (!ch) throw std::runtime_error("CHAN.LEN: invalid channel handle " + std::to_string(handle));
        std::lock_guard<std::mutex> lock(ch->mtx);
        return Value::make_i64((int64_t)ch->buffer.size());
    });

    // CHAN.CAP(ch) → INTEGER. Capacity for diagnostics.
    register_native("CHAN.CAP", 1, 1, [](const std::vector<Value>& args) -> Value {
        int64_t handle = args[0].to_int();
        auto ch = chan_lookup(handle);
        if (!ch) throw std::runtime_error("CHAN.CAP: invalid channel handle " + std::to_string(handle));
        return Value::make_i64(ch->capacity);
    });

    // CHAN.DROPPED(ch) → INTEGER. Values a latest or ring channel let go.
    register_native("CHAN.DROPPED", 1, 1, [](const std::vector<Value>& args) -> Value {
        int64_t handle = args[0].to_int();
        auto ch = chan_lookup(handle);
        if (!ch) throw std::runtime_error("CHAN.DROPPED: invalid channel handle " + std::to_string(handle));
        std::lock_guard<std::mutex> lock(ch->mtx);
        return Value::make_i64((int64_t)ch->dropped);
    });

    // ── FILE streaming handles ────────────────────────────────
    //
    // Line-by-line reader plus tail-follow mode. Mirror of the channel
    // registry - process-global, indexed by an i64 handle so producer
    // and consumer ASYNC FUNCs (separate VMs) hit the same FileHandle.

    // FILE.OPEN_LINES(path$) → handle. Reads UTF-8 text, line by line.
    // Throws if the file cannot be opened or the path is a directory.
    register_native("FILE.OPEN_LINES", 1, 1, [](const std::vector<Value>& args) -> Value {
        std::string path = args[0].as_string()->data;
        auto fh = std::make_shared<FileHandle>();
        fh->path = path;
        fh->tail_mode = false;
        if (jdb_path::is_dir(path))
            throw std::runtime_error("Cannot open file: " + path + " is a directory");
        fh->stream.open(path, std::ios::in | std::ios::binary);
        if (!fh->stream.is_open()) {
            throw std::runtime_error("FILE.OPEN_LINES: cannot open '" + path + "'");
        }
        return Value::make_i64(file_register(fh));
    });

    // FILE.OPEN_TAIL(path$) → handle. Same as OPEN_LINES but READLINE$
    // blocks polling for newly-appended data instead of returning EOF.
    register_native("FILE.OPEN_TAIL", 1, 1, [](const std::vector<Value>& args) -> Value {
        std::string path = args[0].as_string()->data;
        auto fh = std::make_shared<FileHandle>();
        fh->path = path;
        fh->tail_mode = true;
        if (jdb_path::is_dir(path))
            throw std::runtime_error("Cannot open file: " + path + " is a directory");
        fh->stream.open(path, std::ios::in | std::ios::binary);
        if (!fh->stream.is_open()) {
            throw std::runtime_error("FILE.OPEN_TAIL: cannot open '" + path + "'");
        }
        return Value::make_i64(file_register(fh));
    });

    // FILE.READLINE$(handle) → STRING. Trailing \n / \r\n stripped.
    // Tail-mode: blocks until data arrives or the handle is closed.
    register_native("FILE.READLINE$", 1, 1, [](const std::vector<Value>& args) -> Value {
        int64_t handle = args[0].to_int();
        auto fh = file_lookup(handle);
        if (!fh) {
            throw std::runtime_error("FILE.READLINE$: invalid file handle " + std::to_string(handle));
        }
        return Value::make_string(file_readline(*fh));
    });

    // FILE.AT_EOF(handle) → BOOLEAN.
    register_native("FILE.AT_EOF", 1, 1, [](const std::vector<Value>& args) -> Value {
        int64_t handle = args[0].to_int();
        auto fh = file_lookup(handle);
        if (!fh) return Value::make_bool(true);
        return Value::make_bool(file_at_eof(*fh));
    });

    // FILE.CLOSE(handle) - idempotent. Wakes any tail reader parked in
    // its poll loop within ~poll_ms (default 50ms).
    register_native("FILE.CLOSE", 1, 1, [](const std::vector<Value>& args) -> Value {
        int64_t handle = args[0].to_int();
        file_unregister(handle);
        return Value::make_none();
    });

    // ── FILE → CHAN sugar ─────────────────────────────────────
    //
    // FILE.STREAM_LINES(path$, ch [, capacity]) and FILE.STREAM_TAIL(...)
    // wrap the OPEN_LINES / OPEN_TAIL + read-loop pattern as a single
    // call: spawn a producer thread, push each line into the given
    // channel, close the channel when the file is exhausted (or when
    // the consumer closes it from outside, which cancels the read).
    //
    // The user supplies the channel so they own its lifetime. Pass an
    // already-open channel - its policy decides whether a full channel makes
    // the producer wait ("block") or lets the oldest line go.
    //
    // A path that is a directory or cannot be opened throws on the calling
    // thread, as FILE.OPEN_LINES does: no producer starts and the channel
    // stays as it was.
    auto file_pump_lines = [](const char* who, int64_t ch_handle, std::string path, bool tail) {
        if (jdb_path::is_dir(path))
            throw std::runtime_error("Cannot open file: " + path + " is a directory");
        auto fh = std::make_shared<FileHandle>();
        fh->path = path;
        fh->tail_mode = tail;
        fh->stream.open(path, std::ios::in | std::ios::binary);
        if (!fh->stream.is_open())
            throw std::runtime_error(std::string(who) + ": cannot open '" + path + "'");
        auto ch = chan_lookup(ch_handle);
        if (!ch) return; // gone already
        // Closing the channel closes the file before CHAN.CLOSE returns, so
        // the program can delete or rewrite it right after. The hook joins
        // any close action the channel already has.
        {
            std::lock_guard<std::mutex> lock(ch->mtx);
            if (ch->closed.load()) return;
            auto before = std::move(ch->on_close);
            ch->on_close = [before, fh]() {
                if (before) before();
                file_close(*fh);
            };
        }
        int64_t f_handle = file_register(fh);
        std::thread([ch, fh, f_handle]() {
            // We can't use file_readline() here because its poll loop
            // only watches fh->closed; consumer closes via the *channel*
            // (ch->closed) and would otherwise wait the full poll cycle
            // before noticing. Inline the poll so we can watch BOTH
            // flags every tick.
            const auto poll = std::chrono::milliseconds(50);
            try {
                while (!ch->closed.load() && !fh->closed.load()) {
                    std::string line;
                    bool got = false;
                    {
                        std::lock_guard<std::mutex> lock(fh->mtx);
                        if (!fh->stream.is_open()) break;
                        if (std::getline(fh->stream, line)) {
                            got = true;
                        } else {
                            if (!fh->tail_mode) break;     // EOF in finite mode
                            fh->stream.clear();             // re-arm in tail mode
                        }
                    }
                    if (!got) {
                        std::this_thread::sleep_for(poll);
                        continue;
                    }
                    if (!line.empty() && line.back() == '\r') line.pop_back();

                    std::unique_lock<std::mutex> lock(ch->mtx);
                    if (ch->policy != ChanPolicy::Block) {
                        if (ch->closed.load()) break;
                        while (ch->buffer.size() >= (size_t)ch->capacity) {
                            ch->buffer.pop_front();
                            ++ch->dropped;
                        }
                        ch->buffer.push_back(Value::make_string(line));
                        ch->cv_recv.notify_one();
                        chan_wake_selectors(*ch);
                        continue;
                    }
                    ch->cv_send.wait(lock, [&]() {
                        return (ch->capacity == 0) ||
                               (ch->buffer.size() < (size_t)ch->capacity) ||
                                ch->closed.load();
                    });
                    if (ch->closed.load()) break;
                    ch->buffer.push_back(Value::make_string(line));
                    ch->cv_recv.notify_one();
                    chan_wake_selectors(*ch);
                    if (ch->capacity == 0) {
                        ch->cv_send.wait(lock, [&]() {
                            return ch->buffer.empty() || ch->closed.load();
                        });
                        if (ch->closed.load()) break;
                    }
                }
            } catch (...) {
                // swallow - close below
            }
            file_unregister(f_handle);
            chan_close(*ch);
        }).detach();
    };

    register_native("FILE.STREAM_LINES", 2, 3,
        [file_pump_lines](const std::vector<Value>& args) -> Value {
            std::string path = args[0].as_string()->data;
            int64_t ch_handle = args[1].to_int();
            // capacity arg is informational here - the channel was opened
            // by the caller with whatever capacity they chose.
            (void)args; // silence unused-warning
            file_pump_lines("FILE.STREAM_LINES", ch_handle, path, /*tail=*/false);
            return Value::make_i64(ch_handle);
        });

    register_native("FILE.STREAM_TAIL", 2, 3,
        [file_pump_lines](const std::vector<Value>& args) -> Value {
            std::string path = args[0].as_string()->data;
            int64_t ch_handle = args[1].to_int();
            (void)args;
            file_pump_lines("FILE.STREAM_TAIL", ch_handle, path, /*tail=*/true);
            return Value::make_i64(ch_handle);
        });
}
