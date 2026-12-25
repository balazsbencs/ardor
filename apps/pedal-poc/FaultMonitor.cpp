#include "FaultMonitor.h"

namespace ardor {

FaultAction FaultMonitor::observe(std::uint64_t engine, std::uint64_t nonFiniteBlocks,
                                  std::uint64_t backendFaults, Clock::time_point now)
{
  const auto newNonFinite = nonFiniteBlocks_.observe(engine, nonFiniteBlocks);
  const auto newBackend = backendFaults_.observe(engine, backendFaults);
  if (newNonFinite == 0 && newBackend == 0) return FaultAction::None;
  std::erase_if(reloads_, [&](Clock::time_point reload) { return now - reload >= kWindow; });
  if (reloads_.size() >= static_cast<std::size_t>(kMaxReloads)) return FaultAction::StayBypassed;
  return FaultAction::Reload;
}

void FaultMonitor::reloadSubmitted(Clock::time_point now)
{
  reloads_.push_back(now);
}

void FaultMonitor::presetChanged()
{
  reloads_.clear();
}

} // namespace ardor
