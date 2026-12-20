/*
 * dumpfile FILE... [+BYTES]: the last BYTES of each FILE (default 120000) written to the standard output -- the way a file of
 * the system's own (Turnip's GPU trace, /private/var/tmp/m2v-utrace.txt.PID: the plugin's m2v_utrace=1) reaches the log,
 * where the job list has no shell and the image has no tail. A FILE may have the shell's wild cards (* and ?): every file
 * whose name matches is dumped, in the order of their names. A job of etc/rc.jobs runs it through later:
 *
 *   /hakios/bin/later 152 /hakios/bin/dumpfile '/private/var/tmp/m2v-utrace.txt.*' +150000 &
 *
 * (the job list splits a line at its spaces: a pattern without spaces needs no quotes; "+N" as the first argument sets the
 * number of bytes for all the files after it)
 */
#include <errno.h>
#include <glob.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int
dump(const char *path, long want)
{
	char buffer[4096];
	long size;
	size_t got;
	FILE *f;

	setvbuf(stdout, NULL, _IOLBF, 0);
	f = fopen(path, "rb");
	if (f == NULL) {
		printf("dumpfile: %s: %s\n", path, strerror(errno));
		return 1;
	}
	fseek(f, 0, SEEK_END);
	size = ftell(f);
	if (size > want) {
		fseek(f, size - want, SEEK_SET);
		/* (a line cut at its start is dropped) */
		if (fgets(buffer, sizeof(buffer), f) == NULL) {
			printf("dumpfile: %s: %ld bytes, nothing read\n", path, size);
			fclose(f);
			return 1;
		}
	} else {
		/* (the whole file is wanted, and the place is at its end since the size was taken: back to the start -- 2026-12-12,
		 * run 454: the first dump of a file smaller than the number given came back with its two lines and nothing between) */
		rewind(f);
	}
	printf("dumpfile: %s: %ld bytes, the last %ld from here:\n", path, size, size > want ? want : size);
	while ((got = fread(buffer, 1, sizeof(buffer), f)) > 0) {
		fwrite(buffer, 1, got, stdout);
	}
	fclose(f);
	printf("\ndumpfile: %s: the end\n", path);
	return 0;
}

int
main(int argc, char **argv)
{
	long want = 120000;
	int at, failed = 0;

	for (at = 1; at < argc; at++) {
		const char *name = argv[at];
		glob_t found;

		if (name[0] == '+') {
			want = atol(name + 1);
			if (want <= 0) {
				fprintf(stderr, "dumpfile: %s: not a number of bytes\n", name);
				return 2;
			}
			continue;
		}
		if (strpbrk(name, "*?[") == NULL) {
			failed |= dump(name, want);
			continue;
		}
		if (glob(name, 0, NULL, &found) != 0) {
			printf("dumpfile: %s: no file of that name\n", name);
			failed = 1;
			continue;
		}
		for (size_t i = 0; i < found.gl_pathc; i++) {
			failed |= dump(found.gl_pathv[i], want);
		}
		globfree(&found);
	}
	if (at == 1) {
		fprintf(stderr, "dumpfile: usage: dumpfile [+BYTES] FILE...\n");
		return 2;
	}
	return failed;
}
