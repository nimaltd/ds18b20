/**
 * @file        test_ds18b20.c
 * @brief       Host unit tests for ds18b20, over sensors the tests make up.
 *
 * @author      Nima Askari (NimaLTD)
 * @website     https://nimaltd.com
 * @email       nima.askari@gmail.com
 * @github      https://www.github.com/nimaltd
 *
 * @copyright   (c) 2026 Nima Askari (NimaLTD)
 *              SPDX-License-Identifier: Apache-2.0
 *              See LICENSE.md in the project root for the full license text.
 *
 * @note        ow and osal are fakes, played here. Each sensor keeps to the
 *              datasheet: it converts for as long as it may, holds its last
 *              temperature until then, fills the bits a low resolution leaves
 *              out with ones, and forgets everything when its supply goes.
 *              tearDown() fails a test that left a mutex locked.
 */

/*
 * ****************************************************************************************************
 * Includes
 * ****************************************************************************************************
*/

#include <setjmp.h>
#include <string.h>

#include "ds18b20.h"
#include "unity.h"

/*
 * ****************************************************************************************************
 * Macros
 * ****************************************************************************************************
*/

#define SENSORS             5U

#define CONVERT             0x44U
#define WRITE_PAD           0x4EU
#define READ_PAD            0xBEU

/* Sixteenths of a degree. */
#define DEGREES(x)          ((int16_t)((x) * 16))

/* What a sensor holds after power up, 85 degrees. */
#define POWER_UP            0x0550

/* Every call that takes a pointer, each tried with a NULL. */
#define NULL_CALLS          7

/*
 * ****************************************************************************************************
 * Types
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief One sensor on the fake bus.
 */
typedef struct
{
    ow_rom_t rom;
    int16_t  is;           /**< How warm it really is, in sixteenths.             */
    uint8_t  pad[9];       /**< Its scratchpad.                                   */
    uint8_t  eeprom[3];    /**< Alarm high, alarm low and config after power up.  */
    bool     converting;
    uint64_t ready_us;     /**< When its conversion is over.                      */

    /* What is wrong with it. */
    bool     gone;         /**< Off the bus.                                      */
    bool     damaged;      /**< Its answers arrive with a bit turned over.        */
    bool     only_12;      /**< A copy that takes no other resolution.            */
    bool     no_supply;    /**< Starts anew as soon as it converts.               */

} model_t;

/*****************************************************************************************************/
/**
 * @brief One transfer the fake bus has seen.
 */
typedef struct
{
    uint64_t at_us;
    bool     to_all;       /**< With no ROM code. */
    ow_rom_t rom;
    uint8_t  command;
    uint8_t  tx[3];
    size_t   tx_len;
    size_t   rx_len;

} log_t;

/*
 * ****************************************************************************************************
 * Global variables
 * ****************************************************************************************************
*/

static ds18b20_t        thermo;
static ow_t             bus;
static ds18b20_sensor_t sensors[SENSORS];
static model_t          model[SENSORS];
static size_t           models;
static bool             others;        /* Something else on the bus answers the reset. */

/* The clock, and what has gone over the bus. */
static uint64_t         now_us;
static log_t            seen[64];
static size_t           seen_count;

/* The bus. */
static ow_err_t         bus_answer;    /* What every transfer ends with.        */
static int              bus_fails_at;  /* Only this one from now, 0 for every.  */
static ow_err_t         bus_refuses;   /* What a call returns without trying.   */
static int              bus_refusals;  /* How often, -1 for always.             */
static ow_err_t         search_answer;
static bool             job;
static uint64_t         job_end_us;
static ow_err_t         job_result;
static log_t            job_what;
static uint8_t          *job_rx;

/* The fake osal. */
static int              locked;
static int              locks;
static osal_err_t       create_answer;
static osal_err_t       lock_answer;
static uint32_t         lock_timeout;
static int              pauses;
static uint32_t         delayed_ms;
static uint32_t         tick_us;      /* Of the RTOS. 0 sleeps to the microsecond. */
static void             (*at_delay)(void);
static void             (*at_lock)(void);    /* Runs before a lock is had. */

/* Where a failed assert_param() goes. */
static jmp_buf          assert_jump;
static bool             assert_expected;

/*
 * ****************************************************************************************************
 * The sensors
 * ****************************************************************************************************
*/

static void pad_seal(model_t *m)
{
    m->pad[8] = ow_crc8(m->pad, 8U);
}

static void pad_put(model_t *m, uint16_t raw, uint8_t rest)
{
    m->pad[0] = (uint8_t)raw;
    m->pad[1] = (uint8_t)(raw >> 8U);
    m->pad[5] = 0xFFU;
    m->pad[6] = rest;
    m->pad[7] = 0x10U;
    pad_seal(m);
}

static void power_up(model_t *m)
{
    m->converting = false;
    (void)memcpy(&m->pad[2], m->eeprom, sizeof(m->eeprom));
    pad_put(m, POWER_UP, 0x0CU);
}

static uint32_t model_bits(const model_t *m)
{
    return 9U + ((m->pad[4] >> 5U) & 3U);
}

static model_t *add_sensor(uint8_t number, int16_t is)
{
    model_t *m = &model[models];

    models++;
    (void)memset(m, 0, sizeof(*m));
    m->rom.family    = 0x28U;
    m->rom.serial[0] = number;
    m->rom.crc       = ow_crc8((const uint8_t *)&m->rom, 7U);
    m->is            = is;
    m->eeprom[0]     = (uint8_t)(0x40U + number);
    m->eeprom[1]     = (uint8_t)(0x80U + number);
    m->eeprom[2]     = 0x7FU;
    power_up(m);

    return m;
}

static void sensor_convert(model_t *m)
{
    /* The datasheet's longest: 93.75 ms at 9 bits, and twice that for each more. */
    m->converting = true;
    m->ready_us   = now_us + (93750U << (model_bits(m) - 9U));

    if (m->no_supply)
    {
        power_up(m);
    }
}

static void sensor_catch_up(model_t *m)
{
    if (m->converting && (now_us >= m->ready_us))
    {
        uint16_t junk = (uint16_t)((1U << (12U - model_bits(m))) - 1U);

        m->converting = false;
        pad_put(m, (uint16_t)((uint16_t)m->is | junk), (uint8_t)(0x10U - ((uint16_t)m->is & 0xFU)));
    }
}

/*****************************************************************************************************/
/**
 * @brief Do one transfer, as every sensor that it is for sees it.
 */
