/* The framework's nrf52840_s140_v6.ld for the SoftDevice the XIAO comes with,
 * S140 7.3.0: 4 KB longer, so the program starts at 0x27000. The bootloader and
 * its settings, from 0xF4000, stay as they are, and 0xED000 to 0xF3FFF is where
 * the secret goes (src/secret_store.cpp). */

SEARCH_DIR(.)
GROUP(-lgcc -lc -lnosys)

MEMORY
{
  FLASH (rx) : ORIGIN = 0x27000, LENGTH = 0xED000 - 0x27000
  /* Below it: the SoftDevice's. What it asks for with this program's setup is
   * checked by Bluefruit.begin(), which fails if this is not enough. */
  RAM (rwx) : ORIGIN = 0x20006020, LENGTH = 0x20040000 - 0x20006020
  /* For what is to survive a reset: the bootloader, which runs first every time,
   * clears its own RAM from 0x20008000 on. */
  NOINIT (rw) : ORIGIN = 0x20006000, LENGTH = 0x20
}

SECTIONS
{
  . = ALIGN(4);
  .svc_data :
  {
    PROVIDE(__start_svc_data = .);
    KEEP(*(.svc_data))
    PROVIDE(__stop_svc_data = .);
  } > RAM

  .fs_data :
  {
    PROVIDE(__start_fs_data = .);
    KEEP(*(.fs_data))
    PROVIDE(__stop_fs_data = .);
  } > RAM
} INSERT AFTER .data;

SECTIONS
{
  /* Kept across a reset, and garbage after power-on (src/main.cpp). */
  .noinit (NOLOAD) :
  {
    . = ALIGN(4);
    KEEP(*(.noinit*))
    . = ALIGN(4);
  } > NOINIT
} INSERT AFTER .bss;

INCLUDE "nrf52_common.ld"
