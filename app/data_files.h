#pragma once

#include <string>

// where a file or folder from the repo is, such as "shaders", and downloads have a copy in data
std::string dataPath(const std::string& name);

// where the shaders that CMake compiles are
std::string builtShaderPath();
