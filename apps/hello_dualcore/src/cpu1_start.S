/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 *
 * Bare-metal entry and vector tables for HP CPU1 (see cpu1_probe.c).
 * Everything is in IRAM: CPU1 fetches it before touching external memory.
 */

#include <zephyr/toolchain.h>

#define CSR_MTVT	0x307
#define MTVEC_MODE_CLIC	3
#define MSTATUS_FS_INIT	0x2000

GTEXT(cpu1_start)

	.section .iram1.cpu1_start, "ax"
	.balign 4
	.global cpu1_start
	.type cpu1_start, @function
cpu1_start:
	.option push
	.option norelax
	la gp, __global_pointer$
	.option pop

	csrci mstatus, 0x8
	la sp, cpu1_stack + 4096

	la t0, cpu1_vector_table
	ori t0, t0, MTVEC_MODE_CLIC
	csrw mtvec, t0
	la t0, cpu1_mtvt_table
	csrw CSR_MTVT, t0

#ifdef CONFIG_FPU
	li t0, MSTATUS_FS_INIT
	csrs mstatus, t0
	fscsr zero
#endif

	tail cpu1_main
	.size cpu1_start, . - cpu1_start

/* Exceptions; mtvec needs 64-byte alignment. */
	.balign 0x40
cpu1_vector_table:
	j cpu1_exception

/* Hardware-vectored CLIC table: 48 lines, only the IPI is enabled. */
	.balign 0x40
cpu1_mtvt_table:
	.rept 48
	.word cpu1_ipi_isr
	.endr
