/**
 * @file        ds18b20.c
 * @brief       DS18B20 temperature sensors, one or many on a 1-Wire bus, on the STM32 HAL.
 *
 * @author      Nima Askari (NimaLTD)
 * @website     https://nimaltd.com
 * @email       nima.askari@gmail.com
 * @github      https://www.github.com/nimaltd
 * @linkedin    https://www.linkedin.com/in/nimaltd
 * @youtube     https://www.youtube.com/@nimaltd
 * @instagram   https://instagram.com/github.nimaltd
 *
 * @copyright   (c) 2026 Nima Askari (NimaLTD)
 *              SPDX-License-Identifier: Apache-2.0
 *              See LICENSE.md in the project root for the full license text.
 */

/*
 * ****************************************************************************************************
 * Includes
 * ****************************************************************************************************
*/

#include "ds18b20.h"
#include <string.h>

/*
 * ****************************************************************************************************
 * Macros
 * ****************************************************************************************************
*/

/* The first byte of every DS18B20's ROM code. */
#define DS18B20_FAMILY          0x28U

/* The commands it knows. */
#define DS18B20_CONVERT         0x44U
#define DS18B20_WRITE_PAD       0x4EU
#define DS18B20_READ_PAD        0xBEU

/* The bytes of its scratchpad. The two alarm bytes are the user's, to keep
   anything in. */
#define DS18B20_PAD_TEMP_LOW    0U
#define DS18B20_PAD_TEMP_HIGH   1U
#define DS18B20_PAD_ALARM_HIGH  2U
#define DS18B20_PAD_ALARM_LOW   3U
#define DS18B20_PAD_CONFIG      4U
#define DS18B20_PAD_REST        6U
#define DS18B20_PAD_CRC         8U

/* The resolution is in bits 5 and 6 of the config byte, 0 for 9 bits. The other
   five low ones are always 1. */
#define DS18B20_CONFIG_SHIFT    5U
#define DS18B20_CONFIG_ONES     0x1FU

#define DS18B20_BITS_MIN        9U
#define DS18B20_BITS_MAX        12U

/* How long a conversion gets at 12 bits, in milliseconds, and half of it for
   each bit less. The datasheet says 750, and the rest is for a tick that comes
   from an RC oscillator. */
#define DS18B20_CONVERT_MS      800U

/* What a sleep may be short of: one tick of an RTOS, at 100 Hz, which is what
   ThreadX comes with. The first tick of a sleep may be nearly over. */
#define DS18B20_TICK_MS         10U

/* What a sensor holds from power up to the end of its first conversion: 85
   degrees, and this in the byte that otherwise goes along with the temperature,
   and is 0x10 for a true 85. Some copies have this in it all the time, so a true
   85 from them is taken for the false one. Nothing else tells the two apart. */
#define DS18B20_POWER_UP_TEMP   0x0550U
#define DS18B20_POWER_UP_REST   0x0CU

/* How long a measurement goes on asking for a bus that another device's job has, in
   milliseconds. */
#define DS18B20_BUS_MS          1000U

/* ow_process() once returned a bool, under the version ow still has. Taken for an
   ow_err_t, its true for "still running" is an error, so an old ow.h stops here. */
_Static_assert(_Generic(ow_process((ow_t *)NULL), bool: 0, default: 1),
               "ow is older than this ds18b20: update it from nimaltd/one-wire");

/*
 * ****************************************************************************************************
 * Types
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief Where the measurement is.
 */
typedef enum
{
    DS18B20_STEP_IDLE    = 0, /**< Nothing: no measurement.                               */
    DS18B20_STEP_CONVERT = 1, /**< Waits for the convert command to go out.               */
    DS18B20_STEP_ASK     = 2, /**< Reads the next sensor once its conversion is over.     */
    DS18B20_STEP_READ    = 3, /**< Waits for that sensor's answer.                        */

} ds18b20_step_t;

/*
 * ****************************************************************************************************
 * Private function prototypes
 * ****************************************************************************************************
*/

