#include <array>
#include <atomic>
#include <boost/ut.hpp>
#include <fstream>
#include <functional>
#include <future>
#include <pqrs/spdlog.hpp>
#include <pqrs/thread_wait.hpp>
#include <stdexcept>
#include <string_view>
#include <type_traits>

template <typename T>
concept has_monitor_start = requires(T& value) { value.async_start(std::chrono::milliseconds(1)); };
template <typename T>
concept has_monitor_connect = requires(T& value) { value.connect(typename T::handlers{}); };
static_assert(!has_monitor_connect<pqrs::spdlog::monitor>);
static_assert(!has_monitor_start<pqrs::spdlog::monitor>);
static_assert(!std::is_constructible_v<pqrs::spdlog::monitor,
                                       std::weak_ptr<pqrs::dispatcher::dispatcher>, const std::vector<::spdlog::filename_t>&, size_t>);

class monitor_test final {
public:
  monitor_test(size_t max_line_count = 0, std::function<void()> on_update = {})
      : time_source_(std::make_shared<pqrs::dispatcher::pseudo_time_source>()),
        dispatcher_(std::make_shared<pqrs::dispatcher::dispatcher>(time_source_.get())) {
    std::error_code error_code;
    std::filesystem::create_directories("target",
                                        error_code);
    assert(!error_code);

    unlink("target/foo.log");
    unlink("target/foo.1.log");
    unlink("target/bar.log");
    unlink("target/bar.1.log");

    std::vector<::spdlog::filename_t> target_file_paths{
        "target/foo.log",
        "target/bar.log",
    };

    monitor_ = pqrs::spdlog::monitor::make({
                                               .dispatcher = dispatcher_.get(),
                                               .target_file_paths = std::move(target_file_paths),
                                               .max_line_count = max_line_count,
                                               .interval = poll_interval_,
                                               .handlers = {.log_file_updated = [this, on_update = std::move(on_update)](const auto& lines) {
                                                 static_assert(std::is_const_v<std::remove_reference_t<decltype(*lines)>>);
                                                 {
                                                   std::lock_guard lock(lines_mutex_);
                                                   lines_ = lines;
                                                 }
                                                 if (on_update) {
                                                   on_update();
                                                 }
                                               }},
                                           })
                   .value();
  }

  ~monitor_test() {
    monitor_ = nullptr;

    dispatcher_->terminate();
  }

  [[nodiscard]] std::shared_ptr<const std::deque<std::string>> poll() {
    auto when = time_source_->now() + poll_interval_;
    time_source_->set_now(when);

    // A job at the same deadline runs after the timer and its queued callback.
    auto done = pqrs::make_thread_wait();
    auto enqueued = monitor_->enqueue_to_dispatcher([done] {
      done->notify();
    },
                                                    when);
    boost::ut::expect(enqueued) << boost::ut::fatal;
    done->wait_notice();

    std::lock_guard lock(lines_mutex_);
    return lines_;
  }

private:
  static constexpr auto poll_interval_ = std::chrono::milliseconds(100);

  pqrs::not_null_shared_ptr_t<pqrs::dispatcher::pseudo_time_source> time_source_;
  pqrs::not_null_shared_ptr_t<pqrs::dispatcher::dispatcher> dispatcher_;
  std::unique_ptr<pqrs::spdlog::monitor> monitor_;
  std::shared_ptr<const std::deque<std::string>> lines_;
  std::mutex lines_mutex_;
};

