# Changelog

The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project follows [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [3.0.0] - 2026-12-14

Written anew, on top of [ow](https://github.com/nimaltd/one-wire) 2. The
[README](README.md) lists every old call with its new one, under "Coming from
version 2".

### Changed

- **Every call changed.** Code written for version 2 will not compile until it is
  updated.
- **One call measures.** `ds18b20_measure()` starts every sensor on the bus, waits,
  reads them all and checks what they sent. `ds18b20_measure_nb()` does the same
  a step at a time, called on every pass of your main loop: `DS18B20_ERR_BUSY`
  until it is done, then the result.
- Each sensor has an entry in your own array: its ROM code, its temperature, its
  resolution and how its last measurement went. There is no temperature that means
  "error" any more.
- A single sensor needs no search, and can be swapped for another one while the
  program runs.
- The wait follows the resolution the sensors themselves report, so it is never too
  short for one that was set up elsewhere.
- The bus is your own `ow_t`, so other 1-Wire devices may share it.
- Temperatures are rounded to the nearest hundredth. They were cut off.
- **What the handle holds is in groups**: the sensors and their number in `data`, so
  `thermo.data.count`, and what the library keeps for itself in `priv`.
- The licence is Apache 2.0. It was GPL or commercial.
- **The `CMakeLists.txt` at the top is for your project only**, an INTERFACE
  target like the one libnima writes, so `add_subdirectory()` and one
  `target_link_libraries()` are enough. Delete the two
  `target_link_libraries(... PRIVATE stm32cubemx)` lines, for ow and ds18b20,
  the README asked for before. The host tests moved to a CMake project of their own, in `test/`.

### Added

- `DS18B20_ERR_POWER` for a sensor that lost its supply, rather than the 85 degrees
  it then shows.
- `DS18B20_ERR_NO_DEVICE` for a sensor that is gone, by its own entry, while the
  others go on.
- Any number of threads may measure, with FreeRTOS or ThreadX, through
  [osal](https://github.com/nimaltd/osal).
- Unit tests over made up sensors, with CI on every commit.
- The build stops with a message when the project still has an ow whose
  `ow_process()` returns a `bool`. It compiled, and every measurement failed.
- `libnima.yml`, so [libNIMA](https://github.com/nimaltd/libNIMA) can install it.

### Removed

- The alarm limits. The search that finds sensors in alarm was never there, so they
  had no effect. `ds18b20_set_resolution()` keeps what the two bytes hold.

### Fixed

- **With the cable out, every sensor was at 0.00 degrees.** The transfer had failed,
  but `ds18b20_read_c()` took the empty buffer for an answer, and zeros pass the CRC.
- **Fahrenheit was wrong above 36.40 degrees Celsius.** 36.41 came out as -33.53, and
  100 as 80.92.
- A change of resolution that was refused still shortened the wait, so the next
  reading was the one before.
- Below 12 bits, the bits that mean nothing could move a temperature below zero by
  one step.
- `ds18b20_read_f()` was in the README, but not in the code.

## [2.0.0] - 2025-10-04

On top of ow, with no waiting in any call.

## [1.0.0] - 2023-05-24

The versions that did their own 1-Wire, and waited in every call.
