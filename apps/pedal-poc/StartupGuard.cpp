#include "StartupGuard.h"

#include <fstream>
#include <nlohmann/json.hpp>
#include <iostream>
#include <system_error>
#include <utility>

namespace ardor {
namespace {

// A missing or damaged record counts as no unstable start. The guard must never
// prevent a normal start because of its own file.
int readUnstableStarts(const std::filesystem::path& file)
{
  std::ifstream input(file);
  int count = 0;
  if (!(input >> count) || count < 0) return 0;
  return count;
}

} // namespace

StartupGuard::StartupGuard(std::filesystem::path stateFile, std::filesystem::path updateTransaction)
  : stateFile_(std::move(stateFile)), updateTransaction_(std::move(updateTransaction))
{
}

bool StartupGuard::begin()
{
  stableSeconds_ = 0;
  cleared_ = false;
  std::error_code ec;
  // A rollback marker can remain until the next boot. Only a candidate
  // under validation must expose every crash to the updater.
  std::ifstream transaction(updateTransaction_);
  const auto document = transaction ? nlohmann::json::parse(transaction, nullptr, false) : nlohmann::json{};
  if (document.contains("phase") && document["phase"] == "switched") {
    clear();
    return false;
  }
  const int unstableStarts = readUnstableStarts(stateFile_);
  const bool safeStart = unstableStarts >= kMaxUnstableStarts;
  std::filesystem::create_directories(stateFile_.parent_path(), ec);
  std::ofstream output(stateFile_, std::ios::trunc);
  // The count stops at the limit, so it cannot overflow in a long crash loop.
  output << (safeStart ? kMaxUnstableStarts : unstableStarts + 1) << '\n';
  output.flush();
  if (!output) std::cerr << "Could not record the start in " << stateFile_ << "\n";
  return safeStart;
}

void StartupGuard::observeSecond(bool audioRuns)
{
  if (cleared_) return;
  stableSeconds_ = audioRuns ? stableSeconds_ + 1 : 0;
  if (stableSeconds_ >= kStableSeconds) clear();
}

void StartupGuard::clear()
{
  cleared_ = true;
  std::error_code ec;
  std::filesystem::remove(stateFile_, ec);
  if (ec) std::cerr << "Could not clear " << stateFile_ << ": " << ec.message() << "\n";
}

} // namespace ardor
