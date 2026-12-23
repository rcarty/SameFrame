#pragma once

#include <string>
#include <vector>

namespace hunt {

// a problem from describeProblem as its separate causes, by name where we know them
std::vector<std::string> causesOf(const std::string& problem);

// sorts a hunt's findings by cause into causes.md, and prints a line for each
bool groupFindings(const std::string& folder);

}
