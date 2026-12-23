#include "compare/numbers.h"

#include <cfloat>
#include <cmath>
#include <cstdio>

namespace sf = sameframe;

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    if (ok) return;
    std::fprintf(stderr, "FAILED: %s\n", what);
    ++failures;
}

}

int main() {
    const float next = std::nextafter(1.0f, 2.0f);
    const float smallest = std::nextafter(0.0f, 1.0f);
    check(sf::ulpDistance(1.0f, 1.0f) == 0, "same number");
    check(sf::ulpDistance(1.0f, next) == 1, "next number");
    check(sf::ulpDistance(-1.0f, -next) == 1, "next negative number");
    check(sf::ulpDistance(0.0f, -0.0f) == 0, "both zeros");
    check(sf::ulpDistance(smallest, -smallest) == 2, "across zero");
    check(sf::ulpDistance(FLT_MAX, INFINITY) == sf::kNeverClose, "infinity isn't next to a number");
    check(sf::ulpDistance(NAN, 1.0f) == sf::kNeverClose, "NaN and a number");
    check(sf::ulpDistance(FLT_MAX, -FLT_MAX) == 0xfefffffe, "as far apart as they get");

    check(sf::matches(1.0f, 1.0f) && !sf::matches(1.0f, next), "exact by default");
    check(sf::matches(1.0f, next, {1}), "within the steps");
    check(sf::matches(0.0f, 0.001f, {0, 0.01f}), "within the distance");
    check(!sf::matches(0.0f, 0.1f, {5, 0.01f}), "outside both");
    check(sf::matches(NAN, -NAN) && !sf::matches(NAN, 0.0f, {0, 100.0f}), "NaN");
    check(sf::matches(INFINITY, INFINITY) && !sf::matches(INFINITY, -INFINITY, {0, 100.0f}) &&
              !sf::matches(INFINITY, FLT_MAX, {100}),
          "infinity");
    return failures == 0 ? 0 : 1;
}
