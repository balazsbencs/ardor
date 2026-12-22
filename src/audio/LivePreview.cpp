#include "audio/LivePreview.h"

#include <cerrno>
#include <cstring>
#if defined(__unix__) || defined(__APPLE__)
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace ardor {
namespace {
constexpr std::size_t kMaxMessage = 256 * 1024;
}
LivePreview::LivePreview(const std::filesystem::path& dataRoot,
                         const std::filesystem::path& runtimeDir)
{
#if defined(__unix__) || defined(__APPLE__)
  const auto dir = runtimeDir.empty() ? (dataRoot / "runtime") : runtimeDir;
  path_ = dir / "preview.sock";
  std::error_code error;
  std::filesystem::create_directories(path_.parent_path(), error);
  sockaddr_un address{};
  address.sun_family = AF_UNIX;
  const auto name = path_.string();
  if (error || name.size() >= sizeof(address.sun_path)) return;
  // Do not unlink a live listener owned by another pedal process.
  std::memcpy(address.sun_path, name.c_str(), name.size() + 1);
  const int existing = socket(AF_UNIX, SOCK_STREAM, 0);
  if (existing < 0) return;
  const bool connected = connect(existing, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0;
  const int connectError = errno;
  close(existing);
  if (connected || (connectError != ENOENT && connectError != ECONNREFUSED)) return;
  unlink(name.c_str());
  listener_ = socket(AF_UNIX, SOCK_STREAM, 0);
  if (listener_ < 0) return;
  fcntl(listener_, F_SETFD, FD_CLOEXEC);
  fcntl(listener_, F_SETFL, O_NONBLOCK);
  if (bind(listener_, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0
      || chmod(name.c_str(), 0660) != 0 || listen(listener_, 4) != 0) {
    close(listener_);
    listener_ = -1;
  }
#endif
}

LivePreview::~LivePreview()
{
  closeClient();
#if defined(__unix__) || defined(__APPLE__)
  if (listener_ >= 0) {
    close(listener_);
    unlink(path_.c_str());
  }
#endif
}

void LivePreview::closeClient(const std::string& reason)
{
#if defined(__unix__) || defined(__APPLE__)
  if (client_ >= 0) {
    if (!reason.empty()) {
      const auto message = nlohmann::json{{"type", "ended"}, {"message", reason}}.dump() + "\n";
#ifdef MSG_NOSIGNAL
      send(client_, message.data(), message.size(), MSG_NOSIGNAL);
#else
      send(client_, message.data(), message.size(), 0);
#endif
    }
    close(client_);
  }
#endif
  client_ = -1;
  input_.clear();
  output_.clear();
}

void LivePreview::poll(const Handler& handle, const std::function<void()>& disconnected)
{
#if defined(__unix__) || defined(__APPLE__)
  if (listener_ < 0) return;
  const int incoming = accept(listener_, nullptr, nullptr);
  if (incoming >= 0) {
    if (client_ >= 0) {
      // A second browser cannot displace the current owner.
      close(incoming);
    } else {
      client_ = incoming;
      if (fcntl(client_, F_SETFD, FD_CLOEXEC) < 0 || fcntl(client_, F_SETFL, O_NONBLOCK) < 0) {
        closeClient();
        return;
      }
#ifdef SO_NOSIGPIPE
      int noSignal = 1;
      setsockopt(client_, SOL_SOCKET, SO_NOSIGPIPE, &noSignal, sizeof(noSignal));
#endif
      deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    }
  }
  if (client_ < 0) return;
  const auto end = [&] { disconnected(); closeClient(); };
  if (std::chrono::steady_clock::now() >= deadline_) { end(); return; }
  if (output_.empty()) {
    char buffer[8192];
    // One bounded read per control tick also limits work from a flooding peer.
    const auto received = recv(client_, buffer, sizeof(buffer), 0);
    if (received == 0 || (received < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
      end(); return;
    }
    if (received > 0) input_.append(buffer, static_cast<std::size_t>(received));
    if (input_.size() > kMaxMessage) { end(); return; }
    const auto newline = input_.find('\n');
    if (newline != std::string::npos) {
      try {
        const auto request = nlohmann::json::parse(input_.substr(0, newline));
        input_.erase(0, newline + 1);
        auto response = handle(request);
        response["requestId"] = request.value("requestId", std::string{});
        output_ = response.dump() + "\n";
        deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(5);
      } catch (const std::exception&) {
        end(); return;
      }
    }
  }
  if (!output_.empty()) {
#ifdef MSG_NOSIGNAL
    constexpr int flags = MSG_NOSIGNAL;
#else
    constexpr int flags = 0;
#endif
    const auto sent = send(client_, output_.data(), output_.size(), flags);
    if (sent > 0) output_.erase(0, static_cast<std::size_t>(sent));
    else if (sent < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) end();
  }
#endif
}
} // namespace ardor