static void bus_do(const log_t *what, uint8_t *rx)
{
    (void)memset(rx, 0xFF, (rx != NULL) ? what->rx_len : 0U);

    for (size_t i = 0U; i < models; i++)
    {
        model_t *m = &model[i];

        if (!m->gone && (what->to_all || (memcmp(&what->rom, &m->rom, sizeof(m->rom)) == 0)))
        {
            sensor_catch_up(m);

            if (what->command == CONVERT)
            {
                sensor_convert(m);
            }
            else if (what->command == WRITE_PAD)
            {
                TEST_ASSERT_EQUAL(3U, what->tx_len);
                (void)memcpy(&m->pad[2], what->tx, 3U);
                m->pad[4] = m->only_12 ? 0x7FU : m->pad[4];
                pad_seal(m);
            }
            else
            {
                TEST_ASSERT_EQUAL_HEX8(READ_PAD, what->command);
                TEST_ASSERT_EQUAL(9U, what->rx_len);

                /* The line is low when any of them pulls it. */
                for (size_t k = 0U; k < 9U; k++)
                {
                    rx[k] &= m->pad[k];
                }

                rx[3] ^= m->damaged ? 0x10U : 0U;
            }
        }
    }
}

/*
 * ****************************************************************************************************
 * The fake ow
 * ****************************************************************************************************
*/

uint8_t ow_crc8(const uint8_t *data, size_t len)
{
    uint8_t crc = 0U;

    for (size_t i = 0U; i < (len * 8U); i++)
    {
        uint8_t in = (uint8_t)(((data[i / 8U] >> (i % 8U)) ^ crc) & 1U);

        crc = (uint8_t)((crc >> 1U) ^ ((in != 0U) ? 0x8CU : 0U));
    }

    return crc;
}

static bool bus_empty(void)
{
    bool empty = !others;

    for (size_t i = 0U; i < models; i++)
    {
        empty = empty && model[i].gone;
    }

    return empty;
}

/* How a transfer that has gone out ends. */
static ow_err_t bus_end(void)
{
    ow_err_t err = bus_answer;

    if (bus_fails_at > 0)
    {
        bus_fails_at--;
        err        = (bus_fails_at == 0) ? bus_answer : OW_ERR_NONE;
        bus_answer = (bus_fails_at == 0) ? OW_ERR_NONE : bus_answer;
    }

    return ((err == OW_ERR_NONE) && bus_empty()) ? OW_ERR_NO_DEVICE : err;
}

/* Returns OW_ERR_NONE for a transfer to go on with. */
static ow_err_t bus_take(void)
{
    ow_err_t err = job ? OW_ERR_BUSY : OW_ERR_NONE;

    if (bus_refusals != 0)
    {
        bus_refusals -= (bus_refusals > 0) ? 1 : 0;
        err           = bus_refuses;
    }

    return err;
}

static log_t bus_log(const ow_rom_t *rom, uint8_t command, const uint8_t *tx, size_t tx_len, size_t rx_len)
{
    log_t what = { 0 };

    what.at_us   = now_us;
    what.to_all  = (rom == NULL);
    what.command = command;
    what.tx_len  = tx_len;
    what.rx_len  = rx_len;

    if (rom != NULL)
    {
        what.rom = *rom;
    }

    if (tx != NULL)
    {
        TEST_ASSERT_LESS_OR_EQUAL(sizeof(what.tx), tx_len);
        (void)memcpy(what.tx, tx, tx_len);
    }

    if (seen_count < (sizeof(seen) / sizeof(seen[0])))
    {
        seen[seen_count] = what;
        seen_count++;
    }

    return what;
}

static uint64_t bus_time_us(const log_t *what)
{
    return 960U + (600U * ((what->to_all ? 2U : 10U) + what->tx_len + what->rx_len));
}

ow_err_t ow_xfer(ow_t *handle, const ow_rom_t *rom, uint8_t command, const uint8_t *tx, size_t tx_len,
                 uint8_t *rx, size_t rx_len)
{
    ow_err_t err = bus_take();

    TEST_ASSERT_EQUAL_PTR(&bus, handle);
    TEST_ASSERT_EQUAL_MESSAGE(1, locked, "the bus was used without the mutex");

    if (err == OW_ERR_NONE)
    {
        log_t    what    = bus_log(rom, command, tx, tx_len, rx_len);
        uint64_t read_us = 600U * rx_len;

        /* The sensor sends what it has when the reading begins, not when it
           ends. */
        now_us += bus_time_us(&what) - read_us;
        err     = bus_end();

        if (err == OW_ERR_NONE)
        {
            bus_do(&what, rx);
        }

        now_us += read_us;
    }

    return err;
}

ow_err_t ow_xfer_nb(ow_t *handle, const ow_rom_t *rom, uint8_t command, const uint8_t *tx, size_t tx_len,
                    uint8_t *rx, size_t rx_len)
{
    ow_err_t err = bus_take();

    TEST_ASSERT_EQUAL_PTR(&bus, handle);

    if (err == OW_ERR_NONE)
    {
        job_what   = bus_log(rom, command, tx, tx_len, rx_len);
        job_rx     = rx;
        job        = true;
        job_end_us = now_us + bus_time_us(&job_what);
    }

    return err;
}

ow_err_t ow_process(ow_t *handle)
{
    TEST_ASSERT_EQUAL_PTR(&bus, handle);

    if (job && (now_us >= job_end_us))
    {
        job        = false;
        job_result = bus_end();

        if (job_result == OW_ERR_NONE)
        {
            bus_do(&job_what, job_rx);
        }
    }

    return job ? OW_ERR_BUSY : job_result;
}

ow_err_t ow_search(ow_t *handle, uint8_t family, ow_rom_t *roms, size_t max, size_t *found)
{
    ow_err_t err = bus_take();

    TEST_ASSERT_EQUAL_PTR(&bus, handle);
    TEST_ASSERT_EQUAL_HEX8(0x28U, family);
    TEST_ASSERT_EQUAL_MESSAGE(1, locked, "the bus was used without the mutex");

    if (err == OW_ERR_NONE)
    {
        *found = 0U;
        err    = bus_empty() ? OW_ERR_NO_DEVICE : search_answer;

        for (size_t i = 0U; (i < models) && (err != OW_ERR_FULL); i++)
        {
            if (!model[i].gone && (*found == max))
            {
                err = OW_ERR_FULL;
            }
            else if (!model[i].gone)
            {
                (void)memcpy(&roms[*found], &model[i].rom, sizeof(ow_rom_t));
                (*found)++;
            }
            else
            {
                /* Not there. */
            }
        }
    }

    return err;
}

/*
 * ****************************************************************************************************
 * The fake osal, and the rest of the stub HAL
 * ****************************************************************************************************
*/

void osal_pause(void)
{
    pauses++;
    now_us += 1000U;
}

void osal_delay_ms(uint32_t ms)
{
    delayed_ms += ms;

    if (tick_us == 0U)
    {
        now_us += (uint64_t)ms * 1000U;
    }
    else
    {
        /* As an RTOS does it: what is left of a tick is dropped, and the first
           one is over when the tick comes next, however soon that is. */
        now_us = ((now_us / tick_us) + ((ms * 1000U) / tick_us)) * tick_us;
    }

    if (at_delay != NULL)
    {
        at_delay();
    }
}

osal_err_t osal_mutex_create(osal_mutex_t *mutex)
{
    TEST_ASSERT_EQUAL_PTR(&thermo.priv.mutex, mutex);

    return create_answer;
}

