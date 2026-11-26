#include <Windows.h>
#include <d3d11.h>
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
#include <deque>
#include <exception>
#include <mutex>
#include <naddle/capture/frame_probe.hpp>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>

namespace naddle::capture {
namespace {

using Microsoft::WRL::ComPtr;
using winrt::Windows::Graphics::Capture::Direct3D11CaptureFramePool;
using winrt::Windows::Graphics::Capture::GraphicsCaptureItem;
using winrt::Windows::Graphics::Capture::GraphicsCaptureSession;
using winrt::Windows::Graphics::DirectX::DirectXPixelFormat;
using winrt::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice;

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

  [[nodiscard]] bool available() const noexcept {
    return SUCCEEDED(result_);
  }

 private:
  HRESULT result_{};
};

[[nodiscard]] IDirect3DDevice create_direct3d_device() {
  constexpr UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
  ComPtr<ID3D11Device> d3d_device;
  D3D_FEATURE_LEVEL selected_level{};
  HRESULT result = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, nullptr, 0,
                                     D3D11_SDK_VERSION, &d3d_device, &selected_level, nullptr);
  if (FAILED(result)) {
    result = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, nullptr, 0,
                               D3D11_SDK_VERSION, &d3d_device, &selected_level, nullptr);
  }
  winrt::check_hresult(result);

  ComPtr<IDXGIDevice> dxgi_device;
  winrt::check_hresult(d3d_device.As(&dxgi_device));
  winrt::com_ptr<IInspectable> inspectable;
  winrt::check_hresult(CreateDirect3D11DeviceFromDXGIDevice(dxgi_device.Get(), inspectable.put()));
  return inspectable.as<IDirect3DDevice>();
}

[[nodiscard]] GraphicsCaptureItem create_capture_item(const CaptureTarget& target) {
  const auto factory =
      winrt::get_activation_factory<GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
  GraphicsCaptureItem item{nullptr};
  if (target.kind == CaptureTargetKind::window) {
    const HWND window = std::bit_cast<HWND>(static_cast<std::uintptr_t>(target.native_handle));
    if (window == nullptr || IsWindow(window) == FALSE) {
      throw winrt::hresult_invalid_argument(L"The selected window no longer exists.");
    }
    winrt::check_hresult(factory->CreateForWindow(window, winrt::guid_of<GraphicsCaptureItem>(),
                                                  winrt::put_abi(item)));
  } else {
    const HMONITOR monitor =
        std::bit_cast<HMONITOR>(static_cast<std::uintptr_t>(target.native_handle));
    if (monitor == nullptr) {
      throw winrt::hresult_invalid_argument(L"The selected display no longer exists.");
    }
    winrt::check_hresult(factory->CreateForMonitor(monitor, winrt::guid_of<GraphicsCaptureItem>(),
                                                   winrt::put_abi(item)));
  }
  return item;
}

[[nodiscard]] std::string exception_message() {
  try {
    throw;
  } catch (const winrt::hresult_error& error) {
    const std::wstring_view message = error.message();
    if (message.empty()) {
      return "Windows Graphics Capture returned an error.";
    }
    const int required = WideCharToMultiByte(
        CP_UTF8, 0, message.data(), static_cast<int>(message.size()), nullptr, 0, nullptr, nullptr);
    if (required <= 0) {
      return "Windows Graphics Capture returned an unreadable error.";
    }
    std::string converted(static_cast<std::size_t>(required), '\0');
    WideCharToMultiByte(CP_UTF8, 0, message.data(), static_cast<int>(message.size()),
                        converted.data(), required, nullptr, nullptr);
    return converted;
  } catch (const std::exception& error) {
    return error.what();
  } catch (...) {
    return "Unknown frame probe error.";
  }
}

}  // namespace

class FrameProbe::Impl final {
 public:
  explicit Impl(FrameProbeOptions options)
      : options_(std::move(options)),
        capacity_(std::max<std::size_t>(1, options_.queue_capacity)) {}

  ~Impl() {
    stop();
  }

  [[nodiscard]] bool start() {
    std::unique_lock state_lock(state_mutex_);
    if (running_) {
      return true;
    }
    if (worker_.joinable()) {
      state_lock.unlock();
      worker_.join();
      state_lock.lock();
    }

    startup_complete_ = false;
    startup_succeeded_ = false;
    last_error_.clear();
    {
      std::scoped_lock queue_lock(queue_mutex_);
      queue_.clear();
      received_ = 0;
      dropped_ = 0;
      last_width_ = 0;
      last_height_ = 0;
    }
    worker_ = std::jthread([this](const std::stop_token stop_token) { run(stop_token); });
    state_changed_.wait(state_lock, [this] { return startup_complete_; });
    return startup_succeeded_;
  }

