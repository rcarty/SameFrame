#include "hunter.h"

#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <atomic>
#include <cinttypes>
#include <csignal>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <system_error>
#include <utility>

#include "backend.h"
#include "case_files.h"
#include "causes.h"
#include "generate.h"
#include "report.h"
#include "shrink.h"

namespace sf = sameframe;
namespace fs = std::filesystem;

namespace hunt {

namespace {

constexpr uint32_t kMaxKept = 10;     // different shaders with the same problem
constexpr uint32_t kMaxRepeats = 15;  // times to shrink the same problem
constexpr uint32_t kMaxUnsteady = 20;
constexpr uint32_t kHangLimit = 10;  // seconds, once it's known to get stuck
constexpr uint64_t kSaveEvery = 10000;
constexpr const char* kStateName = "state.txt";

std::atomic<bool> stopAsked{false};

void onStop(int /*signal*/) { stopAsked = true; }

struct Problem {
    uint64_t seen = 0;
    uint32_t shrunk = 0;
    uint32_t kept = 0;
};

enum class Phase : uint8_t { Check, Again, Shrink, Final, Save };

struct Task {
    uint64_t seed = 0;
    Phase phase = Phase::Check;
    Shader shader;
    std::string problem;
    std::vector<sf::Backend> failing;
    uint32_t limitSeconds = 0;
    std::unique_ptr<Shrinker> shrinker;
    Finding finding;
};

using TaskPtr = std::unique_ptr<Task>;

struct Slot {
    explicit Slot(const std::vector<std::string>& command) : runner(command) {}
    Runner runner;
    TaskPtr task;
    std::string folder;
};

bool makeFolder(const std::string& path) {
    std::error_code error;
    fs::create_directories(path, error);
    if (error) std::fprintf(stderr, "can't make %s\n", path.c_str());
    return !error;
}

void printSkipped(sf::Backend backend) {
    std::printf("%s was skipped, as there's no device for it\n", backendName(backend));
}

Case caseOf(const Shader& shader) {
    return {printProgram(shader.program), shader.input, shader.expected};
}

class Hunter {
public:
    explicit Hunter(const HuntOptions& options) : options_(options) {}

    int run() {
        if (!makeFolder(options_.folder + "/findings") || !load()) return 2;
        for (uint32_t i = 0; i < options_.workers; ++i) {
            Slot& slot = *slots_.emplace_back(std::make_unique<Slot>(options_.worker));
            slot.folder = options_.folder + "/work/" + std::to_string(i);
            if (!makeFolder(slot.folder)) return 2;
        }
        std::signal(SIGINT, onStop);
        std::signal(SIGTERM, onStop);
        const std::string stopFile = options_.folder + "/stop";
        std::error_code error;
        fs::remove(stopFile, error);
        started_ = SDL_GetTicks();
        saved_ = started_;
        if (options_.count != 0) endSeed_ = nextSeed_ + options_.count;
        bool working = true;
        while (working) {
            const uint64_t now = SDL_GetTicks();
            const bool late =
                options_.minutes != 0 && now - started_ > uint64_t{options_.minutes} * 60000;
            stopping_ = stopping_ || stopAsked || late || fs::exists(stopFile, error);
            working = step();
            if (broken_) break;
            if (now - saved_ > kSaveEvery) save();
            SDL_Delay(1);
        }
        for (const auto& slot : slots_) slot->runner.stop();
        fs::remove_all(options_.folder + "/work", error);
        fs::remove(stopFile, error);
        save();
        if (!problems_.empty()) groupFindings(options_.folder);
        if (broken_) {
            std::fprintf(stderr, "the workers can't start, so nothing more was tested\n");
            return 2;
        }
        return problems_.empty() ? 0 : 1;
    }

private:
    // false once there's nothing left to do
    bool step() {
        bool busy = false;
        for (const auto& slot : slots_) {
            if (slot->runner.poll() || (slot->task && !slot->runner.busy())) finish(*slot);
            broken_ = broken_ || slot->runner.broken();
            if (!slot->task) assign(*slot);
            busy = busy || slot->task;
        }
        return busy;
    }

