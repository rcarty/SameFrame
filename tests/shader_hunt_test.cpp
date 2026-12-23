#include <cstdint>
#include <cstdio>
#include <string>

#include "generate.h"
#include "shrink.h"

namespace {

constexpr uint64_t kSeeds = 40;
// if this changes, change kGeneratorVersion too
constexpr uint64_t kExpectedHash = 0x7f8772171e9a7e99;

bool check(bool ok, const char* what) {
    if (!ok) std::fprintf(stderr, "FAILED: %s\n", what);
    return ok;
}

void addTo(uint64_t* hash, uint32_t value) { *hash = (*hash ^ value) * 0x100000001b3u; }

// a seed has to make the same shader with every compiler
bool testSeeds() {
    uint64_t hash = 0xcbf29ce484222325u;
    for (uint64_t seed = 0; seed < kSeeds; ++seed) {
        const hunt::Shader shader = hunt::generate(seed);
        for (const char c : hunt::printProgram(shader.program)) {
            addTo(&hash, static_cast<unsigned char>(c));
        }
        for (const uint32_t word : shader.expected) addTo(&hash, word);
    }
    if (hash != kExpectedHash) {
        std::fprintf(stderr, "the hash is 0x%016llx\n", static_cast<unsigned long long>(hash));
    }
    return check(hash == kExpectedHash, "the same seeds make the same shaders");
}

// pretends that every shader with a remainder in it goes wrong
bool testShrinking() {
    bool ok = true;
    uint32_t shrunk = 0;
    const auto fails = [](const hunt::Shader& shader) {
        return hunt::printProgram(shader.program).find(" % ") != std::string::npos;
    };
    for (uint64_t seed = 0; seed < 4; ++seed) {
        const hunt::Shader shader = hunt::generate(seed);
        if (!fails(shader)) continue;
        hunt::Shrinker shrinker(shader, 0);
        hunt::Shader candidate;
        while (shrinker.next(&candidate)) {
            hunt::Words expected;
            ok = check(hunt::evaluate(candidate.program, candidate.input, &expected) &&
                           expected == candidate.expected,
                       "every smaller shader comes with its answers") &&
                 ok;
            shrinker.answer(fails(candidate));
        }
        constexpr size_t kSmall = 600;
        ok = check(fails(shrinker.best()), "the smallest shader still goes wrong") && ok;
        ok = check(hunt::printProgram(shrinker.best().program).size() < kSmall,
                   "shaders shrink to a few lines") &&
             ok;
        ++shrunk;
    }
    return check(shrunk > 0, "there was something to shrink") && ok;
}

}

int main() {
    const bool seeds = testSeeds();
    return testShrinking() && seeds ? 0 : 1;
}
