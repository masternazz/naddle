#include <Windows.h>
#include <d3d10_1.h>
#include <d3d11.h>
#include <dxgi1_6.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/base.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <limits>
#include <mutex>
#include <naddle/capture/detail/frame_queue.hpp>
#include <naddle/capture/frame_source.hpp>
#include <naddle/capture/source_enumerator.hpp>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace naddle::capture {
namespace {

using Microsoft::WRL::ComPtr;
using winrt::Windows::Graphics::Capture::Direct3D11CaptureFrame;
using winrt::Windows::Graphics::Capture::Direct3D11CaptureFramePool;
using winrt::Windows::Graphics::Capture::GraphicsCaptureItem;
using winrt::Windows::Graphics::Capture::GraphicsCaptureSession;
using winrt::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice;
using winrt::Windows::Graphics::DirectX::DirectXPixelFormat;

class WinrtApartment final {
 public:
  WinrtApartment() : result_(RoInitialize(RO_INIT_MULTITHREADED)) {}
  ~WinrtApartment() {
    if (SUCCEEDED(result_)) {
      RoUninitialize();
    }
  }

  WinrtApartment(const WinrtApartment&) = delete;
  WinrtApartment& operator=(const WinrtApartment&) = delete;

  [[nodiscard]] bool available() const noexcept { return SUCCEEDED(result_); }

 private:
  HRESULT result_{};
};

struct ResolvedTarget {
  FrameSourceTargetKind kind{FrameSourceTargetKind::Display};
  std::uint64_t native_handle{};
  std::optional<std::uint32_t> display_adapter_index;
  HMONITOR nearest_monitor{};
};

struct AdapterChoice {
  ComPtr<IDXGIAdapter1> adapter;
  std::uint64_t luid{};
  std::string name;
};

struct DeviceBundle {
  ComPtr<ID3D11Device> device;
  ComPtr<ID3D11DeviceContext> context;
  IDirect3DDevice winrt_device{nullptr};
};

[[nodiscard]] std::string wide_to_utf8(const std::wstring_view input) {
  if (input.empty()) {
    return {};
  }
  if (input.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
    return "<name too long>";
  }
  const int size = static_cast<int>(input.size());
  const int required =
      WideCharToMultiByte(CP_UTF8, 0, input.data(), size, nullptr, 0, nullptr, nullptr);
  if (required <= 0) {
    return "<unavailable>";
  }
  std::string output(static_cast<std::size_t>(required), '\0');
  const int converted = WideCharToMultiByte(CP_UTF8, 0, input.data(), size, output.data(), required,
                                            nullptr, nullptr);
  return converted == required ? output : std::string{"<unavailable>"};
}

[[nodiscard]] std::string hresult_text(const HRESULT result) {
  char buffer[11]{};
  static_cast<void>(std::snprintf(buffer, sizeof(buffer), "0x%08lX",
                                  static_cast<unsigned long>(result)));
  return buffer;
}

[[nodiscard]] bool is_device_lost_result(const HRESULT result) noexcept {
  return result == DXGI_ERROR_DEVICE_REMOVED || result == DXGI_ERROR_DEVICE_RESET ||
         result == DXGI_ERROR_DEVICE_HUNG || result == DXGI_ERROR_DRIVER_INTERNAL_ERROR;
}

[[nodiscard]] std::string exception_message() {
  try {
    throw;
  } catch (const winrt::hresult_error& error) {
    const std::wstring_view message = error.message();
    if (message.empty()) {
      return "Windows Graphics Capture failed with " + hresult_text(error.code()) + '.';
    }
    return wide_to_utf8(message) + " (" + hresult_text(error.code()) + ')';
  } catch (const std::exception& error) {
    return error.what();
  } catch (...) {
    return "Windows Graphics Capture returned an unknown error.";
  }
}

[[nodiscard]] std::optional<HRESULT> current_exception_hresult() noexcept {
  try {
    throw;
  } catch (const winrt::hresult_error& error) {
    return error.code();
  } catch (...) {
    return std::nullopt;
  }
}

[[nodiscard]] std::optional<ResolvedTarget> resolve_target(const FrameSourceTarget& requested,
                                                           std::string& error) {
  if (requested.kind == FrameSourceTargetKind::Display) {
    const auto displays = enumerate_displays();
    const auto found = std::ranges::find(displays.sources, requested.source_id, &DisplaySource::id);
    if (found == displays.sources.end()) {
      error = "The display source ID is no longer present; enumerate displays again.";
      return std::nullopt;
    }
    return ResolvedTarget{
        .kind = requested.kind,
        .native_handle = found->native_handle,
        .display_adapter_index = found->adapter_index,
        .nearest_monitor = std::bit_cast<HMONITOR>(
            static_cast<std::uintptr_t>(found->native_handle)),
    };
  }

  const auto windows = enumerate_windows();
  const auto found = std::ranges::find(windows.sources, requested.source_id, &WindowSource::id);
  if (found == windows.sources.end()) {
    error = "The window source ID is no longer present; enumerate windows again.";
    return std::nullopt;
  }
  const HWND window =
      std::bit_cast<HWND>(static_cast<std::uintptr_t>(found->native_handle));
  if (window == nullptr || IsWindow(window) == FALSE) {
    error = "The selected window closed before capture started.";
    return std::nullopt;
  }
  return ResolvedTarget{
      .kind = requested.kind,
      .native_handle = found->native_handle,
      .display_adapter_index = std::nullopt,
      .nearest_monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST),
  };
}

