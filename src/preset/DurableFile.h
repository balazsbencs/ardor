#pragma once

#include <filesystem>
#include <optional>
#include <string_view>

namespace ardor {

// Replaces a file so that a power loss leaves the old or the new content, and
// never a part of it. Creates the parent directory. Throws std::runtime_error.
// The file has the given permissions before it has content, so that a secret is
// never readable for other users.
void replaceFileDurably(const std::filesystem::path& path, std::string_view content,
                        std::optional<std::filesystem::perms> permissions = std::nullopt);

} // namespace ardor
