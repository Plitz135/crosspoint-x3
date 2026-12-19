/*
 * TamaLIB type definitions for the CrossPoint ESP32-C3 port.
 * Based on the upstream hal_types.h.template (GPL-2.0, Jean-Christophe Rona).
 *
 * ESP32's lwIP port already typedefs u8_t/u16_t/u32_t (lwip/port/.../arch/cc.h,
 * pulled in via Arduino.h). Redundant typedefs of the SAME type are legal in
 * C11/C++11, so u8_t/u32_t mirror lwIP's base types exactly - the upstream
 * template's `unsigned int` for u32_t conflicts on rv32imac, where uint32_t
 * is not `unsigned int`. The remaining names (u4/u5/u12/u13, bool_t,
 * timestamp_t) are TamaLib-unique and keep the template types.
 *
 * timestamp_t stays a 32-bit microsecond counter like upstream: it wraps
 * after ~71 minutes, and TamaLib's internal comparisons are wrap-safe.
 * get_timestamp()/sleep_until() in the activity feed it from micros().
 */
#ifndef _HAL_TYPES_H_
#define _HAL_TYPES_H_

#include <stdint.h>

typedef unsigned char bool_t;
typedef unsigned char u4_t;
typedef unsigned char u5_t;
typedef uint8_t u8_t;     // mirrors lwip arch/cc.h
typedef unsigned short u12_t;
typedef unsigned short u13_t;
typedef uint32_t u32_t;   // mirrors lwip arch/cc.h
typedef unsigned int timestamp_t; // WARNING: unsigned - wraps at ~1h11m in us (handled by TamaLib)

#endif /* _HAL_TYPES_H_ */