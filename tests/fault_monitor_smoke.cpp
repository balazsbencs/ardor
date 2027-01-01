#include "FaultMonitor.h"

#include <chrono>
#include <cstdint>
#include <iostream>
#include <stdexcept>

namespace {

using ardor::FaultAction;
using std::chrono::seconds;

void require(bool condition, const char* message)
{
  if (!condition) throw std::runtime_error(message);
}

const ardor::FaultMonitor::Clock::time_point kStart{};
std::uint64_t engine(int index) { return static_cast<std::uint64_t>(index) + 1; }

void healthyEngineNeedsNoAction()
{
  ardor::FaultMonitor monitor;
  for (int second = 0; second < 10; ++second) {
    require(monitor.observe(engine(0), 0, 0, kStart + seconds(second)) == FaultAction::None,
            "a healthy engine needs no action");
  }
}

void eachFaultGivesOneReload()
{
  ardor::FaultMonitor monitor;
  require(monitor.observe(engine(0), 1, 0, kStart) == FaultAction::Reload, "a bad block needs a reload");
  require(monitor.observe(engine(0), 1, 0, kStart + seconds(1)) == FaultAction::None,
          "one fault must not give a second reload");
  require(monitor.observe(engine(1), 0, 0, kStart + seconds(2)) == FaultAction::None,
          "a clean engine needs no action");
  require(monitor.observe(engine(1), 0, 1, kStart + seconds(3)) == FaultAction::Reload,
          "a model fault needs a reload");
}

void newEngineWithSameCountIsAFault()
{
  ardor::FaultMonitor monitor;
  require(monitor.observe(engine(0), 1, 0, kStart) == FaultAction::Reload, "first fault");
  require(monitor.observe(engine(1), 1, 0, kStart + seconds(1)) == FaultAction::Reload,
          "a new engine with the same count has a new fault");
}

void repeatedFaultsStopTheReloads()
{
  ardor::FaultMonitor monitor;
  for (int attempt = 0; attempt < ardor::FaultMonitor::kMaxReloads; ++attempt) {
    require(monitor.observe(engine(attempt), 1, 0, kStart + seconds(attempt)) == FaultAction::Reload,
            "the first faults give a reload");
    monitor.reloadSubmitted(kStart + seconds(attempt));
  }
  require(monitor.observe(engine(5), 1, 0, kStart + seconds(5)) == FaultAction::StayBypassed,
          "too many faults must stop the reloads");
  require(monitor.observe(engine(5), 1, 0, kStart + seconds(6)) == FaultAction::None,
          "the message comes one time only");
  require(monitor.observe(engine(6), 1, 0, kStart + seconds(5) + ardor::FaultMonitor::kWindow) == FaultAction::Reload,
          "old reloads must not count");
}

void blockedFaultsShareOneAttempt()
{
  ardor::FaultMonitor monitor;
  for (int fault = 1; fault <= 4; ++fault) {
    require(monitor.observe(engine(0), fault, 0, kStart + seconds(fault)) == FaultAction::Reload,
            "a blocked reload must not spend an attempt");
  }
  monitor.reloadSubmitted(kStart + seconds(10));
  for (int attempt = 1; attempt <= 2; ++attempt) {
    const auto now = kStart + seconds(10 + attempt);
    require(monitor.observe(engine(attempt), 1, 0, now) == FaultAction::Reload, "missing attempt");
    monitor.reloadSubmitted(now);
  }
  require(monitor.observe(engine(3), 1, 0, kStart + seconds(13)) == FaultAction::StayBypassed,
          "three submissions must exhaust the budget");
}

void presetChangeStartsAgain()
{
  ardor::FaultMonitor monitor;
  for (int attempt = 0; attempt < ardor::FaultMonitor::kMaxReloads; ++attempt) {
    (void)monitor.observe(engine(attempt), 1, 0, kStart);
    monitor.reloadSubmitted(kStart);
  }
  monitor.presetChanged();
  require(monitor.observe(engine(5), 1, 0, kStart) == FaultAction::Reload,
          "another preset has its own limit");
}

} // namespace

int main()
{
  try {
    healthyEngineNeedsNoAction();
    eachFaultGivesOneReload();
    newEngineWithSameCountIsAFault();
    repeatedFaultsStopTheReloads();
    blockedFaultsShareOneAttempt();
    presetChangeStartsAgain();
  } catch (const std::exception& failure) {
    std::cerr << failure.what() << "\n";
    return 1;
  }
  return 0;
}
