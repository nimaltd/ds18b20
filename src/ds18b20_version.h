/**
 * @file        ds18b20_version.h
 * @brief       The version of ds18b20, written by libNIMA from libnima.yml.
 *
 * Change version: in libnima.yml, not this file. libNIMA writes it again on every
 * install, and its editor whenever it saves libnima.yml.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef DS18B20_VERSION_H
#define DS18B20_VERSION_H

#define DS18B20_VERSION_MAJOR      3
#define DS18B20_VERSION_MINOR      0
#define DS18B20_VERSION_PATCH      0

/** The version as one number, for #if DS18B20_VERSION >= DS18B20_VERSION_OF(1, 2, 0). */
#define DS18B20_VERSION_OF(major, minor, patch)  ((major) * 65536UL + (minor) * 256UL + (patch))
#define DS18B20_VERSION            DS18B20_VERSION_OF(DS18B20_VERSION_MAJOR, DS18B20_VERSION_MINOR, DS18B20_VERSION_PATCH)

/** The version as text, such as "1.2.0", made from the three numbers. */
#define DS18B20_VERSION_STRING     DS18B20_VERSION_TEXT(DS18B20_VERSION_MAJOR) "." \
                                   DS18B20_VERSION_TEXT(DS18B20_VERSION_MINOR) "." \
                                   DS18B20_VERSION_TEXT(DS18B20_VERSION_PATCH)
#define DS18B20_VERSION_TEXT(x)    DS18B20_VERSION_TEXT_(x)
#define DS18B20_VERSION_TEXT_(x)   #x

#endif /* DS18B20_VERSION_H */
