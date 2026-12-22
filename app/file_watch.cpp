#include "file_watch.h"

#include <system_error>

void FileWatch::watch(const std::vector<std::string>& paths) {
    files_.clear();
    for (const std::string& path : paths) {
        std::error_code error;
        files_.push_back({path, std::filesystem::last_write_time(path, error)});
    }
}

bool FileWatch::changed() {
    bool result = false;
    for (File& file : files_) {
        std::error_code error;
        const auto time = std::filesystem::last_write_time(file.path, error);
        // some editors delete the file for a moment while saving
        if (error || time == file.time) continue;
        file.time = time;
        result = true;
    }
    return result;
}
