#include "StartupGuard.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace {

void require(bool condition, const char* message)
{
  if (!condition) {
    std::cerr << "pedal-startup-guard-smoke failed: " << message << '\n';
    std::exit(1);
  }
}

} // namespace

int main()
{
  namespace fs = std::filesystem;
  const fs::path root = fs::temp_directory_path() / "ardor-startup-guard-test";
  fs::remove_all(root);
  const fs::path state = root / "run" / "startup-guard";
  const fs::path transaction = root / "system" / "update" / "transaction.json";
  // Each object is one process. An object that calls no clear() is a crash.
  const auto start = [&] { return ardor::StartupGuard(state, transaction).begin(); };

  require(!start() && !start() && !start(), "one of the first three starts was a safe start");
  require(start(), "the start after three crashes was not a safe start");
  require(start(), "a crash of the safe start selected the preset again");

  // A correct exit clears the record. A restart of the service or a change of
  // the block size must never lead to a safe start.
  for (int i = 0; i < 10; ++i) {
    ardor::StartupGuard guard(state, transaction);
    const bool safe = guard.begin();
    require(i == 0 || !safe, "correct exits led to a safe start");
    guard.clear();
  }

  // Thirty seconds of audio clear the record; an interruption starts it again.
  require(!start() && !start(), "setup for the stable test failed");
  {
    ardor::StartupGuard guard(state, transaction);
    guard.begin();
    for (int i = 0; i < 29; ++i) guard.observeSecond(true);
    guard.observeSecond(false);
    for (int i = 0; i < 29; ++i) guard.observeSecond(true);
    require(fs::exists(state), "the record was cleared before 30 s of continuous audio");
    guard.observeSecond(true);
    require(!fs::exists(state), "30 s of audio did not clear the record");
  }
  require(!start(), "a crash after stable audio led to a safe start");

  // The updater must see the crash loop of a new release.
  fs::create_directories(transaction.parent_path());
  { std::ofstream output(transaction); output << R"({"phase":"switched"})"; }
  for (int i = 0; i < 6; ++i) require(!start(), "a safe start hid a bad update");
  fs::remove(transaction);
  require(!start(), "crashes during an update counted after the update");

  for (const char* marker : {R"({"phase":"rolled_back"})", R"({"phase":"confirmed"})", "{"}) {
    ardor::StartupGuard(state, transaction).clear();
    { std::ofstream output(transaction); output << marker; }
    require(!start() && !start() && !start() && start(), "inactive transaction disabled the guard");
  }
  fs::remove(transaction);

  // Damaged records must not prevent a normal start.
  for (const char* content : {"", "x", "-5", "99999999999999999999"}) {
    { std::ofstream output(state, std::ios::trunc); output << content; }
    require(!start(), "a damaged record led to a safe start");
  }

  // An unwritable location must not stop the pedal.
  { std::ofstream output(root / "file"); output << "x"; }
  ardor::StartupGuard blocked(root / "file" / "state", transaction);
  require(!blocked.begin(), "an unwritable location led to a safe start");
  blocked.clear();

  fs::remove_all(root);
  std::cout << "pedal-startup-guard-smoke passed\n";
  return 0;
}
