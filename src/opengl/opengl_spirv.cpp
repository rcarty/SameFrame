#include <spirv_cross_c.h>

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

#include "opengl/opengl_internal.h"

namespace sameframe {

namespace {

constexpr size_t kHeaderWords = 5;

struct Instruction {
    size_t at = kHeaderWords;
    uint32_t count = 0;
    SpvOp op = SpvOpNop;
};

// false at the end, or if the code is cut short
bool next(const std::vector<SpvId>& code, Instruction* it) {
    it->at += it->count;
    if (it->at >= code.size()) return false;
    it->count = code[it->at] >> SpvWordCountShift;
    it->op = static_cast<SpvOp>(code[it->at] & SpvOpCodeMask);
    return it->count > 0 && it->count <= code.size() - it->at;
}

class LoadFinder {
public:
    // returns where the loads are that SPIRV-Cross would repeat inside a loop that changes them
    std::unordered_set<size_t> run(const std::vector<SpvId>& code) {
        for (Instruction it; next(code, &it);) visit(&code[it.at], it);
        std::unordered_set<size_t> found;
        for (const Load& load : loads_) {
            const auto stored = lastStore_.find(load.variable);
            uint32_t changed = stored == lastStore_.end() ? 0 : stored->second;
            if (shared_.count(load.variable) != 0) changed = std::max(changed, lastSync_);
            if (load.isUsedLater && changed > load.loops) found.insert(load.at);
        }
        return found;
    }

private:
    struct Load {
        size_t at;
        SpvId variable;
        uint32_t loops;  // how many had started by then
        bool isUsedLater;
    };

    void visit(const SpvId* words, const Instruction& it) {
        switch (it.op) {
            case SpvOpDecorate:
                if (words[2] == SpvDecorationNonWritable) readOnly_.insert(words[1]);
                return;
            case SpvOpVariable:
                variables_[words[2]] = words[2];
                if (words[3] != SpvStorageClassFunction && readOnly_.count(words[2]) == 0) {
                    shared_.insert(words[2]);
                }
                return;
            case SpvOpFunctionParameter:
                variables_[words[2]] = words[2];
                return;
            case SpvOpLoopMerge:
                ++loops_;
                return;
            default:
                break;
        }
        use(words, it);
        switch (it.op) {
            case SpvOpAccessChain:
            case SpvOpInBoundsAccessChain:
                variables_[words[2]] = variableOf(words[3]);
                break;
            case SpvOpLoad:
                sources_[words[2]].push_back(loads_.size());
                loads_.push_back({it.at, variableOf(words[3]), loops_, false});
                break;
            case SpvOpStore:
            case SpvOpCopyMemory:
                lastStore_[variableOf(words[1])] = loops_;
                break;
            case SpvOpFunctionCall:
                for (uint32_t i = 4; i < it.count; ++i) lastStore_[variableOf(words[i])] = loops_;
                lastSync_ = loops_;
                break;
            case SpvOpControlBarrier:
            case SpvOpMemoryBarrier:
                lastSync_ = loops_;
                break;
            default:
                if (it.op >= SpvOpAtomicLoad && it.op <= SpvOpAtomicXor) lastSync_ = loops_;
                break;
        }
    }

    void use(const SpvId* words, const Instruction& it) {
        // these only pick out parts, so SPIRV-Cross repeats what's behind them
        const bool isPart = it.op == SpvOpCompositeExtract || it.op == SpvOpVectorShuffle ||
                            it.op == SpvOpCopyObject || it.op == SpvOpCopyLogical ||
                            it.op == SpvOpAccessChain || it.op == SpvOpInBoundsAccessChain;
        std::vector<size_t> behind;
        for (uint32_t i = 1; i < it.count; ++i) {
            const auto found = sources_.find(words[i]);
            if (found == sources_.end()) continue;
            for (const size_t load : found->second) {
                loads_[load].isUsedLater = loads_[load].isUsedLater || loops_ > loads_[load].loops;
            }
            behind.insert(behind.end(), found->second.begin(), found->second.end());
        }
        if (isPart && !behind.empty()) sources_[words[2]] = std::move(behind);
    }

    SpvId variableOf(SpvId pointer) const {
        const auto found = variables_.find(pointer);
        return found == variables_.end() ? pointer : found->second;
    }

    std::vector<Load> loads_;
    std::unordered_map<SpvId, std::vector<size_t>> sources_;  // the loads behind each value
    std::unordered_map<SpvId, SpvId> variables_;              // what each pointer points into
    std::unordered_map<SpvId, uint32_t> lastStore_;  // how many loops had started by the last one
    std::unordered_set<SpvId> shared_;               // other threads and functions can change these
    std::unordered_set<SpvId> readOnly_;
    uint32_t lastSync_ = 0;
    uint32_t loops_ = 0;
};

}

std::vector<SpvId> avoidTranslatorBugs(const std::vector<SpvId>& code) {
    if (code.size() < kHeaderWords) return code;
    std::unordered_set<SpvId> unset;
    for (Instruction it; next(code, &it);) {
        if (it.op == SpvOpUndef) unset.insert(code[it.at + 2]);
    }
    const std::unordered_set<size_t> loads = LoadFinder().run(code);
    std::vector<SpvId> out(code.begin(), code.begin() + kHeaderWords);
    out.reserve(code.size() + loads.size());
    Instruction it;
    while (next(code, &it)) {
        // it declares these outside any function, without checking that their names are free
        if (it.op == SpvOpName && unset.count(code[it.at + 1]) != 0) continue;
        const size_t start = out.size();
        const auto from = code.begin() + static_cast<std::ptrdiff_t>(it.at);
        out.insert(out.end(), from, from + it.count);
        if (loads.count(it.at) == 0) continue;
        // it only reads a volatile once, and keeps the value
        constexpr uint32_t kPlainLoad = 4;
        if (it.count == kPlainLoad) {
            out.push_back(SpvMemoryAccessMaskNone);
            out[start] += 1u << SpvWordCountShift;
        }
        out[start + kPlainLoad] |= SpvMemoryAccessVolatileMask;
    }
    out.insert(out.end(), code.begin() + static_cast<std::ptrdiff_t>(std::min(it.at, code.size())),
               code.end());
    return out;
}

}
