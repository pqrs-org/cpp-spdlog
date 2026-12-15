#include <pqrs/thread_wait.hpp>
#include <boost/ut.hpp>
#include <fstream>
#include <pqrs/spdlog.hpp>
#include <stdexcept>
#include <string_view>
#include <type_traits>

class monitor_test final {
public:
  monitor_test(size_t max_line_count = 0)
      : time_source_(std::make_shared<pqrs::dispatcher::pseudo_time_source>()),
        dispatcher_(std::make_shared<pqrs::dispatcher::dispatcher>(time_source_.get())) {
    std::error_code error_code;
    std::filesystem::create_directories("target", error_code);
    assert(!error_code);

    unlink("target/foo.log");
    unlink("target/foo.1.log");
    unlink("target/bar.log");
    unlink("target/bar.1.log");

    std::vector<::spdlog::filename_t> target_file_paths{
        "target/foo.log",
        "target/bar.log",
    };

    monitor_ = std::make_shared<pqrs::spdlog::monitor>(dispatcher_.get(),
                                                       target_file_paths,
                                                       max_line_count);
    log_file_updated_connection_ = monitor_->connect({
        .log_file_updated = [this](const auto& lines) {
          static_assert(std::is_const_v<std::remove_reference_t<decltype(*lines)>>);
          std::lock_guard lock(lines_mutex_);
          lines_ = lines;
        },
    });

    monitor_->async_start(poll_interval_);
  }

  ~monitor_test() {
    log_file_updated_connection_.reset();
    monitor_ = nullptr;

    dispatcher_->terminate();
  }

  [[nodiscard]] pqrs::spdlog::monitor& get_monitor() noexcept {
    return *monitor_;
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
  std::shared_ptr<pqrs::spdlog::monitor> monitor_;
  std::shared_ptr<const std::deque<std::string>> lines_;
  std::mutex lines_mutex_;
  pqrs::signal_slot::scoped_connection log_file_updated_connection_;
};

void run_monitor_test() {
  using namespace boost::ut;
  using namespace boost::ut::literals;

  "copying a log handler can release the monitor"_test = [] {
    struct release_on_copy final {
      std::unique_ptr<pqrs::spdlog::monitor>& owner;
      bool& armed;

      release_on_copy(std::unique_ptr<pqrs::spdlog::monitor>& owner, bool& armed) noexcept
          : owner(owner), armed(armed) {}

      release_on_copy(const release_on_copy& other)
          : owner(other.owner), armed(other.armed) {
        if (armed) {
          owner.reset();
        }
      }

      void operator()(const pqrs::not_null_shared_ptr_t<const std::deque<std::string>>&) const {}
    };

    auto clock = std::make_shared<pqrs::dispatcher::pseudo_time_source>();
    auto dispatcher = std::make_shared<pqrs::dispatcher::dispatcher>(clock);
    auto monitor = std::make_unique<pqrs::spdlog::monitor>(dispatcher, std::vector<::spdlog::filename_t>{}, 0);
    expect(!monitor->connect({}).connected());

    bool armed = false;
    const pqrs::spdlog::monitor::handlers callbacks{
        .log_file_updated = release_on_copy(monitor, armed),
    };

    armed = true;
    auto connection = monitor->connect(callbacks);
    expect(monitor == nullptr);
    expect(!connection.connected());

    monitor.reset();
    dispatcher->terminate();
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

  "monitor continues delivering updates after subscriber exceptions"_test = [] {
    size_t notifications = 0;
    monitor_test fixture;
    auto standard_exception = fixture.get_monitor().connect({
        .log_file_updated = [](const auto&) {
          throw std::runtime_error("test subscriber failure");
        },
    });
    auto unknown_exception = fixture.get_monitor().connect({
        .log_file_updated = [](const auto&) {
          throw 1;
        },
    });
    auto observer = fixture.get_monitor().connect({
        .log_file_updated = [&](const auto&) {
          ++notifications;
        },
    });

    std::ofstream("target/foo.log.tmp") << "[2018-02-01 22:46:33.670] [info] [foo] first update\n";
    std::filesystem::rename("target/foo.log.tmp", "target/foo.log");
    auto first = fixture.poll();
    expect(first != nullptr) << fatal;
    expect(first->size() == 1);
    expect(notifications == 1);

    std::ofstream("target/foo.log", std::ios::app) << "[2018-02-01 22:46:33.671] [info] [foo] second update\n";
    auto second = fixture.poll();
    expect(second != nullptr) << fatal;
    expect(second->size() == 2);
    expect(notifications == 2);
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
