/*
 * sysset NAME VALUE: the 32-bit sysctl NAME (kern.hakios.* of this kernel) written VALUE, the value before and after said.
 *
 * A job of etc/rc.jobs has no shell around it, so a program that has no "wait" of its own runs through later (later.c):
 *
 *   /hakios/bin/later 120 /hakios/bin/sysset kern.hakios.ddr_vote 16383 &
 *
 * casts the memory's bandwidth vote in the middle of a run (board/ddr.c: kern.hakios.ddr_vote), where the log before it
 * is the kernel's whole boot.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>

int
main(int argc, char **argv)
{
	int32_t old = 0, value;
	size_t len = sizeof(old);

	if (argc != 3) {
		fprintf(stderr, "sysset: usage: sysset NAME VALUE\n");
		return 2;
	}
	setvbuf(stdout, NULL, _IOLBF, 0);
	value = (int32_t)strtoll(argv[2], NULL, 0);
	if (sysctlbyname(argv[1], &old, &len, &value, sizeof(value)) != 0) {
		printf("sysset: %s: %s\n", argv[1], strerror(errno));
		return 1;
	}
	printf("sysset: %s was %d, now %d\n", argv[1], old, value);
	return 0;
}
