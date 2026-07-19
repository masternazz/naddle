#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace naddle::audio {

enum class EndpointDirection {
  render,
  capture,
};

enum class EndpointState {
  active,
  disabled,
  not_present,
  unplugged,
  unknown,
};

enum class EndpointRole {
  console,
  multimedia,
  communications,
};

enum class SampleEncoding {
  pcm_integer,
  ieee_float,
  unknown,
};

struct MixFormat {
  std::uint32_t sample_rate{};
  std::uint16_t channel_count{};
  std::uint16_t bits_per_sample{};
  std::uint16_t valid_bits_per_sample{};
  std::uint32_t channel_mask{};
  SampleEncoding encoding{SampleEncoding::unknown};
};

struct Endpoint {
  // Windows endpoint IDs are stable across enumeration order changes and are the only IDs that
  // should be persisted in user settings.
  std::string id;
  std::string name;
  EndpointDirection direction{EndpointDirection::render};
  EndpointState state{EndpointState::unknown};
  std::vector<EndpointRole> default_roles;
  std::optional<MixFormat> mix_format;
};

struct EndpointSnapshot {
  // Revision changes on every completed enumeration. Consumers should copy a snapshot instead of
  // retaining pointers to Endpoint entries across a device-change notification.
  std::uint64_t revision{};
  std::vector<Endpoint> endpoints;
  std::vector<std::string> warnings;
};

[[nodiscard]] const Endpoint* find_endpoint(const EndpointSnapshot& snapshot,
                                            std::string_view endpoint_id);
[[nodiscard]] bool is_default_for(const Endpoint& endpoint, EndpointRole role);
[[nodiscard]] std::string_view to_string(EndpointDirection direction);
[[nodiscard]] std::string_view to_string(EndpointState state);
[[nodiscard]] std::string_view to_string(EndpointRole role);
[[nodiscard]] std::string_view to_string(SampleEncoding encoding);

class EndpointEnumerator final {
 public:
  [[nodiscard]] EndpointSnapshot enumerate() const;
};

class EndpointWatcher final {
 public:
  using Callback = std::function<void(const EndpointSnapshot&)>;

  explicit EndpointWatcher(Callback callback);
  ~EndpointWatcher();

  EndpointWatcher(const EndpointWatcher&) = delete;
  EndpointWatcher& operator=(const EndpointWatcher&) = delete;
  EndpointWatcher(EndpointWatcher&&) = delete;
  EndpointWatcher& operator=(EndpointWatcher&&) = delete;

  // Starts a COM-owned worker that registers for device notifications. The callback receives an
  // initial snapshot, then a fresh immutable snapshot after every group of device changes.
  [[nodiscard]] bool start();
  void stop();
  [[nodiscard]] bool running() const;
  [[nodiscard]] EndpointSnapshot snapshot() const;
  [[nodiscard]] std::string last_error() const;

 private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace naddle::audio
