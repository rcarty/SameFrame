#pragma once

#include <cstdint>
#include <string>
#include <vector>

bool readFile(const std::string& path, std::vector<uint8_t>* out);
