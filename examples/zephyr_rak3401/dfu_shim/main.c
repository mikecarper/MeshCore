#include <zephyr/kernel.h>

#if defined(CONFIG_XIP) || defined(CONFIG_FLASH) || defined(CONFIG_BUILD_OUTPUT_BIN) || \
    defined(CONFIG_BUILD_OUTPUT_HEX) || defined(CONFIG_BUILD_OUTPUT_UF2)
#error "DFU shim must remain a RAM-only ELF fixture"
#endif

int main(void)
{
    /* Never call bt_enable(), advertise, access storage, or trigger a reset. */
    return 0;
}
