#pragma once

#include <chrono>
#include <filesystem>
#include <functional>
#include <string>
#include <nlohmann/json.hpp>

namespace ardor {

// Nonblocking, bounded control-thread IPC. The audio callback never touches it.
class LivePreview {
public:
  using Handler = std::function<nlohmann::json(const nlohmann::json&)>;
  explicit LivePreview(const std::filesystem::path& dataRoot,
                       const std::filesystem::path& runtimeDir = {});
  ~LivePreview();
  LivePreview(const LivePreview&) = delete;
  LivePreview& operator=(const LivePreview&) = delete;
  void poll(const Handler& handle, const std::function<void()>& disconnected);
  bool available() const { return listener_ >= 0; }
  void closeClient(const std::string& reason = {});
private:
  std::filesystem::path path_;
  int listener_ = -1;
  int client_ = -1;
  std::string input_;
  std::string output_;
  std::chrono::steady_clock::time_point deadline_;
};

} // namespace ardor
