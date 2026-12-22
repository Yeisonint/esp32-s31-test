/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 *
 * HP side of the LP supervisor: liveness counters of the main loop and of each
 * HP CPU, and the "lp" shell command.
 */

#include <stdio.h>
#include <string.h>

#include <hal/wdt_hal.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/kernel_structs.h>
#include <zephyr/sys/printk.h>
#include <zephyr/shell/shell.h>

#include "ipc_shared.h"
#include "lp_link.h"

#define BEAT_PERIOD_MS 500
#define BEAT_STACK     768
/* As urgent as the main loop: at the lowest priority, load alone starved it */
#define BEAT_PRIO      CONFIG_MAIN_THREAD_PRIORITY
#define CPU_COUNT      CONFIG_MP_MAX_NUM_CPUS
/* lp_state.hang_boot requests of "lp hang" */
#define HANG_BOOT      1U
#define HANG_EARLY     2U
/* MWDT0 runs from the 40 MHz crystal: 1 ms per tick (measured on the board) */
#define WDT_PRESCALER  40000
#define WDT_TICKS_S    1000

/* Source to stall on purpose ("lp hang"), -1 for none */
static volatile int hang_src = -1;

static K_THREAD_STACK_ARRAY_DEFINE(beat_stacks, CPU_COUNT, BEAT_STACK);
static struct k_thread beat_threads[CPU_COUNT];
static k_tid_t main_tid;

static const char *const src_names[LP_SRC_COUNT] = {"main", "cpu0", "cpu1"};

/**
 * @brief Copy a string to the shared state, truncated and terminated.
 *
 * @param dst Destination of LP_NAME_LEN bytes.
 * @param src Source string, may be NULL.
 */
static void put_name(volatile char *dst, const char *src)
{
	int i = 0;

	for (; src != NULL && src[i] != '\0' && i < LP_NAME_LEN - 1; i++) {
		dst[i] = src[i];
	}
	dst[i] = '\0';
}

/**
 * @brief Record what the HP CPUs and the main thread are doing.
 *
 * The other CPU is read without locking: the value is only diagnostic.
 *
 * @param skip CPU not to sample, -1 for none.
 */
static void sample_context(int skip)
{
	char state[32];

	for (int i = 0; i < CPU_COUNT; i++) {
		k_tid_t tid = _kernel.cpus[i].current;

		if (i != skip && tid != NULL) {
			put_name(LP_STATE->now.thread[i], k_thread_name_get(tid));
		}
	}
	put_name(LP_STATE->now.main_state,
		 k_thread_state_str(main_tid, state, sizeof(state)));
}

/**
 * @brief Periodic sample from interrupt context: sees the interrupted thread, so
 * it also names a thread that starves everything else.
 *
 * @param timer Unused.
 */
static void sample_timer_cb(struct k_timer *timer)
{
	ARG_UNUSED(timer);
	sample_context(-1);
}

static K_TIMER_DEFINE(sample_timer, sample_timer_cb, NULL);

/**
 * @brief Arm MWDT0 to reset the system unless it is fed within the timeout.
 *
 * @param timeout_s Seconds until the reset.
 */
static void arm_hp_wdt(uint32_t timeout_s)
{
	wdt_hal_context_t hal;

	wdt_hal_init(&hal, WDT_MWDT0, WDT_PRESCALER, false);
	wdt_hal_write_protect_disable(&hal);
	wdt_hal_config_stage(&hal, WDT_STAGE0, timeout_s * WDT_TICKS_S,
			     WDT_STAGE_ACTION_RESET_SYSTEM);
	wdt_hal_enable(&hal);
	wdt_hal_feed(&hal);
	wdt_hal_write_protect_enable(&hal);
}

/**
 * @brief Disarm MWDT0.
 */
static void disarm_hp_wdt(void)
{
	wdt_hal_context_t hal;

	wdt_hal_init(&hal, WDT_MWDT0, WDT_PRESCALER, false);
	wdt_hal_write_protect_disable(&hal);
	wdt_hal_disable(&hal);
	wdt_hal_write_protect_enable(&hal);
}

/**
 * @brief Cover the boot before main(): drivers and subsystems that hang or fault
 * there would otherwise stop the board until a power cycle. MWDT0 runs on its own,
 * the LP core is not loaded yet.
 *
 * @return 0.
 */
static int early_wdt_init(void)
{
	/* A mask left by the previous boot would make the LP core feed the watchdog */
	if (LP_STATE->magic == LP_STATE_MAGIC) {
		LP_STATE->expected = 0U;
	}
	arm_hp_wdt(LP_EARLY_WDT_S);
	return 0;
}