[[nodiscard]] bool adapter_owns_monitor(IDXGIAdapter1& adapter, const HMONITOR monitor) {
  if (monitor == nullptr) {
    return false;
  }
  for (UINT index = 0;; ++index) {
    ComPtr<IDXGIOutput> output;
    const HRESULT result = adapter.EnumOutputs(index, &output);
    if (result == DXGI_ERROR_NOT_FOUND) {
      return false;
    }
    if (FAILED(result)) {
      return false;
    }
    DXGI_OUTPUT_DESC description{};
    if (SUCCEEDED(output->GetDesc(&description)) && description.Monitor == monitor) {
      return true;
    }
  }
}

[[nodiscard]] std::optional<AdapterChoice> choose_adapter(
    const ResolvedTarget& target, const std::optional<std::uint64_t> required_luid,
    std::string& error) {
  ComPtr<IDXGIFactory1> factory;
  HRESULT result = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
  if (FAILED(result)) {
    error = "DXGI adapter enumeration failed: " + hresult_text(result);
    return std::nullopt;
  }

  for (UINT index = 0;; ++index) {
    ComPtr<IDXGIAdapter1> adapter;
    result = factory->EnumAdapters1(index, &adapter);
    if (result == DXGI_ERROR_NOT_FOUND) {
      break;
    }
    if (FAILED(result)) {
      error = "DXGI adapter enumeration stopped: " + hresult_text(result);
      return std::nullopt;
    }
    DXGI_ADAPTER_DESC1 description{};
    if (FAILED(adapter->GetDesc1(&description)) ||
        (description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0) {
      continue;
    }
    const auto luid = std::bit_cast<std::uint64_t>(description.AdapterLuid);
    bool selected = required_luid.has_value() && luid == *required_luid;
    if (!required_luid.has_value()) {
      selected = target.display_adapter_index.has_value()
                     ? index == *target.display_adapter_index
                     : adapter_owns_monitor(*adapter.Get(), target.nearest_monitor);
    }
    if (selected) {
      return AdapterChoice{
          .adapter = std::move(adapter),
          .luid = luid,
          .name = wide_to_utf8(description.Description),
      };
    }
  }

  error = required_luid.has_value()
              ? "The required physical DXGI adapter LUID is unavailable."
              : "No physical DXGI adapter owns the selected capture target.";
  return std::nullopt;
}

[[nodiscard]] DeviceBundle create_device(const AdapterChoice& adapter) {
  DeviceBundle bundle;
  constexpr UINT base_flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
  D3D_FEATURE_LEVEL feature_level{};
  HRESULT result = D3D11CreateDevice(
      adapter.adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
      base_flags | D3D11_CREATE_DEVICE_VIDEO_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
      &bundle.device, &feature_level, &bundle.context);
  if (FAILED(result)) {
    result = D3D11CreateDevice(adapter.adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, base_flags,
                               nullptr, 0, D3D11_SDK_VERSION, &bundle.device, &feature_level,
                               &bundle.context);
  }
  winrt::check_hresult(result);

  ComPtr<ID3D10Multithread> multithread;
  if (SUCCEEDED(bundle.device.As(&multithread))) {
    multithread->SetMultithreadProtected(TRUE);
  }
  ComPtr<IDXGIDevice> dxgi_device;
  winrt::check_hresult(bundle.device.As(&dxgi_device));
  winrt::com_ptr<IInspectable> inspectable;
  winrt::check_hresult(CreateDirect3D11DeviceFromDXGIDevice(dxgi_device.Get(), inspectable.put()));
  bundle.winrt_device = inspectable.as<IDirect3DDevice>();
  return bundle;
}

[[nodiscard]] GraphicsCaptureItem create_capture_item(const ResolvedTarget& target) {
  const auto factory =
      winrt::get_activation_factory<GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
  GraphicsCaptureItem item{nullptr};
  if (target.kind == FrameSourceTargetKind::Window) {
    const HWND window =
        std::bit_cast<HWND>(static_cast<std::uintptr_t>(target.native_handle));
    winrt::check_hresult(factory->CreateForWindow(window, winrt::guid_of<GraphicsCaptureItem>(),
                                                  winrt::put_abi(item)));
  } else {
    const HMONITOR monitor =
        std::bit_cast<HMONITOR>(static_cast<std::uintptr_t>(target.native_handle));
    winrt::check_hresult(factory->CreateForMonitor(monitor, winrt::guid_of<GraphicsCaptureItem>(),
                                                   winrt::put_abi(item)));
  }
  return item;
}

[[nodiscard]] ComPtr<ID3D11Texture2D> copy_frame_texture(ID3D11Device& device,
                                                         ID3D11DeviceContext& context,
                                                         const Direct3D11CaptureFrame& frame,
                                                         const std::uint32_t width,
                                                         const std::uint32_t height) {
  const auto surface = frame.Surface();
  const auto access =
      surface.as<Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
  ComPtr<ID3D11Texture2D> source;
  winrt::check_hresult(access->GetInterface(IID_PPV_ARGS(&source)));

  D3D11_TEXTURE2D_DESC description{};
  source->GetDesc(&description);
  if (description.Format != DXGI_FORMAT_B8G8R8A8_UNORM || description.Width < width ||
      description.Height < height) {
    throw winrt::hresult_error(E_UNEXPECTED,
                               L"WGC returned an incompatible Direct3D surface.");
  }
  description.Width = width;
  description.Height = height;
  description.MipLevels = 1;
  description.ArraySize = 1;
  description.Usage = D3D11_USAGE_DEFAULT;
  description.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
  description.CPUAccessFlags = 0;
  description.MiscFlags = 0;

  ComPtr<ID3D11Texture2D> owned;
  winrt::check_hresult(device.CreateTexture2D(&description, nullptr, &owned));
  const D3D11_BOX content_box{
      .left = 0,
      .top = 0,
      .front = 0,
      .right = width,
      .bottom = height,
      .back = 1,
  };
  context.CopySubresourceRegion(owned.Get(), 0, 0, 0, 0, source.Get(), 0, &content_box);
  const HRESULT device_status = device.GetDeviceRemovedReason();
  if (FAILED(device_status)) {
    winrt::check_hresult(device_status);
  }
  return owned;
}

[[nodiscard]] std::int64_t capture_timestamp_nanoseconds(
    const Direct3D11CaptureFrame& frame) {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(frame.SystemRelativeTime()).count();
}

}  // namespace

