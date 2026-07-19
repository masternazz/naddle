#include <Windows.h>
#include <audioclient.h>
// clang-format off
// The Windows SDK's device-property header requires DEFINE_PROPERTYKEY first.
#include <propkeydef.h>
#include <functiondiscoverykeys_devpkey.h>
// clang-format on
#include <ksmedia.h>
#include <mmdeviceapi.h>
#include <propvarutil.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <iomanip>
#include <limits>
#include <mutex>
#include <naddle/audio/endpoints.hpp>
#include <ranges>
#include <sstream>
#include <thread>
#include <tuple>
#include <utility>

namespace naddle::audio {
namespace {

using Microsoft::WRL::ComPtr;

std::atomic<std::uint64_t> next_revision{1};

class ComApartment final {
 public:
  ComApartment() : result_(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
  ~ComApartment() {
    if (result_ == S_OK || result_ == S_FALSE) {
      CoUninitialize();
    }
  }

  ComApartment(const ComApartment&) = delete;
  ComApartment& operator=(const ComApartment&) = delete;

  [[nodiscard]] bool available() const {
    return SUCCEEDED(result_) || result_ == RPC_E_CHANGED_MODE;
  }

 private:
  HRESULT result_{};
};

[[nodiscard]] std::string wide_to_utf8(const std::wstring_view input) {
  if (input.empty()) {
    return {};
  }
  if (input.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
    return "<name too long>";
  }

  const int input_size = static_cast<int>(input.size());
  const int required = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, input.data(), input_size,
                                           nullptr, 0, nullptr, nullptr);
  if (required <= 0) {
    return "<unavailable>";
  }

  std::string output(static_cast<std::size_t>(required), '\0');
  if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, input.data(), input_size, output.data(),
                          required, nullptr, nullptr) <= 0) {
    return "<unavailable>";
  }
  return output;
}

[[nodiscard]] std::string format_hresult(const HRESULT result) {
  std::ostringstream output;
  output << "0x" << std::hex << std::uppercase << std::setw(8) << std::setfill('0')
         << static_cast<std::uint32_t>(result);
  return output.str();
}

[[nodiscard]] EndpointState endpoint_state(const DWORD state) {
  if ((state & DEVICE_STATE_ACTIVE) != 0) {
    return EndpointState::active;
  }
  if ((state & DEVICE_STATE_DISABLED) != 0) {
    return EndpointState::disabled;
  }
  if ((state & DEVICE_STATE_NOTPRESENT) != 0) {
    return EndpointState::not_present;
  }
  if ((state & DEVICE_STATE_UNPLUGGED) != 0) {
    return EndpointState::unplugged;
  }
  return EndpointState::unknown;
}

[[nodiscard]] EDataFlow data_flow(const EndpointDirection direction) {
  return direction == EndpointDirection::render ? eRender : eCapture;
}

[[nodiscard]] ERole endpoint_role(const EndpointRole role) {
  switch (role) {
    case EndpointRole::console:
      return eConsole;
    case EndpointRole::communications:
      return eCommunications;
    case EndpointRole::multimedia:
    default:
      return eMultimedia;
  }
}

[[nodiscard]] std::optional<std::string> device_id(IMMDevice* device) {
  LPWSTR allocated_id = nullptr;
  if (FAILED(device->GetId(&allocated_id)) || allocated_id == nullptr) {
    return std::nullopt;
  }

  const std::string id = wide_to_utf8(allocated_id);
  CoTaskMemFree(allocated_id);
  return id;
}

[[nodiscard]] std::string friendly_name(IMMDevice* device) {
  ComPtr<IPropertyStore> properties;
  if (FAILED(device->OpenPropertyStore(STGM_READ, &properties))) {
    return "Unnamed audio device";
  }

  PROPVARIANT value;
  PropVariantInit(&value);
  const HRESULT result = properties->GetValue(PKEY_Device_FriendlyName, &value);
  std::string name = "Unnamed audio device";
  if (SUCCEEDED(result) && value.vt == VT_LPWSTR && value.pwszVal != nullptr) {
    name = wide_to_utf8(value.pwszVal);
  }
  PropVariantClear(&value);
  return name;
}

[[nodiscard]] SampleEncoding encoding_for(const WAVEFORMATEX& format,
                                          const WAVEFORMATEXTENSIBLE* extensible) {
  if (format.wFormatTag == WAVE_FORMAT_PCM) {
    return SampleEncoding::pcm_integer;
  }
  if (format.wFormatTag == WAVE_FORMAT_IEEE_FLOAT) {
    return SampleEncoding::ieee_float;
  }
  if (extensible != nullptr) {
    if (IsEqualGUID(extensible->SubFormat, KSDATAFORMAT_SUBTYPE_PCM)) {
      return SampleEncoding::pcm_integer;
    }
    if (IsEqualGUID(extensible->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT)) {
      return SampleEncoding::ieee_float;
    }
  }
  return SampleEncoding::unknown;
}

