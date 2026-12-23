#include "validation/access_tracker.h"

#include <algorithm>

namespace sameframe {

namespace {

constexpr Access kWrites = Access::CopyWrite | Access::ComputeWrite | Access::GraphicsWrite;

struct AccessName {
    Access bit;
    const char* name;
};

constexpr AccessName kNames[] = {
    {Access::CopyRead, "CopyRead"},           {Access::CopyWrite, "CopyWrite"},
    {Access::IndirectRead, "IndirectRead"},   {Access::VertexRead, "VertexRead"},
    {Access::IndexRead, "IndexRead"},         {Access::ComputeRead, "ComputeRead"},
    {Access::ComputeWrite, "ComputeWrite"},   {Access::GraphicsRead, "GraphicsRead"},
    {Access::GraphicsWrite, "GraphicsWrite"}, {Access::AccelInput, "AccelInput"},
};

std::string describe(Access access) {
    std::string text;
    for (const AccessName& item : kNames) {
        if (!hasAny(access, item.bit)) continue;
        if (!text.empty()) text += " | ";
        text += item.name;
    }
    return text;
}

std::string describe(const BufferUse& use) {
    std::string text = use.call;
    if (!use.pipeline.empty()) text += " with \"" + use.pipeline + "\"";
    return text + " (" + describe(use.access) + ")";
}

bool covers(Access all, Access some) {
    return (static_cast<uint32_t>(some) & ~static_cast<uint32_t>(all)) == 0;
}

bool needsBarrier(const BufferUse& first, const BufferUse& second) {
    return hasAny(first.access | second.access, kWrites) && first.scope != second.scope &&
           first.begin < second.end && second.begin < first.end;
}

// the new use has to be waited for anyway, so the old one no longer matters
bool replaces(const BufferUse& next, const BufferUse& old) {
    return next.begin <= old.begin && next.end >= old.end &&
           (hasAny(next.access, kWrites) || next.access == old.access);
}

}

void AccessTracker::apply(const std::vector<BufferEvent>& events,
                          std::vector<std::string>* errors) {
    for (const BufferEvent& event : events) {
        Buffer& buffer = buffers_[event.buffer.index];
        if (buffer.generation != event.buffer.generation) {
            buffer.generation = event.buffer.generation;
            buffer.uses.clear();
        }
        if (event.isBarrier) {
            applyBarrier(event, buffer);
        } else {
            applyUse(event, buffer, errors);
        }
    }
}

void AccessTracker::applyBarrier(const BufferEvent& event, Buffer& buffer) {
    for (PastUse& past : buffer.uses) {
        past.hadBarrier = true;
        // None waits for everything, and a barrier can carry on from an earlier one
        if (covers(event.before, past.use.access) || event.before == Access::None ||
            hasAny(past.visibleTo, event.before)) {
            past.visibleTo = past.visibleTo | event.after;
        }
    }
}

void AccessTracker::applyUse(const BufferEvent& event, Buffer& buffer,
                             std::vector<std::string>* errors) {
    const BufferUse& next = event.use;
    for (const PastUse& past : buffer.uses) {
        if (!needsBarrier(past.use, next) || covers(past.visibleTo, next.access)) continue;
        const std::string error = std::string(past.hadBarrier ? "wrong" : "missing") +
                                  " barrier on buffer \"" + event.name + "\" between " +
                                  describe(past.use) + " and " + describe(next);
        if (reported_.insert(error).second) errors->push_back(error);
    }
    buffer.uses.erase(std::remove_if(buffer.uses.begin(), buffer.uses.end(),
                                     [&](const PastUse& past) { return replaces(next, past.use); }),
                      buffer.uses.end());
    buffer.uses.push_back({next, false, Access::None});
}

}
