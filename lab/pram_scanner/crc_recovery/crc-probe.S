; LoRa-only LR2021 PRAM image. It adds a bounded CRC repair candidate search.
; The receive-event hook was deliberately removed after it stalled native RX.
        .arc_attribute Tag_ARC_ABI_rf16, 1
        .section .text
        .global _start

_start:
        .word 0x600DB002
        .word 3
        .word install
        .word lora_nibble_command
        .word lora_nibble_selftest

install:
        ; Use ROM routines instead of the vendor patch's BLE, ranging,
        ; FLRC, OQPSK, and Z-Wave hooks. The bench uses the LDO regulator.
        mov r0, 0x100
        sr r0, [0x290]
        mov r0, 0x800FF8
        mov r1, 0x600DB002
        st_s r1, [r0, 0]
        mov_s r1, 3
        st_s r1, [r0, 4]
        mov_s r0, 2
        j_s [blink]
