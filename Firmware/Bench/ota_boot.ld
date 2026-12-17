ENTRY(boot_vectors)
MEMORY
{
  LOADER (rx) : ORIGIN = 0x08000000, LENGTH = 0x3F00
  KEYS   (r)  : ORIGIN = 0x08003F00, LENGTH = 64
  RAM   (rw)  : ORIGIN = 0x20000000, LENGTH = 64K
}
SECTIONS
{
  .isr_vector : { KEEP(*(.isr_vector)) } > LOADER
  .text : { *(.text*) *(.rodata*) } > LOADER
  .ARM.exidx : { *(.ARM.exidx*) } > LOADER
  .keys : { KEEP(*(.keys)) } > KEYS
  .data : { *(.data*) } > RAM
  .bss (NOLOAD) : { *(.bss*) *(COMMON) } > RAM
  ASSERT(SIZEOF(.keys)==64, "key layout")
  ASSERT(SIZEOF(.data)==0 && SIZEOF(.bss)==0, "unexpected boot globals")
}