static ds18b20_err_t   ds18b20_find(ds18b20_t *handle);
static ds18b20_err_t   ds18b20_set_one(ds18b20_t *handle, ds18b20_sensor_t *sensor, uint8_t bits);
static ds18b20_err_t   ds18b20_measure_all(ds18b20_t *handle);
static ds18b20_err_t   ds18b20_start(ds18b20_t *handle);
static void            ds18b20_step(ds18b20_t *handle);
static ds18b20_err_t   ds18b20_plan(ds18b20_t *handle);
static uint32_t        ds18b20_convert_ms(const ds18b20_t *handle);
static const ow_rom_t *ds18b20_rom(const ds18b20_sensor_t *sensor);
static ds18b20_err_t   ds18b20_read_pad(ds18b20_t *handle, const ds18b20_sensor_t *sensor);
static ds18b20_err_t   ds18b20_check_pad(const ds18b20_t *handle);
static uint8_t         ds18b20_pad_bits(const ds18b20_t *handle);
static ds18b20_err_t   ds18b20_take(ds18b20_t *handle, ds18b20_sensor_t *sensor, ds18b20_err_t err);
static void            ds18b20_fail_all(ds18b20_t *handle, ds18b20_err_t err);
static void            ds18b20_ask(ds18b20_t *handle);
static void            ds18b20_next(ds18b20_t *handle, ds18b20_err_t err);

/*
 * ****************************************************************************************************
 * Public function implementations
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief Set up the sensors of one bus.
 *
 * The ROM codes in the array are left alone. Fill them in before, have
 * ds18b20_search() do it after, or leave them 0 for a single sensor.
 *
 * @param[out]    handle   Handle to set up.
 * @param[in]     bus      The bus, from ow_init(). Other devices may be on it too.
 * @param[in,out] sensors  One entry for each sensor. Must stay where it is.
 * @param[in]     max      How many entries.
 * @return DS18B20_ERR_NONE or DS18B20_ERR_MUTEX.
 */
