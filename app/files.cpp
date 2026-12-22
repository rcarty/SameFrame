#include "files.h"

#include <cstdio>
#include <fstream>

bool readFile(const std::string& path, std::vector<uint8_t>* out) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        std::fprintf(stderr, "can't open %s\n", path.c_str());
        return false;
    }
    out->clear();
    char chunk[4096];
    while (file.read(chunk, sizeof(chunk)) || file.gcount() > 0) {
        out->insert(out->end(), chunk, chunk + file.gcount());
    }
    return !file.bad();
}
