#pragma once

#include <filesystem>
#include <string_view>
#include <vector>

namespace Util {

// Files directly in a folder whose names start and end like this. Never throws. Compares wide names:
// path::string() throws on names outside the system's code page, and any mod can put one into Data.
inline std::vector<std::filesystem::path> FindFiles(const std::filesystem::path& folder,
                                                    std::wstring_view prefix, std::wstring_view suffix)
{
    std::vector<std::filesystem::path> files;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        const std::wstring name = it->path().filename().native();
        std::error_code typeError;
        if (name.starts_with(prefix) && name.ends_with(suffix) && it->is_regular_file(typeError)) {
            files.push_back(it->path());
        }
    }
    return files;
}

} // namespace Util
