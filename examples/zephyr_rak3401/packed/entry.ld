/* Flash only. The resident owns the temporary stack after loader handoff. */
ENTRY(probe_start)
MEMORY { PROBE (rx) : ORIGIN = 0x1000, LENGTH = 0xd000 }
SECTIONS {
  .text : {
    KEEP(*(.probe_vectors))
    *(.text*)
    *(.rodata*)
    . = ALIGN(4);
    __payload = .;
    KEEP(*(.payload))
    __payload_end = .;
    . = ALIGN(4);
  } > PROBE
  .unexpected : { *(.data*) *(.bss*) *(COMMON) } > PROBE
  ASSERT(SIZEOF(.unexpected) == 0, "unpacker must use only the temporary stack")
  /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) }
}
