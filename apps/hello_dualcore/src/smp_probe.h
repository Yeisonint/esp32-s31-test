/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SMP_PROBE_H_
#define SMP_PROBE_H_

/**
 * @brief Check that both HP CPUs schedule threads, wake each other and share the FPU.
 *
 * Prints one "SMP PROBE OK|FAIL" summary line.
 *
 * @return 0 if every check passed, negative errno otherwise.
 */
int smp_probe_run(void);

#endif /* SMP_PROBE_H_ */
