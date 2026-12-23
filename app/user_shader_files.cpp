#include "user_shader_files.h"

#include <stb/stb_image.h>

#include <climits>
#include <cstddef>
#include <filesystem>

#include "files.h"

namespace sf = sameframe;

namespace {

std::string problem(const std::string& path, const char* what) {
    return "\"" + std::filesystem::path(path).filename().string() + "\" " + what;
}

}

sf::Image testPicture() {
    constexpr uint32_t kSize = 256;
    constexpr uint32_t kSquare = 32;
    sf::Image image;
    image.width = kSize;
    image.height = kSize;
    for (uint32_t y = 0; y < kSize; ++y) {
        for (uint32_t x = 0; x < kSize; ++x) {
            const uint32_t scale = (x / kSquare + y / kSquare) % 2 == 0 ? 4 : 3;
            const uint32_t color[] = {x, y, 255 - (x + y) / 2};
            for (const uint32_t value : color) {
                image.rgba.push_back(static_cast<uint8_t>(value * scale / 4));
            }
            image.rgba.push_back(255);
        }
    }
    return image;
}

std::string loadPicture(const std::string& path, sf::Image* out) {
    std::vector<uint8_t> file;
    std::string error = loadBytes(path, &file);
    if (!error.empty()) return error;
    int width = 0;
    int height = 0;
    stbi_uc* pixels = stbi_load_from_memory(file.data(), static_cast<int>(file.size()), &width,
                                            &height, nullptr, 4);
    if (!pixels) return problem(path, "isn't a PNG or JPEG that can be read");
    *out = sf::makeImage(pixels, static_cast<uint32_t>(width), static_cast<uint32_t>(height),
                         static_cast<size_t>(width) * 4);
    stbi_image_free(pixels);
    return {};
}

std::string loadBytes(const std::string& path, std::vector<uint8_t>* out) {
    if (!readFile(path, out)) return problem(path, "can't be read");
    if (out->empty()) return problem(path, "is empty");
    return out->size() > INT_MAX ? problem(path, "is too big") : std::string();
}
