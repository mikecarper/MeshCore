#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef ZDFU_REPEATER
bool zdfu_storage_repeater_init(void);
#elif defined(ZDFU_SIGNED)
bool zdfu_storage_signed_init(void);
#else
/* Configure exact application pins at startup, before the first packet.
 * Both hashes cover the complete .bin as stored at 0x26000. The loader
 * independently verifies those pins on every boot, including after a
 * reset during an EXECUTE. This profile never edits the bank settings.
 */
bool zdfu_storage_init(uint32_t size, const uint8_t sha[32]);
bool zdfu_storage_allow_second(uint32_t size, const uint8_t sha[32]);

/* Optional bootloader-only staging. This reserves 40 KiB at the end of
 * the app slot. Only the current loader can authorize and perform a copy
 * through the MBR. The receiver never writes the running bootloader. */
bool zdfu_storage_allow_loader(const uint8_t sha[32]);
#endif
bool zdfu_loader_ready(void);
