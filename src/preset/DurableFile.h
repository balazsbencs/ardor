#pragma once

#include <filesystem>
#include <string_view>

namespace ardor {

// Replaces a file so that a power loss leaves the old or the new content, and
// never a part of it. Creates the parent directory. Throws std::runtime_error.
void replaceFileDurably(const std::filesystem::path& path, std::string_view content);

} // namespace ardor
