#include "EventLog.h"

#include <chrono>
#include <ctime>
#include <fstream>
#include <iostream>
#include <mutex>
#include <streambuf>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#if defined(__unix__) || defined(__APPLE__)
#define ARDOR_HAS_EVENT_LOG 1
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace ardor {

bool EventCounters::changed(const RuntimeTelemetry& telemetry)
{
  const auto previous = std::exchange(previous_, telemetry);
  if (!previous) return true;
  // The counters start again with each engine, so a lower count is also new.
  const auto increased = [&](auto counter) {
    return telemetry.*counter != 0 && telemetry.*counter != (*previous).*counter;
  };
  return increased(&RuntimeTelemetry::overBudget) || increased(&RuntimeTelemetry::callbackGaps)
    || increased(&RuntimeTelemetry::parallelUnderflows) || increased(&RuntimeTelemetry::parallelSubmissionMisses)
    || increased(&RuntimeTelemetry::parallelWaitOverBudget) || increased(&RuntimeTelemetry::pog3Recoveries)
    || increased(&RuntimeTelemetry::nonFiniteBlocks) || increased(&RuntimeTelemetry::blockSizeMismatches)
    || telemetry.bypassed != previous->bypassed || telemetry.pog3Bypassed != previous->pog3Bypassed;
}

// Puts the time and the run time before each line of std::cerr. The pedal has
// no clock with a battery, so the time can be wrong after a power cycle. The
// run time is always correct.
class EventLog::LineStamper final : public std::streambuf {
public:
  LineStamper() : target_(std::cerr.rdbuf(this)) {}
  ~LineStamper() override { std::cerr.rdbuf(target_); }

protected:
  int_type overflow(int_type character) override
  {
    if (traits_type::eq_int_type(character, traits_type::eof())) return traits_type::not_eof(character);
    const char value = traits_type::to_char_type(character);
    return xsputn(&value, 1) == 1 ? character : traits_type::eof();
  }

  std::streamsize xsputn(const char* text, std::streamsize size) override
  {
    const std::lock_guard lock(mutex_);
    std::string_view rest(text, static_cast<std::size_t>(size));
    while (!rest.empty()) {
      if (lineStart_) {
        const auto stamp = makeStamp();
        target_->sputn(stamp.data(), static_cast<std::streamsize>(stamp.size()));
      }
      const auto end = rest.find('\n');
      const auto part = rest.substr(0, end == std::string_view::npos ? end : end + 1);
      target_->sputn(part.data(), static_cast<std::streamsize>(part.size()));
      lineStart_ = end != std::string_view::npos;
      rest.remove_prefix(part.size());
    }
    return size;
  }

  int sync() override
  {
    const std::lock_guard lock(mutex_);
    return target_->pubsync();
  }

private:
  std::string makeStamp() const
  {
    const auto now = std::time(nullptr);
    std::tm utc{};
#if defined(ARDOR_HAS_EVENT_LOG)
    gmtime_r(&now, &utc);
#endif
    char text[32];
    const auto length = std::strftime(text, sizeof(text), "%Y-%m-%dT%H:%M:%SZ", &utc);
    const auto runTime = std::chrono::duration_cast<std::chrono::seconds>(
      std::chrono::steady_clock::now() - start_).count();
    return std::string(text, length) + " +" + std::to_string(runTime) + "s ";
  }

  std::streambuf* target_;
  std::mutex mutex_;
  bool lineStart_ = true;
  const std::chrono::steady_clock::time_point start_ = std::chrono::steady_clock::now();
};

EventLog::EventLog(std::filesystem::path file, std::size_t maxBytes)
  : file_(std::move(file)), maxBytes_(maxBytes)
{
#if defined(ARDOR_HAS_EVENT_LOG)
  struct stat current{};
  struct stat discard{};
  if (fstat(STDERR_FILENO, &current) != 0 || stat("/dev/null", &discard) != 0
      || !S_ISCHR(current.st_mode) || current.st_rdev != discard.st_rdev) return;
  active_ = redirect();
  if (!active_) return;
  stamper_ = std::make_unique<LineStamper>();
  rotateIfFull();
#endif
}

EventLog::~EventLog() = default;

bool EventLog::active() const noexcept
{
  return active_;
}

void EventLog::rotateIfFull()
{
#if defined(ARDOR_HAS_EVENT_LOG)
  struct stat current{};
  if (!active_ || fstat(STDERR_FILENO, &current) != 0
      || static_cast<std::size_t>(current.st_size) < maxBytes_) return;
  auto previous = file_;
  previous += ".1";
  std::error_code error;
  std::filesystem::rename(file_, previous, error);
  if (error) {
    // A previous rotation may have left stderr on .1. Retry opening the
    // normal path as soon as file descriptors become available again.
    if (ftruncate(STDERR_FILENO, 0) == 0) redirect();
    return;
  }
  if (!redirect()) {
    // stderr still points at .1 when a new file cannot be opened.
    (void)ftruncate(STDERR_FILENO, 0);
    return;
  }
  // Rotation is periodic. Keep only the tail of a burst between checks.
  if (static_cast<std::size_t>(current.st_size) > maxBytes_) {
    std::fstream archive(previous, std::ios::binary | std::ios::in | std::ios::out);
    std::string tail(maxBytes_, '\0');
    if (archive.seekg(-static_cast<std::streamoff>(maxBytes_), std::ios::end)
        && archive.read(tail.data(), static_cast<std::streamsize>(tail.size()))) {
      archive.seekp(0);
      archive.write(tail.data(), static_cast<std::streamsize>(tail.size()));
    }
    archive.close();
    std::filesystem::resize_file(previous, maxBytes_, error);
  }
#endif
}

bool EventLog::redirect()
{
#if defined(ARDOR_HAS_EVENT_LOG)
  std::error_code error;
  std::filesystem::create_directories(file_.parent_path(), error);
  if (error) return false;
  const int target = open(file_.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0640);
  if (target < 0) return false;
  const bool redirected = dup2(target, STDERR_FILENO) >= 0;
  close(target);
  return redirected;
#else
  return false;
#endif
}

} // namespace ardor
