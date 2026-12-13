#pragma once

// Marks a function as real-time safe. Under RealtimeSanitizer
// (-fsanitize=realtime) any allocation, lock or blocking call inside the
// function is reported as an error. Compiles to nothing otherwise.
//
// RTSan is only available with Clang on non-Windows targets.

#if defined(__clang__)
#ifndef __has_attribute
#define __has_attribute(x) 0
#endif
#if __has_attribute(nonblocking)
#define OPK_NONBLOCKING __attribute__((nonblocking))
#else
#define OPK_NONBLOCKING
#endif
#else
#define OPK_NONBLOCKING
#endif
