#include <csignal>
#include <iostream>
#include <pqrs/dispatcher.hpp>
#include <pqrs/spdlog.hpp>
#include <pthread.h>
#include <system_error>

int main() {
  sigset_t signals;
  sigemptyset(&signals);
  sigaddset(&signals, SIGINT);

  // The dispatcher thread inherits this mask, so main can receive SIGINT with sigwait.
  if (auto error = pthread_sigmask(SIG_BLOCK, &signals, nullptr); error != 0) {
    std::cerr << "pthread_sigmask: " << std::generic_category().message(error) << '\n';
    return 1;
  }

  auto time_source = std::make_shared<pqrs::dispatcher::hardware_time_source>();
  auto dispatcher = std::make_shared<pqrs::dispatcher::dispatcher>(time_source);

  std::vector<spdlog::filename_t> target_file_paths{
      "/var/log/karabiner/core_service.log",
      "/var/log/karabiner/virtual_hid_device_service.log",
  };
  auto monitor = std::make_shared<pqrs::spdlog::monitor>(dispatcher,
                                                         target_file_paths,
                                                         10);
  auto log_file_updated_connection = monitor->connect({
      .log_file_updated = [](const auto& lines) {
        for (const auto& l : *lines) {
          std::cout << l << std::endl;
        }

        std::cout << std::endl;
        std::cout << std::endl;
        std::cout << std::endl;
        std::cout << std::endl;
      },
  });
  monitor->async_start(std::chrono::milliseconds(1000));

  int received_signal = 0;
  const auto wait_error = sigwait(&signals, &received_signal);

  log_file_updated_connection.reset();
  monitor = nullptr;

  dispatcher->terminate();
  dispatcher = nullptr;

  if (wait_error != 0) {
    std::cerr << "sigwait: " << std::generic_category().message(wait_error) << '\n';
    return 1;
  }

  return 0;
}