[[nodiscard]] MixFormat convert_mix_format(const WAVEFORMATEX& format) {
  WAVEFORMATEXTENSIBLE extensible_storage{};
  const WAVEFORMATEXTENSIBLE* extensible = nullptr;
  if (format.wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
      format.cbSize >= sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX)) {
    // GetMixFormat allocates sizeof(WAVEFORMATEX) + cbSize bytes. Copying avoids retaining or
    // exposing an SDK-owned pointer and keeps the public interface independent of Windows types.
    std::memcpy(&extensible_storage, &format, sizeof(extensible_storage));
    extensible = &extensible_storage;
  }

  return MixFormat{
      .sample_rate = format.nSamplesPerSec,
      .channel_count = format.nChannels,
      .bits_per_sample = format.wBitsPerSample,
      .valid_bits_per_sample =
          extensible != nullptr ? extensible->Samples.wValidBitsPerSample : format.wBitsPerSample,
      .channel_mask = extensible != nullptr ? extensible->dwChannelMask : 0,
      .encoding = encoding_for(format, extensible),
  };
}

[[nodiscard]] std::optional<MixFormat> endpoint_mix_format(IMMDevice* device) {
  ComPtr<IAudioClient> client;
  if (FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client))) {
    return std::nullopt;
  }

  WAVEFORMATEX* allocated_format = nullptr;
  if (FAILED(client->GetMixFormat(&allocated_format)) || allocated_format == nullptr) {
    return std::nullopt;
  }

  const MixFormat result = convert_mix_format(*allocated_format);
  CoTaskMemFree(allocated_format);
  return result;
}

struct DefaultEndpoint {
  EndpointDirection direction;
  EndpointRole role;
  std::string id;
};

[[nodiscard]] std::vector<DefaultEndpoint> enumerate_defaults(IMMDeviceEnumerator* enumerator) {
  std::vector<DefaultEndpoint> defaults;
  constexpr EndpointDirection directions[] = {EndpointDirection::render,
                                              EndpointDirection::capture};
  constexpr EndpointRole roles[] = {EndpointRole::console, EndpointRole::multimedia,
                                    EndpointRole::communications};

  for (const auto direction : directions) {
    for (const auto role : roles) {
      ComPtr<IMMDevice> device;
      if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(data_flow(direction), endpoint_role(role),
                                                        &device))) {
        if (const auto id = device_id(device.Get())) {
          defaults.push_back(DefaultEndpoint{direction, role, *id});
        }
      }
    }
  }
  return defaults;
}

void append_direction(EndpointSnapshot& snapshot, IMMDeviceEnumerator* enumerator,
                      const EndpointDirection direction,
                      const std::vector<DefaultEndpoint>& defaults) {
  ComPtr<IMMDeviceCollection> collection;
  const HRESULT enum_result =
      enumerator->EnumAudioEndpoints(data_flow(direction), DEVICE_STATEMASK_ALL, &collection);
  if (FAILED(enum_result)) {
    snapshot.warnings.push_back(std::string("Could not enumerate ") +
                                std::string(to_string(direction)) + " endpoints (" +
                                format_hresult(enum_result) + ").");
    return;
  }

  UINT count = 0;
  if (FAILED(collection->GetCount(&count))) {
    snapshot.warnings.push_back("Could not read an audio endpoint count.");
    return;
  }

  for (UINT index = 0; index < count; ++index) {
    ComPtr<IMMDevice> device;
    if (FAILED(collection->Item(index, &device))) {
      snapshot.warnings.push_back("An audio endpoint disappeared during enumeration.");
      continue;
    }

    const auto id = device_id(device.Get());
    if (!id) {
      snapshot.warnings.push_back("An audio endpoint did not expose a stable ID.");
      continue;
    }

    DWORD raw_state = 0;
    const EndpointState state = SUCCEEDED(device->GetState(&raw_state)) ? endpoint_state(raw_state)
                                                                        : EndpointState::unknown;
    Endpoint endpoint{
        .id = *id,
        .name = friendly_name(device.Get()),
        .direction = direction,
        .state = state,
    };

    for (const auto& default_endpoint : defaults) {
      if (default_endpoint.direction == direction && default_endpoint.id == endpoint.id) {
        endpoint.default_roles.push_back(default_endpoint.role);
      }
    }
    if (state == EndpointState::active) {
      endpoint.mix_format = endpoint_mix_format(device.Get());
      if (!endpoint.mix_format) {
        snapshot.warnings.push_back("Mix format unavailable for " + endpoint.name + ".");
      }
    }
    snapshot.endpoints.push_back(std::move(endpoint));
  }
}

