/* Wired bench resident only. OTAFIX verifies the pinned flash image before
 * entry. Reuse its actual Thumb filter, CRC and unpacker. packed_boot_init()
 * is specific to the bootloader and is discarded by the linker.
 */
#include "packed_boot.c"

extern const uint8_t __payload[], __payload_end[];
void probe_start(void);

/* The loader stack overlaps the output. Switch to this temporary stack at
 * the normal MBR vector handoff, before the first byte is expanded.
 */
__attribute__((used, section(".probe_vectors")))
static const uintptr_t vectors[] = {0x20018000u, (uintptr_t)probe_start};

#define RAM_BASE 0x20020000u
_Static_assert(PROBE_SIZE > 8 && PROBE_SIZE <= 0x20000 && PROBE_SIZE % 4 == 0,
               "invalid RAM image size");

static void reject(void) {
    NRF_POWER->GPREGRET = 0x6D;
    NVIC_SystemReset();
}

void probe_start(void) {
    __disable_irq();
    NRF_POWER->GPREGRET = 0x6D;
    uint8_t *const output = (uint8_t *)RAM_BASE;
    const uint32_t checksum = *(const uint32_t *)__payload;
    const uint16_t length = *(const uint16_t *)(__payload + 4);
    if (!length || (uintptr_t)__payload_end - (uintptr_t)__payload != length + 6u ||
        !packed_boot_upkr(output, PROBE_SIZE, __payload + 6, length)) reject();
    packed_boot_restore_thumb_calls((uint16_t *)output, PROBE_SIZE / 2);
    const uint32_t sp = ((const uint32_t *)output)[0];
    const uint32_t pc = ((const uint32_t *)output)[1];
    if (otafix_crc32_update(0, output, PROBE_SIZE) != checksum ||
        sp <= RAM_BASE + PROBE_SIZE || sp > 0x20040000u || (sp & 7u) ||
        !(pc & 1u) || pc < RAM_BASE || pc >= RAM_BASE + PROBE_SIZE) reject();
    otafix_watchdog_feed();
    SCB->VTOR = RAM_BASE;
    __DSB();
    __ISB();
    /* OTAFIX disabled and cleared the peripheral IRQs. Restore PRIMASK for
     * Zephyr, which uses BASEPRI for its own early interrupt masking.
     */
    __asm volatile("msr msp, %0\ncpsie i\nbx %1" :: "r"(sp), "r"(pc) : "memory");
    __builtin_unreachable();
}
