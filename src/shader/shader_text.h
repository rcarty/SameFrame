#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace sameframe {

void replaceAll(std::string* text, const std::string& from, const std::string& to);
// works around what Slang gets wrong in the Metal it writes
void fixMetal(std::vector<uint8_t>* code);

}
