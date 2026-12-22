#include "file_watch.h"

#include <algorithm>
#include <system_error>
#include <utility>

void FileWatch::watch(const std::vector<std::string>& paths) {
    const std::vector<File> old = std::exchange(files_, {});
    for (const std::string& path : paths) {
        // a known file keeps its old time, as it may have been saved again since
        const auto known = std::find_if(old.begin(), old.end(),
                                        [&](const File& file) { return file.path == path; });
        std::error_code error;
        files_.push_back({path, known == old.end() ? std::filesystem::last_write_time(path, error)
                                                   : known->time});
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
