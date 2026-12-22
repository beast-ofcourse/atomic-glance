#pragma once

#include <mutex>

namespace ag::mupdf {

// MuPDF requires a shared lock table for every context in a process. The
// singleton lives for the duration of the program, which keeps it valid for
// contexts created and destroyed on worker threads.
struct LockTable {
    static constexpr int kLockCount = 4;
    std::mutex mutexes[kLockCount];

    static LockTable& instance() {
        static LockTable table;
        return table;
    }

    static void lock_cb(void* user, int number) {
        if (user == nullptr || number < 0 || number >= kLockCount) return;
        static_cast<LockTable*>(user)->mutexes[number].lock();
    }

    static void unlock_cb(void* user, int number) {
        if (user == nullptr || number < 0 || number >= kLockCount) return;
        static_cast<LockTable*>(user)->mutexes[number].unlock();
    }
};

}  // namespace ag::mupdf