    void assign(Slot& slot) {
        if (!waiting_.empty()) {
            slot.task = std::move(waiting_.front());
            waiting_.pop_front();
        } else if (!stopping_ && nextSeed_ < endSeed_) {
            slot.task = newTask(nextSeed_++);
        } else {
            return;
        }
        begin(slot);
    }

    TaskPtr newTask(uint64_t seed) const {
        TaskPtr task = std::make_unique<Task>();
        task->seed = seed;
        task->limitSeconds = options_.limitSeconds;
        task->shader = generate(seed);
        return task;
    }

    void begin(Slot& slot) {
        Task& task = *slot.task;
        const bool all = task.phase == Phase::Check || task.phase == Phase::Final;
        const bool saves = task.phase == Phase::Save;
        const std::string folder = saves ? findingFolder(task) : slot.folder;
        if (!saves) broken_ = !writeCase(folder, caseOf(task.shader)) || broken_;
        slot.runner.start(saves ? "save" : "run", folder,
                          all || saves ? options_.backends : task.failing, task.limitSeconds);
    }

    void finish(Slot& slot) {
        if (slot.runner.broken()) return;
        for (const sf::Backend backend : slot.runner.skipped()) {
            if (skipped_.insert(backend).second) printSkipped(backend);
        }
        Task& task = *slot.task;
        const std::vector<Outcome>& outcomes = slot.runner.outcomes();
        const std::string problem = describeProblem(outcomes);
        bool more = false;
        switch (task.phase) {
            case Phase::Check:
                more = checked(slot, problem);
                break;
            case Phase::Again:
                more = ranAgain(slot, problem);
                break;
            case Phase::Shrink:
                task.shrinker->answer(problem == task.problem);
                more = shrinkMore(task);
                break;
            case Phase::Final:
                more = finished(task, outcomes);
                break;
            case Phase::Save:
                break;
        }
        if (more) {
            waiting_.push_front(std::move(slot.task));
        } else {
            slot.task.reset();
        }
    }

    bool checked(const Slot& slot, const std::string& problem) {
        ++tested_;
        if (problem.empty()) return false;
        Task& task = *slot.task;
        Problem& known = problems_[problem];
        ++known.seen;
        if (known.seen == 1) {
            std::printf("seed %" PRIu64 ": %s\n", task.seed, problem.c_str());
            std::fflush(stdout);
        }
        if (stopping_ || known.kept >= kMaxKept || known.shrunk >= kMaxRepeats) return false;
        ++known.shrunk;
        task.problem = problem;
        task.finding.seed = task.seed;
        task.finding.problem = problem;
        task.finding.outcomes = slot.runner.outcomes();
        task.finding.devices = slot.runner.devices();
        task.finding.slangVersion = slot.runner.slangVersion();
        for (const Outcome& outcome : task.finding.outcomes) {
            if (outcome.verdict != Verdict::Right) task.failing.push_back(outcome.backend);
            if (outcome.verdict == Verdict::Hung) {
                task.limitSeconds = std::min(task.limitSeconds, kHangLimit);
            }
        }
        task.phase = Phase::Again;
        return true;
    }

    // a driver that's having a bad day isn't a shader bug
    bool ranAgain(const Slot& slot, const std::string& problem) {
        Task& task = *slot.task;
        if (problem != task.problem) {
            Problem& known = problems_[task.problem];
            --known.seen;
            --known.shrunk;
            if (known.seen == 0) problems_.erase(task.problem);
            task.finding.unsteady = true;
            if (++unsteady_ <= kMaxUnsteady) writeFinding(task, task.shader);
            return false;
        }
        writeFinding(task, task.shader);
        writeText(findingFolder(task) + "/original.slang", printProgram(task.shader.program));
        uint32_t thread = 0;
        for (const Outcome& outcome : slot.runner.outcomes()) {
            if (outcome.verdict == Verdict::Wrong) thread = outcome.thread;
        }
        task.shrinker = std::make_unique<Shrinker>(task.shader, thread);
        task.phase = Phase::Shrink;
        return shrinkMore(task);
    }

