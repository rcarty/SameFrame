#pragma once

#include <string>
#include <vector>

// leaves only the file's name from each full path, so messages don't say where anyone's files are
// the folders are found even if they have spaces in them
std::string withoutPaths(const std::string& text, const std::vector<std::string>& folders);
