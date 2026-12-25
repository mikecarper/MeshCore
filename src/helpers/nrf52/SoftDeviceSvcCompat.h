#pragma once

#include <stdint.h>

// Nordic's SDK SVC wrappers contain assembly without a memory clobber. With
// whole-program optimization, GCC can infer that the wrappers neither read
// nor write the structures passed to the SoftDevice. That assumption is false
// for GAP pairing keys, GATT notifications, and many other supervisor calls.
// Keep each SVC opaque to its callers and declare its memory side effects.
// This header is force-included in nRF52 C and C++ compilation, including the
// framework, before nrf_svc.h defines SVCALL.
#if defined(NRF52_PLATFORM) && defined(__GNUC__) \
    && !defined(SVCALL_AS_NORMAL_FUNCTION) && !defined(SVCALL)
#if __GNUC__ >= 9
#define MESHCORE_SVC_ATTRIBUTES __attribute__((naked, unused, noipa))
#else
#define MESHCORE_SVC_ATTRIBUTES __attribute__((naked, unused, noinline))
#endif

// Without S140 the MBR forwards SVC directly to the FreeRTOS first-task
// handler. Guard the SDK calls at their source, including the framework's
// own calls from USB, idle and InternalFS. The scheduler's raw svc 0 stays
// untouched. Preserve all four register arguments and the 8-byte stack
// alignment across the probe. The fallback needs at most three arguments.
#if MESH_NRF52_OPTIONAL_S140
#define MESHCORE_SVC_GUARD                                           \
    "push {r0-r4, lr}\n"                                             \
    "bl mesh_nrf52_has_s140\n"                                       \
    "cmp r0, #0\n"                                                   \
    "pop {r0-r4, lr}\n"                                              \
    "bne 1f\n"                                                       \
    "movs r3, %0\n"                                                  \
    "b.w mesh_nrf52_no_s140\n"                                       \
    "1:\n"
#else
#define MESHCORE_SVC_GUARD ""
#endif

#define SVCALL(number, return_type, signature)                         \
  _Pragma("GCC diagnostic push")                                     \
  _Pragma("GCC diagnostic ignored \"-Wreturn-type\"")                 \
  MESHCORE_SVC_ATTRIBUTES static return_type signature {              \
    __asm volatile (MESHCORE_SVC_GUARD "svc %0\n" "bx r14"           \
                    : : "I" ((uint16_t)(number))                    \
                    : "r0", "memory");                             \
  }                                                                 \
  _Pragma("GCC diagnostic pop")
#endif

#if defined(MESH_NRF52_S113)
#if MESH_NRF52_OPTIONAL_S140 || MOTA_PREAPP_PAGES || MESH_NRF52_RESIDENT_UPDATE || defined(S140)
#error "S113 requires its own installed SoftDevice and a matched loader"
#endif
#include <nrf_sdm.h>
#if SD_VARIANT_ID != 113 || SD_VERSION != 7002000 || SD_FLASH_SIZE != 0x1B000
#error "MeshCore S113 requires Nordic S113 7.2.0 headers"
#endif
#ifdef __cplusplus
// Bluefruit declares both members unconditionally. No scanner or central
// methods are available on S113. Calls to either must fail at compile time.
#define BLECENTRAL_H_
#define BLESCANNER_H_
class BLECentral {};
class BLEScanner {};
#endif
#endif