osal_err_t osal_mutex_lock(osal_mutex_t *mutex, uint32_t timeout_ms)
{
    TEST_ASSERT_EQUAL_PTR(&thermo.priv.mutex, mutex);
    locks++;
    lock_timeout = timeout_ms;

    if (at_lock != NULL)
    {
        at_lock();
    }

    if (lock_answer == OSAL_ERR_NONE)
    {
        locked++;
    }

    return lock_answer;
}

void osal_mutex_unlock(osal_mutex_t *mutex)
{
    TEST_ASSERT_EQUAL_PTR(&thermo.priv.mutex, mutex);
    locked--;
}

uint32_t HAL_GetTick(void)
{
    return (uint32_t)(now_us / 1000U);
}

void assert_failed(uint8_t *file, uint32_t line)
{
    (void)file;
    (void)line;

    if (assert_expected)
    {
        longjmp(assert_jump, 1);
    }

    TEST_FAIL_MESSAGE("an assert_param() failed");
}

/*
 * ****************************************************************************************************
 * Helpers
 * ****************************************************************************************************
*/

static void init(size_t max)
{
    TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ds18b20_init(&thermo, &bus, sensors, max));
}

/* Three sensors, found by a search. */
static void three(void)
{
    (void)add_sensor(1U, DEGREES(20));
    (void)add_sensor(2U, DEGREES(-5));
    (void)add_sensor(3U, DEGREES(100));
    init(SENSORS);
    TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ds18b20_search(&thermo));
    TEST_ASSERT_EQUAL(3U, thermo.data.count);
}

static void assert_three(int16_t a, int16_t b, int16_t c)
{
    TEST_ASSERT_EQUAL_INT16(a, sensors[0].temperature);
    TEST_ASSERT_EQUAL_INT16(b, sensors[1].temperature);
    TEST_ASSERT_EQUAL_INT16(c, sensors[2].temperature);
}

static void assert_errors(ds18b20_err_t a, ds18b20_err_t b, ds18b20_err_t c)
{
    TEST_ASSERT_EQUAL(a, sensors[0].err);
    TEST_ASSERT_EQUAL(b, sensors[1].err);
    TEST_ASSERT_EQUAL(c, sensors[2].err);
}

/* Call ds18b20_measure_nb() every step_us until the measurement is over, as a main loop does. */
static ds18b20_err_t ask_until_done(uint64_t step_us)
{
    uint64_t      end = now_us + 5000000U;
    ds18b20_err_t err = ds18b20_measure_nb(&thermo);

    while (err == DS18B20_ERR_BUSY)
    {
        now_us += step_us;
        TEST_ASSERT_TRUE_MESSAGE(now_us < end, "the measurement does not end");
        err = ds18b20_measure_nb(&thermo);
    }

    TEST_ASSERT_EQUAL_MESSAGE(0, pauses, "ds18b20_measure_nb() slept");

    return err;
}

static size_t count_command(uint8_t command)
{
    size_t count = 0U;

    for (size_t i = 0U; i < seen_count; i++)
    {
        count += (seen[i].command == command) ? 1U : 0U;
    }

    return count;
}

/* Hundredths, rounded to the nearest, worked out another way. */
static int16_t hundredths(double degrees)
{
    double x = degrees * 100.0;

    return (int16_t)((x < 0.0) ? (x - 0.5) : (x + 0.5));
}

void setUp(void)
{
    (void)memset(&thermo, 0xA5, sizeof(thermo));
    (void)memset(sensors, 0, sizeof(sensors));
    (void)memset(model, 0, sizeof(model));
    (void)memset(seen, 0, sizeof(seen));
    models          = 0U;
    others          = false;
    now_us          = 12345678U;
    seen_count      = 0U;
    bus_answer      = OW_ERR_NONE;
    bus_fails_at    = 0;
    bus_refuses     = OW_ERR_BUSY;
    bus_refusals    = 0;
    search_answer   = OW_ERR_NONE;
    job             = false;
    job_result      = OW_ERR_NONE;
    locked          = 0;
    locks           = 0;
    create_answer   = OSAL_ERR_NONE;
    lock_answer     = OSAL_ERR_NONE;
    lock_timeout    = 1234U;
    pauses          = 0;
    delayed_ms      = 0U;
    tick_us         = 0U;
    at_delay        = NULL;
    at_lock         = NULL;
    assert_expected = false;
}

void tearDown(void)
{
    TEST_ASSERT_EQUAL_MESSAGE(0, locked, "a mutex is still locked, or was given back twice");
}

/*
 * ****************************************************************************************************
 * Setting up
 * ****************************************************************************************************
*/

static void test_init_leaves_the_codes_and_marks_nothing_as_measured(void)
{
    sensors[1].rom.family  = 0x28U;
    sensors[1].rom.crc     = 0x77U;
    sensors[1].temperature = 1;
    sensors[1].bits        = 9U;
    sensors[2].bits        = 9U;

    init(2U);

    TEST_ASSERT_EQUAL_HEX8(0x28U, sensors[1].rom.family);
    TEST_ASSERT_EQUAL_HEX8(0x77U, sensors[1].rom.crc);
    TEST_ASSERT_EQUAL(0, sensors[1].temperature);
    TEST_ASSERT_EQUAL(0U, sensors[1].bits);
    TEST_ASSERT_EQUAL(DS18B20_ERR_INVALID, sensors[0].err);
    TEST_ASSERT_EQUAL(DS18B20_ERR_INVALID, sensors[1].err);
    TEST_ASSERT_EQUAL(2U, thermo.data.count);

    /* Nothing past the end of the array. */
    TEST_ASSERT_EQUAL(9U, sensors[2].bits);

    /* And no measurement is under way. */
    TEST_ASSERT_EQUAL_UINT8(0U, thermo.priv.step);
    TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, thermo.data.result);
}

static void test_a_handle_that_is_not_set_up_is_refused(void)
{
    create_answer = OSAL_ERR_MUTEX;
    TEST_ASSERT_EQUAL(DS18B20_ERR_MUTEX, ds18b20_init(&thermo, &bus, sensors, 1U));

    TEST_ASSERT_EQUAL(DS18B20_ERR_INVALID, ds18b20_search(&thermo));
    TEST_ASSERT_EQUAL(DS18B20_ERR_INVALID, ds18b20_set_resolution(&thermo, 9U));
    TEST_ASSERT_EQUAL(DS18B20_ERR_INVALID, ds18b20_measure(&thermo));
    TEST_ASSERT_EQUAL(DS18B20_ERR_INVALID, ds18b20_measure_nb(&thermo));
    TEST_ASSERT_EQUAL(0, locks);
    TEST_ASSERT_EQUAL(0U, seen_count);
}

