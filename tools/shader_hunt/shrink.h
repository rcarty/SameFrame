#pragma once

#include <cstddef>
#include <cstdint>

#include "generate.h"

namespace hunt {

// takes bits out of a shader for as long as it still goes wrong
class Shrinker {
public:
    // failing is a thread that got a wrong answer
    Shrinker(Shader shader, uint32_t failing);

    // false once there's nothing left to try
    bool next(Shader* candidate);
    void answer(bool stillFails);

    const Shader& best() const { return best_; }
    uint32_t tried() const { return tried_; }

private:
    Shader best_;
    Shader candidate_;
    size_t bestCost_ = 0;
    size_t candidateCost_ = 0;
    uint32_t failing_ = 0;
    uint32_t pass_ = 0;
    uint32_t position_ = 0;
    uint32_t tried_ = 0;
    bool progress_ = false;
};

}
