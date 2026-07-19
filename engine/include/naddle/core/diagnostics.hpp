#pragma once

#include <chrono>
#include <cstddef>
#include <memory>
#include <mutex>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

namespace naddle {

enum class Subsystem {
  core,
  capture,
  audio,
  encoding,
  replay,
  storage,
  user_interface,
};

enum class ErrorCode {
  unknown,
  unsupported,
  invalid_configuration,
  initialization_failed,
  device_unavailable,
  permission_denied,
  resource_exhausted,
  timeout,
  interrupted,
  input_output,
};

enum class RetryAdvice {
  never,
  immediate,
  after_delay,
  after_reconfiguration,
  after_device_change,
};

struct DiagnosticError {
  ErrorCode code{ErrorCode::unknown};
  Subsystem subsystem{Subsystem::core};
  std::string summary;
  std::string technical_detail;
  std::string affected_device_id;
  RetryAdvice retry{RetryAdvice::never};
};

enum class LogLevel { debug, info, warning, error };

struct LogField {
  std::string key;
  std::string value;
};

struct LogEvent {
  std::chrono::system_clock::time_point timestamp;
  LogLevel level{LogLevel::info};
  Subsystem subsystem{Subsystem::core};
  std::string message;
  std::vector<LogField> fields;
};

class LogSink {
 public:
  virtual ~LogSink() = default;
  virtual void write(const LogEvent& event) = 0;
};

class StreamLogSink final : public LogSink {
 public:
  explicit StreamLogSink(std::ostream& stream);
  void write(const LogEvent& event) override;

 private:
  std::ostream& stream_;
  std::mutex mutex_;
};

class Logger final {
 public:
  void add_sink(std::shared_ptr<LogSink> sink);
  void write(LogLevel level, Subsystem subsystem, std::string message,
             std::vector<LogField> fields = {});

 private:
  std::mutex mutex_;
  std::vector<std::shared_ptr<LogSink>> sinks_;
};

[[nodiscard]] std::string_view to_string(Subsystem subsystem);
[[nodiscard]] std::string_view to_string(ErrorCode code);
[[nodiscard]] std::string_view to_string(RetryAdvice advice);
[[nodiscard]] std::string_view to_string(LogLevel level);

[[nodiscard]] bool is_sensitive_log_key(std::string_view key);
[[nodiscard]] std::string sanitize_log_value(std::string_view key, std::string_view value,
                                             std::size_t maximum_length = 512);
[[nodiscard]] std::string format_log_event(const LogEvent& event);

}  // namespace naddle
