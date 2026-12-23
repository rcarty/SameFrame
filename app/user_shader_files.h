#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "image/image.h"

// for a texture without a file, a grid with a different colour in each corner
sameframe::Image testPicture();

// these return what went wrong, or empty
std::string loadPicture(const std::string& path, sameframe::Image* out);
std::string loadBytes(const std::string& path, std::vector<uint8_t>* out);
