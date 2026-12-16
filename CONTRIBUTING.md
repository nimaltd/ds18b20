# Contributing

Thanks for wanting to help. Bug reports, fixes and new features are all welcome.
There is no contributor agreement to sign: under section 5 of the Apache Licence
2.0, anything you submit for inclusion is covered by the project's own licence.

## Reporting a bug

Open an issue and include the STM32 you are using, how many sensors are on the
bus and how VDD is connected, the pull up resistor and the length of the cable,
the timer's clock and its prescaler, the RTOS set in your `osal_config.h`, the
error value you got back, and the smallest piece of code that shows the problem.
If the temperature is wrong, add the nine bytes in `handle.pad`. A failing test is
even better, see below.

What happens on the line itself is [ow's](https://github.com/nimaltd/one-wire), so a bug
in a pulse belongs there.

## Making a change

1. Add or update a test in `test/test_ds18b20.c` that fails before your change and
   passes after it. The sensors there are made up and keep to the datasheet, and ow
   and osal are fakes in `test/fake/`, implemented in the test file. So a test can
   take a sensor's supply away, damage its answer, refuse the mutex, or have
   another device's job on the bus. If a change cannot be covered by a test, say
   why in the pull request.
2. Run the tests:

   ```bash
   python test/run_tests.py
   ```

   There is one build, since ds18b20 has no settings, and none per RTOS: it reaches
   the RTOS only through osal, and osal's own tests cover each one.

3. Match the existing code style. The short version: 4 spaces and no tabs, Allman
   braces, `snake_case`, every file scope name prefixed with `ds18b20_`, a Doxygen
   block on every public function, section banners at 103 columns, and comments
   in plain 7-bit ASCII with no em dashes. A `.clang-format` in the project root
   handles the mechanical parts:

   ```bash
   clang-format -i src/ds18b20.c src/ds18b20.h
   ```

4. Keep the layers apart. `src/ds18b20.h` includes only the standard headers,
   `main.h` for the HAL's tick, `ow.h` for the bus and `osal.h` for the mutex and
   the waits. No pin, no timer and nothing RTOS specific belongs here. That is what
   lets the tests replace all of them on a PC.

A change to a wait, or to how an answer is judged, should also be tried on a real
sensor, and the pull request should say on which.

## What CI checks

Every pull request runs two jobs, and both must be green:

- the full test suite on Ubuntu, with `-Wall -Wextra -Wpedantic -Werror -Wundef`
- a cross compile of `src/ds18b20.c` for Cortex-M0+, M4, M7 and M33 with the same
  warning settings, against the real ow and osal, for each RTOS

Warnings are errors, so a build that warns will not merge.

## Questions

Open an issue, or reach me at nima.askari@gmail.com.