class FrameSource::Impl final {
 public:
  explicit Impl(FrameSourceOptions options)
      : options_(std::move(options)), queue_(options_.queue_capacity) {}

  ~Impl() { stop(); }

  [[nodiscard]] bool start() {
    std::unique_lock lock(lifecycle_mutex_);
    if (queue_.stats().state == FrameSourceState::Running) {
      return true;
    }
    if (worker_.joinable()) {
      lock.unlock();
      worker_.join();
      lock.lock();
    }

    const std::string validation = validate_frame_source_options(options_);
    if (!validation.empty()) {
      queue_.begin_start();
      queue_.mark_failed(validation);
      return false;
    }

    startup_complete_ = false;
    startup_succeeded_ = false;
    active_.store(false, std::memory_order_release);
    queue_.begin_start();
    worker_ = std::jthread([this](const std::stop_token token) { run(token); });
    lifecycle_changed_.wait(lock, [this] { return startup_complete_; });
    return startup_succeeded_;
  }

  void stop() noexcept {
    active_.store(false, std::memory_order_release);
    worker_.request_stop();
    lifecycle_changed_.notify_all();
    if (worker_.joinable() && worker_.get_id() != std::this_thread::get_id()) {
      worker_.join();
    }
    queue_.mark_stopped();
  }

  [[nodiscard]] std::optional<GpuFrame> try_pop() { return queue_.try_pop(); }

  [[nodiscard]] std::optional<GpuFrame> wait_pop(const std::chrono::milliseconds timeout) {
    return queue_.wait_pop(timeout);
  }

  [[nodiscard]] FrameSourceStats stats() const { return queue_.stats(); }
  [[nodiscard]] std::string last_error() const { return queue_.last_error(); }

  [[nodiscard]] ComPtr<ID3D11Device> device() const {
    std::scoped_lock lock(callback_mutex_);
    return device_;
  }