    bool shrinkMore(Task& task) {
        if (stopping_) {
            // the next run starts this one again
            writeFinding(task, task.shrinker->best());
            unfinished_.emplace_back(task.seed, task.problem);
            return false;
        }
        if (task.shrinker->next(&task.shader)) return true;
        task.shader = task.shrinker->best();
        task.phase = Phase::Final;
        return true;
    }

    // one last run on every backend, now that it's small
    bool finished(Task& task, const std::vector<Outcome>& outcomes) {
        Problem& known = problems_[task.problem];
        const std::string shape = withoutNumbers(printProgram(task.shader.program));
        if (!shapes_.insert(std::hash<std::string>()(shape)).second) {
            std::error_code error;
            fs::remove_all(findingFolder(task), error);
            return false;
        }
        ++known.kept;
        task.finding.shrunk = true;
        task.finding.outcomes = outcomes;
        writeFinding(task, task.shader);
        std::printf("seed %" PRIu64 ": cut down to %zu lines after %u tries, see %s\n", task.seed,
                    static_cast<size_t>(std::count(shape.begin(), shape.end(), '\n')),
                    task.shrinker->tried(), findingFolder(task).c_str());
        std::fflush(stdout);
        task.phase = Phase::Save;
        return true;
    }

    std::string findingFolder(const Task& task) const {
        return options_.folder + "/findings/" + std::to_string(task.seed) +
               (task.finding.unsteady ? "-once" : "");
    }

    void writeFinding(Task& task, const Shader& shader) {
        const std::string folder = findingFolder(task);
        const Case item = caseOf(shader);
        task.finding.source = item.source;
        if (!makeFolder(folder) || !writeCase(folder, item) ||
            !writeText(folder + "/README.md", findingReadme(task.finding))) {
            broken_ = true;
        }
    }

    // everything that would have to start again
    std::vector<const Task*> shrinking() const {
        std::vector<const Task*> tasks;
        for (const auto& slot : slots_) {
            if (slot->task) tasks.push_back(slot->task.get());
        }
        for (const TaskPtr& task : waiting_) tasks.push_back(task.get());
        const auto isDone = [](const Task* task) {
            return task->phase == Phase::Check || task->phase == Phase::Save;
        };
        tasks.erase(std::remove_if(tasks.begin(), tasks.end(), isDone), tasks.end());
        return tasks;
    }

    // it's about to be counted again
    void restart(uint64_t seed, const std::string& name) {
        Problem& problem = problems_[name];
        if (problem.seen > 0) --problem.seen;
        if (problem.shrunk > 0) --problem.shrunk;
        if (problem.seen == 0) problems_.erase(name);
        if (tested_ > 0) --tested_;
        waiting_.push_back(newTask(seed));
    }

    // the oldest seed that might not have been checked
    uint64_t resumeSeed() const {
        uint64_t seed = nextSeed_;
        for (const auto& slot : slots_) {
            if (slot->task && slot->task->phase == Phase::Check) {
                seed = std::min(seed, slot->task->seed);
            }
        }
        return seed;
    }

    double secondsSoFar() const {
        return secondsBefore_ + static_cast<double>(SDL_GetTicks() - started_) / 1000.0;
    }

    void save() {
        saved_ = SDL_GetTicks();
        std::ostringstream out;
        out << "version " << kGeneratorVersion << "\nseed " << resumeSeed() << "\ntested "
            << tested_ << "\nunsteady " << unsteady_ << "\nseconds " << secondsSoFar() << "\n";
        for (const size_t shape : shapes_) out << "shape " << shape << "\n";
        for (const auto& [name, problem] : problems_) {
            out << "problem " << problem.seen << " " << problem.shrunk << " " << problem.kept << " "
                << name << "\n";
        }
        for (const auto& [seed, name] : unfinished_) {
            out << "unfinished " << seed << " " << name << "\n";
        }
        for (const Task* task : shrinking()) {
            out << "unfinished " << task->seed << " " << task->problem << "\n";
        }
        const std::string path = options_.folder + "/" + kStateName;
        std::error_code error;
        if (writeText(path + ".new", out.str())) fs::rename(path + ".new", path, error);
        const double minutes = std::max(secondsSoFar() / 60.0, 0.001);
        char text[256];
        std::snprintf(text, sizeof(text),
                      "%" PRIu64 " shaders in %.1f minutes, %.0f a minute, %zu problems, %" PRIu64
                      " that only happened once",
                      tested_, minutes, static_cast<double>(tested_) / minutes, problems_.size(),
                      unsteady_);
        std::printf("%s\n", text);
        std::fflush(stdout);
        std::string summary = std::string("# Shader hunt\n\n") + text + ".\n";
        for (const sf::Backend backend : skipped_) {
            summary += std::string("\n") + backendName(backend) + " was skipped.\n";
        }
        if (!problems_.empty()) summary += "\n| Shaders | Kept | Problem |\n| --- | --- | --- |\n";
        for (const auto& [name, problem] : problems_) {
            std::string cell = name;
            std::replace(cell.begin(), cell.end(), '|', '/');
            summary += "| " + std::to_string(problem.seen) + " | " + std::to_string(problem.kept) +
                       " | " + cell + " |\n";
        }
        writeText(options_.folder + "/summary.md", summary);
    }