/* Not earlier: the clock driver (PRE_KERNEL_1) resets TIMG0, which disarms MWDT0 */
SYS_INIT(early_wdt_init, PRE_KERNEL_2, 0);

/**
 * @brief Test hook: hang before main() when "lp hang early" asked for it.
 *
 * @return 0.
 */
static int early_hang_init(void)
{
	if (LP_STATE->magic == LP_STATE_MAGIC && LP_STATE->hang_boot == HANG_EARLY) {
		LP_STATE->hang_boot = 0U;
		(void)arch_irq_lock();
		while (true) {
		}
	}
	return 0;
}

SYS_INIT(early_hang_init, APPLICATION, 99);

/**
 * @brief Per-CPU liveness thread.
 *
 * @param p1 CPU index.
 * @param p2 Unused.
 * @param p3 Unused.
 */
static void beat_thread(void *p1, void *p2, void *p3)
{
	int cpu = POINTER_TO_INT(p1);

	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	while (true) {
		if (hang_src == LP_SRC_CPU0 + cpu) {
			/* Dead CPU: local interrupts off, no other CPU involved */
			(void)arch_irq_lock();
			while (true) {
			}
		}
		LP_STATE->beat[LP_SRC_CPU0 + cpu]++;
		/* Covers a CPU whose interrupts are off, which the timer may not see */
		if (CPU_COUNT > 1) {
			unsigned int key = arch_irq_lock();
			int self = arch_curr_cpu()->id;

			arch_irq_unlock(key);
			sample_context(self);
		}
		k_msleep(BEAT_PERIOD_MS);
	}
}

void lp_link_init(void)
{
	volatile struct lp_state *st = LP_STATE;
	bool hang;
	uint32_t ticks;

	if (st->magic != LP_STATE_MAGIC) {
		memset((void *)st, 0, sizeof(*st));
	}
	st->expected = 0U;
	for (int i = 0; i < LP_SRC_COUNT; i++) {
		st->beat[i] = 0U;
		st->last[i] = 0U;
		st->silent_s[i] = 0U;
		st->max_silent_s[i] = 0U;
		st->up_s[i] = 0U;
	}
	st->boot_s = 0U;
	memset((void *)&st->now, 0, sizeof(st->now));
	hang = st->hang_boot != 0U;
	st->hang_boot = 0U;
	st->magic = LP_STATE_MAGIC;
	main_tid = k_current_get();

	for (int i = 0; i < CPU_COUNT; i++) {
		k_tid_t tid = k_thread_create(&beat_threads[i], beat_stacks[i], BEAT_STACK,
					      beat_thread, INT_TO_POINTER(i), NULL, NULL,
					      BEAT_PRIO, 0, K_FOREVER);

#ifdef CONFIG_SCHED_CPU_MASK
		(void)k_thread_cpu_pin(tid, i);
#endif
		(void)k_thread_name_set(tid, i == 0 ? "lp_beat0" : "lp_beat1");
		k_thread_start(tid);
	}
	k_timer_start(&sample_timer, K_MSEC(BEAT_PERIOD_MS), K_MSEC(BEAT_PERIOD_MS));

	/* Arm only once the LP core is seen running, or the board would boot loop */
	ticks = st->ticks;
	for (int i = 0; i < 25 && st->ticks == ticks; i++) {
		k_msleep(100);
	}
	if (st->ticks == ticks) {
		/* Nothing would feed it: better unsupervised than a reset loop */
		disarm_hp_wdt();
		printk("[ERR] LP core not running, HP is not supervised\n");
		return;
	}
	arm_hp_wdt(LP_HP_WDT_S);
	/* Only now, so the LP core does not feed while the watchdog is reconfigured */
	st->expected = BIT_MASK(1 + CPU_COUNT);

	if (hang) {
		printk("[WARN] lp: hanging this boot on request\n");
		while (true) {
			k_msleep(BEAT_PERIOD_MS);
		}
	}
}

void lp_link_beat(void)
{
	while (hang_src == LP_SRC_MAIN) {
		k_msleep(BEAT_PERIOD_MS);
	}
	LP_STATE->beat[LP_SRC_MAIN]++;
}

/**
 * @brief Format one logged hang.
 *
 * @param ev Logged event.
 * @param buf Destination.
 * @param len Size of @p buf.
 */