ds18b20_err_t ds18b20_init(ds18b20_t *handle, ow_t *bus, ds18b20_sensor_t *sensors, size_t max)
{
    ds18b20_err_t err = DS18B20_ERR_MUTEX;

    assert_param(handle != NULL);
    assert_param(bus != NULL);
    assert_param(sensors != NULL);
    assert_param(max > 0U);

    /* No bus marks the handle as not set up, and every call refuses it. */
    handle->bus     = NULL;
    handle->sensors = sensors;
    handle->max     = max;
    handle->count   = max;
    handle->step    = (uint8_t)DS18B20_STEP_IDLE;
    handle->result  = DS18B20_ERR_NONE;

    for (size_t i = 0U; i < max; i++)
    {
        sensors[i].temperature = 0;
        sensors[i].bits        = 0U;
        sensors[i].err         = DS18B20_ERR_INVALID;
    }

    if (osal_mutex_create(&handle->mutex) == OSAL_ERR_NONE)
    {
        handle->bus = bus;
        err         = DS18B20_ERR_NONE;
    }

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Find the sensors on the bus and fill the array with them. Not from an interrupt.
 *
 * Other devices on the bus are passed over. Afterwards count in the handle says
 * how many entries are filled in, also after an error.
 *
 * @param[in,out] handle  Handle from ds18b20_init().
 * @return DS18B20_ERR_NONE once every sensor is found, DS18B20_ERR_NO_DEVICE when there is none, or
 *         the DS18B20_ERR_ value that says what went wrong.
 */
ds18b20_err_t ds18b20_search(ds18b20_t *handle)
{
    ds18b20_err_t err = DS18B20_ERR_INVALID;

    assert_param(handle != NULL);

    /* Runs once. A check that fails breaks out to the one return at the end. */
    do
    {
        if (handle->bus == NULL)
        {
            break;
        }

        /* For ever is safe: whoever has the mutex gives it back within the time
           its own measurement may take. */
        if (osal_mutex_lock(&handle->mutex, HAL_MAX_DELAY) != OSAL_ERR_NONE)
        {
            err = DS18B20_ERR_MUTEX;
            break;
        }

        /* No break from here on: the mutex is held. A measurement under way
           has the handle, also while nobody has the mutex. */
        err = DS18B20_ERR_BUSY;

        if (handle->step == (uint8_t)DS18B20_STEP_IDLE)
        {
            err = ds18b20_find(handle);
        }

        osal_mutex_unlock(&handle->mutex);
    }
    while (false);

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Give every sensor a resolution, until it loses its supply. Not from an interrupt.
 *
 * The alarm bytes of the sensor are kept, and its EEPROM is not written. A sensor
 * that fails does not keep the others from theirs.
 *
 * @param[in,out] handle  Handle from ds18b20_init().
 * @param[in]     bits    9 to 12. A conversion takes 100, 200, 400 or 800 ms.
 * @return DS18B20_ERR_NONE once every sensor has it, or the DS18B20_ERR_ value of the first that has not.
 */
ds18b20_err_t ds18b20_set_resolution(ds18b20_t *handle, uint8_t bits)
{
    ds18b20_err_t err = DS18B20_ERR_INVALID;

    assert_param(handle != NULL);

    /* Runs once. A check that fails breaks out to the one return at the end. */
    do
    {
        if ((handle->bus == NULL) || (bits < DS18B20_BITS_MIN) || (bits > DS18B20_BITS_MAX))
        {
            break;
        }

        /* For ever is safe: whoever has the mutex gives it back within the time
           its own measurement may take. */
        if (osal_mutex_lock(&handle->mutex, HAL_MAX_DELAY) != OSAL_ERR_NONE)
        {
            err = DS18B20_ERR_MUTEX;
            break;
        }

        /* No break from here on: the mutex is held. A measurement under way
           has the handle, also while nobody has the mutex. */
        err = DS18B20_ERR_BUSY;

        if (handle->step == (uint8_t)DS18B20_STEP_IDLE)
        {
            err = (handle->count > 0U) ? DS18B20_ERR_NONE : DS18B20_ERR_NO_DEVICE;

            for (size_t i = 0U; i < handle->count; i++)
            {
                ds18b20_err_t one = ds18b20_set_one(handle, &handle->sensors[i], bits);

                if (err == DS18B20_ERR_NONE)
                {
                    err = one;
                }
            }
        }

        osal_mutex_unlock(&handle->mutex);
    }
    while (false);

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Have every sensor measure, and read them all. Not from an interrupt.
 *
 * They all measure at the same time. The wait is the time of the highest
 * resolution among them, and then 13 ms for each to be read.
 *
 * @param[in,out] handle  Handle from ds18b20_init().
 * @return DS18B20_ERR_NONE when every temperature is new, or the DS18B20_ERR_ value of the first
 *         sensor that failed. Each sensor has its own as well.
 */
ds18b20_err_t ds18b20_measure(ds18b20_t *handle)
{
    ds18b20_err_t err = DS18B20_ERR_INVALID;

    assert_param(handle != NULL);

    /* Runs once. A check that fails breaks out to the one return at the end. */
    do
    {
        if (handle->bus == NULL)
        {
            break;
        }

        /* For ever is safe: whoever has the mutex gives it back within the time
           its own measurement may take. */
        if (osal_mutex_lock(&handle->mutex, HAL_MAX_DELAY) != OSAL_ERR_NONE)
        {
            err = DS18B20_ERR_MUTEX;
            break;
        }

        /* No break from here on: the mutex is held. A measurement under way
           has the handle, also while nobody has the mutex. */
        err = DS18B20_ERR_BUSY;

        if (handle->step == (uint8_t)DS18B20_STEP_IDLE)
        {
            err = ds18b20_measure_all(handle);
        }

        osal_mutex_unlock(&handle->mutex);
    }
    while (false);

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Measure a step at a time. Call it on every pass of the loop. Not from an interrupt.
 *
 * @param[in,out] handle  Handle from ds18b20_init().
 * @return DS18B20_ERR_BUSY while the measurement goes on, then DS18B20_ERR_NONE when every
 *         temperature is new, or the DS18B20_ERR_ value of the first sensor that failed. The
 *         call after that starts the next one.
 */
ds18b20_err_t ds18b20_measure_nb(ds18b20_t *handle)
{
    ds18b20_err_t err = DS18B20_ERR_INVALID;

    assert_param(handle != NULL);

    /* Runs once. A check that fails breaks out to the one return at the end. */
    do
    {
        if (handle->bus == NULL)
        {
            break;
        }

        /* A call with no measurement under way starts one. */
        if (handle->step == (uint8_t)DS18B20_STEP_IDLE)
        {
            err = ds18b20_start(handle);

            if (err != DS18B20_ERR_NONE)
            {
                break;
            }
        }

        /* Nothing is lost when it is called late: the sensors keep what they
           measured. */
        ds18b20_step(handle);

        err = (handle->step == (uint8_t)DS18B20_STEP_IDLE) ? handle->result : DS18B20_ERR_BUSY;
    }
    while (false);

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Hundredths of a degree Celsius to hundredths of a degree Fahrenheit.
 *
 * @param[in] celsius  2437 for 24.37 degrees.
 * @return 7587 for that, rounded to the nearest.
 */
int16_t ds18b20_to_fahrenheit(int16_t celsius)
{
    int32_t fifths = (int32_t)celsius * 9;

    return (int16_t)(((fifths + ((fifths < 0) ? -2 : 2)) / 5) + 3200);
}

/*
 * ****************************************************************************************************
 * Private function implementations
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief Find the sensors on the bus and fill the array with them.
 *
 * @param[in,out] handle  Handle with its mutex held and no measurement under way.
 * @return What ds18b20_search() returns.
 */
static ds18b20_err_t ds18b20_find(ds18b20_t *handle)
{
    size_t found = 0U;

    /* ow writes the codes one after the other, and a code is smaller than an
       entry, so the array has room for them all at its start. */
    ds18b20_err_t err = (ds18b20_err_t)ow_search(handle->bus, DS18B20_FAMILY,
                                                 (ow_rom_t *)(void *)handle->sensors, handle->max, &found);

    /* Then each goes to its own entry. The last one first, so none is written
       over before it has moved. */
    for (size_t i = found; i > 0U; i--)
    {
        ds18b20_sensor_t *sensor = &handle->sensors[i - 1U];

        (void)memmove(&sensor->rom, (const uint8_t *)handle->sensors + ((i - 1U) * sizeof(ow_rom_t)),
                      sizeof(ow_rom_t));
        sensor->temperature = 0;
        sensor->bits        = 0U;
        sensor->err         = DS18B20_ERR_INVALID;
    }

    if ((err == DS18B20_ERR_NONE) && (found == 0U))
    {
        /* Something is on the bus, but no DS18B20. */
        err = DS18B20_ERR_NO_DEVICE;
    }

    /* Refused as busy, the search never ran, and what the last one found still
       holds. */
    if (err != DS18B20_ERR_BUSY)
    {
        handle->count = found;
    }

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Give one sensor a resolution.
 *
 * @param[in,out] handle  Handle with its mutex held and no measurement under way.
 * @param[in,out] sensor  The sensor.
 * @param[in]     bits    9 to 12.
 * @return DS18B20_ERR_NONE once it has it, or the DS18B20_ERR_ value that says what went wrong.
 */
static ds18b20_err_t ds18b20_set_one(ds18b20_t *handle, ds18b20_sensor_t *sensor, uint8_t bits)
{
    ds18b20_err_t err = ds18b20_read_pad(handle, sensor);

    if ((err == DS18B20_ERR_NONE) && (ds18b20_pad_bits(handle) != bits))
    {
        /* The sensor takes these three together or not at all, so the alarm
           bytes are written back as they were. */
        const uint8_t set[3] = {
            handle->pad[DS18B20_PAD_ALARM_HIGH],
            handle->pad[DS18B20_PAD_ALARM_LOW],
            (uint8_t)(((bits - DS18B20_BITS_MIN) << DS18B20_CONFIG_SHIFT) | DS18B20_CONFIG_ONES),
        };

        err = (ds18b20_err_t)ow_xfer(handle->bus, ds18b20_rom(sensor), DS18B20_WRITE_PAD, set, sizeof(set),
                                     NULL, 0U);

        /* It says nothing to a write, so ask it. */
        if (err == DS18B20_ERR_NONE)
        {
            err = ds18b20_read_pad(handle, sensor);
        }

        if ((err == DS18B20_ERR_NONE) && (ds18b20_pad_bits(handle) != bits))
        {
            err = DS18B20_ERR_RESOLUTION;
        }
    }

    if ((err == DS18B20_ERR_NONE) || (err == DS18B20_ERR_RESOLUTION))
    {
        sensor->bits = ds18b20_pad_bits(handle);
    }

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Have every sensor measure, wait, and read them all.
 *
 * @param[in,out] handle  Handle with its mutex held and no measurement under way.
 * @return What ds18b20_measure() returns.
 */
static ds18b20_err_t ds18b20_measure_all(ds18b20_t *handle)
{
    ds18b20_err_t err = ds18b20_plan(handle);

    if (err == DS18B20_ERR_NONE)
    {
        /* With no ROM code it is for every sensor at once. */
        err = (ds18b20_err_t)ow_xfer(handle->bus, NULL, DS18B20_CONVERT, NULL, 0U, NULL, 0U);
    }

    if (err == DS18B20_ERR_NONE)
    {
        /* The bus is free meanwhile, for another thread's devices. */
        osal_delay_ms(ds18b20_convert_ms(handle) + DS18B20_TICK_MS);

        for (size_t i = 0U; i < handle->count; i++)
        {
            ds18b20_sensor_t *sensor = &handle->sensors[i];
            ds18b20_err_t    one     = (ds18b20_err_t)ow_xfer(handle->bus, ds18b20_rom(sensor),
                                                              DS18B20_READ_PAD, NULL, 0U, handle->pad,
                                                              sizeof(handle->pad));

            one = ds18b20_take(handle, sensor, one);

            if (err == DS18B20_ERR_NONE)
            {
                err = one;
            }
        }
    }
    else
    {
        ds18b20_fail_all(handle, err);
    }

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Start a measurement: send the convert command. ds18b20_step() does the rest.
 *
 * @param[in,out] handle  Handle from ds18b20_init(), with no measurement under way.
 * @return DS18B20_ERR_NONE once started, or the DS18B20_ERR_ value that says why not.
 */
static ds18b20_err_t ds18b20_start(ds18b20_t *handle)
{
    ds18b20_err_t err  = DS18B20_ERR_BUSY;
    /* Tried once, with no wait, and held only to start: from then on the step
       keeps the others out. */
    osal_err_t    lock = osal_mutex_lock(&handle->mutex, 0U);

    if (lock == OSAL_ERR_TIMEOUT)
    {
        /* Another thread measures, and has the handle until it is done. */
    }
    else if (lock != OSAL_ERR_NONE)
    {
        err            = DS18B20_ERR_MUTEX;
        handle->result = err;
    }
    else
    {
        /* Another thread may have started one since the step was looked at. */
        if (handle->step == (uint8_t)DS18B20_STEP_IDLE)
        {
            err = ds18b20_plan(handle);

            if (err == DS18B20_ERR_NONE)
            {
                /* With no ROM code it is for every sensor at once. */
                err = (ds18b20_err_t)ow_xfer_nb(handle->bus, NULL, DS18B20_CONVERT, NULL, 0U, NULL, 0U);
            }

            if (err == DS18B20_ERR_NONE)
            {
                handle->step = (uint8_t)DS18B20_STEP_CONVERT;
            }
            else
            {
                ds18b20_fail_all(handle, err);
            }

            handle->result = err;
        }

        osal_mutex_unlock(&handle->mutex);
    }

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Move the measurement on as far as the time and the bus allow. Returns at once.
 *
 * @param[in,out] handle  Handle from ds18b20_init(), with a measurement under way.
 */
static void ds18b20_step(ds18b20_t *handle)
{
    ds18b20_err_t err;

    switch ((ds18b20_step_t)handle->step)
    {
        case DS18B20_STEP_CONVERT:
            err = (ds18b20_err_t)ow_process(handle->bus);

            if (err == DS18B20_ERR_NONE)
            {
                handle->start = HAL_GetTick();
                handle->at    = 0U;
                handle->step  = (uint8_t)DS18B20_STEP_ASK;
            }
            else if (err != DS18B20_ERR_BUSY)
            {
                ds18b20_fail_all(handle, err);
                handle->result = err;
                handle->step   = (uint8_t)DS18B20_STEP_IDLE;
            }
            else
            {
                /* The convert command is still on its way. */
            }
            break;

        case DS18B20_STEP_ASK:
            ds18b20_ask(handle);
            break;

        case DS18B20_STEP_READ:
            err = (ds18b20_err_t)ow_process(handle->bus);

            if (err != DS18B20_ERR_BUSY)
            {
                ds18b20_next(handle, err);
            }
            break;

        case DS18B20_STEP_IDLE:
        default:
            /* No measurement. */
            break;
    }
}

/*****************************************************************************************************/
/**
 * @brief Work out the resolution to wait for: the highest one of all the sensors.
 *
 * @param[in,out] handle  Handle with its mutex held.
 * @return DS18B20_ERR_NONE, or DS18B20_ERR_NO_DEVICE when there is no sensor to measure.
 */
static ds18b20_err_t ds18b20_plan(ds18b20_t *handle)
{
    handle->bits = DS18B20_BITS_MIN;

    for (size_t i = 0U; i < handle->count; i++)
    {
        /* One that has never answered may have any resolution. */
        uint8_t bits = (handle->sensors[i].bits != 0U) ? handle->sensors[i].bits : DS18B20_BITS_MAX;

        handle->bits = (bits > handle->bits) ? bits : handle->bits;
    }

    return (handle->count > 0U) ? DS18B20_ERR_NONE : DS18B20_ERR_NO_DEVICE;
}

/*****************************************************************************************************/
/**
 * @brief How long the conversion takes.
 *
 * @param[in] handle  Handle with its bits worked out.
 * @return Milliseconds.
 */
static uint32_t ds18b20_convert_ms(const ds18b20_t *handle)
{
    return DS18B20_CONVERT_MS >> (DS18B20_BITS_MAX - handle->bits);
}

/*****************************************************************************************************/
/**
 * @brief What ow wants to know the sensor by.
 *
 * @param[in] sensor  The sensor.
 * @return Its ROM code, or NULL, which is every device, when it is the only one.
 */
static const ow_rom_t *ds18b20_rom(const ds18b20_sensor_t *sensor)
{
    return (sensor->rom.family != 0U) ? &sensor->rom : NULL;
}

/*****************************************************************************************************/
/**
 * @brief Read a sensor's scratchpad and check it.
 *
 * @param[in,out] handle  Handle with its mutex held. Its pad takes the bytes.
 * @param[in]     sensor  The sensor.
 * @return DS18B20_ERR_NONE when the pad is good, or the DS18B20_ERR_ value that says why not.
 */
static ds18b20_err_t ds18b20_read_pad(ds18b20_t *handle, const ds18b20_sensor_t *sensor)
{
    ds18b20_err_t err = (ds18b20_err_t)ow_xfer(handle->bus, ds18b20_rom(sensor), DS18B20_READ_PAD, NULL, 0U,
                                               handle->pad, sizeof(handle->pad));

    return (err == DS18B20_ERR_NONE) ? ds18b20_check_pad(handle) : err;
}

/*****************************************************************************************************/
/**
 * @brief Check a scratchpad by its CRC.
 *
 * @param[in] handle  Handle with a pad just read.
 * @return DS18B20_ERR_NONE, DS18B20_ERR_CRC, or DS18B20_ERR_NO_DEVICE when nobody sent it.
 */
static ds18b20_err_t ds18b20_check_pad(const ds18b20_t *handle)
{
    const uint8_t *pad = handle->pad;
    ds18b20_err_t err  = DS18B20_ERR_NONE;

    if (ow_crc8(pad, sizeof(handle->pad)) != 0U)
    {
        /* Another device may have answered the reset. When this one did not
           speak, the line stayed high. */
        err = ((pad[DS18B20_PAD_TEMP_LOW] & pad[DS18B20_PAD_CONFIG] & pad[DS18B20_PAD_CRC]) == 0xFFU) ?
              DS18B20_ERR_NO_DEVICE : DS18B20_ERR_CRC;
    }

    return err;
}

/*****************************************************************************************************/
/**
 * @brief The resolution a scratchpad tells of.
 *
 * @param[in] handle  Handle with a good pad.
 * @return 9 to 12.
 */
static uint8_t ds18b20_pad_bits(const ds18b20_t *handle)
{
    return (uint8_t)(DS18B20_BITS_MIN + ((handle->pad[DS18B20_PAD_CONFIG] >> DS18B20_CONFIG_SHIFT) & 3U));
}

/*****************************************************************************************************/
/**
 * @brief Take what a sensor answered, and put its temperature or its error in its entry.
 *
 * @param[in]     handle  Handle with the pad just read.
 * @param[in,out] sensor  The sensor it is from.
 * @param[in]     err     How the transfer went.
 * @return How the measurement went, the sensor's err.
 */
static ds18b20_err_t ds18b20_take(ds18b20_t *handle, ds18b20_sensor_t *sensor, ds18b20_err_t err)
{
    if (err == DS18B20_ERR_NONE)
    {
        err = ds18b20_check_pad(handle);
    }

    if (err == DS18B20_ERR_NONE)
    {
        uint32_t raw = handle->pad[DS18B20_PAD_TEMP_LOW] |
                       ((uint32_t)handle->pad[DS18B20_PAD_TEMP_HIGH] << 8U);

        sensor->bits = ds18b20_pad_bits(handle);

        if ((sensor->bits > handle->bits) ||
            ((raw == DS18B20_POWER_UP_TEMP) && (handle->pad[DS18B20_PAD_REST] == DS18B20_POWER_UP_REST)))
        {
            /* It started anew on the way. Either it has forgotten its
               resolution, and the wait was too short for the one it has now, or
               it holds what it wakes up with. The next measurement waits for
               its new resolution. */
            err = DS18B20_ERR_POWER;
        }
        else
        {
            /* Below 12 bits the lowest ones mean nothing. What is left is in
               sixteenths of a degree, and a sixteenth is 25 / 4 hundredths. */
            int32_t quarters = 25 * (int32_t)(int16_t)(raw & (0xFFFFU << (DS18B20_BITS_MAX - sensor->bits)));

            sensor->temperature = (int16_t)((quarters + ((quarters < 0) ? -2 : 2)) / 4);
        }
    }

    sensor->err = err;

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Give every sensor the error that kept all of them from measuring.
 *
 * @param[in,out] handle  Handle with its sensors.
 * @param[in]     err     The error.
 */
static void ds18b20_fail_all(ds18b20_t *handle, ds18b20_err_t err)
{
    for (size_t i = 0U; i < handle->count; i++)
    {
        handle->sensors[i].err = err;
    }
}

/*****************************************************************************************************/
/**
 * @brief Read the next sensor once its conversion is over and the bus is free.
 *
 * @param[in,out] handle  Handle whose sensors convert or have converted.
 */
static void ds18b20_ask(ds18b20_t *handle)
{
    uint32_t gone = HAL_GetTick() - handle->start;
    uint32_t need = ds18b20_convert_ms(handle);

    /* More and not equal: the first tick may have come right after the start. */
    if (gone > need)
    {
        ds18b20_err_t err = (ds18b20_err_t)ow_xfer_nb(handle->bus, ds18b20_rom(&handle->sensors[handle->at]),
                                                      DS18B20_READ_PAD, NULL, 0U, handle->pad,
                                                      sizeof(handle->pad));

        if (err == DS18B20_ERR_NONE)
        {
            handle->step = (uint8_t)DS18B20_STEP_READ;
        }
        else if ((err != DS18B20_ERR_BUSY) || (gone > (need + DS18B20_BUS_MS)))
        {
            ds18b20_next(handle, err);
        }
        else
        {
            /* Another device's job has the bus. Ask again next time. */
        }
    }
}

/*****************************************************************************************************/
/**
 * @brief Take what the sensor the measurement is at answered, and go on to the next or end.
 *
 * @param[in,out] handle  Handle with a measurement under way.
 * @param[in]     err     How the transfer went.
 */
static void ds18b20_next(ds18b20_t *handle, ds18b20_err_t err)
{
    if (err != DS18B20_ERR_BUSY)
    {
        /* The bus was free, so the next sensor has all of DS18B20_BUS_MS again
           to wait for it. Counted as if its conversion ended just now. */
        handle->start = HAL_GetTick() - ds18b20_convert_ms(handle) - 1U;
    }

    err = ds18b20_take(handle, &handle->sensors[handle->at], err);

    /* It ends with the error of the first sensor that failed. */
    if (handle->result == DS18B20_ERR_NONE)
    {
        handle->result = err;
    }

    handle->at++;
    handle->step = (uint8_t)((handle->at < handle->count) ? DS18B20_STEP_ASK : DS18B20_STEP_IDLE);
}
