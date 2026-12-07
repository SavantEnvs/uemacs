/*
 * mayhem/em_harness.c — drive the real uEmacs/PK editor (`em`) on one input file.
 *
 * The editor is a whole program with process-global state and exit() paths, so each input is one
 * process: this file provides main(), which builds an `em` command line and calls upstream's main()
 * (main.c is compiled with -Dmain=em_original_main; this TU is compiled separately so its own main is
 * not renamed). The binary is built with afl-clang-fast and runs as an AFL target, one input per exec.
 *
 *   em-fuzz macro <file>  ->  em -r @<file>       the file is a macro/startup script (exec.c, eval.c)
 *   em-fuzz keys  <file>  ->  em -r               the file is the keystroke stream on the terminal
 *   em-fuzz file  <file>  ->  em -r -n <file>     the file is opened for editing, then a fixed key
 *                                                 script pages/searches through it
 *
 * The terminal is mocked, nothing in upstream code is replaced:
 *   - read(0) (the keyboard; posix.c ttgetc) is served from an in-memory key buffer. When the
 *     buffer is exhausted the terminal has hung up and the process exits 0, as SIGHUP would end it.
 *     Upstream's ttgetc() returns 0 forever on EOF, so without this every input would hang.
 *   - system() reports that no shell is available (-1). With -r upstream already refuses its shell
 *     commands; the one system() it still reaches is filename completion in getstring (input.c),
 *     whose fixed-size command buffer is still built and fuzzed — only the shell is not run, so an
 *     input cannot execute commands or leave files behind for the next input.
 *   - ioctl(TIOCGWINSZ) (the window size; display.c getscreensize) always reports 80x24. Otherwise
 *     the width comes from whatever fd 0 the fuzzer hands the process, and a terminal wider than
 *     MAXCOL (500) overflows the mode line on the first redisplay no matter what the input is.
 *   - fopen() for writing, appending or update fails with EACCES, as on a read-only filesystem.
 *     -r does not cover save-file or setting $cfname, so without this an input could write files
 *     anywhere the user can, and they would outlive it into later inputs. The write path still
 *     runs up to the open (file_open_write reports "Cannot open file for writing").
 * HOME points at a directory that does not exist and TERM is fixed to vt100, so no startup file
 * from the environment is read and every run sees the same terminal.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <stdarg.h>
#include <sys/ioctl.h>
#include <sys/types.h>

int em_original_main(int argc, char **argv);
ssize_t __real_read(int fd, void *buf, size_t count);

static unsigned char *keys;
static size_t nkeys, keypos;

ssize_t __wrap_read(int fd, void *buf, size_t count)
{
	size_t n;

	if (fd != 0)
		return __real_read(fd, buf, count);
	if (keypos >= nkeys)
		exit(0);		/* terminal hung up: end of the keystroke stream */
	n = nkeys - keypos;
	if (n > count)
		n = count;
	memcpy(buf, keys + keypos, n);
	keypos += n;
	return (ssize_t)n;
}

int __wrap_system(const char *command)
{
	(void)command;
	return -1;		/* no shell in this environment */
}

int __real_ioctl(int fd, unsigned long request, ...);
FILE *__real_fopen(const char *path, const char *mode);

int __wrap_ioctl(int fd, unsigned long request, ...)
{
	va_list ap;
	void *arg;

	va_start(ap, request);
	arg = va_arg(ap, void *);
	va_end(ap);
	if (request == TIOCGWINSZ) {
		struct winsize *ws = arg;

		memset(ws, 0, sizeof(*ws));
		ws->ws_row = 24;	/* a fixed vt100 screen, whatever fd 0 is */
		ws->ws_col = 80;
		return 0;
	}
	return __real_ioctl(fd, request, arg);
}

FILE *__wrap_fopen(const char *path, const char *mode)
{
	if (strpbrk(mode, "wa+")) {
		errno = EACCES;	/* read-only filesystem: inputs leave no files behind */
		return NULL;
	}
	return __real_fopen(path, mode);
}

static unsigned char *slurp(const char *path, size_t *len)
{
	FILE *f = fopen(path, "rb");
	unsigned char *buf = NULL;
	size_t cap = 0, n = 0, r;

	if (!f)
		return NULL;
	for (;;) {
		if (n == cap) {
			cap = cap ? cap * 2 : 4096;
			buf = realloc(buf, cap);
			if (!buf)
				abort();
		}
		r = fread(buf + n, 1, cap - n, f);
		if (r == 0)
			break;
		n += r;
	}
	fclose(f);
	*len = n;
	return buf;
}

/* Keys for the `file` mode: walk the loaded file the way a reader would, then quit. */
static const char file_keys[] =
	"\x16\x16\x16"		/* C-v x3: page down */
	"\x1bv\x1bv"		/* M-v x2: page up */
	"\x05"			/* C-e: end of line */
	"\x1b>"			/* M->: end of buffer */
	"\x1b<"			/* M-<: start of buffer */
	"\x13" "e\r"		/* C-s e RET: search forward */
	"\x12" "a\r"		/* C-r a RET: search backward */
	"\x1b" "f\x1b" "f"	/* M-f M-f: forward word */
	"\x18" "=" 		/* C-x =: show position */
	"\x0e\x0e\x0e\x06\x06"	/* C-n C-n C-n C-f C-f */
	"\x18\x03" "n";		/* C-x C-c, n */

int main(int argc, char **argv)
{
	char *em_argv[5];
	char *script;
	int em_argc = 0;

	if (argc != 3) {
		fprintf(stderr, "usage: %s macro|keys|file <input>\n", argv[0]);
		return 2;
	}
	setenv("HOME", "/nonexistent-uemacs-home", 1);
	setenv("TERM", "vt100", 1);
	unsetenv("LINES");
	unsetenv("COLUMNS");

	em_argv[em_argc++] = "em";
	em_argv[em_argc++] = "-r";
	if (strcmp(argv[1], "macro") == 0) {
		script = malloc(strlen(argv[2]) + 2);
		if (!script)
			abort();
		script[0] = '@';
		strcpy(script + 1, argv[2]);
		em_argv[em_argc++] = script;
		/* after the script the editor reads keys: none, so it ends at the first read */
		keys = NULL;
		nkeys = 0;
	} else if (strcmp(argv[1], "keys") == 0) {
		keys = slurp(argv[2], &nkeys);
		if (!keys)
			return 1;
	} else if (strcmp(argv[1], "file") == 0) {
		em_argv[em_argc++] = "-n";
		em_argv[em_argc++] = argv[2];
		keys = (unsigned char *)file_keys;
		nkeys = sizeof(file_keys) - 1;
	} else {
		fprintf(stderr, "unknown mode %s\n", argv[1]);
		return 2;
	}
	em_argv[em_argc] = NULL;
	return em_original_main(em_argc, em_argv);
}
