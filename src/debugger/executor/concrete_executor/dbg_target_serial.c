/*
 * The console: a byte is shown at once on a terminal; to a file or a pipe
 * the output is flushed at each newline.
 */
#include "concrete_executor/target/dbg_target_serial.h"
#include "device_state.h"
#include "std_errno.h"
#include <stdio.h>
#include <unistd.h>

static FILE *console_file(uint8 channel)
{
	return (channel != 0U) ? stderr : stdout;
}

/* The console takes no input yet. */
Std_ReturnType dbg_serial_in(uint8 channel, uint8 data)
{
	(void)channel;
	(void)data;
	return STD_E_INVALID;
}

bool dbg_serial_getchar(uint8 channel, uint8 *data)
{
	(void)channel;
	(void)data;
	return FALSE;
}

bool dbg_serial_putchar(uint8 channel, uint8 data)
{
	FILE *file = console_file(channel);

	if (!armv8a_is_process()) {
		return athrill_machine_console_write(athrill_current_thread_machine(), channel, data) == 0;
	}
	fputc(data, file);
	if ((data == '\n') || isatty(fileno(file))) {
		fflush(file);
	}
	return TRUE;
}

bool dbg_serial_getchar_file(uint8 channel, uint8 *data)
{
	return dbg_serial_getchar(channel, data);
}

bool dbg_serial_putchar_file(uint8 channel, uint8 data)
{
	return dbg_serial_putchar(channel, data);
}

void dbg_serial_flush_file(uint8 channel)
{
	(void)channel;
	fflush(stdout);
	fflush(stderr);
}