    bool load() {
        nextSeed_ = options_.firstSeed;
        std::string text;
        if (!readText(options_.folder + "/" + kStateName, &text)) return true;
        std::istringstream lines(text);
        std::vector<std::pair<uint64_t, std::string>> unfinished;
        for (std::string line; std::getline(lines, line);) {
            std::istringstream words(line);
            std::string name;
            words >> name;
            if (name == "version") {
                uint32_t version = 0;
                words >> version;
                if (version != kGeneratorVersion) {
                    std::fprintf(stderr, "an older version made %s, so use another folder\n",
                                 options_.folder.c_str());
                    return false;
                }
            }
            if (name == "seed") words >> nextSeed_;
            if (name == "tested") words >> tested_;
            if (name == "unsteady") words >> unsteady_;
            if (name == "seconds") words >> secondsBefore_;
            if (name == "shape") {
                size_t shape = 0;
                words >> shape;
                shapes_.insert(shape);
            }
            if (name == "unfinished") {
                auto& [seed, key] = unfinished.emplace_back();
                words >> seed >> std::ws;
                std::getline(words, key);
            }
            if (name == "problem") {
                Problem problem;
                std::string key;
                words >> problem.seen >> problem.shrunk >> problem.kept >> std::ws;
                std::getline(words, key);
                problems_[key] = problem;
            }
        }
        for (const auto& [seed, name] : unfinished) restart(seed, name);
        std::printf("carrying on from seed %" PRIu64 "\n", nextSeed_);
        return true;
    }

    const HuntOptions& options_;
    std::vector<std::unique_ptr<Slot>> slots_;
    std::deque<TaskPtr> waiting_;
    std::map<std::string, Problem> problems_;
    std::vector<std::pair<uint64_t, std::string>> unfinished_;
    std::set<sf::Backend> skipped_;
    std::set<size_t> shapes_;  // of the shaders that were kept
    uint64_t nextSeed_ = 0;
    uint64_t endSeed_ = UINT64_MAX;
    uint64_t tested_ = 0;
    uint64_t unsteady_ = 0;
    uint64_t started_ = 0;
    uint64_t saved_ = 0;
    double secondsBefore_ = 0.0;
    bool stopping_ = false;
    bool broken_ = false;
};

}

int huntBugs(const HuntOptions& options) { return Hunter(options).run(); }

int runCase(const HuntOptions& options) {
    Runner runner(options.worker);
    runner.start("run", options.folder, options.backends, options.limitSeconds);
    while (!runner.poll()) SDL_Delay(1);
    for (const sf::Backend backend : runner.skipped()) printSkipped(backend);
    if (runner.broken() || runner.outcomes().empty()) {
        std::fprintf(stderr, "can't run %s\n", options.folder.c_str());
        return 2;
    }
    bool right = true;
    for (const Outcome& outcome : runner.outcomes()) {
        for (const DeviceInfo& device : runner.devices()) {
            if (device.backend != outcome.backend) continue;
            std::printf("%s, driver %s\n    %s\n", device.adapter.c_str(), device.driver.c_str(),
                        describeOutcome(outcome).c_str());
        }
        right = right && outcome.verdict == Verdict::Right;
    }
    return right ? 0 : 1;
}

}
