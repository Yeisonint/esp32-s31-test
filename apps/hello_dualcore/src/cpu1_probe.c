/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 *
 * Boot proof for HP CPU1 without SMP. CPU1 runs no kernel: it has its own
 * entry stub, stack and vector table (cpu1_start.S) and only executes this
 * file. The kernel stays single core on CPU0.
 */

#include <errno.h>
#include <stdio.h>
#include <zephyr/kernel.h>
#include <zephyr/linker/section_tags.h>

#include <esp_attr.h>
#include <esp_cpu.h>
#include <esp_intr_alloc.h>
#include <hal/cache_ll.h>
#include <hal/cpu_utility_ll.h>
#include <esp_rom_sys.h>
#include <riscv/interrupt.h>
#include <soc/hp_sys_clkrst_reg.h>
#include <soc/hp_system_reg.h>
#include <soc/interrupts.h>

#include "cpu1_probe.h"

/* CPU1 external interrupt line that receives FROM_CPU_1 (free choice). */
#define CPU1_IPI_INUM     1
#define CPU1_STACK_SIZE   4096
#define IPI_ROUNDS        1000
#define MEM_ROUNDS        100
#define MEM_WORDS         1024
#define BOOT_TIMEOUT_MS   100

/* Boot progress, so a hang can be located from CPU0. */
enum cpu1_stage {
	STAGE_NONE,
	STAGE_C_ENTRY,
	STAGE_PMA,
	STAGE_IRQ_ON,
};

enum cpu1_cmd {
	CMD_NONE,
	CMD_FLASH,
	CMD_PSRAM,
};

/* Lives in internal SRAM; both cores access it without cache maintenance. */
struct cpu1_shared {
	volatile uint32_t stage;
	volatile uint32_t hartid;
	volatile uint32_t ipi_rx;
	volatile uint32_t counter;
	volatile uint32_t cmd;
	volatile uint32_t flash_sum;
	volatile uint32_t psram_seed;
	volatile uint32_t psram_errors;
	volatile uint32_t exc_cause;
	volatile uint32_t exc_pc;
	volatile uint32_t exc_tval;
};

static struct cpu1_shared shared;

uint8_t cpu1_stack[CPU1_STACK_SIZE] __aligned(16);

static const volatile uint32_t flash_data[MEM_WORDS] = {
	[0 ... MEM_WORDS - 1] = 0x5a5a1234U,
};

static uint32_t __attribute__((section(".ext_ram.bss"))) psram_data[MEM_WORDS];

static K_SEM_DEFINE(reply_sem, 0, 1);

extern void cpu1_start(void);
extern void ets_set_appcpu_boot_addr(uint32_t addr);

/* Not in IRAM on purpose: proves that CPU1 can execute from flash. */
static __noinline uint32_t flash_sum(void)
{
	uint32_t sum = 0;

	for (int i = 0; i < MEM_WORDS; i++) {
		sum += flash_data[i];
	}
	return sum;
}

/* CPU0 wrote seed + i with no write-back; CPU1 must see it and answer ~value. */
static IRAM_ATTR void psram_check_and_invert(void)
{
	volatile uint32_t *mem = psram_data;
	uint32_t errors = 0;

	for (int i = 0; i < MEM_WORDS; i++) {
		uint32_t expected = shared.psram_seed + i;

		if (mem[i] != expected) {
			errors++;
		}
		mem[i] = ~expected;
	}
	shared.psram_errors += errors;
}

/** @brief CPU1 handler for the FROM_CPU_1 cross-core interrupt. */
void IRAM_ATTR __attribute__((interrupt)) cpu1_ipi_isr(void)
{
	REG_WRITE(HP_SYSTEM_CPU_INT_FROM_CPU_1_REG, 0);
	shared.ipi_rx++;

	switch (shared.cmd) {
	case CMD_FLASH:
		shared.flash_sum = flash_sum();
		break;
	case CMD_PSRAM:
		psram_check_and_invert();
		break;
	default:
		break;
	}

	__asm__ volatile("fence");
	REG_WRITE(HP_SYSTEM_CPU_INT_FROM_CPU_0_REG, HP_SYSTEM_CPU_INT_FROM_CPU_0);
}

/** @brief CPU1 exception handler: record the trap for CPU0 and stop. */
void IRAM_ATTR __attribute__((interrupt)) cpu1_exception(void)
{
	uint32_t value;

	__asm__ volatile("csrr %0, mepc" : "=r"(value));
	shared.exc_pc = value;
	__asm__ volatile("csrr %0, mtval" : "=r"(value));
	shared.exc_tval = value;
	__asm__ volatile("csrr %0, mcause" : "=r"(value));
	shared.exc_cause = value;

	while (true) {
	}
}

/** @brief CPU1 C entry, called by cpu1_start with interrupts disabled. */
void IRAM_ATTR cpu1_main(void)
{
	uint32_t hartid;

	__asm__ volatile("csrr %0, mhartid" : "=r"(hartid));
	shared.hartid = hartid;
	shared.stage = STAGE_C_ENTRY;

	ets_set_appcpu_boot_addr(0);

	/* PMA CSRs are per hart. */
	esp_cpu_configure_region_protection();
	shared.stage = STAGE_PMA;

	esprv_int_set_vectored(CPU1_IPI_INUM, true);
	esprv_int_set_type(CPU1_IPI_INUM, INTR_TYPE_LEVEL);
	esprv_int_set_priority(CPU1_IPI_INUM, 1);
	esprv_int_set_threshold(0);
	esprv_int_enable(BIT(CPU1_IPI_INUM));
	__asm__ volatile("csrsi mstatus, 0x8");
	shared.stage = STAGE_IRQ_ON;

	while (true) {
		shared.counter++;
	}
}

