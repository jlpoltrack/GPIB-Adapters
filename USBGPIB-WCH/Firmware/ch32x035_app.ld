/* USBGPIB-WCH application: the whole 62 KB flash from 0x08000000 (no bootloader of our own: WCH's ROM ISP updates it).
 * The last two 256-byte pages hold the settings log (gpib-core settings.c). */
ENTRY(_start)

MEMORY
{
  FLASH    (rx)  : ORIGIN = 0x08000000, LENGTH = 62K - 512
  SETTINGS (r)   : ORIGIN = 0x0800F600, LENGTH = 512
  RAM      (rwx) : ORIGIN = 0x20000000, LENGTH = 20K
}

__stack_size = 6K; /* no heap: nothing mallocs; data + bss take about 7 KB */

SECTIONS
{
  .text : ALIGN(4)
  {
    KEEP(*(.init))              /* _start first */
    *(.text .text.*)
    *(.rodata .rodata.* .srodata .srodata.*)
    . = ALIGN(4);
  } > FLASH

  .settings (NOLOAD) :
  {
    _settings_start = .;
  } > SETTINGS

  _sidata = LOADADDR(.data);
  .data : ALIGN(4)
  {
    _sdata = .;
    *(.data .data.*)
    . = ALIGN(8);
    PROVIDE(__global_pointer$ = . + 0x800);
    *(.sdata .sdata.*)
    . = ALIGN(4);
    _edata = .;
  } > RAM AT > FLASH

  .bss (NOLOAD) : ALIGN(4)
  {
    _sbss = .;
    *(.sbss .sbss.* .bss .bss.* COMMON)
    . = ALIGN(4);
    _ebss = .;
  } > RAM

  .noinit (NOLOAD) : ALIGN(4)   /* survives a system reset (trap.c) */
  {
    *(.noinit .noinit.*)
    . = ALIGN(4);
  } > RAM

  /* the stack at the top of RAM; the link fails if the sections above reach it */
  .stack ORIGIN(RAM) + LENGTH(RAM) - __stack_size (NOLOAD) :
  {
    . += __stack_size;
    __stack_top = .;
  } > RAM
  ASSERT(ADDR(.noinit) + SIZEOF(.noinit) <= ADDR(.stack), "RAM: data and bss reach into the stack")
}
