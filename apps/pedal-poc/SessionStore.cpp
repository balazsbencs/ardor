#include "SessionStore.h"

#include "preset/DurableFile.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <exception>
#include <fstream>
#include <iostream>
#include <utility>

namespace ardor {
namespace {

std::optional<int> readInteger(const nlohmann::json& document, const char* key, int maximum)
{
  const auto value = document.find(key);
  if (value == document.end() || !value->is_number_unsigned()) return std::nullopt;
  const auto number = value->get<std::uint64_t>();
  if (number > static_cast<std::uint64_t>(maximum)) return std::nullopt;
  return static_cast<int>(number);
}

} // namespace

std::optional<SessionState> loadSession(const std::filesystem::path& file)
{
  std::ifstream input(file);
  if (!input) return std::nullopt;
  const auto document = nlohmann::json::parse(input, nullptr, false);
  if (!document.is_object()) return std::nullopt;
  const auto bank = readInteger(document, "bank", 99);
  const auto slot = readInteger(document, "slot", 3);
  const auto masterVolume = readInteger(document, "masterVolume", 100);
  if (!bank || !slot || !masterVolume) return std::nullopt;
  if (document.contains("dryStart") && !document["dryStart"].is_boolean()) return std::nullopt;
  return SessionState{*bank, *slot, *masterVolume, document.value("dryStart", false)};
}

void saveSession(const std::filesystem::path& file, const SessionState& state)
{
  const nlohmann::json document{
    {"bank", state.bank}, {"slot", state.slot}, {"masterVolume", state.masterVolume},
    {"dryStart", state.dryStart},
  };
  replaceFileDurably(file, document.dump(2) + '\n');
}

SessionRecorder::SessionRecorder(std::filesystem::path file, std::optional<SessionState> stored)
  : file_(std::move(file)), stored_(stored)
{
  if (stored_) stored_->masterVolume = std::min(stored_->masterVolume, kMaxStartupVolume);
}

SessionRecorder::~SessionRecorder()
{
  wait();
}

void SessionRecorder::observe(const SessionState& state, Clock::time_point now)
{
  if (state == stored_) {
    pending_.reset();
    return;
  }
  if (state != pending_) {
    pending_ = state;
    changedAt_ = now;
    return;
  }
  if (now - changedAt_ < kQuietPeriod) return;
  if (write_.valid() && write_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
  startWrite();
}

void SessionRecorder::wait()
{
  if (write_.valid()) write_.wait();
}

void SessionRecorder::flush()
{
  wait();
  if (pending_) startWrite();
  wait();
}

void SessionRecorder::startWrite()
{
  // A failed write also counts as stored. The next change tries again, so a full
  // or damaged card does not give an endless series of writes.
  stored_ = std::exchange(pending_, std::nullopt);
  const auto write = [file = file_, state = *stored_] {
    try {
      saveSession(file, state);
    } catch (const std::exception& error) {
      std::cerr << "Could not save the session: " << error.what() << "\n";
    }
  };
  try {
    write_ = std::async(std::launch::async, write);
  } catch (const std::exception& error) {
    // Each thread locks its stack in memory, so the start can fail when memory is
    // short. The audio must continue without the stored session.
    std::cerr << "Could not start the session write: " << error.what() << "\n";
  }
}

} // namespace ardor
