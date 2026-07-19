#include <chrono>
#include <cstdlib>
#include <iostream>
#include <naddle/core/bounded_queue.hpp>
#include <string_view>
#include <thread>

namespace {

int failures = 0;

void expect(const bool condition, const std::string_view name) {
  if (!condition) {
    std::cerr << "FAILED: " << name << '\n';
    ++failures;
  }
}

}  // namespace

int main() {
  naddle::BoundedQueue<int> rejecting(2);
  expect(rejecting.push(1) == naddle::QueuePushResult::accepted, "first item accepted");
  expect(rejecting.push(2) == naddle::QueuePushResult::accepted, "second item accepted");
  expect(rejecting.push(3) == naddle::QueuePushResult::rejected_full,
         "newest item rejected at capacity");
  expect(rejecting.dropped_count() == 1, "rejected item counted");
  expect(rejecting.try_pop() == 1, "oldest retained after rejection");
  expect(rejecting.try_pop() == 2, "second retained after rejection");

  naddle::BoundedQueue<int> newest(2, naddle::QueueOverflowPolicy::drop_oldest);
  expect(newest.push(10) == naddle::QueuePushResult::accepted, "drop queue first accepted");
  expect(newest.push(20) == naddle::QueuePushResult::accepted, "drop queue second accepted");
  expect(newest.push(30) == naddle::QueuePushResult::accepted_after_dropping_oldest,
         "oldest dropped at capacity");
  expect(newest.try_pop() == 20, "newest queue removed old value");
  expect(newest.try_pop() == 30, "newest queue retained latest value");

  naddle::BoundedQueue<int> closing(1);
  bool waiter_released = false;
  std::thread waiter([&closing, &waiter_released] {
    waiter_released = !closing.pop_for(std::chrono::seconds(5)).has_value();
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(10));
  closing.close();
  waiter.join();
  expect(waiter_released, "close releases waiting consumer");
  expect(closing.push(1) == naddle::QueuePushResult::closed, "closed queue rejects writes");

  if (failures == 0) {
    std::cout << "All Naddle bounded queue tests passed.\n";
    return EXIT_SUCCESS;
  }
  return EXIT_FAILURE;
}
