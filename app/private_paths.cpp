#include "private_paths.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstring>

namespace {

bool isSlash(char c) { return c == '/' || c == '\\'; }

bool isLetter(char c) { return std::isalpha(static_cast<unsigned char>(c)) != 0; }

bool isWord(char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0; }

bool isSame(char a, char b) {
    if (isSlash(a)) return isSlash(b);
    return std::tolower(static_cast<unsigned char>(a)) ==
           std::tolower(static_cast<unsigned char>(b));
}

size_t folderAt(const std::string& text, size_t at, const std::vector<std::string>& folders) {
    size_t longest = 0;
    for (std::string folder : folders) {
        while (!folder.empty() && isSlash(folder.back())) folder.pop_back();
        if (folder.empty() || folder.size() > text.size() - at) continue;
        if (!std::equal(folder.begin(), folder.end(), text.begin() + static_cast<ptrdiff_t>(at),
                        isSame)) {
            continue;
        }
        const size_t end = at + folder.size();
        if (end == text.size() || !isWord(text[end])) longest = std::max(longest, folder.size());
    }
    return longest;
}

size_t endOfPath(const std::string& text, size_t at) {
    while (at < text.size() && !std::strchr(" \t\r\n\"'<>|*?():;,", text[at])) ++at;
    return at;
}

// how much of the start of a path is there, or 0
size_t rootAt(const std::string& text, size_t at) {
    if (at > 0 && (isWord(text[at - 1]) || isSlash(text[at - 1]) || text[at - 1] == '.')) return 0;
    const size_t left = text.size() - at;
    if (left > 2 && isLetter(text[at]) && text[at + 1] == ':' && isSlash(text[at + 2])) return 3;
    if (left > 2 && text[at] == '\\' && text[at + 1] == '\\' && isWord(text[at + 2])) return 2;
    if (left < 2 || text[at] != '/' || isSlash(text[at + 1])) return 0;
    return text.find('/', at + 1) < endOfPath(text, at) ? 1 : 0;
}

}

std::string withoutPaths(const std::string& text, const std::vector<std::string>& folders) {
    std::string out;
    size_t at = 0;
    while (at < text.size()) {
        const size_t start = std::max(folderAt(text, at, folders), rootAt(text, at));
        if (start == 0) {
            out += text[at++];
            continue;
        }
        const size_t end = endOfPath(text, at + start);
        size_t name = end;
        while (name > at + start && !isSlash(text[name - 1])) --name;
        // a folder on its own has no file to name
        out += name == at + start && !isSlash(text[name - 1]) ? "" : text.substr(name, end - name);
        at = end;
    }
    return out;
}
