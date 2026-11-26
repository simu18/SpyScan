#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/** Run coproc hardware & subsystem self-test, emitting ST,<t>,<mod>,PASS|FAIL lines. */
void selftest_run(void);

#ifdef __cplusplus
}
#endif
