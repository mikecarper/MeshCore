/* S140 v6, OTAFIX. The following page is the per-install plan. */
ENTRY(start)
MEMORY {
  FLASH (rx) : ORIGIN = 0x26000, LENGTH = 8K
  RAM (rwx) : ORIGIN = 0x20004000, LENGTH = 224K
}
SECTIONS {
  .text : { KEEP(*(.vectors)) *(.text*) *(.rodata*) } > FLASH
  .data : { *(.data*) } > RAM
  .bss (NOLOAD) : { *(.bss*) *(COMMON) } > RAM
  /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment*) }
}
ASSERT(SIZEOF(.data) == 0, "No runtime copy of initialized data")
