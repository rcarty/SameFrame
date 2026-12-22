#include "validation/access_tracker.h"

#include <cstdio>

namespace sf = sameframe;

namespace {

using sf::Access;
using Events = std::vector<sf::BufferEvent>;

uint64_t nextScope = 1;

sf::BufferEvent use(Access access, uint64_t begin = 0, uint64_t end = 100, uint64_t scope = 0) {
    sf::BufferEvent event;
    event.buffer.generation = 1;
    event.use.access = access;
    event.use.begin = begin;
    event.use.end = end;
    event.use.scope = scope != 0 ? scope : nextScope++;
    return event;
}

sf::BufferEvent barrier(Access before, Access after) {
    sf::BufferEvent event;
    event.buffer.generation = 1;
    event.isBarrier = true;
    event.before = before;
    event.after = after;
    return event;
}

struct Case {
    const char* name;
    Events events;
    const char* expected;  // how the error starts, or null
};

}

int main() {
    constexpr uint64_t kPass = 1000000;
    const Case cases[] = {
        {"reads", {use(Access::ComputeRead), use(Access::CopyRead)}, nullptr},
        {"write then read", {use(Access::ComputeWrite), use(Access::ComputeRead)}, "missing"},
        {"write then write", {use(Access::ComputeWrite), use(Access::ComputeWrite)}, "missing"},
        {"read then write", {use(Access::ComputeRead), use(Access::ComputeWrite)}, "missing"},
        {"right barrier",
         {use(Access::ComputeWrite), barrier(Access::ComputeWrite, Access::ComputeRead),
          use(Access::ComputeRead), use(Access::ComputeRead)},
         nullptr},
        {"wrong before",
         {use(Access::ComputeWrite), barrier(Access::CopyWrite, Access::ComputeRead),
          use(Access::ComputeRead)},
         "wrong"},
        {"wrong after",
         {use(Access::ComputeWrite), barrier(Access::ComputeWrite, Access::CopyRead),
          use(Access::ComputeRead)},
         "wrong"},
        {"one barrier for two writes",
         {use(Access::ComputeWrite), barrier(Access::ComputeWrite, Access::ComputeWrite),
          use(Access::ComputeWrite), use(Access::ComputeWrite)},
         "missing"},
        {"two barriers in a row",
         {use(Access::CopyWrite), barrier(Access::CopyWrite, Access::ComputeRead),
          barrier(Access::ComputeRead, Access::VertexRead), use(Access::VertexRead)},
         nullptr},
        {"discard",
         {use(Access::ComputeWrite), barrier(Access::None, Access::CopyWrite),
          use(Access::CopyWrite)},
         nullptr},
        {"separate ranges",
         {use(Access::CopyWrite, 0, 50), use(Access::CopyWrite, 50, 100)},
         nullptr},
        {"overlapping ranges",
         {use(Access::CopyWrite, 0, 51), use(Access::CopyWrite, 50, 100)},
         "missing"},
        {"earlier write behind a later read",
         {use(Access::CopyWrite), barrier(Access::CopyWrite, Access::ComputeRead),
          use(Access::ComputeRead, 0, 50), use(Access::VertexRead, 50, 100)},
         "wrong"},
        {"one render pass",
         {use(Access::GraphicsWrite, 0, 100, kPass), use(Access::GraphicsWrite, 0, 100, kPass)},
         nullptr},
    };

    int failures = 0;
    for (const Case& test : cases) {
        sf::AccessTracker tracker;
        std::vector<std::string> errors;
        // one list per event, as they can be split anywhere
        for (const sf::BufferEvent& event : test.events) tracker.apply({event}, &errors);
        const bool ok = test.expected ? errors.size() == 1 && errors[0].rfind(test.expected, 0) == 0
                                      : errors.empty();
        if (ok) continue;
        ++failures;
        std::printf("FAILED: %s, %s\n", test.name, errors.empty() ? "no error" : errors[0].c_str());
    }

    sf::AccessTracker tracker;
    std::vector<std::string> errors;
    tracker.apply({use(Access::ComputeWrite)}, &errors);
    tracker.reset();
    tracker.apply({use(Access::ComputeRead)}, &errors);
    if (!errors.empty()) {
        ++failures;
        std::printf("FAILED: reset\n");
    }
    std::printf("%d failures\n", failures);
    return failures == 0 ? 0 : 1;
}
