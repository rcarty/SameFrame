#include "case_files.h"

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>

namespace hunt {

namespace {

std::string toHex(const Words& words, uint32_t perLine) {
    std::string out;
    for (size_t i = 0; i < words.size(); ++i) {
        char text[12];
        std::snprintf(text, sizeof(text), "%08x", words[i]);
        out += text;
        out += (i + 1) % perLine == 0 ? '\n' : ' ';
    }
    return out;
}

bool readHex(const std::string& path, size_t count, Words* out) {
    std::string text;
    if (!readText(path, &text)) return false;
    out->clear();
    const char* at = text.c_str();
    char* end = nullptr;
    for (unsigned long word = std::strtoul(at, &end, 16); end != at;
         word = std::strtoul(at, &end, 16)) {
        out->push_back(static_cast<uint32_t>(word));
        at = end;
    }
    return out->size() == count;
}

}

bool writeText(const std::string& path, const std::string& text) {
    std::ofstream file(path, std::ios::binary);
    file << text;
    file.close();
    if (file.fail()) std::fprintf(stderr, "can't write %s\n", path.c_str());
    return !file.fail();
}

bool readText(const std::string& path, std::string* out) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    out->assign(std::istreambuf_iterator<char>(file), {});
    return true;
}

bool writeCase(const std::string& folder, const Case& item) {
    return writeText(folder + "/shader.slang", item.source) &&
           writeText(folder + "/input.txt", toHex(item.input, kInputs)) &&
           writeText(folder + "/expected.txt", toHex(item.expected, kOutputs));
}

bool readCase(const std::string& folder, Case* out) {
    return readText(folder + "/shader.slang", &out->source) &&
           readHex(folder + "/input.txt", size_t{kThreads} * kInputs, &out->input) &&
           readHex(folder + "/expected.txt", size_t{kThreads} * kOutputs, &out->expected);
}

}