 private:
  void signal_startup(const bool succeeded) {
    {
      std::scoped_lock lock(lifecycle_mutex_);
      startup_complete_ = true;
      startup_succeeded_ = succeeded;
    }
    lifecycle_changed_.notify_all();
  }

  void run(const std::stop_token stop_token) noexcept {
    const WinrtApartment apartment;
    if (!apartment.available()) {
      queue_.mark_failed("The GPU frame source could not initialize Windows Runtime.");
      signal_startup(false);
      return;
    }

    try {
      if (!GraphicsCaptureSession::IsSupported()) {
        queue_.mark_failed("Windows Graphics Capture is not supported on this system.");
        signal_startup(false);
        return;
      }

      std::string resolution_error;
      const auto target = resolve_target(options_.target, resolution_error);
      if (!target.has_value()) {
        queue_.mark_failed(std::move(resolution_error));
        signal_startup(false);
        return;
      }
      const auto adapter = choose_adapter(*target, options_.required_adapter_luid, resolution_error);
      if (!adapter.has_value()) {
        queue_.mark_failed(std::move(resolution_error));
        signal_startup(false);
        return;
      }

      DeviceBundle bundle = create_device(*adapter);
      {
        std::scoped_lock device_lock(callback_mutex_);
        device_ = std::move(bundle.device);
      }
      context_ = std::move(bundle.context);
      winrt_device_ = std::move(bundle.winrt_device);
      item_ = create_capture_item(*target);
      const auto initial_size = item_.Size();
      if (initial_size.Width <= 0 || initial_size.Height <= 0) {
        throw winrt::hresult_invalid_argument(L"The capture target has no drawable area.");
      }
      expected_width_ = static_cast<std::uint32_t>(initial_size.Width);
      expected_height_ = static_cast<std::uint32_t>(initial_size.Height);

      item_closed_token_ = item_.Closed(
          [this](const GraphicsCaptureItem&, const winrt::Windows::Foundation::IInspectable&) {
            on_target_closed();
          });
      pool_ = Direct3D11CaptureFramePool::CreateFreeThreaded(
          winrt_device_, DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, initial_size);
      frame_arrived_token_ = pool_.FrameArrived(
          [this](const Direct3D11CaptureFramePool& sender,
                 const winrt::Windows::Foundation::IInspectable&) { on_frame_arrived(sender); });
      session_ = pool_.CreateCaptureSession(item_);
      session_.IsCursorCaptureEnabled(options_.capture_cursor);
      // Hide the yellow outline Windows draws around captured content. Older Windows builds lack
      // the property and keep the outline, which is not a reason to fail capture.
      try {
        session_.IsBorderRequired(false);
      } catch (const winrt::hresult_error&) {
      }
      session_.StartCapture();

      queue_.mark_running(adapter->luid, adapter->name);
      active_.store(true, std::memory_order_release);
      signal_startup(true);

      // The item's Closed event is not delivered to this thread (it pumps no messages), so a
      // destroyed window is also detected by polling.
      const HWND window =
          target->kind == FrameSourceTargetKind::Window
              ? std::bit_cast<HWND>(static_cast<std::uintptr_t>(target->native_handle))
              : nullptr;
      std::unique_lock lock(lifecycle_mutex_);
      while (!lifecycle_changed_.wait_for(
                 lock, stop_token, std::chrono::milliseconds{200},
                 [this] { return !active_.load(std::memory_order_acquire); }) &&
             !stop_token.stop_requested()) {
        if (window != nullptr && IsWindow(window) == FALSE) {
          lock.unlock();
          on_target_closed();
          lock.lock();
        }
      }
      lock.unlock();
      release_capture_objects();
    } catch (...) {
      const std::string detail = exception_message();
      const auto exception_result = current_exception_hresult();
      const HRESULT device_result =
          device_ == nullptr ? S_OK : device_->GetDeviceRemovedReason();
      release_capture_objects();
      const bool device_lost =
          (exception_result.has_value() && is_device_lost_result(*exception_result)) ||
          is_device_lost_result(device_result);
      if (device_lost) {
        queue_.mark_device_lost("The capture D3D11 device was lost: " + detail);
      } else {
        queue_.mark_failed(detail);
      }
      active_.store(false, std::memory_order_release);

      bool startup_was_complete = false;
      {
        std::scoped_lock lock(lifecycle_mutex_);
        startup_was_complete = startup_complete_;
      }
      if (!startup_was_complete) {
        signal_startup(false);
      }
      lifecycle_changed_.notify_all();
    }
  }