static void format_event(const volatile struct lp_event *ev, char *buf, size_t len)
{
	struct lp_event e = *(const struct lp_event *)ev;
	char who[24] = "";
	size_t off = 0;

	for (int i = 0; i < LP_SRC_COUNT; i++) {
		if ((e.reason & BIT(i)) != 0U) {
			off += snprintf(who + off, sizeof(who) - off, "%s%s", off ? "+" : "",
					src_names[i]);
		}
	}
	snprintf(buf, len, "%s%s at %us, cpu0=%.11s cpu1=%.11s main=%.11s", who,
		 e.boot_mask != 0U ? " (boot)" : "", e.boot_s, e.ctx.thread[0], e.ctx.thread[1],
		 e.ctx.main_state);
}

void lp_link_get_status(struct lp_link_status *out)
{
	static uint32_t seen_ticks;
	static int64_t seen_ms = -1;
	volatile struct lp_state *st = LP_STATE;
	uint32_t ticks = st->ticks;

	if (ticks != seen_ticks) {
		seen_ticks = ticks;
		seen_ms = k_uptime_get();
	}

	out->ticks = ticks;
	out->last_seen_ms = seen_ms;
	out->resets = st->resets;
	out->reason = 0U;
	out->last_fault[0] = '\0';
	if (out->resets != 0U) {
		const volatile struct lp_event *ev = &st->log[(out->resets - 1U) % LP_LOG_LEN];

		out->reason = ev->reason;
		format_event(ev, out->last_fault, sizeof(out->last_fault));
	}
	out->alert = false;
	for (int i = 0; i < LP_SRC_COUNT; i++) {
		/* A source that never reported yet is booting, not late */
		if (st->beat[i] != 0U && st->silent_s[i] >= 3U) {
			out->alert = true;
		}
		out->max_silent_s[i] = st->max_silent_s[i];
		out->up_s[i] = st->up_s[i];
	}
}

/**
 * @brief Shell "lp status": per source monitor data and the hang log.
 */
static int cmd_lp_status(const struct shell *sh, size_t argc, char **argv)
{
	volatile struct lp_state *st = LP_STATE;
	uint32_t resets = st->resets;

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);

	shell_print(sh, "ticks=%u expected=0x%x resets=%u boot=%us", st->ticks, st->expected,
		    resets, st->boot_s);
	for (int i = 0; i < 1 + CPU_COUNT; i++) {
		shell_print(sh, "%s: beats=%u silent=%us max=%us up_after=%us", src_names[i],
			    st->beat[i], st->silent_s[i], st->max_silent_s[i], st->up_s[i]);
	}
	for (uint32_t n = resets; n > 0U && resets - n < LP_LOG_LEN; n--) {
		char text[LP_FAULT_LEN];

		format_event(&st->log[(n - 1U) % LP_LOG_LEN], text, sizeof(text));
		shell_print(sh, "hang #%u: %s", n, text);
	}
	return 0;
}

/**
 * @brief Shell "lp hang <main|cpu0|cpu1|boot|early>": provoke a hang to test the monitor.
 */
static int cmd_lp_hang(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);

	if (strcmp(argv[1], "early") == 0) {
		LP_STATE->hang_boot = HANG_EARLY;
		shell_warn(sh, "next boot hangs before main(), reset after %u s", LP_EARLY_WDT_S);
		return 0;
	}
	if (strcmp(argv[1], "boot") == 0) {
		LP_STATE->hang_boot = HANG_BOOT;
		shell_warn(sh, "next boot hangs, LP resets it after %u s: kernel reboot cold",
			   LP_BOOT_TIMEOUT_S);
		return 0;
	}
	for (int i = 0; i < 1 + CPU_COUNT; i++) {
		if (strcmp(argv[1], src_names[i]) == 0) {
			shell_warn(sh, "hanging %s, LP resets the board in %u s", src_names[i],
				   LP_WDT_TIMEOUT_S);
			hang_src = i;
			return 0;
		}
	}
	shell_error(sh, "unknown source %s", argv[1]);
	return -EINVAL;
}

SHELL_STATIC_SUBCMD_SET_CREATE(lp_cmds,
	SHELL_CMD(status, NULL, "Supervisor state", cmd_lp_status),
	SHELL_CMD_ARG(hang, NULL, "Hang <main|cpu0|cpu1|boot|early> (resets the board)", cmd_lp_hang, 2, 0),
	SHELL_SUBCMD_SET_END);
SHELL_CMD_REGISTER(lp, &lp_cmds, "LP core supervisor", NULL);
