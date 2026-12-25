#include "SessionStore.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void require(bool condition, const char* message)
{
  if (!condition) {
    std::cerr << "pedal-session-store-smoke failed: " << message << '\n';
    std::exit(1);
  }
}

} // namespace

int main()
{
  namespace fs = std::filesystem;
  using ardor::SessionRecorder;
  using ardor::SessionState;
  using ardor::loadSession;
  using std::chrono::milliseconds;
  using std::chrono::seconds;

  const fs::path root = fs::temp_directory_path() / "ardor-session-store-test";
  fs::remove_all(root);
  const fs::path file = root / "settings" / "session.json";

  require(!loadSession(file), "a missing file gave a session");
  ardor::saveSession(file, {12, 3, 41});
  require(loadSession(file) == SessionState{12, 3, 41}, "the session changed in the file");
  ardor::saveSession(file, {99, 0, 0});
  require(loadSession(file) == SessionState{99, 0, 0}, "the second save did not replace the first");
  for (const auto& entry : fs::directory_iterator(file.parent_path())) {
    require(entry.path() == file, "a temporary file remains");
  }

  for (const char* content : {
         "", "{", "[]", "null", R"({"bank":1})",
         R"({"bank":"1","slot":0,"masterVolume":50})",
         R"({"bank":1.5,"slot":0,"masterVolume":50})",
         R"({"bank":-1,"slot":0,"masterVolume":50})",
         R"({"bank":100,"slot":0,"masterVolume":50})",
         R"({"bank":0,"slot":4,"masterVolume":50})",
         R"({"bank":0,"slot":0,"masterVolume":101})",
         R"({"bank":4294967296,"slot":0,"masterVolume":50})",
         R"({"bank":18446744073709551615,"slot":0,"masterVolume":50})",
       }) {
    { std::ofstream output(file, std::ios::trunc); output << content; }
    require(!loadSession(file), content);
  }

  for (const auto& selection : {SessionState{0, 0, 50, true}, SessionState{7, 2, 60, true}}) {
    ardor::saveSession(file, selection);
    require(loadSession(file) == selection, "dry mode did not survive reboot");
    SessionRecorder recorder(file, loadSession(file));
    recorder.observe({selection.bank, selection.slot, selection.masterVolume}, {});
    recorder.flush();
    require(!loadSession(file)->dryStart, "a working selection must exit dry mode");
  }
  { std::ofstream output(file); output << R"({"bank":1,"slot":2,"masterVolume":50})"; }
  require(loadSession(file) == SessionState{1, 2, 50}, "old sessions default to normal mode");

  // One write after the quiet period, with the last value.
  fs::remove(file);
  const SessionRecorder::Clock::time_point start{};
  {
    SessionRecorder recorder(file, std::nullopt);
    recorder.observe({1, 1, 80}, start);
    recorder.observe({1, 2, 80}, start + milliseconds(1500));
    recorder.observe({1, 2, 80}, start + milliseconds(3000));
    require(!fs::exists(file), "the write came before the quiet period");
    recorder.observe({1, 2, 80}, start + milliseconds(3500));
    recorder.wait();
    require(loadSession(file) == SessionState{1, 2, 80}, "the change was not written");

    // No write without a change: the recorder must not create the file again.
    fs::remove(file);
    recorder.observe({1, 2, 80}, start + seconds(10));
    recorder.observe({1, 2, 80}, start + seconds(20));
    recorder.wait();
    require(!fs::exists(file), "an unchanged state was written");

    // A change that returns to the stored value needs no write.
    recorder.observe({1, 2, 70}, start + seconds(21));
    recorder.observe({1, 2, 80}, start + seconds(22));
    recorder.observe({1, 2, 80}, start + seconds(30));
    recorder.wait();
    require(!fs::exists(file), "a cancelled change was written");

    recorder.observe({1, 2, 60}, start + seconds(31));
    recorder.flush();
    require(loadSession(file) == SessionState{1, 2, 60}, "flush did not write the change");
  }
  {
    SessionRecorder recorder(file, SessionState{1, 2, 60});
    fs::remove(file);
    recorder.observe({1, 2, 60}, start);
    recorder.observe({1, 2, 60}, start + seconds(5));
    recorder.wait();
    recorder.flush();
    require(!fs::exists(file), "the stored session was written again");
  }

  {
    // The pedal starts with the limited volume. That is no change by the player.
    SessionRecorder recorder(file, SessionState{1, 2, 95});
    recorder.observe({1, 2, ardor::kMaxStartupVolume}, start);
    recorder.observe({1, 2, ardor::kMaxStartupVolume}, start + seconds(5));
    recorder.wait();
    require(!fs::exists(file), "the start limit replaced the stored volume");
    recorder.observe({1, 2, 95}, start + seconds(6));
    recorder.flush();
    require(loadSession(file) == SessionState{1, 2, 95}, "a louder volume was not written");
  }

  {
    const auto previousDirectory = fs::current_path();
    fs::current_path(root);
    ardor::saveSession("relative.json", {1, 2, 3});
    fs::current_path(previousDirectory);
    require(loadSession(root / "relative.json") == SessionState{1, 2, 3}, "a path with no directory failed");
  }

  // A write failure must not stop the pedal, and must not repeat each cycle.
  { std::ofstream output(root / "blocked"); output << "x"; }
  bool failed = false;
  try { ardor::saveSession(root / "blocked" / "session.json", {}); }
  catch (const std::runtime_error&) { failed = true; }
  require(failed, "saveSession hid a write failure");
  SessionRecorder blocked(root / "blocked" / "session.json", std::nullopt);
  blocked.observe({1, 1, 1}, start);
  blocked.observe({1, 1, 1}, start + seconds(3));
  blocked.flush();

  fs::remove_all(root);
  std::cout << "pedal-session-store-smoke passed\n";
  return 0;
}
