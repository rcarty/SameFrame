#include "image/image.h"

#include <lodepng.h>

#include <cstdlib>
#include <cstring>

namespace sameframe {

namespace {

constexpr uint32_t kMaxSize = 16384;

bool fail(std::string* error, const char* path, const char* reason) {
    *error = std::string(path) + ": " + reason;
    return false;
}

bool decode(const char* path, const unsigned char* file, size_t fileSize, Image* out,
            std::string* error) {
    LodePNGState state;
    lodepng_state_init(&state);
    unsigned width = 0;
    unsigned height = 0;
    const unsigned code = lodepng_inspect(&width, &height, &state, file, fileSize);
    const unsigned bitDepth = state.info_png.color.bitdepth;
    lodepng_state_cleanup(&state);

    if (code) return fail(error, path, lodepng_error_text(code));
    if (bitDepth > 8) return fail(error, path, "16-bit PNGs aren't supported");
    if (width > kMaxSize || height > kMaxSize) return fail(error, path, "image is too big");

    unsigned char* pixels = nullptr;
    const unsigned decodeCode = lodepng_decode32(&pixels, &width, &height, file, fileSize);
    if (!decodeCode) *out = makeImage(pixels, width, height, size_t{width} * 4);
    std::free(pixels);
    return decodeCode ? fail(error, path, lodepng_error_text(decodeCode)) : true;
}

}

Image makeImage(const uint8_t* rgba, uint32_t width, uint32_t height, size_t rowPitch) {
    Image image;
    image.width = width;
    image.height = height;
    const size_t rowSize = size_t{width} * 4;
    image.rgba.resize(rowSize * height);
    if (image.rgba.empty()) return image;
    for (size_t y = 0; y < height; ++y)
        std::memcpy(image.rgba.data() + y * rowSize, rgba + y * rowPitch, rowSize);
    return image;
}

bool loadPng(const char* path, Image* out, std::string* error) {
    unsigned char* file = nullptr;
    size_t fileSize = 0;
    const unsigned code = lodepng_load_file(&file, &fileSize, path);
    const bool ok = code ? fail(error, path, lodepng_error_text(code))
                         : decode(path, file, fileSize, out, error);
    std::free(file);
    return ok;
}

bool encodePng(const Image& image, std::vector<uint8_t>* out) {
    std::vector<uint8_t> rgb;
    rgb.reserve(image.rgba.size() / 4 * 3);
    for (size_t i = 0; i + 3 < image.rgba.size(); i += 4) {
        rgb.insert(rgb.end(), &image.rgba[i], &image.rgba[i] + 3);
    }
    if (rgb.empty() || rgb.size() != size_t{image.width} * image.height * 3) return false;
    unsigned char* bytes = nullptr;
    size_t size = 0;
    const unsigned code = lodepng_encode24(&bytes, &size, rgb.data(), image.width, image.height);
    if (!code) out->assign(bytes, bytes + size);
    std::free(bytes);
    return !code;
}

bool savePng(const char* path, const Image& image, std::string* error) {
    if (image.rgba.empty() || image.rgba.size() != size_t{image.width} * image.height * 4)
        return fail(error, path, "image size doesn't match its pixels");
    const unsigned code = lodepng_encode32_file(path, image.rgba.data(), image.width, image.height);
    return code ? fail(error, path, lodepng_error_text(code)) : true;
}

}