  void stop() noexcept {
    {
      std::scoped_lock state_lock(state_mutex_);
      running_ = false;
    }
    worker_.request_stop();
    state_changed_.notify_all();
    queue_changed_.notify_all();
    if (worker_.joinable() && worker_.get_id() != std::this_thread::get_id()) {
      worker_.join();
    }
  }

  [[nodiscard]] std::optional<FrameProbeSample> try_pop() {
    std::scoped_lock queue_lock(queue_mutex_);
    return pop_locked();
  }

  [[nodiscard]] std::optional<FrameProbeSample> wait_pop(const std::chrono::milliseconds timeout) {
    std::unique_lock queue_lock(queue_mutex_);
    queue_changed_.wait_for(queue_lock, timeout, [this] {
      return !queue_.empty() || !running_.load(std::memory_order_acquire);
    });
    return pop_locked();
  }

  [[nodiscard]] FrameProbeStats stats() const {
    std::scoped_lock queue_lock(queue_mutex_);
    return FrameProbeStats{
        .received = received_,
        .dropped = dropped_,
        .queued = queue_.size(),
        .last_width = last_width_,
        .last_height = last_height_,
        .running = running_.load(std::memory_order_acquire),
    };
  }

  [[nodiscard]] std::string last_error() const {
    std::scoped_lock state_lock(state_mutex_);
    return last_error_;
  }

 private:
  void signal_startup(const bool succeeded, std::string error = {}) {
    {
      std::scoped_lock state_lock(state_mutex_);
      startup_succeeded_ = succeeded;
      startup_complete_ = true;
      running_.store(succeeded, std::memory_order_release);
      last_error_ = std::move(error);
    }
    state_changed_.notify_all();
    queue_changed_.notify_all();
  }

  void run(const std::stop_token stop_token) noexcept {
    const WinrtApartment apartment;
    if (!apartment.available()) {
      signal_startup(false, "The frame probe could not initialize Windows Runtime.");
      return;
    }

    try {
      if (!GraphicsCaptureSession::IsSupported()) {
        signal_startup(false, "Windows Graphics Capture is not supported on this system.");
        return;
      }

      device_ = create_direct3d_device();
      const GraphicsCaptureItem item = create_capture_item(options_.target);
      const auto initial_size = item.Size();
      if (initial_size.Width <= 0 || initial_size.Height <= 0) {
        release_capture_objects();
        signal_startup(false, "The selected capture target has no drawable area.");
        return;
      }

      expected_width_ = static_cast<std::uint32_t>(initial_size.Width);
      expected_height_ = static_cast<std::uint32_t>(initial_size.Height);
      pool_ = Direct3D11CaptureFramePool::CreateFreeThreaded(
          device_, DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, initial_size);
      frame_arrived_token_ = pool_.FrameArrived(
          [this](const Direct3D11CaptureFramePool& sender,
                 const winrt::Windows::Foundation::IInspectable&) { on_frame_arrived(sender); });
      session_ = pool_.CreateCaptureSession(item);
      session_.IsCursorCaptureEnabled(options_.capture_cursor);
      // Hide the yellow outline Windows draws around captured content. Older Windows builds lack
      // the property and keep the outline, which is not a reason to fail capture.
      try {
        session_.IsBorderRequired(false);
      } catch (const winrt::hresult_error&) {
      }
      session_.StartCapture();
      signal_startup(true);

      std::unique_lock state_lock(state_mutex_);
      state_changed_.wait(state_lock, stop_token, [this] { return !running_; });
      state_lock.unlock();
      release_capture_objects();
      running_.store(false, std::memory_order_release);
      queue_changed_.notify_all();
    } catch (...) {
      const std::string error = exception_message();
      release_capture_objects();
      bool startup_complete = false;
      {
        std::scoped_lock state_lock(state_mutex_);
        startup_complete = startup_complete_;
      }
      if (!startup_complete) {
        signal_startup(false, error);
      } else {
        std::scoped_lock state_lock(state_mutex_);
        last_error_ = error;
        running_.store(false, std::memory_order_release);
      }
      queue_changed_.notify_all();
    }
  }