static void null_call(int which)
{
    switch (which)
    {
        case 0:  (void)ds18b20_init(NULL, &bus, sensors, 1U);      break;
        case 1:  (void)ds18b20_init(&thermo, NULL, sensors, 1U);   break;
        case 2:  (void)ds18b20_init(&thermo, &bus, NULL, 1U);      break;
        case 3:  (void)ds18b20_search(NULL);                       break;
        case 4:  (void)ds18b20_set_resolution(NULL, 9U);           break;
        case 5:  (void)ds18b20_measure(NULL);                      break;
        default: (void)ds18b20_measure_nb(NULL);                   break;
    }
}

static void test_a_null_is_stopped(void)
{
    static volatile int which;

    init(1U);

    for (which = 0; which < NULL_CALLS; which++)
    {
        assert_expected = true;

        if (setjmp(assert_jump) == 0)
        {
            null_call(which);
            assert_expected = false;
            TEST_FAIL_MESSAGE("a NULL went through");
        }
    }

    /* An array with no room is the same kind of mistake. */
    if (setjmp(assert_jump) == 0)
    {
        (void)ds18b20_init(&thermo, &bus, sensors, 0U);
        assert_expected = false;
        TEST_FAIL_MESSAGE("an array of nothing went through");
    }
}

/*
 * ****************************************************************************************************
 * Temperatures
 * ****************************************************************************************************
*/

static void test_one_sensor_needs_no_search(void)
{
    (void)add_sensor(1U, 0x0184);
    init(1U);

    TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ds18b20_measure(&thermo));
    TEST_ASSERT_EQUAL_INT16(2425, sensors[0].temperature);
    TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, sensors[0].err);
    TEST_ASSERT_EQUAL(12U, sensors[0].bits);

    /* Nobody was asked by name. */
    TEST_ASSERT_EQUAL(2U, seen_count);
    TEST_ASSERT_TRUE(seen[0].to_all);
    TEST_ASSERT_EQUAL_HEX8(CONVERT, seen[0].command);
    TEST_ASSERT_TRUE(seen[1].to_all);
    TEST_ASSERT_EQUAL_HEX8(READ_PAD, seen[1].command);
    TEST_ASSERT_EQUAL_HEX32(HAL_MAX_DELAY, lock_timeout);
}

static void test_the_temperatures_of_the_datasheet(void)
{
    static const struct
    {
        uint16_t raw;
        int16_t  is;
    } table[] = {
        { 0x07D0U, 12500 }, { 0x0550U, 8500 }, { 0x0191U, 2506 }, { 0x00A2U, 1013 },  { 0x0008U, 50 },
        { 0x0000U, 0 },     { 0xFFF8U, -50 },  { 0xFF5EU, -1013 }, { 0xFE6FU, -2506 }, { 0xFC90U, -5500 },
    };

    model_t *m = add_sensor(1U, 0);

    init(1U);

    for (size_t i = 0U; i < (sizeof(table) / sizeof(table[0])); i++)
    {
        m->is = (int16_t)table[i].raw;
        TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ds18b20_measure(&thermo));
        TEST_ASSERT_EQUAL_INT16(table[i].is, sensors[0].temperature);
    }
}

static void test_every_temperature_at_every_resolution(void)
{
    model_t *m = add_sensor(1U, 0);

    init(1U);

    for (uint8_t bits = 9U; bits <= 12U; bits++)
    {
        int step = 1 << (12 - bits);

        TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ds18b20_set_resolution(&thermo, bits));

        for (int raw = DEGREES(-55); raw <= DEGREES(125); raw += step)
        {
            m->is = (int16_t)raw;
            TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ds18b20_measure(&thermo));
            TEST_ASSERT_EQUAL_INT16(hundredths((double)raw / 16.0), sensors[0].temperature);
            TEST_ASSERT_EQUAL(bits, sensors[0].bits);
        }
    }
}

static void test_fahrenheit(void)
{
    TEST_ASSERT_EQUAL_INT16(3200, ds18b20_to_fahrenheit(0));
    TEST_ASSERT_EQUAL_INT16(7587, ds18b20_to_fahrenheit(2437));
    TEST_ASSERT_EQUAL_INT16(9860, ds18b20_to_fahrenheit(3700));
    TEST_ASSERT_EQUAL_INT16(25700, ds18b20_to_fahrenheit(12500));
    TEST_ASSERT_EQUAL_INT16(-4000, ds18b20_to_fahrenheit(-4000));
    TEST_ASSERT_EQUAL_INT16(-6700, ds18b20_to_fahrenheit(-5500));

    for (int c = -5500; c <= 12500; c++)
    {
        /* To the nearest, worked out in tenths of a hundredth. */
        double f = ((double)c * 1.8) + 3200.0;
        double d = f - (double)ds18b20_to_fahrenheit((int16_t)c);

        TEST_ASSERT_TRUE((d < 0.5001) && (d > -0.5001));
    }
}

static void test_every_sensor_gets_its_own(void)
{
    three();

    TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ds18b20_measure(&thermo));
    assert_three(2000, -500, 10000);
    assert_errors(DS18B20_ERR_NONE, DS18B20_ERR_NONE, DS18B20_ERR_NONE);

    /* One command for all of them, and then each by its name. */
    TEST_ASSERT_EQUAL(4U, seen_count);
    TEST_ASSERT_TRUE(seen[0].to_all);

    for (size_t i = 0U; i < 3U; i++)
    {
        TEST_ASSERT_FALSE(seen[i + 1U].to_all);
        TEST_ASSERT_EQUAL_MEMORY(&model[i].rom, &seen[i + 1U].rom, sizeof(ow_rom_t));
    }

    model[1].is = DEGREES(30);
    TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ds18b20_measure(&thermo));
    assert_three(2000, 3000, 10000);
}

static void test_codes_may_be_filled_in_by_hand(void)
{
    (void)add_sensor(1U, DEGREES(20));
    (void)add_sensor(2U, DEGREES(40));

    /* In another order than a search would give. */
    sensors[0].rom = model[1].rom;
    sensors[1].rom = model[0].rom;
    init(2U);

    TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ds18b20_measure(&thermo));
    TEST_ASSERT_EQUAL_INT16(4000, sensors[0].temperature);
    TEST_ASSERT_EQUAL_INT16(2000, sensors[1].temperature);
}

/*
 * ****************************************************************************************************
 * Searching
 * ****************************************************************************************************
*/

static void test_a_search_fills_every_entry(void)
{
    for (uint8_t i = 0U; i < SENSORS; i++)
    {
        (void)add_sensor((uint8_t)(i + 1U), DEGREES(i));
    }

    init(SENSORS);
    sensors[4].bits        = 9U;
    sensors[4].temperature = 77;
    sensors[4].err         = DS18B20_ERR_NONE;

    TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ds18b20_search(&thermo));
    TEST_ASSERT_EQUAL(SENSORS, thermo.data.count);
    TEST_ASSERT_EQUAL_HEX32(HAL_MAX_DELAY, lock_timeout);

    for (size_t i = 0U; i < SENSORS; i++)
    {
        TEST_ASSERT_EQUAL_MEMORY(&model[i].rom, &sensors[i].rom, sizeof(ow_rom_t));
        TEST_ASSERT_EQUAL(0, sensors[i].temperature);
        TEST_ASSERT_EQUAL(0U, sensors[i].bits);
        TEST_ASSERT_EQUAL(DS18B20_ERR_INVALID, sensors[i].err);
    }
}

