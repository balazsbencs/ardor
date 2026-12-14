#pragma once

#include <filesystem>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

namespace ardor {

struct AssetVersion {
  std::filesystem::path path;
  std::filesystem::file_time_type modified;
  std::uintmax_t bytes;
  bool operator==(const AssetVersion&) const = default;
};

inline std::optional<AssetVersion> assetVersion(const std::filesystem::path& path)
{
  std::error_code ec;
  auto canonical = std::filesystem::canonical(path, ec);
  if (ec) return {};
  const auto modified = std::filesystem::last_write_time(canonical, ec);
  if (ec) return {};
  const auto bytes = std::filesystem::file_size(canonical, ec);
  if (ec) return {};
  return AssetVersion{std::move(canonical), modified, bytes};
}

// Preparation threads only. Cache immutable inputs, never live processor
// history. Keep disk reads and DSP construction outside the cache lock.
template<class Key, class Value, std::size_t Capacity = 4>
class PreparedAssetCache {
public:
  std::shared_ptr<const Value> find(const Key& key)
  {
    std::lock_guard lock(mutex_);
    for (auto it = entries_.begin(); it != entries_.end(); ++it) {
      if (it->first != key) continue;
      entries_.splice(entries_.begin(), entries_, it);
      return entries_.front().second;
    }
    return {};
  }

  void insert(Key key, std::shared_ptr<const Value> value)
  {
    std::lock_guard lock(mutex_);
    entries_.emplace_front(std::move(key), std::move(value));
    if (entries_.size() > Capacity) entries_.pop_back();
  }

private:
  std::mutex mutex_;
  std::list<std::pair<Key, std::shared_ptr<const Value>>> entries_;
};

// Exact normalized samples account for resampling, truncation and the
// reverb split. Keep input history and FFT workspaces private to each engine.
template<class Prepare>
auto cachedImpulse(const std::vector<float>& impulse, std::size_t frames,
                   Prepare prepare, bool cacheable = true)
{
  using Spectra = decltype(prepare());
  using Key = std::pair<std::size_t, std::vector<float>>;
  static PreparedAssetCache<Key, Spectra, 8> cache;
  std::optional<Key> key;
  if (cacheable && !impulse.empty() && impulse.size() <= 262144 && frames <= 4096) {
    key.emplace(frames, impulse);
    if (auto hit = cache.find(*key)) return hit;
  }
  auto spectra = std::make_shared<const Spectra>(prepare());
  if (key) cache.insert(std::move(*key), spectra);
  return spectra;
}

} // namespace ardor
