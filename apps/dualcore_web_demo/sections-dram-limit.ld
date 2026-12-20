/* SPDX-License-Identifier: Apache-2.0 */

/*
 * MCUboot copies the initialized IRAM/DRAM of the application into SRAM while
 * it is still running. If that data reaches the part of the bootloader's DRAM
 * that is in use, the board hangs at boot without any console output.
 *
 * The exact boundary is unknown: BOOTLOADER_DRAM_SEG_START (0x2f03f250) is only
 * where that segment begins, and images ending above it do boot. The ceiling
 * below is the highest load end verified on the board (phase 3 image). Raise it
 * only after booting a larger image. .bss and .noinit are not loaded.
 */
#ifdef CONFIG_BOOTLOADER_MCUBOOT
ASSERT(_data_end <= 0x2f040600,
       "DRAM load end is above the highest value verified to boot under MCUboot.")
#endif
