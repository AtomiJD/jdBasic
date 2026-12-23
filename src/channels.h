#pragma once
#include "value.h"
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

// jdBasic Channel - bounded MP/MC queue.
//
// Producer and consumer typically live in different ASYNC FUNCs (each ASYNC
// FUNC spawns a fresh std::thread + fresh VM in vm.cpp:1811). Channels live
// in a process-global registry keyed by an i64 handle. The handle survives
// the per-VM globals copy (it's just an integer), so workers can look up
// the same Channel by id regardless of which VM they belong to.
//
// SEND blocks the calling thread when the buffer is full; RECV blocks when
// empty. CLOSE wakes everyone - pending RECVs drain the remaining buffer
// and then start returning the EOF marker (a small `MAP { __chan_eof: TRUE }`
// - chosen so we don't need a new ValueType, see CHAN.IS_EOF).

enum class ChanPolicy : uint8_t { Block, Latest, Ring };

// One CHAN.SELECT that waits: it is registered on each of its channels, and
// a value put into one of them or a close sets `fired` and wakes it.
struct ChanSelectWaiter {
    std::mutex              mtx;
    std::condition_variable cv;
    bool                    fired = false;
};

struct Channel {
    std::mutex                mtx;
    std::condition_variable   cv_recv;     // wakes RECVers when buffer fills
    std::condition_variable   cv_send;     // wakes SENDers when slot frees
    std::deque<Value>         buffer;
    int64_t                   capacity = 0;  // 0 → unbuffered rendezvous
    // Block waits for room; Latest and Ring never block and drop the oldest
    // value instead (Latest keeps one value, Ring keeps `capacity`).
    ChanPolicy                policy = ChanPolicy::Block;
    uint64_t                  dropped = 0;   // values a full Latest/Ring channel let go
    // Set by the Node Bus: SEND hands the value to `forward` instead of the
    // buffer (a topic publisher), and CLOSE calls `on_close` once. on_close
    // runs with g_channels_mutex possibly held, so it must not touch the
    // channel registry.
    std::function<void(const Value&)> forward;
    std::function<void()>             on_close;
    std::atomic<bool>         closed{false};
    // Counts of threads currently parked in SEND/RECV. Lets CLOSE wake
    // everyone deterministically and lets the destructor refuse to drop a
    // Channel that still has live waiters (we keep it alive via shared_ptr,
    // but the assertion is useful in debug builds).
    int                       waiting_send = 0;
    int                       waiting_recv = 0;
    // The CHAN.SELECTs waiting on this channel, guarded by mtx.
    std::vector<std::shared_ptr<ChanSelectWaiter>> selectors;
};

// Registry - i64 handle → Channel. Process-global so cross-VM lookup works.
extern std::mutex                                       g_channels_mutex;
extern std::map<int64_t, std::shared_ptr<Channel>>      g_channels;
extern std::atomic<int64_t>                             g_channels_next_id;

// Construct an EOF marker map: { __chan_eof: TRUE }. CHAN.IS_EOF inspects
// the marker key; arbitrary user maps don't accidentally match.
Value chan_make_eof();
bool  chan_value_is_eof(const Value& v);

// The marker CHAN.RECV with a timeout and CHAN.TRY_RECV answer when no value
// arrived in time: { __chan_timeout__: TRUE }, tested by CHAN.IS_TIMEOUT.
Value chan_make_timeout();
bool  chan_value_is_timeout(const Value& v);

// Helpers used by the natives (and by the destructor / cleanup paths).
std::shared_ptr<Channel> chan_lookup(int64_t handle);
int64_t                  chan_register(std::shared_ptr<Channel> c);
void                     chan_unregister(int64_t handle);

// Close + wake every waiter. Idempotent.
void chan_close(Channel& ch);

// Wakes every CHAN.SELECT waiting on the channel. The caller holds ch.mtx
// and calls it after a value went into the buffer.
void chan_wake_selectors(Channel& ch);

// VM teardown: close every still-registered channel so threads that are
// parked on SEND/RECV come unstuck. Called from VM::~VM (best effort -
// other VMs may still hold references via the registry).
void chan_shutdown_all();
