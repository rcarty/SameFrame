#include "error_log.h"

#include <atomic>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr int kThreads = 8;
constexpr int kRounds = 1000;

// long enough that copying one takes a while, and each has its own length
std::string message(int thread) {
    return std::string(static_cast<size_t>(4000 + (thread * 500)), static_cast<char>('a' + thread));
}

bool isWhole(const std::string& text) {
    for (int thread = 0; thread < kThreads; ++thread) {
        if (text == message(thread)) return true;
    }
    return false;
}

}

int main() {
    int mangled = 0;
    for (int round = 0; round < kRounds; ++round) {
        ErrorLog log;
        std::atomic<int> waiting{kThreads};
        std::vector<std::thread> threads;
        threads.reserve(kThreads);
        for (int thread = 0; thread < kThreads; ++thread) {
            threads.emplace_back([&log, &waiting, thread] {
                const std::string text = message(thread);
                --waiting;
                while (waiting > 0) std::this_thread::yield();
                log.add(text.c_str());
            });
        }
        for (std::thread& thread : threads) thread.join();
        if (!log.any() || !isWhole(log.last())) ++mangled;
    }
    if (mangled == 0) return 0;
    std::fprintf(stderr, "FAILED: %d of %d errors were mangled\n", mangled, kRounds);
    return 1;
}
