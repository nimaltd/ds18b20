/**
 * @file        ds18b20.h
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

#ifndef DS18B20_H
#define DS18B20_H

/*
 * ****************************************************************************************************
 * Includes
 * ****************************************************************************************************
*/

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "main.h"
#include "osal.h"
#include "ow.h"
#include "ds18b20_version.h"

#ifdef __cplusplus
extern "C"
{
#endif

/*
 * ****************************************************************************************************
 * Types
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief Error values returned by every function. The first nine are ow's own.
 */
typedef enum
{
    DS18B20_ERR_NONE       = OW_ERR_NONE,      /**< Done.                                                 */
    DS18B20_ERR_INVALID    = OW_ERR_INVALID,   /**< No init, a value out of range, or not measured yet.   */
    DS18B20_ERR_BUS        = OW_ERR_BUS,       /**< The line is low when it should be high.               */
    DS18B20_ERR_NO_DEVICE  = OW_ERR_NO_DEVICE, /**< No sensor answers, or this one does not.              */
    DS18B20_ERR_CRC        = OW_ERR_CRC,       /**< What arrived was damaged.                             */
    DS18B20_ERR_FULL       = OW_ERR_FULL,      /**< More sensors than the array holds. It has the first.  */
    DS18B20_ERR_TIMEOUT    = OW_ERR_TIMEOUT,   /**< The bus timer's interrupt does not come.              */
    DS18B20_ERR_MUTEX      = OW_ERR_MUTEX,     /**< The RTOS could not create or take the mutex.          */
    DS18B20_ERR_BUSY       = OW_ERR_BUSY,      /**< A measurement goes on, or the bus is another's.       */
    DS18B20_ERR_POWER      = 9,                /**< The sensor lost its supply while it measured.         */
    DS18B20_ERR_RESOLUTION = 10,               /**< The sensor did not take the resolution.               */

} ds18b20_err_t;

/*****************************************************************************************************/
/**
 * @brief One sensor: which one it is, and what it last measured.
 */
typedef struct
{
    ow_rom_t      rom;         /**< Its code, or all 0 for the only device on the bus.     */
    int16_t       temperature; /**< Hundredths of a degree Celsius: 2437 is 24.37.         */
    uint8_t       bits;        /**< Its resolution, 9 to 12, or 0 until it has answered.   */
    ds18b20_err_t err;         /**< How its last measurement went. Not NONE, and
                                    temperature is still the one before.                   */

} ds18b20_sensor_t;

/*****************************************************************************************************/
/**
 * @brief The sensors, and how their last measurement went.
 */
typedef struct
{
    ds18b20_sensor_t *sensors; /**< The caller's array.                                  */
    size_t           count;    /**< How many to measure: max until a search has counted. */
    ds18b20_err_t    result;   /**< How the last measurement ended.                      */

} ds18b20_data_t;

/*****************************************************************************************************/
/**
 * @brief What the library keeps for itself. Not yours to read or to change.
 */
typedef struct
{
    ow_t         *bus;   /**< The bus, NULL until ds18b20_init() works.          */
    size_t       max;    /**< How many it holds.                                 */
    osal_mutex_t mutex;  /**< Lets one thread use the handle at a time.          */
    uint32_t     start;  /**< The HAL_GetTick() the waits are counted from.      */
    size_t       at;     /**< The sensor the measurement is at.                  */
    __IO uint8_t step;   /**< Where the measurement is.                          */
    uint8_t      bits;   /**< The resolution the last conversion was waited for. */
    uint8_t      pad[9]; /**< What a sensor sent, its scratchpad.                */

} ds18b20_priv_t;

/*****************************************************************************************************/
/**
 * @brief The sensors of one bus. Declare one per bus and hand it to ds18b20_init().
 */
typedef struct
{
    ds18b20_data_t data; /**< The sensors, for you to read. */
    ds18b20_priv_t priv; /**< The library's own.            */

} ds18b20_t;

/*
 * ****************************************************************************************************
 * Public function prototypes
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief Set up the sensors of one bus.
 * @note  Call it once per handle. With an RTOS, only from a thread once the RTOS runs.
 */
ds18b20_err_t ds18b20_init(ds18b20_t *handle, ow_t *bus, ds18b20_sensor_t *sensors, size_t max);

/*****************************************************************************************************/
/**
 * @brief Find the sensors on the bus and fill the array with them.
 */
ds18b20_err_t ds18b20_search(ds18b20_t *handle);

/*****************************************************************************************************/
/**
 * @brief Give every sensor a resolution, 9 to 12 bits, until it loses its supply.
 */
ds18b20_err_t ds18b20_set_resolution(ds18b20_t *handle, uint8_t bits);

/*****************************************************************************************************/
/**
 * @brief Have every sensor measure, and read them all. Takes 0.1 to 0.8 seconds.
 */
ds18b20_err_t ds18b20_measure(ds18b20_t *handle);

/*****************************************************************************************************/
/**
 * @brief Measure a step at a time: DS18B20_ERR_BUSY until it is done. Call it on every pass.
 */
ds18b20_err_t ds18b20_measure_nb(ds18b20_t *handle);

/*****************************************************************************************************/
/**
 * @brief Hundredths of a degree Celsius to hundredths of a degree Fahrenheit.
 */
int16_t ds18b20_to_fahrenheit(int16_t celsius);

#ifdef __cplusplus
}
#endif

#endif /* DS18B20_H */
