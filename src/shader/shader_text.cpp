#include "shader/shader_text.h"

#include <algorithm>
#include <cctype>

namespace sameframe {

void replaceAll(std::string* text, const std::string& from, const std::string& to) {
    for (size_t at = text->find(from); at != std::string::npos; at = text->find(from, at)) {
        text->replace(at, from.size(), to);
        at += to.size();
    }
}

namespace {

// Metal gives a float3 16 bytes and a bool only one, unlike constant buffers everywhere else
void packUniforms(std::string* metal) {
    const auto isName = [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
    };
    std::vector<std::string> names;
    const std::string uniform = " constant*";
    for (size_t at = metal->find(uniform); at != std::string::npos;
         at = metal->find(uniform, at + 1)) {
        size_t begin = at;
        while (begin > 0 && isName((*metal)[begin - 1])) --begin;
        names.push_back(metal->substr(begin, at - begin));
    }
    for (size_t i = 0; i < names.size(); ++i) {
        if (std::find(names.begin(), names.begin() + static_cast<ptrdiff_t>(i), names[i]) !=
            names.begin() + static_cast<ptrdiff_t>(i)) {
            continue;
        }
        const size_t begin = metal->find("struct " + names[i] + "\n{");
        const size_t end = metal->find("\n};", begin);
        if (begin == std::string::npos || end == std::string::npos) continue;
        std::string body = metal->substr(begin, end - begin);
        constexpr const char* kPacked[][2] = {
            {"\n    float3 ", "\n    alignas(16) packed_float3 "},
            {"\n    int3 ", "\n    alignas(16) packed_int3 "},
            {"\n    uint3 ", "\n    alignas(16) packed_uint3 "},
            {"\n    bool ", "\n    uint "},
        };
        for (const auto& item : kPacked) replaceAll(&body, item[0], item[1]);
        metal->replace(begin, end - begin, body);
        // the structs inside it need the same
        for (size_t at = 0; at < body.size();) {
            size_t stop = at;
            while (stop < body.size() && isName(body[stop])) ++stop;
            // but not the ones it points to, as those are in storage buffers
            const bool isPointer = body.compare(stop, 8, " device*") == 0;
            if (stop > at && !isPointer) names.push_back(body.substr(at, stop - at));
            at = stop + 1;
        }
    }
}

}

void fixMetal(std::vector<uint8_t>* code) {
    std::string text(code->begin(), code->end());
    packUniforms(&text);
    // two passes that draw the same thing have to agree on its depth
    replaceAll(&text, " [[position]];", " [[position, invariant]];");
    // Slang sometimes uses this without declaring it
    if (text.find(" RayDesc ") != std::string::npos) {
        const std::string start = "using namespace metal;\n";
        const size_t at = text.find(start);
        if (at != std::string::npos) {
            text.insert(
                at + start.size(),
                "struct RayDesc { float3 Origin; float TMin; float3 Direction; float TMax; };\n");
        }
    }
    code->assign(text.begin(), text.end());
}

}