static void test_a_search_with_more_sensors_than_room(void)
{
    (void)add_sensor(1U, DEGREES(10));
    (void)add_sensor(2U, DEGREES(20));
    (void)add_sensor(3U, DEGREES(30));
    init(2U);

    TEST_ASSERT_EQUAL(DS18B20_ERR_FULL, ds18b20_search(&thermo));
    TEST_ASSERT_EQUAL(2U, thermo.data.count);
    TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ds18b20_measure(&thermo));
    TEST_ASSERT_EQUAL_INT16(1000, sensors[0].temperature);
    TEST_ASSERT_EQUAL_INT16(2000, sensors[1].temperature);

    /* Nothing past the end. */
    TEST_ASSERT_EQUAL(0U, sensors[2].rom.family);
}

static void test_a_search_that_finds_none(void)
{
    init(SENSORS);

    TEST_ASSERT_EQUAL(DS18B20_ERR_NO_DEVICE, ds18b20_search(&thermo));
    TEST_ASSERT_EQUAL(0U, thermo.data.count);

    /* Others on the bus, but no DS18B20. */
    others = true;
    TEST_ASSERT_EQUAL(DS18B20_ERR_NO_DEVICE, ds18b20_search(&thermo));
    TEST_ASSERT_EQUAL(0U, thermo.data.count);

    /* And then there is nothing to do. */
    TEST_ASSERT_EQUAL(DS18B20_ERR_NO_DEVICE, ds18b20_measure(&thermo));
    TEST_ASSERT_EQUAL(DS18B20_ERR_NO_DEVICE, ds18b20_set_resolution(&thermo, 9U));
    TEST_ASSERT_EQUAL(DS18B20_ERR_NO_DEVICE, ds18b20_measure_nb(&thermo));
    TEST_ASSERT_EQUAL(0U, seen_count);
}

static void test_a_search_that_goes_wrong(void)
{
    three();

    /* Damaged on the way: what it has is kept, and it says so. */
    search_answer = OW_ERR_CRC;
    models        = 2U;
    TEST_ASSERT_EQUAL(DS18B20_ERR_CRC, ds18b20_search(&thermo));
    TEST_ASSERT_EQUAL(2U, thermo.data.count);

    /* Never begun: the old list stands. */
    bus_refusals = 1;
    TEST_ASSERT_EQUAL(DS18B20_ERR_BUSY, ds18b20_search(&thermo));
    TEST_ASSERT_EQUAL(2U, thermo.data.count);
    TEST_ASSERT_EQUAL_MEMORY(&model[1].rom, &sensors[1].rom, sizeof(ow_rom_t));
}

/*
 * ****************************************************************************************************
 * Resolution, and how long to wait
 * ****************************************************************************************************
*/

static void test_the_wait_follows_the_resolution(void)
{
    static const uint32_t ms[4] = { 110U, 210U, 410U, 810U };

    (void)add_sensor(1U, DEGREES(21));
    init(1U);

    for (uint8_t bits = 9U; bits <= 12U; bits++)
    {
        TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ds18b20_set_resolution(&thermo, bits));
        TEST_ASSERT_EQUAL(bits, sensors[0].bits);
        TEST_ASSERT_EQUAL(bits, model_bits(&model[0]));
        delayed_ms = 0U;
        TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ds18b20_measure(&thermo));
        TEST_ASSERT_EQUAL(ms[bits - 9U], delayed_ms);
    }
}

static void test_a_sleep_that_counts_in_slow_ticks(void)
{
    (void)add_sensor(1U, DEGREES(21));
    init(1U);

    /* ThreadX comes with 100 of them in a second. */
    tick_us = 10000U;

    for (uint8_t bits = 9U; bits <= 12U; bits++)
    {
        TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ds18b20_set_resolution(&thermo, bits));

        /* From every place within a tick. A sensor read too early still has the
           temperature from the time before. */
        for (uint32_t us = 0U; us < 10000U; us += 250U)
        {
            int16_t degrees = (((us / 250U) % 2U) == 0U) ? 30 : 20;

            now_us      = (((now_us / tick_us) + 1U) * tick_us) + us;
            model[0].is = DEGREES(degrees);
            TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ds18b20_measure(&thermo));
            TEST_ASSERT_EQUAL_INT16(degrees * 100, sensors[0].temperature);
        }
    }
}

static void test_the_wait_learns_from_the_sensors(void)
{
    three();

    /* As the sensors' own memory has them, which nobody has told us. */
    model[0].eeprom[2] = 0x1FU;
    model[1].eeprom[2] = 0x3FU;
    model[2].eeprom[2] = 0x1FU;

    for (size_t i = 0U; i < 3U; i++)
    {
        power_up(&model[i]);
    }

    TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ds18b20_measure(&thermo));
    TEST_ASSERT_EQUAL(810U, delayed_ms);

    /* Now it knows, and waits for the slowest of them. */
    delayed_ms = 0U;
    TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ds18b20_measure(&thermo));
    TEST_ASSERT_EQUAL(210U, delayed_ms);
    assert_three(2000, -500, 10000);
}

static void test_a_resolution_keeps_the_alarm_bytes(void)
{
    three();
    TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ds18b20_set_resolution(&thermo, 10U));

    for (size_t i = 0U; i < 3U; i++)
    {
        TEST_ASSERT_EQUAL_HEX8(0x41U + i, model[i].pad[2]);
        TEST_ASSERT_EQUAL_HEX8(0x81U + i, model[i].pad[3]);
        TEST_ASSERT_EQUAL_HEX8(0x3FU, model[i].pad[4]);
    }

    TEST_ASSERT_EQUAL(3U, count_command(WRITE_PAD));

    /* Already so: nothing to write. */
    TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ds18b20_set_resolution(&thermo, 10U));
    TEST_ASSERT_EQUAL(3U, count_command(WRITE_PAD));
    TEST_ASSERT_EQUAL_HEX32(HAL_MAX_DELAY, lock_timeout);
}

static void test_a_resolution_that_does_not_exist(void)
{
    (void)add_sensor(1U, 0);
    init(1U);

    TEST_ASSERT_EQUAL(DS18B20_ERR_INVALID, ds18b20_set_resolution(&thermo, 8U));
    TEST_ASSERT_EQUAL(DS18B20_ERR_INVALID, ds18b20_set_resolution(&thermo, 13U));
    TEST_ASSERT_EQUAL(0U, seen_count);
}

