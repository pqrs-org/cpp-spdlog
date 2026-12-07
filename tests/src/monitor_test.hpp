#include <boost/ut.hpp>
#include <pqrs/spdlog.hpp>

class monitor_test final {
public:
  monitor_test(size_t max_line_count = 0)
      : time_source_(std::make_shared<pqrs::dispatcher::hardware_time_source>()),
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
    log_file_updated_connection_ = monitor_->log_file_updated.connect([this](auto&& lines) {
      std::lock_guard<std::mutex> lock(lines_mutex_);

      lines_ = lines;
    });

    monitor_->async_start(std::chrono::milliseconds(100));
  }

  ~monitor_test() {
    log_file_updated_connection_.reset();
    monitor_ = nullptr;

    dispatcher_->terminate();
  }

  [[nodiscard]] std::shared_ptr<std::deque<std::string>> get_lines() {
    std::lock_guard<std::mutex> lock(lines_mutex_);

    return lines_;
  }

  void wait() {
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
  }

private:
  pqrs::not_null_shared_ptr_t<pqrs::dispatcher::hardware_time_source> time_source_;
  pqrs::not_null_shared_ptr_t<pqrs::dispatcher::dispatcher> dispatcher_;
  std::shared_ptr<pqrs::spdlog::monitor> monitor_;
  std::shared_ptr<std::deque<std::string>> lines_;
  mutable std::mutex lines_mutex_;
  pqrs::signal_slot::scoped_connection log_file_updated_connection_;
};

void run_monitor_test() {
  using namespace boost::ut;
  using namespace boost::ut::literals;

  "monitor"_test = [] {
    monitor_test monitor_test;

    system("echo '[2018-02-01 22:46:33.670] [info] [foo] message 1' >> target/foo.log");
    monitor_test.wait();

    {
      auto lines = monitor_test.get_lines();
      expect(lines.get() != nullptr);
      expect(lines->size() == 1);
      expect((*lines)[0] == "[2018-02-01 22:46:33.670] [info] [foo] message 1");
    }

    system("echo '[2018-02-01 22:46:33.671] [info] [bar] message 1' >> target/bar.log");
    monitor_test.wait();

    {
      auto lines = monitor_test.get_lines();
      expect(lines.get() != nullptr);
      expect(lines->size() == 2);
      expect((*lines)[0] == "[2018-02-01 22:46:33.670] [info] [foo] message 1");
      expect((*lines)[1] == "[2018-02-01 22:46:33.671] [info] [bar] message 1");
    }

    system("echo '[2018-02-01 22:46:33.678] [info] [foo] message 5' >> target/foo.log");
    monitor_test.wait();

    {
      auto lines = monitor_test.get_lines();
      expect(lines.get() != nullptr);
      expect(lines->size() == 3);
      expect((*lines)[0] == "[2018-02-01 22:46:33.670] [info] [foo] message 1");
      expect((*lines)[1] == "[2018-02-01 22:46:33.671] [info] [bar] message 1");
      expect((*lines)[2] == "[2018-02-01 22:46:33.678] [info] [foo] message 5");
    }

    // Rotate

    system("mv target/foo.log target/foo.1.log");
    system("echo '[2018-02-01 22:46:33.707] [info] [foo] message 8' >> target/foo.log");
    monitor_test.wait();

    {
      auto lines = monitor_test.get_lines();
      expect(lines.get() != nullptr);
      expect(lines->size() == 4);
      expect((*lines)[0] == "[2018-02-01 22:46:33.670] [info] [foo] message 1");
      expect((*lines)[1] == "[2018-02-01 22:46:33.671] [info] [bar] message 1");
      expect((*lines)[2] == "[2018-02-01 22:46:33.678] [info] [foo] message 5");
      expect((*lines)[3] == "[2018-02-01 22:46:33.707] [info] [foo] message 8");
    }

    // Update rotated file only.

    system("echo '[2018-02-01 22:46:33.708] [info] [foo] message 9' >> target/foo.1.log");
    monitor_test.wait();

    {
      auto lines = monitor_test.get_lines();
      expect(lines.get() != nullptr);
      expect(lines->size() == 5);
      expect((*lines)[0] == "[2018-02-01 22:46:33.670] [info] [foo] message 1");
      expect((*lines)[1] == "[2018-02-01 22:46:33.671] [info] [bar] message 1");
      expect((*lines)[2] == "[2018-02-01 22:46:33.678] [info] [foo] message 5");
      expect((*lines)[3] == "[2018-02-01 22:46:33.707] [info] [foo] message 8");
      expect((*lines)[4] == "[2018-02-01 22:46:33.708] [info] [foo] message 9");
    }
  };

  "monitor max_line_count"_test = [] {
    monitor_test monitor_test(2);

    system("echo '[2018-02-01 22:46:33.670] [info] [foo] message 1' >> target/foo.log");
    system("echo '[2018-02-01 22:46:33.671] [info] [bar] message 1' >> target/bar.log");
    system("echo '[2018-02-01 22:46:33.678] [info] [foo] message 5' >> target/foo.log");
    monitor_test.wait();

    auto lines = monitor_test.get_lines();
    expect(lines.get() != nullptr);
    expect(lines->size() == 2);
    expect((*lines)[0] == "[2018-02-01 22:46:33.671] [info] [bar] message 1");
    expect((*lines)[1] == "[2018-02-01 22:46:33.678] [info] [foo] message 5");
  };
}
