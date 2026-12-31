#include <csignal>
#include <iostream>
#include <pqrs/dispatcher.hpp>
#include <pqrs/spdlog.hpp>
#include <pthread.h>
#include <system_error>

int main() {
  sigset_t signals;
  sigemptyset(&signals);
  sigaddset(&signals,
            SIGINT);

  // The dispatcher thread inherits this mask, so main can receive SIGINT with sigwait.
  if (auto error = pthread_sigmask(SIG_BLOCK,
                                   &signals,
                                   nullptr);
      error != 0) {
    std::cerr << "pthread_sigmask: " << std::generic_category().message(error) << '\n';
    return 1;
  }

  auto time_source = std::make_shared<pqrs::dispatcher::hardware_time_source>();
  auto dispatcher = std::make_shared<pqrs::dispatcher::dispatcher>(time_source);

  std::vector<spdlog::filename_t> target_file_paths{
      "/var/log/karabiner/core_service.log",
      "/var/log/karabiner/virtual_hid_device_service.log",
  };
  auto result = pqrs::spdlog::monitor::make({
      .dispatcher = dispatcher,
      .target_file_paths = std::move(target_file_paths),
      .max_line_count = 10,
      .interval = std::chrono::milliseconds(1000),
      .handlers = {
          .log_file_updated = [](const auto& lines) {
            for (const auto& l : *lines) {
              std::cout << l << std::endl;
            }

            std::cout << std::endl;
            std::cout << std::endl;
            std::cout << std::endl;
            std::cout << std::endl;
          },
      },
  });
  if (!result) {
    std::cerr << pqrs::spdlog::monitor::make_error_message(result.error()) << '\n';
    dispatcher->terminate();
    return 1;
  }
  auto monitor = std::move(*result);

  int received_signal = 0;
  const auto wait_error = sigwait(&signals,
                                  &received_signal);

  monitor = nullptr;

  dispatcher->terminate();
  dispatcher = nullptr;

  if (wait_error != 0) {
    std::cerr << "sigwait: " << std::generic_category().message(wait_error) << '\n';
    return 1;
  }

  return 0;
}
