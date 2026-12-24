#include "runner.h"

#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <utility>

#include "backend.h"
#include "worker.h"

namespace sf = sameframe;

namespace hunt {

namespace {

constexpr uint64_t kStartLimit = 120000;  // drivers can be slow the first time
constexpr uint32_t kKillWait = 5000;

std::vector<std::string> split(const std::string& line) {
    std::vector<std::string> parts(1);
    for (const char c : line) {
        if (c == '\t') {
            parts.emplace_back();
        } else if (c != '\r') {
            parts.back() += c;
        }
    }
    return parts;
}

uint32_t toNumber(const std::string& text) {
    return static_cast<uint32_t>(std::strtoul(text.c_str(), nullptr, 10));
}

}

void Runner::launch() {
    std::vector<const char*> args;
    args.reserve(command_.size() + 1);
    for (const std::string& arg : command_) args.push_back(arg.c_str());
    args.push_back(nullptr);
    const SDL_PropertiesID properties = SDL_CreateProperties();
    SDL_SetPointerProperty(properties, SDL_PROP_PROCESS_CREATE_ARGS_POINTER,
                           reinterpret_cast<void*>(args.data()));
    SDL_SetNumberProperty(properties, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(properties, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    process_ = SDL_CreateProcessWithProperties(properties);
    SDL_DestroyProperties(properties);
    if (!process_) std::fprintf(stderr, "can't start a worker: %s\n", SDL_GetError());
    devices_.clear();
    unread_.clear();
    ready_ = false;
    heard_ = SDL_GetTicks();
}

void Runner::stop() {
    if (!process_) return;
    SDL_KillProcess(process_, true);
    // a stuck driver can hold on to it for a while, so don't wait for ever
    for (uint32_t waited = 0; waited < kKillWait; waited += 10) {
        if (SDL_WaitProcess(process_, false, nullptr)) break;
        SDL_Delay(10);
    }
    SDL_DestroyProcess(process_);
    process_ = nullptr;
}

void Runner::start(const char* order, const std::string& folder,
                   const std::vector<sf::Backend>& backends, uint32_t limitSeconds) {
    order_ = order;
    folder_ = folder;
    left_ = backends;
    limit_ = uint64_t{limitSeconds} * 1000;
    outcomes_.clear();
    haveCurrent_ = false;
    busy_ = true;
    // a lost device doesn't come back, and Vulkan's checks only report a bad shader once
    if (std::exchange(restart_, false)) stop();
    if (!process_) {
        launch();
    } else if (ready_) {
        send();
    }
}

void Runner::send() {
    const std::string line = order_ + " " + joinBackends(left_) + " " + folder_ + "\n";
    SDL_IOStream* input = SDL_GetProcessInput(process_);
    SDL_WriteIO(input, line.data(), line.size());
    SDL_FlushIO(input);
    heard_ = SDL_GetTicks();
}

void Runner::handle(const std::string& line) {
    if (line.rfind("@ ", 0) != 0) return;
    const std::vector<std::string> parts = split(line.substr(2));
    const std::string& kind = parts[0];
    heard_ = SDL_GetTicks();
    if (kind == "ready") {
        ready_ = true;
        if (parts.size() > 1) slangVersion_ = parts[1];
        // leave out what this machine doesn't have
        const auto missing =
            std::stable_partition(left_.begin(), left_.end(), [this](sf::Backend backend) {
                return std::any_of(
                    devices_.begin(), devices_.end(),
                    [backend](const DeviceInfo& device) { return device.backend == backend; });
            });
        for (auto backend = missing; backend != left_.end(); ++backend) {
            if (std::find(skipped_.begin(), skipped_.end(), *backend) == skipped_.end()) {
                skipped_.push_back(*backend);
            }
        }
        left_.erase(missing, left_.end());
        if (left_.empty()) {
            busy_ = false;
        } else if (busy_) {
            send();
        }
        return;
    }
    if (kind == "unreadable") failedStarts_ = kMaxFailedStarts;
    if (kind == "done") failedStarts_ = 0;
    if (kind == "done" || kind == "unreadable") {
        haveCurrent_ = false;
        left_.clear();
        busy_ = false;
        return;
    }
    Outcome item;
    if (parts.size() < 2 || !parseBackend(parts[1].c_str(), &item.backend)) return;
    if (kind == "device" && parts.size() == 4) {
        devices_.push_back({item.backend, parts[2], parts[3]});
        return;
    }
    if (kind == "at" && parts.size() == 3) {
        item.stage = parts[2];
        current_ = item;
        haveCurrent_ = true;
        return;
    }
    if (kind == "failed" && parts.size() == 4) {
        item.verdict = Verdict::Failed;
        item.stage = parts[2];
        item.message = parts[3];
        restart_ = restart_ || item.stage != "compile";
    } else if (kind == "wrong" && parts.size() == 7) {
        item.verdict = Verdict::Wrong;
        item.wrongWords = toNumber(parts[2]);
        item.thread = toNumber(parts[3]);
        item.slot = toNumber(parts[4]);
        item.got = parts[5];
        item.expected = parts[6];
    } else if (kind != "right") {
        return;
    }
    outcomes_.push_back(item);
    haveCurrent_ = false;
    left_.erase(std::remove(left_.begin(), left_.end(), item.backend), left_.end());
}

void Runner::read() {
    char buffer[4096];
    SDL_IOStream* output = SDL_GetProcessOutput(process_);
    for (size_t size = SDL_ReadIO(output, buffer, sizeof(buffer)); size > 0;
         size = SDL_ReadIO(output, buffer, sizeof(buffer))) {
        unread_.append(buffer, size);
    }
    for (size_t end = unread_.find('\n'); end != std::string::npos; end = unread_.find('\n')) {
        const std::string line = unread_.substr(0, end);
        unread_.erase(0, end + 1);
        handle(line);
    }
}

// the process is gone, or about to be
void Runner::ended(Verdict verdict) {
    stop();
    if (!haveCurrent_) {
        ++failedStarts_;
        if (broken()) {
            busy_ = false;
            return;
        }
    } else {
        failedStarts_ = 0;
        current_.verdict = verdict;
        outcomes_.push_back(current_);
        left_.erase(std::remove(left_.begin(), left_.end(), current_.backend), left_.end());
        haveCurrent_ = false;
    }
    if (left_.empty()) {
        busy_ = false;
    } else {
        launch();
    }
}

bool Runner::poll() {
    if (!busy_) return false;
    if (!process_) {
        ended(Verdict::Crashed);
        return !busy_;
    }
    // asked first, so that nothing it said on the way out is missed
    const bool exited = SDL_WaitProcess(process_, false, nullptr);
    read();
    if (!busy_) return true;
    if (exited) {
        ended(Verdict::Crashed);
    } else if (SDL_GetTicks() - heard_ > (ready_ ? limit_ : kStartLimit)) {
        ended(Verdict::Hung);
    }
    return !busy_;
}

}
