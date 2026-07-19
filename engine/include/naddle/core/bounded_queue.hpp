#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <utility>

namespace naddle {

enum class QueueOverflowPolicy { reject_newest, drop_oldest };
enum class QueuePushResult { accepted, accepted_after_dropping_oldest, rejected_full, closed };

template <typename T>
class BoundedQueue final {
 public:
  explicit BoundedQueue(const std::size_t capacity, const QueueOverflowPolicy overflow_policy =
                                                        QueueOverflowPolicy::reject_newest)
      : capacity_(capacity), overflow_policy_(overflow_policy) {
    if (capacity == 0) {
      throw std::invalid_argument("BoundedQueue capacity must be greater than zero.");
    }
  }

  BoundedQueue(const BoundedQueue&) = delete;
  BoundedQueue& operator=(const BoundedQueue&) = delete;

  [[nodiscard]] QueuePushResult push(T value) {
    std::unique_lock lock(mutex_);
    if (closed_) {
      return QueuePushResult::closed;
    }

    QueuePushResult result = QueuePushResult::accepted;
    if (queue_.size() == capacity_) {
      ++dropped_count_;
      if (overflow_policy_ == QueueOverflowPolicy::reject_newest) {
        return QueuePushResult::rejected_full;
      }
      queue_.pop_front();
      result = QueuePushResult::accepted_after_dropping_oldest;
    }

    queue_.push_back(std::move(value));
    lock.unlock();
    condition_.notify_one();
    return result;
  }

  [[nodiscard]] std::optional<T> try_pop() {
    std::scoped_lock lock(mutex_);
    if (queue_.empty()) {
      return std::nullopt;
    }
    return pop_front_locked();
  }

  template <typename Rep, typename Period>
  [[nodiscard]] std::optional<T> pop_for(const std::chrono::duration<Rep, Period>& timeout) {
    std::unique_lock lock(mutex_);
    condition_.wait_for(lock, timeout, [this] { return closed_ || !queue_.empty(); });
    if (queue_.empty()) {
      return std::nullopt;
    }
    return pop_front_locked();
  }

  void close() {
    {
      std::scoped_lock lock(mutex_);
      closed_ = true;
    }
    condition_.notify_all();
  }

  [[nodiscard]] bool closed() const {
    std::scoped_lock lock(mutex_);
    return closed_;
  }

  [[nodiscard]] std::size_t size() const {
    std::scoped_lock lock(mutex_);
    return queue_.size();
  }

  [[nodiscard]] std::size_t capacity() const {
    return capacity_;
  }

  [[nodiscard]] std::size_t dropped_count() const {
    std::scoped_lock lock(mutex_);
    return dropped_count_;
  }

 private:
  [[nodiscard]] T pop_front_locked() {
    T value = std::move(queue_.front());
    queue_.pop_front();
    return value;
  }

  const std::size_t capacity_;
  const QueueOverflowPolicy overflow_policy_;
  mutable std::mutex mutex_;
  std::condition_variable condition_;
  std::deque<T> queue_;
  std::size_t dropped_count_{};
  bool closed_{};
};

}  // namespace naddle
