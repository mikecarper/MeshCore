#pragma once

/* Start once before polling. Caller owns the main thread, watchdog and
 * boot policy. Name is a complete advertising name, at most 20 bytes. */
int zdfu_start(const char *name);
void zdfu_poll(void);

/* Platform hook. Invoked from the polling thread only after both durable
 * DATA completion and the last EXECUTE notification have drained. */
void zdfu_install_reset(void);
