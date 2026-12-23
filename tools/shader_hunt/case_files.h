#pragma once

#include <string>

#include "program.h"

namespace hunt {

// what a worker needs to run one shader
struct Case {
    std::string source;
    Words input;
    Words expected;
};

bool writeText(const std::string& path, const std::string& text);
bool readText(const std::string& path, std::string* out);

// shader.slang, input.txt and expected.txt, with a line of hex for each thread
bool writeCase(const std::string& folder, const Case& item);
bool readCase(const std::string& folder, Case* out);

}
