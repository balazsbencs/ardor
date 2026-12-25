#include "EventLog.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <regex>
#include <stdexcept>
#include <string>
#include <vector>

#include <fcntl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

void require(bool condition, const char* message)
{
  if (!condition) throw std::runtime_error(message);
}

std::string read(const std::filesystem::path& path)
{
  std::ifstream input(path);
  return {std::istreambuf_iterator<char>(input), {}};
}

// Points stderr to a file for one test and restores it at the end.
class StderrTarget {
public:
  explicit StderrTarget(const char* path) : saved_(dup(STDERR_FILENO))
  {
    const int target = open(path, O_WRONLY | O_CREAT | O_APPEND, 0600);
    dup2(target, STDERR_FILENO);
    close(target);
  }
  ~StderrTarget()
  {
    dup2(saved_, STDERR_FILENO);
    close(saved_);
  }

private:
  int saved_;
};

void visibleStderrStays(const std::filesystem::path& root)
{
  const auto terminal = root / "terminal";
  StderrTarget target(terminal.c_str());
  ardor::EventLog log(root / "visible" / "pedal.log");
  std::cerr << "hello\n";
  require(!log.active(), "a visible stderr must stay");
  require(read(terminal) == "hello\n", "the message must stay unchanged");
  require(!std::filesystem::exists(root / "visible"), "no file for a visible stderr");
}

void discardedStderrGoesToTheFile(const std::filesystem::path& root)
{
  const auto file = root / "logs" / "pedal.log";
  {
    StderrTarget target("/dev/null");
    ardor::EventLog log(file);
    require(log.active(), "a discarded stderr must go to the file");
    std::cerr << "fault in block " << 7 << "\nsecond" << " line\n";
    std::fputs("from a library\n", stderr);
  }
  {
    StderrTarget target("/dev/null");
    ardor::EventLog log(file);
    std::cerr << "after a restart\n";
  }
  const auto text = read(file);
  const std::string stamp = R"(\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ \+\d+s )";
  require(std::regex_search(text, std::regex(stamp + "fault in block 7\n" + stamp + "second line\n")),
          "each line needs one time stamp");
  require(text.find("from a library\n") != std::string::npos, "library messages must be in the file");
  require(text.find("after a restart\n") != std::string::npos, "a restart must keep the old messages");
}

void fullFileMovesAway(const std::filesystem::path& root)
{
  const auto file = root / "full" / "pedal.log";
  StderrTarget target("/dev/null");
  ardor::EventLog log(file, 100);
  std::cerr << "first " << std::string(300, 'x') << "last\n";
  log.rotateIfFull();
  std::cerr << "second\n";
  log.rotateIfFull();
  const auto archived = read(file.string() + ".1");
  require(archived.size() == 100 && archived.ends_with("last\n"), "rotation must bound the archived tail");
  const auto text = read(file);
  require(text.find("second") != std::string::npos && text.find("first") == std::string::npos,
          "new messages must go to the new file");
}

void failedNewFileKeepsTheLimit(const std::filesystem::path& root)
{
  const auto file = root / "limit" / "pedal.log";
  StderrTarget target("/dev/null");
  ardor::EventLog log(file, 100);
  std::cerr << std::string(120, 'x') << "\n";
  // Use all file descriptors, so that the log cannot open a new file.
  struct rlimit original{};
  require(getrlimit(RLIMIT_NOFILE, &original) == 0, "the limit of open files is not available");
  struct rlimit small = original;
  small.rlim_cur = 64;
  require(setrlimit(RLIMIT_NOFILE, &small) == 0, "the limit of open files cannot change");
  std::vector<int> used;
  for (int fd = dup(STDOUT_FILENO); fd >= 0; fd = dup(STDOUT_FILENO)) used.push_back(fd);
  for (int round = 0; round < 20; ++round) {
    log.rotateIfFull();
    std::cerr << std::string(120, 'x') << "\n";
  }
  struct stat current{};
  const bool known = fstat(STDERR_FILENO, &current) == 0;
  for (const int fd : used) close(fd);
  setrlimit(RLIMIT_NOFILE, &original);
  require(known && current.st_size < 400, "a log that cannot open a new file must keep its limit");
  log.rotateIfFull();
  std::cerr << "after\n";
  require(read(file).find("after") != std::string::npos, "the log must use its file again");
}

void badDirectoryIsNotFatal(const std::filesystem::path& root)
{
  std::ofstream(root / "blocked") << "a file and not a directory";
  StderrTarget target("/dev/null");
  ardor::EventLog log(root / "blocked" / "pedal.log");
  require(!log.active(), "a bad directory gives no log");
  std::cerr << "still works\n";
  log.rotateIfFull();
}

void onlyProblemsAreEvents()
{
  ardor::EventCounters events;
  ardor::RuntimeTelemetry telemetry;
  telemetry.callbacks = 750;
  require(events.changed(telemetry), "the first second is an event");
  telemetry.callbacks = 1500;
  require(!events.changed(telemetry), "a normal second is no event");
  telemetry.callbackGaps = 1;
  require(events.changed(telemetry) && !events.changed(telemetry), "a new gap is one event");
  telemetry.bypassed = true;
  require(events.changed(telemetry), "a bypass is an event");
  telemetry.parallelUnderflows = 5;
  require(events.changed(telemetry), "missed blocks are an event");
  telemetry.parallelUnderflows = 1;
  require(events.changed(telemetry), "missed blocks of a new engine are an event");
  telemetry.parallelUnderflows = 0;
  telemetry.callbackGaps = 0;
  require(!events.changed(telemetry), "a new engine with no problem is no event");
}

} // namespace

int main()
{
  const auto root = std::filesystem::temp_directory_path() / ("ardor-event-log-" + std::to_string(getpid()));
  std::filesystem::create_directories(root);
  int result = 0;
  try {
    onlyProblemsAreEvents();
    visibleStderrStays(root);
    discardedStderrGoesToTheFile(root);
    fullFileMovesAway(root);
    failedNewFileKeepsTheLimit(root);
    badDirectoryIsNotFatal(root);
  } catch (const std::exception& failure) {
    std::cout << failure.what() << "\n";
    result = 1;
  }
  std::filesystem::remove_all(root);
  return result;
}
