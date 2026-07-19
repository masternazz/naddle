#include <Windows.h>

#include <algorithm>
#include <cctype>
#include <ctime>
#include <iomanip>
#include <naddle/core/diagnostics.hpp>
#include <sstream>
#include <utility>

namespace naddle {
namespace {

[[nodiscard]] std::string lowercase(std::string_view value) {
  std::string output(value);
  std::ranges::transform(output, output.begin(), [](const unsigned char character) {
    return static_cast<char>(std::tolower(character));
  });
  return output;
}

[[nodiscard]] std::string sanitize_printable(std::string_view value, std::size_t maximum_length) {
  std::string output;
  output.reserve(std::min(value.size(), maximum_length));

  for (const unsigned char character : value) {
    if (output.size() >= maximum_length) {
      break;
    }

    if (character < 0x20 || character == 0x7F) {
      output.push_back(' ');
    } else if (character == '"') {
      output.push_back('\'');
    } else {
      output.push_back(static_cast<char>(character));
    }
  }

  if (value.size() > maximum_length) {
    output += "...";
  }
  return output;
}

[[nodiscard]] std::tm utc_time(const std::time_t time) {
  std::tm result{};
  gmtime_s(&result, &time);
  return result;
}

}  // namespace

StreamLogSink::StreamLogSink(std::ostream& stream) : stream_(stream) {}

void StreamLogSink::write(const LogEvent& event) {
  std::scoped_lock lock(mutex_);
  stream_ << format_log_event(event) << '\n';
  stream_.flush();
}

void Logger::add_sink(std::shared_ptr<LogSink> sink) {
  if (!sink) {
    return;
  }
  std::scoped_lock lock(mutex_);
  sinks_.push_back(std::move(sink));
}

void Logger::write(const LogLevel level, const Subsystem subsystem, std::string message,
                   std::vector<LogField> fields) {
  std::vector<std::shared_ptr<LogSink>> sinks;
  {
    std::scoped_lock lock(mutex_);
    sinks = sinks_;
  }

  LogEvent event{
      .timestamp = std::chrono::system_clock::now(),
      .level = level,
      .subsystem = subsystem,
      .message = sanitize_log_value("message", message),
      .fields = std::move(fields),
  };

  for (auto& field : event.fields) {
    field.key = sanitize_printable(field.key, 64);
    field.value = sanitize_log_value(field.key, field.value);
  }

  for (const auto& sink : sinks) {
    sink->write(event);
  }
}

std::string_view to_string(const Subsystem subsystem) {
  switch (subsystem) {
    case Subsystem::core:
      return "core";
    case Subsystem::capture:
      return "capture";
    case Subsystem::audio:
      return "audio";
    case Subsystem::encoding:
      return "encoding";
    case Subsystem::replay:
      return "replay";
    case Subsystem::storage:
      return "storage";
    case Subsystem::user_interface:
      return "ui";
  }
  return "unknown";
}

std::string_view to_string(const ErrorCode code) {
  switch (code) {
    case ErrorCode::unknown:
      return "unknown";
    case ErrorCode::unsupported:
      return "unsupported";
    case ErrorCode::invalid_configuration:
      return "invalid_configuration";
    case ErrorCode::initialization_failed:
      return "initialization_failed";
    case ErrorCode::device_unavailable:
      return "device_unavailable";
    case ErrorCode::permission_denied:
      return "permission_denied";
    case ErrorCode::resource_exhausted:
      return "resource_exhausted";
    case ErrorCode::timeout:
      return "timeout";
    case ErrorCode::interrupted:
      return "interrupted";
    case ErrorCode::input_output:
      return "input_output";
  }
  return "unknown";
}

std::string_view to_string(const RetryAdvice advice) {
  switch (advice) {
    case RetryAdvice::never:
      return "never";
    case RetryAdvice::immediate:
      return "immediate";
    case RetryAdvice::after_delay:
      return "after_delay";
    case RetryAdvice::after_reconfiguration:
      return "after_reconfiguration";
    case RetryAdvice::after_device_change:
      return "after_device_change";
  }
  return "never";
}

std::string_view to_string(const LogLevel level) {
  switch (level) {
    case LogLevel::debug:
      return "debug";
    case LogLevel::info:
      return "info";
    case LogLevel::warning:
      return "warning";
    case LogLevel::error:
      return "error";
  }
  return "unknown";
}

bool is_sensitive_log_key(const std::string_view key) {
  const std::string normalized = lowercase(key);
  constexpr std::string_view sensitive_fragments[] = {
      "authorization", "cookie",  "credential",   "password",    "secret",
      "token",         "api_key", "audio_sample", "video_frame", "captured_media"};

  return std::ranges::any_of(sensitive_fragments, [&normalized](const std::string_view fragment) {
    return normalized.find(fragment) != std::string::npos;
  });
}

std::string sanitize_log_value(const std::string_view key, const std::string_view value,
                               const std::size_t maximum_length) {
  if (is_sensitive_log_key(key)) {
    return "[REDACTED]";
  }
  return sanitize_printable(value, maximum_length);
}

std::string format_log_event(const LogEvent& event) {
  const auto time = std::chrono::system_clock::to_time_t(event.timestamp);
  const auto milliseconds =
      std::chrono::duration_cast<std::chrono::milliseconds>(event.timestamp.time_since_epoch()) %
      1000;
  std::tm utc = utc_time(time);

  std::ostringstream output;
  output << std::put_time(&utc, "%Y-%m-%dT%H:%M:%S") << '.' << std::setfill('0') << std::setw(3)
         << milliseconds.count() << "Z " << to_string(event.level) << ' '
         << to_string(event.subsystem) << " message=\""
         << sanitize_log_value("message", event.message) << '"';

  for (const auto& field : event.fields) {
    const std::string key = sanitize_printable(field.key, 64);
    output << ' ' << key << "=\"" << sanitize_log_value(key, field.value) << '"';
  }
  return output.str();
}

}  // namespace naddle