static void test_a_copy_that_only_knows_12_bits(void)
{
    three();
    model[1].only_12 = true;

    TEST_ASSERT_EQUAL(DS18B20_ERR_RESOLUTION, ds18b20_set_resolution(&thermo, 9U));
    TEST_ASSERT_EQUAL(9U, sensors[0].bits);
    TEST_ASSERT_EQUAL(12U, sensors[1].bits);
    TEST_ASSERT_EQUAL(9U, sensors[2].bits);

    /* It still measures, and gets the time it needs. */
    TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ds18b20_measure(&thermo));
    TEST_ASSERT_EQUAL(810U, delayed_ms);
    assert_three(2000, -500, 10000);
}

static void test_one_that_fails_does_not_keep_the_others_from_theirs(void)
{
    three();
    model[0].gone    = true;
    model[1].damaged = true;

    TEST_ASSERT_EQUAL(DS18B20_ERR_NO_DEVICE, ds18b20_set_resolution(&thermo, 9U));
    TEST_ASSERT_EQUAL(0U, sensors[0].bits);
    TEST_ASSERT_EQUAL(0U, sensors[1].bits);
    TEST_ASSERT_EQUAL(9U, sensors[2].bits);

    /* What cannot be read is not written to either: the alarm bytes would go. */
    TEST_ASSERT_EQUAL(1U, count_command(WRITE_PAD));
    TEST_ASSERT_EQUAL_HEX8(0x7FU, model[1].pad[4]);

    /* The bus itself. */
    bus_answer = OW_ERR_BUS;
    TEST_ASSERT_EQUAL(DS18B20_ERR_BUS, ds18b20_set_resolution(&thermo, 10U));
}

/*
 * ****************************************************************************************************
 * What can go wrong
 * ****************************************************************************************************
*/

static void test_a_sensor_that_is_gone(void)
{
    three();
    TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ds18b20_measure(&thermo));

    model[1].gone = true;
    model[0].is   = DEGREES(21);
    model[2].is   = DEGREES(101);
    TEST_ASSERT_EQUAL(DS18B20_ERR_NO_DEVICE, ds18b20_measure(&thermo));
    assert_errors(DS18B20_ERR_NONE, DS18B20_ERR_NO_DEVICE, DS18B20_ERR_NONE);

    /* Its last one stays, and the others go on. */
    assert_three(2100, -500, 10100);

    model[1].gone = false;
    TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ds18b20_measure(&thermo));
    assert_errors(DS18B20_ERR_NONE, DS18B20_ERR_NONE, DS18B20_ERR_NONE);
}

static void test_the_first_error_is_the_answer(void)
{
    three();
    model[0].damaged = true;
    model[2].gone    = true;

    TEST_ASSERT_EQUAL(DS18B20_ERR_CRC, ds18b20_measure(&thermo));
    assert_errors(DS18B20_ERR_CRC, DS18B20_ERR_NONE, DS18B20_ERR_NO_DEVICE);
    assert_three(0, -500, 0);

    TEST_ASSERT_EQUAL(DS18B20_ERR_BUSY, ds18b20_measure_nb(&thermo));
    TEST_ASSERT_EQUAL(DS18B20_ERR_CRC, ask_until_done(10000U));
    assert_errors(DS18B20_ERR_CRC, DS18B20_ERR_NONE, DS18B20_ERR_NO_DEVICE);

    /* Mended, the next one is good: the error of the one before is not kept. */
    model[0].damaged = false;
    model[2].gone    = false;
    TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ask_until_done(10000U));
    assert_errors(DS18B20_ERR_NONE, DS18B20_ERR_NONE, DS18B20_ERR_NONE);
}

static void test_a_bus_that_fails_is_every_sensors_error(void)
{
    three();
    TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ds18b20_measure(&thermo));

    delayed_ms = 0U;
    bus_answer = OW_ERR_BUS;
    TEST_ASSERT_EQUAL(DS18B20_ERR_BUS, ds18b20_measure(&thermo));
    assert_errors(DS18B20_ERR_BUS, DS18B20_ERR_BUS, DS18B20_ERR_BUS);
    TEST_ASSERT_EQUAL_MESSAGE(0U, delayed_ms, "it waited for nothing");

    /* As a job: found out when the command is over. */
    bus_answer = OW_ERR_TIMEOUT;
    TEST_ASSERT_EQUAL(DS18B20_ERR_BUSY, ds18b20_measure_nb(&thermo));
    TEST_ASSERT_EQUAL(DS18B20_ERR_TIMEOUT, ask_until_done(1000U));
    assert_errors(DS18B20_ERR_TIMEOUT, DS18B20_ERR_TIMEOUT, DS18B20_ERR_TIMEOUT);

    /* And when ow refuses it at once. */
    bus_refuses  = OW_ERR_BUS;
    bus_refusals = 1;
    TEST_ASSERT_EQUAL(DS18B20_ERR_BUS, ds18b20_measure_nb(&thermo));
    assert_errors(DS18B20_ERR_BUS, DS18B20_ERR_BUS, DS18B20_ERR_BUS);
    assert_three(2000, -500, 10000);

    bus_answer = OW_ERR_NONE;
    TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ds18b20_measure(&thermo));
}

static void test_one_transfer_that_fails(void)
{
    three();

    /* Setting the second one: its first read, its write, and its second read.
       What the first one sent is still at hand, and must not pass for its
       answer. */
    for (int i = 0; i < 3; i++)
    {
        TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ds18b20_set_resolution(&thermo, 12U));
        TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ds18b20_measure(&thermo));
        bus_answer   = OW_ERR_TIMEOUT;
        bus_fails_at = 4 + i;
        TEST_ASSERT_EQUAL(DS18B20_ERR_TIMEOUT, ds18b20_set_resolution(&thermo, 9U));
        TEST_ASSERT_EQUAL(9U, sensors[0].bits);
        TEST_ASSERT_EQUAL(12U, sensors[1].bits);
        TEST_ASSERT_EQUAL(9U, sensors[2].bits);
    }

    /* Reading the second one. */
    TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ds18b20_set_resolution(&thermo, 12U));
    bus_answer   = OW_ERR_BUS;
    bus_fails_at = 3;
    TEST_ASSERT_EQUAL(DS18B20_ERR_BUS, ds18b20_measure(&thermo));
    assert_errors(DS18B20_ERR_NONE, DS18B20_ERR_BUS, DS18B20_ERR_NONE);

    /* A job whose sensors were never told to convert: nobody is asked. */
    seen_count   = 0U;
    bus_answer   = OW_ERR_BUS;
    bus_fails_at = 1;
    TEST_ASSERT_EQUAL(DS18B20_ERR_BUSY, ds18b20_measure_nb(&thermo));
    TEST_ASSERT_EQUAL(DS18B20_ERR_BUS, ask_until_done(1000U));
    assert_errors(DS18B20_ERR_BUS, DS18B20_ERR_BUS, DS18B20_ERR_BUS);
    TEST_ASSERT_EQUAL(1U, seen_count);

    /* And one that finds the line low when it comes to the first sensor. */
    TEST_ASSERT_EQUAL(DS18B20_ERR_BUSY, ds18b20_measure_nb(&thermo));
    bus_refuses  = OW_ERR_BUS;
    bus_refusals = 1;
    TEST_ASSERT_EQUAL(DS18B20_ERR_BUS, ask_until_done(1000U));
    assert_errors(DS18B20_ERR_BUS, DS18B20_ERR_NONE, DS18B20_ERR_NONE);
    assert_three(2000, -500, 10000);
}

