#pragma once
#include <stdarg.h>

/* Single output sink. Defined in sniffer.c; writes to USB-Serial/JTAG and the
   inter-board UART. Every module emits through this so there is one framing
   point and one place to add a mutex later. */
void sc_out(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void sc_tx_log(const char *cmd, int err);