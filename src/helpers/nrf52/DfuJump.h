// Keep all stack operations inside this assembly-only transition. In particular,
// the callback must return neither through its PSP frame nor through a C helper
// after CONTROL selects MSP. Preserve handler-mode entry supported by BLEDfu.
extern "C" __attribute__((naked, noinline, noreturn, used))
void mesh_nrf52_dfu_jump(uint32_t start_addr, const void* staged_peer)
{
  __asm volatile (
      "cpsid i\n"
      // The 60-byte peer plus 2-byte CRC is the bootloader's retained ABI.
      // No C, flash, scheduler or SoftDevice code may run after this copy.
      "mov r3, r1\n"
      "movw r1, #0x7f80\n"
      "movt r1, #0x2000\n"
      "movs r2, #62\n"
      "0:\n"
      "ldrb r12, [r3], #1\n"
      "strb r12, [r1], #1\n"
      "subs r2, #1\n"
      "bne 0b\n"
      "mrs r3, ipsr\n"
      "ldr r1, [r0]\n"
      "ldr r2, [r0, #4]\n"
      "msr msp, r1\n"
      "movs r0, #0\n"
      "msr control, r0\n"
      "msr basepri, r0\n"
      "msr faultmask, r0\n"
      "dsb\n"
      "isb\n"
      "cmp r3, #0\n"
      "bne 1f\n"
      "mvn lr, #0\n"
      "cpsie i\n"
      "bx r2\n"
      "1:\n"
      "sub sp, sp, #32\n"
      "str r0, [sp, #0]\n"
      "str r0, [sp, #4]\n"
      "str r0, [sp, #8]\n"
      "str r0, [sp, #12]\n"
      "str r0, [sp, #16]\n"
      "mvn r0, #0\n"
      "str r0, [sp, #20]\n"
      "str r2, [sp, #24]\n"
      "mov r0, #0x21000000\n"
      "str r0, [sp, #28]\n"
      "mvn lr, #6\n"
      "cpsie i\n"
      "bx lr\n"
  );
}
