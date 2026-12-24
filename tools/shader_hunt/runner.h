#pragma once

#include <SDL3/SDL_process.h>

#include <cstdint>
#include <string>
#include <vector>

#include "sameframe/rhi.h"

namespace hunt {

enum class Verdict : uint8_t { Right, Wrong, Failed, Crashed, Hung };

// how one shader went on one graphics API
struct Outcome {
    sameframe::Backend backend = sameframe::Backend::Vulkan;
    Verdict verdict = Verdict::Right;
    std::string stage;    // where it failed, crashed or hung
    std::string message;  // for Failed
    // for Wrong
    uint32_t wrongWords = 0;
    uint32_t thread = 0;  // the first wrong answer
    uint32_t slot = 0;
    std::string got;
    std::string expected;
};

struct DeviceInfo {
    sameframe::Backend backend = sameframe::Backend::Vulkan;
    std::string adapter;
    std::string driver;
};

// runs shaders in another process, and starts a new one if that crashes or gets stuck
class Runner {
public:
    explicit Runner(std::vector<std::string> command) : command_(std::move(command)) {}
    ~Runner() { stop(); }
    Runner(const Runner&) = delete;
    Runner& operator=(const Runner&) = delete;

    // order is run or save, and limit is how long one stage can take
    void start(const char* order, const std::string& folder,
               const std::vector<sameframe::Backend>& backends, uint32_t limitSeconds);
    // true once it's finished, and never waits
    bool poll();
    bool busy() const { return busy_; }
    // it can't even start
    bool broken() const { return failedStarts_ >= kMaxFailedStarts; }
    void stop();

    const std::vector<Outcome>& outcomes() const { return outcomes_; }
    // empty until it has started
    const std::vector<DeviceInfo>& devices() const { return devices_; }
    // asked for, but this machine doesn't have them
    const std::vector<sameframe::Backend>& skipped() const { return skipped_; }
    const std::string& slangVersion() const { return slangVersion_; }

private:
    static constexpr uint32_t kMaxFailedStarts = 3;

    void launch();
    void send();
    void read();
    void handle(const std::string& line);
    void ended(Verdict verdict);

    std::vector<std::string> command_;
    SDL_Process* process_ = nullptr;
    std::string unread_;
    std::string order_;
    std::string folder_;
    std::vector<sameframe::Backend> left_;
    std::vector<Outcome> outcomes_;
    std::vector<DeviceInfo> devices_;
    std::vector<sameframe::Backend> skipped_;
    std::string slangVersion_;
    Outcome current_;
    bool haveCurrent_ = false;
    bool ready_ = false;
    bool busy_ = false;
    bool restart_ = false;
    uint32_t failedStarts_ = 0;
    uint64_t limit_ = 0;
    uint64_t heard_ = 0;  // when it last said something
};

}