  void on_target_closed() noexcept {
    if (!active_.exchange(false, std::memory_order_acq_rel)) {
      return;
    }
    queue_.mark_target_closed("The selected capture target closed.");
    lifecycle_changed_.notify_all();
  }

  void on_frame_arrived(const Direct3D11CaptureFramePool& sender) noexcept {
    std::scoped_lock callback_lock(callback_mutex_);
    if (!active_.load(std::memory_order_acquire)) {
      return;
    }

    try {
      const auto frame = sender.TryGetNextFrame();
      if (frame == nullptr) {
        return;
      }
      const auto content_size = frame.ContentSize();
      if (content_size.Width <= 0 || content_size.Height <= 0) {
        frame.Close();
        return;
      }

      const auto width = static_cast<std::uint32_t>(content_size.Width);
      const auto height = static_cast<std::uint32_t>(content_size.Height);
      const bool resized = width != expected_width_ || height != expected_height_;
      GpuFrame queued_frame{
          .width = width,
          .height = height,
          .pixel_format = FramePixelFormat::Bgra8Unorm,
          .monotonic_timestamp_nanoseconds = capture_timestamp_nanoseconds(frame),
          .content_size_changed = resized,
          .texture = copy_frame_texture(*device_.Get(), *context_.Get(), frame, width, height),
      };
      frame.Close();
      static_cast<void>(queue_.push(std::move(queued_frame)));

      if (resized && active_.load(std::memory_order_acquire)) {
        expected_width_ = width;
        expected_height_ = height;
        sender.Recreate(winrt_device_, DirectXPixelFormat::B8G8R8A8UIntNormalized, 2,
                        content_size);
      }
    } catch (...) {
      const std::string detail = exception_message();
      const auto exception_result = current_exception_hresult();
      const HRESULT device_result =
          device_ == nullptr ? S_OK : device_->GetDeviceRemovedReason();
      active_.store(false, std::memory_order_release);
      if ((exception_result.has_value() && is_device_lost_result(*exception_result)) ||
          is_device_lost_result(device_result)) {
        queue_.mark_device_lost("The capture D3D11 device was lost: " + detail);
      } else {
        queue_.mark_failed(detail);
      }
      lifecycle_changed_.notify_all();
    }
  }

  void release_capture_objects() noexcept {
    try {
      if (pool_ != nullptr) {
        pool_.FrameArrived(frame_arrived_token_);
      }
      if (item_ != nullptr) {
        item_.Closed(item_closed_token_);
      }
    } catch (...) {
    }

    std::scoped_lock callback_lock(callback_mutex_);
    try {
      if (session_ != nullptr) {
        session_.Close();
      }
      if (pool_ != nullptr) {
        pool_.Close();
      }
    } catch (...) {
    }
    session_ = nullptr;
    pool_ = nullptr;
    item_ = nullptr;
    winrt_device_ = nullptr;
    context_.Reset();
    device_.Reset();
  }

  FrameSourceOptions options_;
  detail::FrameQueue queue_;
  mutable std::mutex lifecycle_mutex_;
  std::condition_variable_any lifecycle_changed_;
  std::jthread worker_;
  std::atomic_bool active_{};
  bool startup_complete_{};
  bool startup_succeeded_{};

  mutable std::mutex callback_mutex_;
  ComPtr<ID3D11Device> device_;
  ComPtr<ID3D11DeviceContext> context_;
  IDirect3DDevice winrt_device_{nullptr};
  GraphicsCaptureItem item_{nullptr};
  Direct3D11CaptureFramePool pool_{nullptr};
  GraphicsCaptureSession session_{nullptr};
  winrt::event_token item_closed_token_{};
  winrt::event_token frame_arrived_token_{};
  std::uint32_t expected_width_{};
  std::uint32_t expected_height_{};
};

FrameSource::FrameSource(FrameSourceOptions options)
    : impl_(std::make_unique<Impl>(std::move(options))) {}

FrameSource::~FrameSource() = default;

bool FrameSource::start() {
  return impl_->start();
}

void FrameSource::stop() noexcept {
  impl_->stop();
}

std::optional<GpuFrame> FrameSource::try_pop() {
  return impl_->try_pop();
}

std::optional<GpuFrame> FrameSource::wait_pop(const std::chrono::milliseconds timeout) {
  return impl_->wait_pop(timeout);
}

FrameSourceStats FrameSource::stats() const {
  return impl_->stats();
}

std::string FrameSource::last_error() const {
  return impl_->last_error();
}

ComPtr<ID3D11Device> FrameSource::device() const {
  return impl_->device();
}

}  // namespace naddle::capture
