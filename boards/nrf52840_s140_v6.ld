/* Linker script to configure memory regions. */

SEARCH_DIR(.)
GROUP(-lgcc -lc -lnosys)

MEMORY
{
  FLASH (rx)     : ORIGIN = 0x26000, LENGTH = 0xED000 - 0x26000

  /* SRAM required by Softdevice depend on
   * - Attribute Table Size (Number of Services and Characteristics)
   * - Vendor UUID count
   * - Max ATT MTU
   * - Concurrent connection peripheral + central + secure links
   * - Event Len, HVN queue, Write CMD queue
   */ 
  RAM (rwx) :  ORIGIN = 0x20006000, LENGTH = 0x20040000 - 0x20006000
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

/* Offband #361 (Epic #350), placement corrected in #378: retained RAM for the
 * nRF52 crash log and reset trace.
 *
 * Startup touches two RAM ranges on every reset (Reset_Handler in the core's
 * gcc_startup_nrf52.S):
 *   - a COPY loop from flash over __data_start__ .. __bss_start__, and
 *   - a ZERO loop over __bss_start__ .. __bss_end__.
 * This section must sit outside both, so it goes AFTER .bss, which puts it
 * between __bss_end__ and the heap. The heap starts at the location counter
 * after it, so the section comes out of the heap, not out of .data or .bss.
 *
 * Until #378 it was INSERT AFTER .data. That kept it out of the zero loop but
 * inside the copy loop, so every reset filled it from the flash past the end
 * of the image -- erased, 0xFFFFFFFF -- and no record ever survived a reset.
 * scripts/check_nrf52_noinit_placement.py fails the build if it moves back.
 *
 * NOLOAD: nothing is loaded from flash. Survives a soft or watchdog reset,
 * not a power cut -- accepted trade.
 *
 * Lives in this repo-local override, never in the vendored PlatformIO core
 * script: that copy is machine-local, unversioned, absent from CI, and is
 * destroyed on package reinstall.
 */
SECTIONS
{
  .noinit (NOLOAD) : ALIGN(4)
  {
    PROVIDE(__start_noinit = .);
    KEEP(*(.noinit))
    KEEP(*(.noinit.*))
    PROVIDE(__stop_noinit = .);
  } > RAM
} INSERT AFTER .bss;

INCLUDE "nrf52_common.ld"
