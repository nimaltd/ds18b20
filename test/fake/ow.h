/**
 * @file        ow.h
 * @brief       Host fake standing in for nimaltd/one-wire, with sensors on it that the tests make up.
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
 * @note        This file exists only so the library can be tested on a PC. It
 *              is not part of the shipped library: a real build uses ow.h
 *              from nimaltd/one-wire. The calls, types and error values
 *              match it, and the functions are implemented by the tests,
 *              which play the bus and the sensors on it. ow's own tests
 *              cover the real ones.
 */

#ifndef OW_H
#define OW_H

/*
 * ****************************************************************************************************
 * Includes
 * ****************************************************************************************************
*/

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * ****************************************************************************************************
 * Types
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief Error values returned by every function.
 */
typedef enum
{
    OW_ERR_NONE      = 0, /**< Done, or from a _nb call, started.                     */
    OW_ERR_INVALID   = 1, /**< A handle with no ow_init().                            */
    OW_ERR_BUS       = 2, /**< The line is low when it should be high.                */
    OW_ERR_NO_DEVICE = 3, /**< No device answered the reset, or one left in a search. */
    OW_ERR_CRC       = 4, /**< A search read a damaged ROM code. Search again.        */
    OW_ERR_FULL      = 5, /**< More devices than the array holds. It holds the first. */
    OW_ERR_TIMEOUT   = 6, /**< The timer's interrupt does not come.                   */
    OW_ERR_MUTEX     = 7, /**< The RTOS could not create or take the mutex.           */
    OW_ERR_BUSY      = 8, /**< A _nb job still runs: see ow_process().                */

} ow_err_t;

/*****************************************************************************************************/
/**
 * @brief The ROM code every device is born with, in the order it goes over the bus.
 */
typedef struct
{
    uint8_t family;    /**< What the device is: 0x28 for a DS18B20. */
    uint8_t serial[6]; /**< Its own number, lowest byte first.      */
    uint8_t crc;       /**< ow_crc8() of the seven bytes above.     */

} ow_rom_t;

/*****************************************************************************************************/
/**
 * @brief A bus. The tests tell one from another by its address.
 */
typedef struct
{
    uint8_t unused; /**< C wants a member. */

} ow_t;

/*
 * ****************************************************************************************************
 * Public function prototypes
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief Send a command to one device, or to all with a NULL rom, then tx_len bytes, then read rx_len.
 */
ow_err_t ow_xfer(ow_t *handle, const ow_rom_t *rom, uint8_t command, const uint8_t *tx, size_t tx_len,
                 uint8_t *rx, size_t rx_len);

/*****************************************************************************************************/
/**
 * @brief Find the devices on the bus, all of them or one family.
 */
ow_err_t ow_search(ow_t *handle, uint8_t family, ow_rom_t *roms, size_t max, size_t *found);

/*****************************************************************************************************/
/**
 * @brief ow_xfer() as a job. Returns at once, and the timer does the rest.
 */
ow_err_t ow_xfer_nb(ow_t *handle, const ow_rom_t *rom, uint8_t command, const uint8_t *tx, size_t tx_len,
                    uint8_t *rx, size_t rx_len);

/*****************************************************************************************************/
/**
 * @brief Say whether the job still runs. Returns at once.
 */
bool ow_process(ow_t *handle);

/*****************************************************************************************************/
/**
 * @brief Wait until the job has ended, and say how it ended.
 */
ow_err_t ow_wait(ow_t *handle);

/*****************************************************************************************************/
/**
 * @brief CRC-8 of 1-Wire. Over data and the CRC byte that follows it, it gives 0.
 */
uint8_t ow_crc8(const uint8_t *data, size_t len);

#endif /* OW_H */