void run_monitor_test() {
  using namespace boost::ut;
  using namespace boost::ut::literals;

  "monitor factory rejects invalid intervals and unavailable dispatchers"_test = [] {
    using monitor = pqrs::spdlog::monitor;
    for (auto interval : {std::chrono::milliseconds(0),
                          std::chrono::milliseconds(-1),
                          std::chrono::milliseconds::min()}) {
      auto result = monitor::make({.interval = interval});
      expect(!result) << fatal;
      expect(result.error() == monitor::make_error::invalid_interval);
    }
    bool released = false;
    auto capture = std::shared_ptr<void>(nullptr, [&](void*) {
      released = true;
    });
    auto missing = monitor::make({.handlers = {.log_file_updated = [capture](const auto&) {}}});
    capture.reset();
    expect(!missing) << fatal;
    expect(missing.error() == monitor::make_error::dispatcher_unavailable);
    expect(released);

    auto dispatcher = std::make_shared<pqrs::dispatcher::dispatcher>(
        std::make_shared<pqrs::dispatcher::hardware_time_source>());
    dispatcher->terminate();
    auto stopped = monitor::make({.dispatcher = dispatcher});
    expect(!stopped) << fatal;
    expect(stopped.error() == monitor::make_error::dispatcher_unavailable);
  };

  "monitor rejects oversized intervals before scheduling"_test = [] {
    using namespace std::chrono_literals;
    using namespace pqrs::dispatcher;
    using monitor = pqrs::spdlog::monitor;
    auto clock = std::make_shared<pseudo_time_source>();
    // Regression: 1ms + milliseconds::max() overflowed inside the timer.
    clock->set_now(time_point(1ms));
    auto dispatcher = std::make_shared<pqrs::dispatcher::dispatcher>(clock);
    const std::array intervals{
        24h + 1ms,
        std::chrono::milliseconds::max() - 1ms,
        std::chrono::milliseconds::max(),
    };
    size_t notifications = 0;
    for (const auto interval : intervals) {
      bool released = false;
      auto capture = std::shared_ptr<void>(nullptr, [&](void*) {
        released = true;
      });
      auto result = monitor::make({
          .dispatcher = dispatcher,
          .interval = interval,
          .handlers = {.log_file_updated = [&, capture](const auto&) {
            ++notifications;
          }},
      });
      capture.reset();
      expect(!result) << fatal;
      expect(result.error() == monitor::make_error::invalid_interval);
      expect(released);
    }
    expect(notifications == 0_u);
    dispatcher->terminate();
  };

  "monitor accepts both interval limits and keeps periodic polling"_test = [] {
    using namespace std::chrono_literals;
    using namespace pqrs::dispatcher;
    std::filesystem::create_directories("target");
    const std::string path = "target/interval-limits.log";
    for (const auto interval : std::array{1ms,
                                          std::chrono::duration_cast<std::chrono::milliseconds>(24h)}) {
      std::ofstream(path) << "[2018-02-01 22:46:33.670] [info] [foo] first\n";
      auto clock = std::make_shared<pseudo_time_source>();
      clock->set_now(time_point(1ms));
      auto dispatcher = std::make_shared<pqrs::dispatcher::dispatcher>(clock);
      std::atomic_size_t notifications{0};
      std::promise<void> first;
      auto first_poll = first.get_future();
      auto owner = pqrs::spdlog::monitor::make({
                                                   .dispatcher = dispatcher,
                                                   .target_file_paths = {path},
                                                   .interval = interval,
                                                   .handlers = {.log_file_updated = [&](const auto&) {
                                                     if (++notifications == 1) {
                                                       first.set_value();
                                                     }
                                                   }},
                                               })
                       .value();
      expect(first_poll.wait_for(3s) == std::future_status::ready) << fatal;
      expect(notifications.load() == 1_u);

      std::ofstream(path,
                    std::ios::app)
          << "[2018-02-01 22:46:33.671] [info] [foo] second\n";
      const auto next = clock->now() + interval;
      clock->set_now(next);
      dispatcher->invoke();
      auto completed = std::make_shared<std::promise<void>>();
      auto ready = completed->get_future();
      expect(owner->enqueue_to_dispatcher([completed] {
        completed->set_value();
      },
                                          next))
          << fatal;
      expect(ready.wait_for(3s) == std::future_status::ready) << fatal;
      expect(notifications.load() == 2_u);
      owner.reset();
      dispatcher->terminate();
    }
    std::filesystem::remove(path);
  };

  "monitor destruction waits for its initial handler and releases captures"_test = [] {
    using namespace std::chrono_literals;
    std::filesystem::create_directories("target");
    const std::string path = "target/handler-wait.log";
    std::ofstream(path) << "[2018-02-01 22:46:33.670] [info] [foo] initial line\n";
    auto dispatcher = std::make_shared<pqrs::dispatcher::dispatcher>(
        std::make_shared<pqrs::dispatcher::hardware_time_source>());
    std::promise<void> entered;
    auto entered_result = entered.get_future();
    std::promise<void> release;
    auto released = release.get_future().share();
    bool capture_released = false;
    auto capture = std::shared_ptr<void>(nullptr, [&](void*) {
      capture_released = true;
    });
    auto result = pqrs::spdlog::monitor::make({
        .dispatcher = dispatcher,
        .target_file_paths = {path},
        .interval = 10ms,
        .handlers = {.log_file_updated = [&, capture, released](const auto& lines) {
          expect(dispatcher->dispatcher_thread());
          expect(lines->size() == 1_u);
          entered.set_value();
          released.wait();
        }},
    });
    capture.reset();
    expect(result.has_value()) << fatal;
    auto entered_status = entered_result.wait_for(3s);
    if (entered_status != std::future_status::ready) {
      release.set_value();
      result->reset();
      dispatcher->terminate();
      expect(false) << "Initial handler did not run automatically";
      return;
    }
    std::promise<void> destroying;
    auto destroying_result = destroying.get_future();
    auto destroyed = std::async(std::launch::async, [owner = std::move(*result), &destroying]() mutable {
      destroying.set_value();
      owner.reset();
    });
    destroying_result.get();
    expect(destroyed.wait_for(50ms) == std::future_status::timeout);
    release.set_value();
    destroyed.get();
    expect(capture_released);
    dispatcher->terminate();
    std::filesystem::remove(path);
  };

  "monitor"_test = [] {
    monitor_test monitor_test;

    system("echo '[2018-02-01 22:46:33.670] [info] [foo] message 1' >> target/foo.log");

    {
      auto lines = monitor_test.poll();
      expect(lines != nullptr) << fatal;
      expect(lines->size() == 1) << fatal;
      expect((*lines)[0] == "[2018-02-01 22:46:33.670] [info] [foo] message 1");
    }

    system("echo '[2018-02-01 22:46:33.671] [info] [bar] message 1' >> target/bar.log");

    {
      auto lines = monitor_test.poll();
      expect(lines != nullptr) << fatal;
      expect(lines->size() == 2) << fatal;
      expect((*lines)[0] == "[2018-02-01 22:46:33.670] [info] [foo] message 1");
      expect((*lines)[1] == "[2018-02-01 22:46:33.671] [info] [bar] message 1");
    }

    system("echo '[2018-02-01 22:46:33.678] [info] [foo] message 5' >> target/foo.log");

    {
      auto lines = monitor_test.poll();
      expect(lines != nullptr) << fatal;
      expect(lines->size() == 3) << fatal;
      expect((*lines)[0] == "[2018-02-01 22:46:33.670] [info] [foo] message 1");
      expect((*lines)[1] == "[2018-02-01 22:46:33.671] [info] [bar] message 1");
      expect((*lines)[2] == "[2018-02-01 22:46:33.678] [info] [foo] message 5");
    }

    // Rotate

    system("mv target/foo.log target/foo.1.log");
    system("echo '[2018-02-01 22:46:33.707] [info] [foo] message 8' >> target/foo.log");

    {
      auto lines = monitor_test.poll();
      expect(lines != nullptr) << fatal;
      expect(lines->size() == 4) << fatal;
      expect((*lines)[0] == "[2018-02-01 22:46:33.670] [info] [foo] message 1");
      expect((*lines)[1] == "[2018-02-01 22:46:33.671] [info] [bar] message 1");
      expect((*lines)[2] == "[2018-02-01 22:46:33.678] [info] [foo] message 5");
      expect((*lines)[3] == "[2018-02-01 22:46:33.707] [info] [foo] message 8");
    }

    // Update rotated file only.

    system("echo '[2018-02-01 22:46:33.708] [info] [foo] message 9' >> target/foo.1.log");

    {
      auto lines = monitor_test.poll();
      expect(lines != nullptr) << fatal;
      expect(lines->size() == 5) << fatal;
      expect((*lines)[0] == "[2018-02-01 22:46:33.670] [info] [foo] message 1");
      expect((*lines)[1] == "[2018-02-01 22:46:33.671] [info] [bar] message 1");
      expect((*lines)[2] == "[2018-02-01 22:46:33.678] [info] [foo] message 5");
      expect((*lines)[3] == "[2018-02-01 22:46:33.707] [info] [foo] message 8");
      expect((*lines)[4] == "[2018-02-01 22:46:33.708] [info] [foo] message 9");
    }
  };

  "monitor continues polling after handler exceptions"_test = [] {
    for (bool unknown_exception : {false,
                                   true}) {
      size_t notifications = 0;
      monitor_test fixture(0, [&] {
        ++notifications;
        if (unknown_exception) {
          throw 1;
        }
        throw std::runtime_error("test handler failure");
      });

      std::ofstream("target/foo.log.tmp") << "[2018-02-01 22:46:33.670] [info] [foo] first update\n";
      std::filesystem::rename("target/foo.log.tmp",
                              "target/foo.log");
      auto first = fixture.poll();
      expect(first != nullptr) << fatal;
      expect(first->size() == 1);
      expect(notifications == 1);

      std::ofstream("target/foo.log",
                    std::ios::app)
          << "[2018-02-01 22:46:33.671] [info] [foo] second update\n";
      auto second = fixture.poll();
      expect(second != nullptr) << fatal;
      expect(second->size() == 2);
      expect(notifications == 2);
    }
  };

  "monitor waits for a log file to reappear during rotation"_test = [] {
    monitor_test monitor_test;

    constexpr std::string_view original_line = "[2018-02-01 22:46:33.670] [info] [foo] message 1";
    constexpr std::string_view replacement_line = "[2018-02-01 22:46:33.671] [info] [foo] message 2";
    static_assert(original_line.size() == replacement_line.size());
    const auto archive_path = "target/foo.1.log";

    std::ofstream(archive_path) << original_line << '\n';
    auto original = monitor_test.poll();
    expect(original != nullptr) << fatal;
    expect(original->size() == 1);
    expect(original->front() == original_line);

    expect(std::filesystem::remove(archive_path)) << fatal;
    expect(monitor_test.poll() == original);

    std::ofstream(archive_path) << replacement_line << '\n';
    auto replacement = monitor_test.poll();
    expect(replacement != nullptr) << fatal;
    expect(replacement->size() == 1);
    expect(replacement->front() == replacement_line);
  };

  "monitor max_line_count"_test = [] {
    monitor_test monitor_test(2);

    system("echo '[2018-02-01 22:46:33.670] [info] [foo] message 1' >> target/foo.log");
    system("echo '[2018-02-01 22:46:33.671] [info] [bar] message 1' >> target/bar.log");
    system("echo '[2018-02-01 22:46:33.678] [info] [foo] message 5' >> target/foo.log");

    auto lines = monitor_test.poll();
    expect(lines != nullptr) << fatal;
    expect(lines->size() == 2) << fatal;
    expect((*lines)[0] == "[2018-02-01 22:46:33.671] [info] [bar] message 1");
    expect((*lines)[1] == "[2018-02-01 22:46:33.678] [info] [foo] message 5");
  };
}