  void release_capture_objects() noexcept {
    try {
      if (pool_ != nullptr) {
        pool_.FrameArrived(frame_arrived_token_);
      }
    } catch (...) {
    }

    // Once the event is revoked, taking this lock waits for a callback that was already active.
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
    device_ = nullptr;
  }

  void on_frame_arrived(const Direct3D11CaptureFramePool& sender) noexcept {
    std::scoped_lock callback_lock(callback_mutex_);
    if (!running_.load(std::memory_order_acquire)) {
      return;
    }

    try {
      const auto frame = sender.TryGetNextFrame();
      if (frame == nullptr) {
        return;
      }
      const auto size = frame.ContentSize();
      frame.Close();
      if (size.Width <= 0 || size.Height <= 0) {
        return;
      }

      const std::uint32_t width = static_cast<std::uint32_t>(size.Width);
      const std::uint32_t height = static_cast<std::uint32_t>(size.Height);
      const bool size_changed = width != expected_width_ || height != expected_height_;
      const auto now = std::chrono::steady_clock::now().time_since_epoch();
      const auto timestamp = std::chrono::duration_cast<std::chrono::nanoseconds>(now).count();

      {
        std::scoped_lock queue_lock(queue_mutex_);
        ++received_;
        if (queue_.size() == capacity_) {
          queue_.pop_front();
          ++dropped_;
        }
        queue_.push_back(FrameProbeSample{
            .sequence = received_,
            .width = width,
            .height = height,
            .monotonic_timestamp_nanoseconds = timestamp,
            .content_size_changed = size_changed,
        });
        last_width_ = width;
        last_height_ = height;
      }
      queue_changed_.notify_one();

      if (size_changed) {
        expected_width_ = width;
        expected_height_ = height;
        sender.Recreate(device_, DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, size);
      }
    } catch (...) {
      std::scoped_lock state_lock(state_mutex_);
      if (last_error_.empty()) {
        last_error_ = exception_message();
      }
    }
  }

  [[nodiscard]] std::optional<FrameProbeSample> pop_locked() {
    if (queue_.empty()) {
      return std::nullopt;
    }
    FrameProbeSample sample = queue_.front();
    queue_.pop_front();
    return sample;
  }

  FrameProbeOptions options_;
  std::size_t capacity_{};
  mutable std::mutex state_mutex_;
  std::condition_variable_any state_changed_;
  std::jthread worker_;
  std::atomic_bool running_{};
  bool startup_complete_{};
  bool startup_succeeded_{};
  std::string last_error_;

  mutable std::mutex queue_mutex_;
  std::condition_variable queue_changed_;
  std::deque<FrameProbeSample> queue_;
  std::uint64_t received_{};
  std::uint64_t dropped_{};
  std::uint32_t last_width_{};
  std::uint32_t last_height_{};

  std::mutex callback_mutex_;
  IDirect3DDevice device_{nullptr};
  Direct3D11CaptureFramePool pool_{nullptr};
  GraphicsCaptureSession session_{nullptr};
  winrt::event_token frame_arrived_token_{};
  std::uint32_t expected_width_{};
  std::uint32_t expected_height_{};
};

CaptureTarget capture_target(const DisplaySource& display) {
  return CaptureTarget{
      .kind = CaptureTargetKind::display,
      .native_handle = display.native_handle,
      .label = display.display_name.empty() ? display.device_name : display.display_name,
  };
}

CaptureTarget capture_target(const WindowSource& window) {
  return CaptureTarget{
      .kind = CaptureTargetKind::window,
      .native_handle = window.native_handle,
      .label = window.title,
  };
}

FrameProbe::FrameProbe(FrameProbeOptions options)
    : impl_(std::make_unique<Impl>(std::move(options))) {}

FrameProbe::~FrameProbe() = default;

bool FrameProbe::start() {
  return impl_->start();
}

void FrameProbe::stop() noexcept {
  impl_->stop();
}

std::optional<FrameProbeSample> FrameProbe::try_pop() {
  return impl_->try_pop();
}

std::optional<FrameProbeSample> FrameProbe::wait_pop(const std::chrono::milliseconds timeout) {
  return impl_->wait_pop(timeout);
}

FrameProbeStats FrameProbe::stats() const {
  return impl_->stats();
}

std::string FrameProbe::last_error() const {
  return impl_->last_error();
}

}  // namespace naddle::capture
