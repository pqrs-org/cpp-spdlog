[![Build Status](https://github.com/pqrs-org/cpp-spdlog/workflows/CI/badge.svg)](https://github.com/pqrs-org/cpp-spdlog/actions)
[![License](https://img.shields.io/badge/license-Boost%20Software%20License-blue.svg)](https://github.com/pqrs-org/cpp-spdlog/blob/main/LICENSE.md)

# cpp-spdlog

A utility for `spdlog`.

## Requirements

cpp-spdlog depends the following classes.

- [nemtrif/utfcpp](https://github.com/nemtrif/utfcpp).
- [pqrs::dispatcher](https://github.com/pqrs-org/cpp-dispatcher)
- [pqrs::gsl](https://github.com/pqrs-org/cpp-gsl)
- [pqrs::signal_slot](https://github.com/pqrs-org/cpp-signal_slot)
- [pqrs::string](https://github.com/pqrs-org/cpp-string)
- [spdlog](https://github.com/gabime/spdlog)

## Install

Copy `include/pqrs` and `vendor/vendor/include` directories into your include directory.

## Refreshing vendored dependencies

Run the following command from the repository root.

```shell
make -C vendor update
```