[[nodiscard]] EndpointSnapshot enumerate_with(IMMDeviceEnumerator* enumerator) {
  EndpointSnapshot snapshot;
  snapshot.revision = next_revision.fetch_add(1, std::memory_order_relaxed);
  const auto defaults = enumerate_defaults(enumerator);
  append_direction(snapshot, enumerator, EndpointDirection::render, defaults);
  append_direction(snapshot, enumerator, EndpointDirection::capture, defaults);
  std::ranges::sort(snapshot.endpoints, {}, [](const Endpoint& endpoint) {
    return std::tuple(endpoint.direction, endpoint.name, endpoint.id);
  });
  return snapshot;
}

struct WatcherState {
  mutable std::mutex mutex;
  std::condition_variable changed;
  bool stopping{};
  bool dirty{true};
  bool startup_complete{};
  bool registered{};
  EndpointSnapshot snapshot;
  std::string error;
  EndpointWatcher::Callback callback;
};

class NotificationClient final : public IMMNotificationClient {
 public:
  explicit NotificationClient(std::shared_ptr<WatcherState> state) : state_(std::move(state)) {}

  ULONG STDMETHODCALLTYPE AddRef() override {
    return references_.fetch_add(1, std::memory_order_relaxed) + 1;
  }

  ULONG STDMETHODCALLTYPE Release() override {
    const ULONG remaining = references_.fetch_sub(1, std::memory_order_acq_rel) - 1;
    if (remaining == 0) {
      delete this;
    }
    return remaining;
  }

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID interface_id, void** object) override {
    if (object == nullptr) {
      return E_POINTER;
    }
    if (interface_id == __uuidof(IUnknown) || interface_id == __uuidof(IMMNotificationClient)) {
      *object = static_cast<IMMNotificationClient*>(this);
      AddRef();
      return S_OK;
    }
    *object = nullptr;
    return E_NOINTERFACE;
  }

  HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow, ERole, LPCWSTR) override {
    signal();
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override {
    signal();
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override {
    signal();
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override {
    signal();
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override {
    signal();
    return S_OK;
  }

 private:
  ~NotificationClient() = default;

  void signal() {
    const auto state = state_;
    {
      std::lock_guard lock(state->mutex);
      if (state->stopping) {
        return;
      }
      state->dirty = true;
    }
    state->changed.notify_one();
  }

  std::atomic<ULONG> references_{1};
  std::shared_ptr<WatcherState> state_;
};

}  // namespace

const Endpoint* find_endpoint(const EndpointSnapshot& snapshot,
                              const std::string_view endpoint_id) {
  const auto found = std::ranges::find(snapshot.endpoints, endpoint_id, &Endpoint::id);
  return found == snapshot.endpoints.end() ? nullptr : &*found;
}

bool is_default_for(const Endpoint& endpoint, const EndpointRole role) {
  return std::ranges::find(endpoint.default_roles, role) != endpoint.default_roles.end();
}

std::string_view to_string(const EndpointDirection direction) {
  return direction == EndpointDirection::render ? "render" : "capture";
}

std::string_view to_string(const EndpointState state) {
  switch (state) {
    case EndpointState::active:
      return "active";
    case EndpointState::disabled:
      return "disabled";
    case EndpointState::not_present:
      return "not present";
    case EndpointState::unplugged:
      return "unplugged";
    case EndpointState::unknown:
    default:
      return "unknown";
  }
}

std::string_view to_string(const EndpointRole role) {
  switch (role) {
    case EndpointRole::console:
      return "console";
    case EndpointRole::communications:
      return "communications";
    case EndpointRole::multimedia:
    default:
      return "multimedia";
  }
}

std::string_view to_string(const SampleEncoding encoding) {
  switch (encoding) {
    case SampleEncoding::pcm_integer:
      return "PCM";
    case SampleEncoding::ieee_float:
      return "float";
    case SampleEncoding::unknown:
    default:
      return "unknown";
  }
}

EndpointSnapshot EndpointEnumerator::enumerate() const {
  EndpointSnapshot snapshot;
  ComApartment apartment;
  if (!apartment.available()) {
    snapshot.revision = next_revision.fetch_add(1, std::memory_order_relaxed);
    snapshot.warnings.emplace_back("COM initialization failed while enumerating audio endpoints.");
    return snapshot;
  }

  ComPtr<IMMDeviceEnumerator> enumerator;
  const HRESULT result = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                          IID_PPV_ARGS(&enumerator));
  if (FAILED(result)) {
    snapshot.revision = next_revision.fetch_add(1, std::memory_order_relaxed);
    snapshot.warnings.push_back("Could not create the Windows audio device enumerator (" +
                                format_hresult(result) + ").");
    return snapshot;
  }
  return enumerate_with(enumerator.Get());
}

class EndpointWatcher::Impl final {
 public:
  explicit Impl(Callback callback) : state_(std::make_shared<WatcherState>()) {
    state_->callback = std::move(callback);
  }

  ~Impl() {
    stop();
  }

  bool start() {
    std::unique_lock lock(state_->mutex);
    if (worker_.joinable()) {
      return state_->registered;
    }

    state_->stopping = false;
    state_->dirty = true;
    state_->startup_complete = false;
    state_->registered = false;
    state_->error.clear();
    worker_ = std::thread([state = state_] { worker_main(std::move(state)); });
    state_->changed.wait(lock, [this] { return state_->startup_complete; });
    const bool registered = state_->registered;
    lock.unlock();
    if (!registered && worker_.joinable()) {
      worker_.join();
    }
    return registered;
  }

  void stop() {
    {
      std::lock_guard lock(state_->mutex);
      state_->stopping = true;
    }
    state_->changed.notify_all();
    if (worker_.joinable()) {
      worker_.join();
    }
    std::lock_guard lock(state_->mutex);
    state_->registered = false;
  }

  [[nodiscard]] bool running() const {
    std::lock_guard lock(state_->mutex);
    return state_->registered && !state_->stopping;
  }

  [[nodiscard]] EndpointSnapshot snapshot() const {
    std::lock_guard lock(state_->mutex);
    return state_->snapshot;
  }

  [[nodiscard]] std::string last_error() const {
    std::lock_guard lock(state_->mutex);
    return state_->error;
  }

 private:
  static void fail_startup(const std::shared_ptr<WatcherState>& state, std::string error) {
    {
      std::lock_guard lock(state->mutex);
      state->error = std::move(error);
      state->startup_complete = true;
    }
    state->changed.notify_all();
  }

  static void worker_main(std::shared_ptr<WatcherState> state) {
    ComApartment apartment;
    if (!apartment.available()) {
      fail_startup(state, "COM initialization failed in the audio endpoint watcher.");
      return;
    }

    ComPtr<IMMDeviceEnumerator> enumerator;
    const HRESULT create_result = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr,
                                                   CLSCTX_ALL, IID_PPV_ARGS(&enumerator));
    if (FAILED(create_result)) {
      fail_startup(state, "Could not create the audio endpoint watcher (" +
                              format_hresult(create_result) + ").");
      return;
    }

    ComPtr<IMMNotificationClient> notifications;
    notifications.Attach(new NotificationClient(state));
    const HRESULT register_result =
        enumerator->RegisterEndpointNotificationCallback(notifications.Get());
    if (FAILED(register_result)) {
      fail_startup(state, "Could not register for audio device changes (" +
                              format_hresult(register_result) + ").");
      return;
    }

    {
      std::lock_guard lock(state->mutex);
      state->dirty = false;
    }
    EndpointSnapshot initial_snapshot = enumerate_with(enumerator.Get());
    Callback initial_callback;
    {
      std::lock_guard lock(state->mutex);
      state->registered = true;
      state->snapshot = initial_snapshot;
      initial_callback = state->callback;
    }
    if (initial_callback) {
      try {
        initial_callback(initial_snapshot);
      } catch (...) {
        std::lock_guard lock(state->mutex);
        state->error = "The audio endpoint callback threw an exception.";
      }
    }
    {
      std::lock_guard lock(state->mutex);
      state->startup_complete = true;
    }
    state->changed.notify_all();

    for (;;) {
      {
        std::unique_lock lock(state->mutex);
        state->changed.wait(lock, [&state] { return state->dirty || state->stopping; });
        if (state->stopping) {
          break;
        }
        state->dirty = false;
      }

      EndpointSnapshot fresh_snapshot = enumerate_with(enumerator.Get());
      Callback callback;
      {
        std::lock_guard lock(state->mutex);
        state->snapshot = fresh_snapshot;
        callback = state->callback;
      }
      if (callback) {
        try {
          callback(fresh_snapshot);
        } catch (...) {
          std::lock_guard lock(state->mutex);
          state->error = "The audio endpoint callback threw an exception.";
        }
      }
    }

    enumerator->UnregisterEndpointNotificationCallback(notifications.Get());
    std::lock_guard lock(state->mutex);
    state->registered = false;
  }

  std::shared_ptr<WatcherState> state_;
  std::thread worker_;
};

EndpointWatcher::EndpointWatcher(Callback callback)
    : impl_(std::make_unique<Impl>(std::move(callback))) {}
EndpointWatcher::~EndpointWatcher() = default;

bool EndpointWatcher::start() {
  return impl_->start();
}

void EndpointWatcher::stop() {
  impl_->stop();
}

bool EndpointWatcher::running() const {
  return impl_->running();
}

EndpointSnapshot EndpointWatcher::snapshot() const {
  return impl_->snapshot();
}

std::string EndpointWatcher::last_error() const {
  return impl_->last_error();
}

}  // namespace naddle::audio
