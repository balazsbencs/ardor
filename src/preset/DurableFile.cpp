#include "preset/DurableFile.h"

#include <fstream>
#include <stdexcept>
#include <string>
#include <system_error>

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace ardor {
namespace {

#ifdef _WIN32
void syncPath(const std::filesystem::path&) {}

void replaceFile(const std::filesystem::path& from, const std::filesystem::path& to)
{
  if (!MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    throw std::runtime_error("cannot replace " + to.string());
  }
}
#else
void syncPath(const std::filesystem::path& path)
{
  const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) throw std::runtime_error("cannot open for sync: " + path.string());
  const bool synced = ::fsync(fd) == 0;
  ::close(fd);
  if (!synced) throw std::runtime_error("cannot sync: " + path.string());
}

void replaceFile(const std::filesystem::path& from, const std::filesystem::path& to)
{
  std::filesystem::rename(from, to);
}
#endif

void writeAndSync(const std::filesystem::path& path, std::string_view content,
                  std::optional<std::filesystem::perms> permissions)
{
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  if (!output) throw std::runtime_error("cannot open for writing: " + path.string());
  if (permissions) {
    std::filesystem::permissions(path, *permissions, std::filesystem::perm_options::replace);
  }
  output.write(content.data(), static_cast<std::streamsize>(content.size()));
  output.close();
  if (!output) throw std::runtime_error("cannot write: " + path.string());
  syncPath(path);
}

} // namespace

void replaceFileDurably(const std::filesystem::path& path, std::string_view content,
                        std::optional<std::filesystem::perms> permissions)
{
  auto temporary = path;
  temporary += ".tmp";
  const auto directory = path.has_parent_path() ? path.parent_path() : std::filesystem::path(".");
  try {
    std::filesystem::create_directories(directory);
    writeAndSync(temporary, content, permissions);
    replaceFile(temporary, path);
    syncPath(directory);
  } catch (const std::exception& error) {
    std::error_code ignored;
    std::filesystem::remove(temporary, ignored);
    throw std::runtime_error(error.what());
  }
}

} // namespace ardor
