// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>

namespace nexus::directupload {
// One USB write may run while the network thread fills its other buffer.
template<class Write>
class UploadWriter {
public:
    explicit UploadWriter(Write write) : write(write) {}

    bool Submit(std::uint64_t offset, const void* data, std::size_t size) {
        std::unique_lock lock(mutex);
        changed.wait(lock, [&]{ return !busy; });
        if (stopped) return false;
        block = {offset, data, size};
        busy = true;
        changed.notify_one();
        return true;
    }

    void Run() {
        std::unique_lock lock(mutex);
        for (;;) {
            changed.wait(lock, [&]{ return busy || stopped; });
            if (stopped) return;
            const auto current = block;
            lock.unlock();
            const bool ok = write(current.offset, current.data, current.size);
            lock.lock();
            busy = false;
            if (!ok) { failed = true; stopped = true; }
            changed.notify_all();
            if (!ok) return;
        }
    }

    bool Finish() {
        std::unique_lock lock(mutex);
        changed.wait(lock, [&]{ return !busy; });
        stopped = true;
        changed.notify_all();
        return !failed;
    }

private:
    Write write;
    struct Block { std::uint64_t offset; const void* data; std::size_t size; } block{};
    std::mutex mutex;
    std::condition_variable changed;
    bool busy{}, stopped{}, failed{};
};
}
