#pragma once

#include <filesystem>

namespace ardor {

// Breaks a crash loop. The supervisor restarts the pedal after each exit, so a
// preset that stops the process would stop it again after each start.
//
// begin() records one start in a file. A correct exit, a hardware fault or 30 s
// of audio clears the record. After three starts with no clear, begin() selects
// a safe start: the pedal then passes the dry signal and loads no preset.
class StartupGuard {
public:
  static constexpr int kMaxUnstableStarts = 3;
  static constexpr int kStableSeconds = 30;

  // The guard does nothing while updateTransaction exists. The updater must see
  // the crash loop of a bad release, so that it can go back to the old release.
  StartupGuard(std::filesystem::path stateFile, std::filesystem::path updateTransaction);

  // Returns true if this start must be a safe start.
  bool begin();
  // Call one time each second. A second with no audio starts the count again.
  void observeSecond(bool audioRuns);
  // The exit of this process is not a crash.
  void clear();

private:
  std::filesystem::path stateFile_;
  std::filesystem::path updateTransaction_;
  int stableSeconds_ = 0;
  bool cleared_ = false;
};

} // namespace ardor
