# 🌡️ ds18b20

[![CI](https://github.com/nimaltd/ds18b20/actions/workflows/ci.yml/badge.svg)](https://github.com/nimaltd/ds18b20/actions/workflows/ci.yml)
[![Stars](https://img.shields.io/github/stars/nimaltd/ds18b20?style=social)](https://github.com/nimaltd/ds18b20)
[![License](https://img.shields.io/badge/license-Apache--2.0-blue)](LICENSE.md)

A driver for DS18B20 temperature sensors, written in C for the STM32 HAL.

One sensor or many on one pin, read with one call, and every temperature checked before you get it. It works on any STM32 family, bare metal or with FreeRTOS or ThreadX.

---

## ✨ What you get

- `ds18b20_measure()` has every sensor on the bus measure, waits, and reads them
  all. `ds18b20_measure_nb()` does it in the background of your main loop
- One sensor needs no search and no ROM code, and can be swapped for another while
  the program runs
- Many sensors on one pin measure at the same time, so ten of them take 0.9 seconds
  and not eight
- Each sensor has its own error. One that is unplugged does not stop the others
- The well known false 85 degrees of a sensor that lost its supply is reported as an
  error, and a true 85 is not. Some [copies](#%EF%B8%8F-troubleshooting) cannot tell
  the two apart
- Temperatures are whole numbers, 2437 for 24.37 degrees, so nothing needs floating
  point
- The wait follows the resolution of the sensors themselves, 0.1 seconds at 9 bits
  and 0.8 at 12
- No configuration file. There is nothing to set
- Small: 1.5 KB of flash and 40 bytes of RAM, 12 more for each sensor, next to
  [ow](https://github.com/nimaltd/ow), which takes 2.2 KB and 92 bytes
- Unit tested on every commit, and run on a real DS18B20

---

## 📁 Layout

```
src/    ds18b20.h, ds18b20.c, ds18b20_version.h
test/   host unit tests, run on a PC
```

Installed into a project, the code keeps its `src/` folder, with the README, changelog and licence files around it. There is no `test/`: the section below about the tests refers to this repository, not to an installed copy.

`ds18b20_version.h` is for code that needs to know the version: `#if DS18B20_VERSION >= DS18B20_VERSION_OF(3, 0, 0)`, or `DS18B20_VERSION_STRING` to print it.

---

## ⚙️ Installing it

[libNIMA](https://github.com/nimaltd/libNIMA) copies the library into your project and adds it to your CMake, STM32CubeIDE, Keil, IAR or Makefile project for you. Your project file is backed up first.

Get it once per machine from [its releases page](https://github.com/nimaltd/libNIMA/releases/latest): the installer for Windows, macOS or Linux, which puts the `libnima` command on your PATH as well.

Then, from the root of your STM32 project:

```bash
libnima nimaltd/ds18b20
```

ds18b20 talks to the bus through [ow](https://github.com/nimaltd/ow), and waits and locks through [osal](https://github.com/nimaltd/osal), so libNIMA puts those two in first, and asks for their folders like any library. One that is in your project already is kept, and nothing is asked.

### From a downloaded zip

Downloaded this repository with **Code**, **Download ZIP**? Give libNIMA the zip in place of `nimaltd/ds18b20`, with no need to unpack it:

```bash
libnima D:/Downloads/ds18b20-main.zip
```

Only the files the library needs are copied into your project, and the zip is left alone. An unpacked folder works the same way. On a machine with no internet, give it the other two as well, so it does not try to fetch them: `libnima D:/Downloads/ds18b20-main.zip D:/Downloads/ow-main.zip D:/Downloads/osal-main.zip`. [libNIMA's README](https://github.com/nimaltd/libNIMA#using-it) has every option, and how to install on a machine with no internet at all.

### Updating, and pinning a version

Run the same command again, and the code is replaced. ow and osal are updated only when ds18b20 needs a newer one, and your setting in `osal_config.h` is kept.

By default you get the newest code on `main`. To hold a project on one version, add `--ref` with a commit:

```bash
libnima nimaltd/ds18b20 --ref 0000000
```

### Or copy the files in by hand

1. Copy `src/ds18b20.h` and `src/ds18b20_version.h` into your project's `Core/Inc`
2. Copy `src/ds18b20.c` into your project's `Core/Src`
3. Do the same with the three files in the `src` folder of [ow](https://github.com/nimaltd/ow)
4. Copy every header in the `src` folder of [osal](https://github.com/nimaltd/osal) into `Core/Inc`

### Or add the whole repository to a CMake build

If you keep this repository as a submodule rather than installing it:

```cmake
add_subdirectory(osal)     # ds18b20 needs these two, and links them for you
add_subdirectory(ow)
add_subdirectory(ds18b20)
target_link_libraries(${CMAKE_PROJECT_NAME} nimaltd::ds18b20)

# Both are static libraries, so they do not inherit your application's include
# paths and defines, and they need main.h and the HAL. A CubeMX project keeps
# them on the stm32cubemx target.
target_link_libraries(ow PRIVATE stm32cubemx)
target_link_libraries(ds18b20 PRIVATE stm32cubemx)
```

The first `target_link_libraries` has no `PRIVATE` on purpose. CubeMX links your application without one, and CMake refuses to mix the two forms on one target. The RTOS setting comes from `osal/src/osal_config.h`, beside `osal.h`.

`libnima` avoids all of this: it writes an INTERFACE target instead, whose sources compile as part of your own target and inherit everything it has.

---

## 🔌 Wiring and CubeMX

| Sensor pin | Goes to |
|---|---|
| GND | Ground |
| DQ | Any GPIO pin, with a 4.7k resistor to the supply |
| VDD | The supply, 3.3 V |

Connect VDD. A DS18B20 can also run on two wires, with VDD tied to ground, but it then needs a strong pull up while it measures, and ow does not have one. Such a sensor starts anew instead of measuring, which you get as `DS18B20_ERR_POWER`.

In CubeMX the bus takes one open drain pin and one timer that counts microseconds:

1. The pin: **Output Open Drain**, output level **High**, **No pull**
2. A timer: clock source **Internal Clock**, the prescaler at the timer's clock in MHz minus 1, so `48-1` for 48 MHz, and its update interrupt enabled
3. In your code, hand the interrupt on to ow, as in the example below

[ow's README](https://github.com/nimaltd/ow#-cubemx-setup) has the details, and a bus with two pins for an isolator.

---

## 🚀 Getting started

One sensor on one pin. This is the whole program:

```c
#include "ow.h"
#include "ds18b20.h"

ow_t             bus;
ds18b20_t        thermo;
ds18b20_sensor_t sensor;

void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim)
{
    if (htim == &htim1)
    {
        ow_irq(&bus);
    }
}

int main(void)
{
    /* ... HAL init, MX_GPIO_Init(), MX_TIM1_Init() ... */

    ow_init(&bus, &htim1, GPIOA, GPIO_PIN_8);
    ds18b20_init(&thermo, &bus, &sensor, 1);

    while (1)
    {
        if (ds18b20_measure(&thermo) == DS18B20_ERR_NONE)
        {
            show(sensor.temperature);       /* 2437 is 24.37 degrees Celsius */
        }
    }
}
```

Every call returns `DS18B20_ERR_NONE` when it worked, which is 0. So check for it by name: `if (ds18b20_measure(...))` would mean "if it failed".

Declare the sensors outside of any function, or with `= { 0 }`. A ROM code of zeros means the only device on the bus, and that is what makes the search unnecessary.

The temperature is in hundredths of a degree. To print it without floating point:

```c
int t = sensor.temperature;

printf("%s%d.%02d C\n", (t < 0) ? "-" : "", abs(t) / 100, abs(t) % 100);
```

`ds18b20_to_fahrenheit()` turns it into hundredths of a degree Fahrenheit.

### Several sensors on one pin

Give it an array, and have it find them:

```c
ds18b20_sensor_t sensors[8];

ds18b20_init(&thermo, &bus, sensors, 8);

/* One damaged bit ends a search early, so it gets three tries. */
for (int i = 0; (i < 3) && (ds18b20_search(&thermo) != DS18B20_ERR_NONE); i++)
{
}

while (1)
{
    ds18b20_measure(&thermo);

    for (size_t i = 0; i < thermo.count; i++)
    {
        if (sensors[i].err == DS18B20_ERR_NONE)
        {
            show(i, sensors[i].temperature);
        }
    }
}
```

`thermo.count` says how many it has found. Other 1-Wire devices on the bus are passed over.

Do look at what `ds18b20_search()` returns. After an error the array holds only the sensors found before it, and `ds18b20_measure()` knows of no others: it goes on with those and returns `DS18B20_ERR_NONE`. If your product has a fixed number of sensors, compare `thermo.count` with it.

The call returns the error of the first sensor that failed, and goes on to the others. Each has its own in `err`. Where that is not `DS18B20_ERR_NONE`, `temperature` is still the one before.

The sensors come in the order of their codes. That stays the same for as long as the same sensors are there, but a new one can come in between. When a product has to know which is which, keep the codes, `sensors[i].rom`, and fill them in yourself rather than searching:

```c
ds18b20_sensor_t sensors[2] = {
    { .rom = { 0x28, { 0xC8, 0x00, 0x00, 0x9C, 0x0A, 0x00 }, 0x54 } },     /* boiler */
    { .rom = { 0x28, { 0x11, 0x00, 0x00, 0x9C, 0x0A, 0x00 }, 0x06 } },     /* outside */
};

ds18b20_init(&thermo, &bus, sensors, 2);
```

### Without waiting

`ds18b20_measure()` takes up to 0.8 seconds, most of it the sensors' own work. `ds18b20_measure_nb()` starts the same thing and returns at once, and `ds18b20_process()` moves it on from your main loop:

```c
ds18b20_measure_nb(&thermo);

while (1)
{
    if (!ds18b20_process(&thermo))
    {
        if (ds18b20_wait(&thermo) == DS18B20_ERR_NONE)
        {
            show(sensor.temperature);
        }

        ds18b20_measure_nb(&thermo);
    }

    /* The rest of your program. */
}
```

- `ds18b20_process()` returns at once: `true` while the job runs, `false` once it has ended
- `ds18b20_wait()` waits until it has ended, and returns how it ended. Called once `ds18b20_process()` has said `false`, it returns at once

It does not matter how often you call `ds18b20_process()`. A late call only makes the job end later. Until it has ended, every other call on that handle gets `DS18B20_ERR_BUSY`.

The bus itself is free while the sensors measure, so the same loop can use other devices on it with ow's own calls. One of them may get `OW_ERR_BUSY`, when a sensor is being read, and has to be tried again. [ow's README](https://github.com/nimaltd/ow#jobs-the-_nb-calls) shows how. The other way round, the job waits up to a second for a device that has the bus.

### Resolution

```c
ds18b20_set_resolution(&thermo, 9);
```

| Bits | Step | A measurement takes |
|---|---|---|
| 9 | 0.5 C | 0.1 s |
| 10 | 0.25 C | 0.2 s |
| 11 | 0.125 C | 0.4 s |
| 12 | 0.0625 C | 0.8 s |

Add 13 ms for each sensor to be read, or 8 ms for a single one without its code.

It goes to every sensor in the array, since they all measure together and the slowest one sets the time. The sensor forgets it when its supply goes, and takes the one in its EEPROM again, 12 bits from the factory. So call it once at every start. Without it, the sensors measure with what they have, and the driver finds that out by itself.

The EEPROM is never written, and the two alarm bytes keep what they hold.

### With an RTOS

Set `OSAL_RTOS` in your `osal_config.h`:

| Value | For |
|---|---|
| `OSAL_RTOS_NONE` | Bare metal, no RTOS |
| `OSAL_RTOS_CMSIS_V1` | FreeRTOS through CMSIS-RTOS v1, `cmsis_os.h` |
| `OSAL_RTOS_CMSIS_V2` | FreeRTOS through CMSIS-RTOS v2, `cmsis_os2.h` |
| `OSAL_RTOS_THREADX` | ThreadX, `tx_api.h` |

`ds18b20_measure()` then sleeps while the sensors work, and your other threads run. Call it from as many threads as you like: they take turns. Other threads can use other devices on the same bus meanwhile.

Read the temperatures in the thread that measured, and hand them on from there. Another thread that looks into the array may find a new temperature next to an old error.

Start the RTOS first. With one set, call every function from a thread, `ds18b20_init()` included, and never from `main()` before the kernel starts. A job belongs to the thread that started it, so ask `ds18b20_process()` and `ds18b20_wait()` from there. While it runs, another thread that uses the bus may get `OW_ERR_BUSY`.

---

## 🧰 API

| Function | What it does |
|---|---|
| `ds18b20_err_t ds18b20_init(ds18b20_t *handle, ow_t *bus, ds18b20_sensor_t *sensors, size_t max)` | Set up the sensors of one bus. Call it once per bus, after `ow_init()` |
| `ds18b20_err_t ds18b20_search(ds18b20_t *handle)` | Find the sensors and fill the array. `handle->count` says how many |
| `ds18b20_err_t ds18b20_set_resolution(ds18b20_t *handle, uint8_t bits)` | Give every sensor 9 to 12 bits |
| `ds18b20_err_t ds18b20_measure(ds18b20_t *handle)` | Have every sensor measure, and read them all |
| `ds18b20_err_t ds18b20_measure_nb(ds18b20_t *handle)` | The same as a job: start it and return at once |
| `bool ds18b20_process(ds18b20_t *handle)` | Move the job on. `true` while it runs. Returns at once |
| `ds18b20_err_t ds18b20_wait(ds18b20_t *handle)` | Wait until the job has ended, and return how it ended |
| `int16_t ds18b20_to_fahrenheit(int16_t celsius)` | Hundredths of a degree Celsius to Fahrenheit |

What each `ds18b20_sensor_t` holds:

| Member | Is |
|---|---|
| `rom` | Its ROM code, or all zeros for the only device on the bus |
| `temperature` | Hundredths of a degree Celsius, from the last measurement that worked |
| `bits` | Its resolution, or 0 until it has answered |
| `err` | How its last measurement went. `DS18B20_ERR_INVALID` before the first |

| Error | Means |
|---|---|
| `DS18B20_ERR_NONE` | Done, or from `ds18b20_measure_nb()`, started |
| `DS18B20_ERR_INVALID` | A handle or a bus that is not set up, or a resolution that does not exist |
| `DS18B20_ERR_BUS` | The line is low when it should be high: shorted, or no pull up |
| `DS18B20_ERR_NO_DEVICE` | No sensor on the bus, or this one is gone |
| `DS18B20_ERR_CRC` | What the sensor sent was damaged on the way |
| `DS18B20_ERR_FULL` | More sensors than the array has room for. It holds the first ones |
| `DS18B20_ERR_TIMEOUT` | The bus timer's interrupt does not come |
| `DS18B20_ERR_MUTEX` | The RTOS could not create the mutex, usually a heap that is too small, or refused it, as from an interrupt |
| `DS18B20_ERR_BUSY` | A `_nb` job still runs, on this handle or on the bus |
| `DS18B20_ERR_POWER` | The sensor lost its supply while it measured, or since the last time |
| `DS18B20_ERR_RESOLUTION` | The sensor did not take the resolution. Some copies only know 12 bits |

The first nine have the same values as ow's. Only `ds18b20_to_fahrenheit()` may be called from an interrupt.

A `NULL` pointer is a bug in the calling code, so it is not returned as an error: `assert_param()` stops at it, the way the HAL does. That needs **Enable Full Assert** in CubeMX (Project Manager, Code Generator), which defines `USE_FULL_ASSERT`. Turn it on while developing, and a `NULL` lands in `assert_failed()` with the file and line. Without it, nothing checks.

---

## 🧪 Running the tests

The tests run on your PC, not on hardware. ow and osal are replaced by fakes, and the sensors are made up: they take as long as the datasheet allows, hold their old temperature until then, lose their supply, go missing, and send damaged answers. Every temperature from -55 to 125 is tried at every resolution. You need cmake and any C compiler, nothing else: [Unity](https://github.com/ThrowTheSwitch/Unity) is vendored into `test/unity/`, so there is nothing to install.

One command does everything:

```bash
python test/run_tests.py
```

It configures, builds and runs the suite, then tells you plainly whether it passed. The bits on the line are ow's, and the RTOS is osal's. Each has its own tests. Add `--clean` to start from an empty build folder.

If you prefer doing it by hand:

```bash
cmake -S . -B build -DDS18B20_BUILD_TESTS=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

---

## ⬆️ Coming from version 2

Move [ow to version 2](https://github.com/nimaltd/ow#%EF%B8%8F-coming-from-version-1) at the same time. The bus is set up by `ow_init()` now, and the timer's interrupt goes to `ow_irq()`.

| Was | Is now |
|---|---|
| `ds18b20_init(&h, &ow_init_struct)` | `ow_init(&bus, &htim, port, pin)`, then `ds18b20_init(&h, &bus, sensors, max)` |
| `ds18b20_update_rom_id(&h)` | `ds18b20_search(&h)`, and not needed for a single sensor |
| `ds18b20_cnv(&h)`, `ds18b20_is_cnv_done(&h)`, `ds18b20_req_read(&h, i)` and `ds18b20_read_c(&h)` | `ds18b20_measure_nb(&h)` and `ds18b20_process(&h)`, or `ds18b20_measure(&h)`, then `sensors[i].temperature` |
| `ds18b20_is_busy(&h)` | `ds18b20_process(&h)` |
| `ds18b20_last_error(&h)` | `ds18b20_wait(&h)`, and `sensors[i].err` |
| `DS18B20_ERROR`, a temperature of -10000 | `sensors[i].err` |
| `ds18b20_conf(&h, &conf)` | `ds18b20_set_resolution(&h, bits)`. The alarm limits are gone |
| `ds18b20_read_last_cnv_bit(&h)` | `sensors[i].bits` |
| `ds18b20_cnv_to_f(t)` | `ds18b20_to_fahrenheit(t)` |

Two faults of version 2 may have shaped your code: with the cable out it read 0.00 degrees, and above 36.40 degrees Celsius its Fahrenheit was wrong. The [changelog](CHANGELOG.md) lists all that is fixed.

---

## 🛠️ Troubleshooting

**`DS18B20_ERR_POWER`.** The sensor started anew while it measured, and would have shown 85 degrees. Check that VDD goes to the supply and not to ground, and put a capacitor of 100 nF at the sensor. It comes once after the sensor has been off, and then goes by itself.

**`DS18B20_ERR_POWER` at 85 degrees, every time, and the supply is fine.** The sensor is a copy. An original changes one byte of its answer once it has measured, and that tells a true 85 from the false one. Some copies never change it, so they give this error at a true 85.0 as well. One kind always has it as if it had measured, and its false 85 gets through. If your product works around 85 degrees, buy the sensors from a distributor. [This list](https://github.com/cpetrich/counterfeit_DS18B20) says how to tell the copies.

**`DS18B20_ERR_NO_DEVICE`, and the sensor is there.** Check the timer's prescaler, then the wiring. In a sensor's own `err`, with others working, its ROM code is not the one on the bus: search again.

**`DS18B20_ERR_CRC` with a single sensor and no search.** There is more than one device on the bus, and they all answer at once. Search, or fill in the code.

**`DS18B20_ERR_CRC` now and then.** Long cables and a pull up that is too weak for them. Try 2.2k.

**`DS18B20_ERR_TIMEOUT`.** The timer's interrupt does not reach `ow_irq()`. [ow's README](https://github.com/nimaltd/ow#%EF%B8%8F-troubleshooting) says what to check.

**The temperature is a little high.** A sensor that measures without a pause warms itself, and one soldered next to the MCU or a regulator is warmed by them. Measure less often, or give it some distance.

**Readings are off by degrees.** Many DS18B20 sold cheaply are copies, and some are far outside of the half degree the original keeps. Compare two of them in the same place.

---

## 🤝 Contributing

Bug reports and pull requests are welcome. See [CONTRIBUTING.md](CONTRIBUTING.md) for the style rules and how to run the tests. Nothing to sign, just open a pull request.

---

## 💖 Support

I write these libraries in my own time and give them away, because good tools should be easy to get. If this one saved you an afternoon, there are two things that genuinely help:

**⭐ Star the repo.** It costs you one click, it helps other engineers find the library, and it is the main reason I keep going.

**☕ [Buy me a coffee on Ko-fi](https://ko-fi.com/nimaltd).** Any amount is a real motivation to keep writing, documenting and maintaining this work.

[![GitHub](https://img.shields.io/badge/GitHub-Follow-black?style=for-the-badge&logo=github)](https://github.com/NimaLTD)
[![YouTube](https://img.shields.io/badge/YouTube-Subscribe-red?style=for-the-badge&logo=youtube)](https://youtube.com/@nimaltd)
[![Instagram](https://img.shields.io/badge/Instagram-Follow-purple?style=for-the-badge&logo=instagram)](https://instagram.com/github.nimaltd)
[![LinkedIn](https://img.shields.io/badge/LinkedIn-Connect-blue?style=for-the-badge&logo=linkedin)](https://linkedin.com/in/nimaltd)
[![Email](https://img.shields.io/badge/Email-Contact-red?style=for-the-badge&logo=gmail)](mailto:nima.askari@gmail.com)
[![Ko-fi](https://img.shields.io/badge/Ko--fi-Support-orange?style=for-the-badge&logo=ko-fi)](https://ko-fi.com/nimaltd)

---

## 📜 License

Apache License 2.0. See [LICENSE.md](LICENSE.md).

You are free to use this in commercial and closed source products. What the license asks in return is that you keep the copyright notice and pass along the [NOTICE](NOTICE) file, so the credit travels with the code.

The test folder vendors [Unity](https://github.com/ThrowTheSwitch/Unity) under its own MIT license, kept in [test/unity/LICENSE.txt](test/unity/LICENSE.txt). It is only used for testing and is not part of what you flash to a device.
