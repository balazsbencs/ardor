#include "preset/DurableFile.h"

#include <cerrno>
#include <fstream>
#include <stdexcept>
#include <string>
#include <system_error>

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace ardor {
namespace {

#ifdef _WIN32
void syncPath(const std::filesystem::path&) {}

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
}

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

// The file is always new, so no other process has it open before it has its
// permissions.
void writeAndSync(const std::filesystem::path& path, std::string_view content,
                  std::optional<std::filesystem::perms> permissions)
{
  std::filesystem::remove(path);
  const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, permissions ? 0600 : 0666);
  if (fd < 0) throw std::runtime_error("cannot open for writing: " + path.string());
  bool written = !permissions || ::fchmod(fd, static_cast<mode_t>(*permissions)) == 0;
  while (written && !content.empty()) {
    const auto size = ::write(fd, content.data(), content.size());
    if (size < 0 && errno == EINTR) continue;
    written = size > 0;
    if (written) content.remove_prefix(static_cast<std::size_t>(size));
  }
  written = written && ::fsync(fd) == 0;
  written = ::close(fd) == 0 && written;
  if (!written) throw std::runtime_error("cannot write: " + path.string());
}
#endif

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
