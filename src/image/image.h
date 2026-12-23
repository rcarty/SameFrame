#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace sameframe {

struct Image {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> rgba;  // 8 bits per channel, no gaps between rows
};

// rowPitch is in bytes, so padded GPU readbacks can be passed straight in
Image makeImage(const uint8_t* rgba, uint32_t width, uint32_t height, size_t rowPitch);

bool loadPng(const char* path, Image* out, std::string* error);
// leaves out the alpha
bool encodePng(const Image& image, std::vector<uint8_t>* out);
bool savePng(const char* path, const Image& image, std::string* error);

}
