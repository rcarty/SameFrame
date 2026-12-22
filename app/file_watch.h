#pragma once

#include <filesystem>
#include <string>
#include <vector>

class FileWatch {
public:
    void watch(const std::vector<std::string>& paths);

    // true once for each change
    bool changed();

private:
    struct File {
        std::filesystem::path path;
        std::filesystem::file_time_type time;
    };
    std::vector<File> files_;
};
