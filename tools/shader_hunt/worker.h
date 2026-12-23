#pragma once

#include <string>
#include <vector>

#include "sameframe/rhi.h"

namespace hunt {

// a mistake put in on purpose, to check that it gets noticed
enum class Plant : uint8_t { None, Wrong, Crash, Hang };

struct WorkerOptions {
    std::vector<sameframe::Backend> backends;
    Plant plant = Plant::None;  // in the first backend
    bool validate = true;
};

// Takes orders on stdin and answers on stdout, so that a driver can only crash this process.
// "run <backends> <folder>" runs a case, and "save <backends> <folder>" writes its compiled code.
// Every answer starts with @, because drivers print things too.
int runWorker(const WorkerOptions& options);

// the line that says what's wrong, as Slang prints the code around it too
std::string firstError(const std::string& messages);

std::string joinBackends(const std::vector<sameframe::Backend>& backends);
bool splitBackends(const std::string& text, std::vector<sameframe::Backend>* out);
// in lower case, as the command line has it
std::string shortName(sameframe::Backend backend);

}
