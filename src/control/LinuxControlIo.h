#pragma once

#include "control/Midi.h"

#include <filesystem>
#include <string>
#include <string_view>

namespace ardor {

class LinuxMidiInput {
public:
  ~LinuxMidiInput();

  bool open(const std::filesystem::path& path, std::string& error);
  bool poll(MidiMessage& message);
  void close();

private:
  int fd_ = -1;
  MidiStreamParser parser_;
};

class LinuxExpressionInput {
public:
  ~LinuxExpressionInput();

  // Accepts either an IIO device directory or its in_voltage0_raw file.
  bool open(const std::filesystem::path& path, std::string& error);
  bool readRaw(int& raw);
  void close();

  // Finds a matching IIO device under `root` exposing `in_voltage0_raw`.
  // When `deviceName` is empty, matches the TI ADS1115/ADS1015 driver
  // ("ads1115" or "ads1015", since Linux's ti-ads1015 driver reports name
  // "ads1015" for ADS1115 chips as well).
  static std::filesystem::path findIioDevice(
    std::string_view deviceName = {},
    const std::filesystem::path& root = "/sys/bus/iio/devices");

private:
  int fd_ = -1;
};

} // namespace ardor
