/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 *
 * Boot self check of Zephyr SMP on the two HP cores.
 */

#include <errno.h>
#include <stdio.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>

#include "smp_probe.h"

#define STACK_SIZE   1536
#define PRIO         5
#define PING_ROUNDS  1000
#define FPU_THREADS  4
#define FPU_ROUNDS   2000
#define SPIN_LOOPS   2000000
#define TIMEOUT      K_SECONDS(5)

BUILD_ASSERT(CONFIG_MP_MAX_NUM_CPUS == 2, "SMP probe expects two CPUs");

K_THREAD_STACK_ARRAY_DEFINE(stacks, FPU_THREADS, STACK_SIZE);
static struct k_thread threads[FPU_THREADS];

static K_SEM_DEFINE(ping_sem, 0, 1);
static K_SEM_DEFINE(pong_sem, 0, 1);

static volatile uint32_t spin_cycles[2];
static volatile int spin_cpu[2];
static atomic_t fpu_errors;
static atomic_t cpus_used;

/* Spawn a thread, pinned to a CPU when cpu >= 0. */
static void spawn(int slot, k_thread_entry_t entry, int arg, int cpu)
{
	k_thread_create(&threads[slot], stacks[slot], STACK_SIZE, entry,
			INT_TO_POINTER(arg), NULL, NULL, PRIO, K_FP_REGS, K_FOREVER);
	if (cpu >= 0) {
		(void)k_thread_cpu_pin(&threads[slot], cpu);
	}
	k_thread_start(&threads[slot]);
}

static int join(int count)
{
	int ret = 0;

	for (int i = 0; i < count; i++) {
		if (k_thread_join(&threads[i], TIMEOUT) != 0) {
			k_thread_abort(&threads[i]);
			ret = -ETIMEDOUT;
		}
	}
	return ret;
}

/* Same busy loop on each CPU: cycle counts expose a misconfigured core. */
static void spin_entry(void *arg, void *b, void *c)
{
	int cpu = POINTER_TO_INT(arg);
	uint32_t start = k_cycle_get_32();

	for (volatile int i = 0; i < SPIN_LOOPS; i++) {
	}
	spin_cycles[cpu] = k_cycle_get_32() - start;
	spin_cpu[cpu] = arch_curr_cpu()->id;
}

static void pong_entry(void *a, void *b, void *c)
{
	for (int i = 0; i < PING_ROUNDS; i++) {
		if (k_sem_take(&ping_sem, TIMEOUT) != 0) {
			return;
		}
		k_sem_give(&pong_sem);
	}
}

static void ping_entry(void *arg, void *b, void *c)
{
	uint32_t *done = arg;

	for (int i = 0; i < PING_ROUNDS; i++) {
		k_sem_give(&ping_sem);
		if (k_sem_take(&pong_sem, TIMEOUT) != 0) {
			return;
		}
		(*done)++;
	}
}

/*
 * Accumulate in FPU registers across yields and sleeps, so the value has to
 * survive context switches and migration between CPUs.
 */
static void fpu_entry(void *arg, void *b, void *c)
{
	float step = (float)(POINTER_TO_INT(arg) + 1);
	float sum = 0.0f;

	for (int i = 0; i < FPU_ROUNDS; i++) {
		sum += step;
		atomic_or(&cpus_used, BIT(arch_curr_cpu()->id));
		if (i % 100 == 0) {
			k_usleep(100);
		} else {
			k_yield();
		}
	}
	if (sum != step * FPU_ROUNDS) {
		atomic_inc(&fpu_errors);
	}
}

int smp_probe_run(void)
{
	static uint32_t pings;
	int ret;
	int joined = 0;

	pings = 0;
	for (int cpu = 0; cpu < 2; cpu++) {
		spawn(cpu, spin_entry, cpu, cpu);
	}
	joined |= join(2);

	spawn(0, pong_entry, 0, 1);
	spawn(1, ping_entry, POINTER_TO_INT(&pings), 0);
	joined |= join(2);

	for (int i = 0; i < FPU_THREADS; i++) {
		spawn(i, fpu_entry, i, -1);
	}
	joined |= join(FPU_THREADS);

	ret = (arch_num_cpus() == 2 && joined == 0 && spin_cpu[0] == 0 && spin_cpu[1] == 1 &&
	       pings == PING_ROUNDS && atomic_get(&fpu_errors) == 0 &&
	       atomic_get(&cpus_used) == 3) ? 0 : -EIO;

	printf("SMP PROBE %s: cpus=%u pinned=%d,%d spin_cycles=%u,%u ping=%u/%u "
	       "fpu_err=%ld fpu_cpus=0x%lx join=%d\n",
	       ret == 0 ? "OK" : "FAIL", arch_num_cpus(), spin_cpu[0], spin_cpu[1],
	       spin_cycles[0], spin_cycles[1], pings, PING_ROUNDS,
	       (long)atomic_get(&fpu_errors), (long)atomic_get(&cpus_used), joined);

	return ret;
}