static void test_a_sensor_without_a_supply_is_not_at_85_degrees(void)
{
    three();
    model[1].no_supply = true;

    TEST_ASSERT_EQUAL(DS18B20_ERR_POWER, ds18b20_measure(&thermo));
    assert_errors(DS18B20_ERR_NONE, DS18B20_ERR_POWER, DS18B20_ERR_NONE);
    assert_three(2000, 0, 10000);

    /* A true 85 is one, and so is every temperature near it. */
    model[1].no_supply = false;

    for (int16_t raw = POWER_UP - 16; raw <= (POWER_UP + 16); raw++)
    {
        model[1].is = raw;
        TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ds18b20_measure(&thermo));
        TEST_ASSERT_EQUAL_INT16(hundredths((double)raw / 16.0), sensors[1].temperature);
    }
}

static void lose_supply(void)
{
    /* Just before it would have been ready. */
    power_up(&model[2]);
    model[2].converting = false;
    at_delay            = NULL;
}

static void test_a_sensor_that_forgot_its_resolution(void)
{
    three();
    TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ds18b20_set_resolution(&thermo, 9U));
    TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ds18b20_measure(&thermo));
    TEST_ASSERT_EQUAL(110U, delayed_ms);

    /* It lost its supply between two measurements, and is at 12 bits again. In
       100 ms it gets nowhere, and still holds an old temperature. */
    power_up(&model[2]);
    pad_put(&model[2], (uint16_t)DEGREES(33), 0x10U);
    TEST_ASSERT_EQUAL(DS18B20_ERR_POWER, ds18b20_measure(&thermo));
    assert_errors(DS18B20_ERR_NONE, DS18B20_ERR_NONE, DS18B20_ERR_POWER);
    assert_three(2000, -500, 10000);

    /* From now on there is time for it. */
    delayed_ms = 0U;
    model[2].is = DEGREES(99);
    TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ds18b20_measure(&thermo));
    TEST_ASSERT_EQUAL(810U, delayed_ms);
    assert_three(2000, -500, 9900);

    /* And in the middle of one. */
    at_delay = lose_supply;
    TEST_ASSERT_EQUAL(DS18B20_ERR_POWER, ds18b20_measure(&thermo));
    assert_errors(DS18B20_ERR_NONE, DS18B20_ERR_NONE, DS18B20_ERR_POWER);
}

static void test_a_mutex_that_cannot_be_had(void)
{
    (void)add_sensor(1U, DEGREES(20));
    init(1U);

    lock_answer = OSAL_ERR_MUTEX;
    TEST_ASSERT_EQUAL(DS18B20_ERR_MUTEX, ds18b20_search(&thermo));
    TEST_ASSERT_EQUAL(DS18B20_ERR_MUTEX, ds18b20_set_resolution(&thermo, 9U));
    TEST_ASSERT_EQUAL(DS18B20_ERR_MUTEX, ds18b20_measure(&thermo));
    TEST_ASSERT_EQUAL(DS18B20_ERR_MUTEX, ds18b20_measure_nb(&thermo));
    TEST_ASSERT_EQUAL(DS18B20_ERR_MUTEX, thermo.data.result);

    /* Another thread measures: measure_nb does not wait for it. */
    lock_answer = OSAL_ERR_TIMEOUT;
    TEST_ASSERT_EQUAL(DS18B20_ERR_BUSY, ds18b20_measure_nb(&thermo));
    TEST_ASSERT_EQUAL(0U, lock_timeout);
    TEST_ASSERT_EQUAL(0U, seen_count);
    TEST_ASSERT_EQUAL(1U, thermo.data.count);
}

/*
 * ****************************************************************************************************
 * Jobs
 * ****************************************************************************************************
*/

static void test_a_job_does_the_same(void)
{
    /* Asked all the time, now and then, and very late. */
    static const uint64_t steps[3] = { 100U, 7000U, 2000000U };

    three();

    for (size_t i = 0U; i < 3U; i++)
    {
        uint64_t before = now_us;

        ds18b20_err_t err;

        model[0].is = (int16_t)(DEGREES(20) + (int16_t)(16U * i));
        sensors[0].err = DS18B20_ERR_INVALID;
        TEST_ASSERT_EQUAL(DS18B20_ERR_BUSY, ds18b20_measure_nb(&thermo));
        TEST_ASSERT_EQUAL_MESSAGE(before, now_us, "it did not return at once");
        TEST_ASSERT_EQUAL(0U, lock_timeout);

        do
        {
            now_us += steps[i];
            err     = ds18b20_measure_nb(&thermo);
        }
        while (err == DS18B20_ERR_BUSY);

        TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, err);
        assert_three((int16_t)(2000 + (int16_t)(100U * i)), -500, 10000);
        assert_errors(DS18B20_ERR_NONE, DS18B20_ERR_NONE, DS18B20_ERR_NONE);
    }

    TEST_ASSERT_EQUAL(0, pauses);
    TEST_ASSERT_EQUAL(0U, delayed_ms);
    TEST_ASSERT_EQUAL(12U, seen_count);
}

static void test_a_job_gives_the_sensors_all_their_time(void)
{
    (void)add_sensor(1U, DEGREES(20));
    init(1U);
    TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ds18b20_set_resolution(&thermo, 9U));

    /* The command ends at every place within a tick, and the tick goes round. */
    for (uint64_t us = 0U; us < 1000U; us += 50U)
    {
        uint64_t end = 0U;

        now_us     = (0xFFFFFFFFULL * 1000U) - 40000U + us;
        seen_count = 0U;

        TEST_ASSERT_EQUAL(DS18B20_ERR_BUSY, ds18b20_measure_nb(&thermo));
        end = job_end_us;
        TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ask_until_done(50U));
        TEST_ASSERT_EQUAL(2U, seen_count);
        TEST_ASSERT_TRUE((seen[1].at_us - end) >= 100000U);
        TEST_ASSERT_TRUE((seen[1].at_us - end) < 102000U);
    }
}

static void test_a_job_reads_one_sensor_right_after_the_other(void)
{
    three();
    seen_count = 0U;
    TEST_ASSERT_EQUAL(DS18B20_ERR_BUSY, ds18b20_measure_nb(&thermo));
    TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ask_until_done(100U));
    TEST_ASSERT_EQUAL(4U, seen_count);

    for (size_t i = 2U; i < 4U; i++)
    {
        TEST_ASSERT_TRUE((seen[i].at_us - seen[i - 1U].at_us) <= (bus_time_us(&seen[i - 1U]) + 200U));
    }
}