static void cpu0_reply_isr(void *arg)
{
	ARG_UNUSED(arg);

	REG_WRITE(HP_SYSTEM_CPU_INT_FROM_CPU_0_REG, 0);
	k_sem_give(&reply_sem);
}

/* Interrupt CPU1 with a command and wait for the reply interrupt. */
static int cpu1_call(enum cpu1_cmd cmd)
{
	shared.cmd = cmd;
	__asm__ volatile("fence");
	REG_WRITE(HP_SYSTEM_CPU_INT_FROM_CPU_1_REG, HP_SYSTEM_CPU_INT_FROM_CPU_1);

	return k_sem_take(&reply_sem, K_MSEC(10));
}

static void cpu1_boot(void)
{
	/* Reset first: CPU1 may still run stale code after a warm reset. */
	REG_SET_BIT(HP_SYS_CLKRST_HPCORE1_CTRL0_REG, HP_SYS_CLKRST_REG_CORE1_GLOBAL_RST_EN);

	/* Same external memory view as CPU0 (ICache bus is per core). */
	cache_ll_l1_enable_bus(1, cache_ll_l1_get_enabled_bus(0));

	REG_WRITE(HP_SYSTEM_CPU_INT_FROM_CPU_1_REG, 0);
	/* The ROM call adds the CLIC external line offset; the HAL LL helper does not. */
	esp_rom_route_intr_matrix(1, ETS_CPU_INTR_FROM_CPU_1_SOURCE, CPU1_IPI_INUM);

	REG_SET_BIT(HP_SYS_CLKRST_HPCORE1_CTRL0_REG, HP_SYS_CLKRST_REG_CORE1_CPU_CLK_EN);
	REG_SET_BIT(HP_SYS_CLKRST_HPCORE1_CTRL0_REG, HP_SYS_CLKRST_REG_CORE1_CLIC_CLK_EN);
	cpu_utility_ll_unstall_cpu(1);
	ets_set_appcpu_boot_addr((uint32_t)cpu1_start);
	REG_CLR_BIT(HP_SYS_CLKRST_HPCORE1_CTRL0_REG, HP_SYS_CLKRST_REG_CORE1_GLOBAL_RST_EN);
}

uint32_t cpu1_probe_heartbeat(void)
{
	return shared.counter;
}

int cpu1_probe_run(void)
{
	uint32_t ipi_ok = 0;
	uint32_t psram_errors = 0;
	uint32_t expected_sum = flash_sum();
	bool flash_ok;
	bool alive;
	int ret;

	ret = esp_intr_alloc(ETS_CPU_INTR_FROM_CPU_0_SOURCE, 0, cpu0_reply_isr, NULL, NULL);
	if (ret != 0) {
		printf("CPU1 PROBE FAIL: esp_intr_alloc %d\n", ret);
		return -EIO;
	}

	cpu1_boot();

	for (int i = 0; i < BOOT_TIMEOUT_MS && shared.stage != STAGE_IRQ_ON; i++) {
		k_msleep(1);
	}

	if (shared.stage != STAGE_IRQ_ON) {
		printf("CPU1 PROBE FAIL: boot stage=%u exc cause=0x%x pc=0x%x tval=0x%x\n",
		       shared.stage, shared.exc_cause, shared.exc_pc, shared.exc_tval);
		return -ETIMEDOUT;
	}

	for (int i = 0; i < IPI_ROUNDS; i++) {
		if (cpu1_call(CMD_NONE) != 0) {
			break;
		}
		ipi_ok++;
	}

	flash_ok = cpu1_call(CMD_FLASH) == 0 && shared.flash_sum == expected_sum;

	for (int round = 0; round < MEM_ROUNDS; round++) {
		volatile uint32_t *mem = psram_data;

		shared.psram_seed = k_cycle_get_32();
		for (int i = 0; i < MEM_WORDS; i++) {
			mem[i] = shared.psram_seed + i;
		}
		if (cpu1_call(CMD_PSRAM) != 0) {
			psram_errors++;
			break;
		}
		for (int i = 0; i < MEM_WORDS; i++) {
			if (mem[i] != ~(shared.psram_seed + i)) {
				psram_errors++;
			}
		}
	}
	psram_errors += shared.psram_errors;

	uint32_t before = shared.counter;

	k_busy_wait(100);
	alive = shared.counter != before;

	ret = (shared.hartid == 1 && alive && ipi_ok == IPI_ROUNDS && flash_ok &&
	       psram_errors == 0 && shared.exc_cause == 0) ? 0 : -EIO;

	printf("CPU1 PROBE %s: hart=%u counter=%s ipi=%u/%u flash=%s psram_err=%u "
	       "psram=%p exc=0x%x pc=0x%x\n",
	       ret == 0 ? "OK" : "FAIL", shared.hartid, alive ? "running" : "stopped",
	       ipi_ok, IPI_ROUNDS, flash_ok ? "ok" : "bad", psram_errors,
	       (void *)psram_data, shared.exc_cause, shared.exc_pc);

	return ret;
}