static void test_a_job_keeps_every_other_call_out(void)
{
    ds18b20_err_t err;

    three();
    err = ds18b20_measure_nb(&thermo);

    /* At each of its steps. */
    while (err == DS18B20_ERR_BUSY)
    {
        size_t before = seen_count;

        TEST_ASSERT_EQUAL(DS18B20_ERR_BUSY, ds18b20_measure(&thermo));
        TEST_ASSERT_EQUAL(DS18B20_ERR_BUSY, ds18b20_search(&thermo));
        TEST_ASSERT_EQUAL(DS18B20_ERR_BUSY, ds18b20_set_resolution(&thermo, 9U));
        TEST_ASSERT_EQUAL(before, seen_count);
        TEST_ASSERT_EQUAL(3U, thermo.data.count);

        now_us += 1000U;
        err     = ds18b20_measure_nb(&thermo);
    }

    TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, err);
    assert_three(2000, -500, 10000);
}

static void another_thread_measures(void)
{
    /* Once: its own call locks too. */
    at_lock = NULL;
    TEST_ASSERT_EQUAL(DS18B20_ERR_BUSY, ds18b20_measure_nb(&thermo));
}

static void test_a_job_another_thread_has_just_started(void)
{
    three();
    seen_count = 0U;

    /* It starts one after this call has looked at the step, and before its lock. */
    at_lock = another_thread_measures;
    TEST_ASSERT_EQUAL(DS18B20_ERR_BUSY, ds18b20_measure_nb(&thermo));

    /* That one is left alone, and goes on to the end. */
    TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, thermo.data.result);
    TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ask_until_done(1000U));
    TEST_ASSERT_EQUAL(1U, count_command(CONVERT));
    assert_three(2000, -500, 10000);
}

static void test_a_bus_that_is_taken_for_a_while(void)
{
    three();
    TEST_ASSERT_EQUAL(DS18B20_ERR_BUSY, ds18b20_measure_nb(&thermo));

    while (seen_count < 2U)
    {
        (void)ds18b20_measure_nb(&thermo);
        now_us += 1000U;
    }

    /* Another device's job, between two of the sensors. */
    bus_refusals = 50;
    TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ask_until_done(1000U));
    TEST_ASSERT_EQUAL(0, bus_refusals);
    assert_three(2000, -500, 10000);
}

static void test_a_bus_that_is_taken_late_in_a_slow_job(void)
{
    three();
    TEST_ASSERT_EQUAL(DS18B20_ERR_BUSY, ds18b20_measure_nb(&thermo));

    /* A main loop of 400 ms. The last sensor is asked 2 s after the first. */
    while (seen_count < 3U)
    {
        (void)ds18b20_measure_nb(&thermo);
        now_us += 400000U;
    }

    bus_refusals = 2;
    TEST_ASSERT_EQUAL(DS18B20_ERR_NONE, ask_until_done(400000U));
    TEST_ASSERT_EQUAL(0, bus_refusals);
    assert_three(2000, -500, 10000);
}

static void test_a_bus_that_is_taken_for_ever(void)
{
    uint64_t start = 0U;

    three();
    start = now_us;
    TEST_ASSERT_EQUAL(DS18B20_ERR_BUSY, ds18b20_measure_nb(&thermo));

    while (seen_count < 2U)
    {
        (void)ds18b20_measure_nb(&thermo);
        now_us += 1000U;
    }

    bus_refusals = -1;

    /* BUSY to the end, and the end too, since the bus never came free. */
    do
    {
        now_us += 1000U;
        TEST_ASSERT_EQUAL(DS18B20_ERR_BUSY, ds18b20_measure_nb(&thermo));
    }
    while (thermo.priv.step != 0U);

    TEST_ASSERT_EQUAL(DS18B20_ERR_BUSY, thermo.data.result);
    assert_errors(DS18B20_ERR_NONE, DS18B20_ERR_BUSY, DS18B20_ERR_BUSY);
    TEST_ASSERT_TRUE((now_us - start) > 1800000U);
    TEST_ASSERT_TRUE((now_us - start) < 1900000U);

    /* The call that waits does not ask twice: its turn comes with the mutex.
       The next measure_nb starts afresh, and the bus refuses it at once. */
    TEST_ASSERT_EQUAL(DS18B20_ERR_BUSY, ds18b20_measure(&thermo));
    TEST_ASSERT_EQUAL(DS18B20_ERR_BUSY, ds18b20_measure_nb(&thermo));
    TEST_ASSERT_EQUAL_UINT8(0U, thermo.priv.step);
}

/*
 * ****************************************************************************************************
 * Entry point
 * ****************************************************************************************************
*/

int main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_init_leaves_the_codes_and_marks_nothing_as_measured);
    RUN_TEST(test_a_handle_that_is_not_set_up_is_refused);
    RUN_TEST(test_a_null_is_stopped);
    RUN_TEST(test_one_sensor_needs_no_search);
    RUN_TEST(test_the_temperatures_of_the_datasheet);
    RUN_TEST(test_every_temperature_at_every_resolution);
    RUN_TEST(test_fahrenheit);
    RUN_TEST(test_every_sensor_gets_its_own);
    RUN_TEST(test_codes_may_be_filled_in_by_hand);
    RUN_TEST(test_a_search_fills_every_entry);
    RUN_TEST(test_a_search_with_more_sensors_than_room);
    RUN_TEST(test_a_search_that_finds_none);
    RUN_TEST(test_a_search_that_goes_wrong);
    RUN_TEST(test_the_wait_follows_the_resolution);
    RUN_TEST(test_a_sleep_that_counts_in_slow_ticks);
    RUN_TEST(test_the_wait_learns_from_the_sensors);
    RUN_TEST(test_a_resolution_keeps_the_alarm_bytes);
    RUN_TEST(test_a_resolution_that_does_not_exist);
    RUN_TEST(test_a_copy_that_only_knows_12_bits);
    RUN_TEST(test_one_that_fails_does_not_keep_the_others_from_theirs);
    RUN_TEST(test_a_sensor_that_is_gone);
    RUN_TEST(test_the_first_error_is_the_answer);
    RUN_TEST(test_a_bus_that_fails_is_every_sensors_error);
    RUN_TEST(test_one_transfer_that_fails);
    RUN_TEST(test_a_sensor_without_a_supply_is_not_at_85_degrees);
    RUN_TEST(test_a_sensor_that_forgot_its_resolution);
    RUN_TEST(test_a_mutex_that_cannot_be_had);
    RUN_TEST(test_a_job_does_the_same);
    RUN_TEST(test_a_job_gives_the_sensors_all_their_time);
    RUN_TEST(test_a_job_reads_one_sensor_right_after_the_other);
    RUN_TEST(test_a_job_keeps_every_other_call_out);
    RUN_TEST(test_a_job_another_thread_has_just_started);
    RUN_TEST(test_a_bus_that_is_taken_for_a_while);
    RUN_TEST(test_a_bus_that_is_taken_late_in_a_slow_job);
    RUN_TEST(test_a_bus_that_is_taken_for_ever);

    return UNITY_END();
}
