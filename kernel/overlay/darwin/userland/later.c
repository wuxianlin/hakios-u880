/*
 * later SECONDS PROGRAM [ARG ...]: that long waited, by the kernel's clock, then the program run. A job of etc/rc.jobs has
 * no shell around it, so a program that has no "wait" of its own (df, ps, sysctl) runs through this one at its time:
 *   /hakios/bin/later 150 /bin/df -k &
 *
 * It used to sleep SECONDS as ten steps of 100 ms, and every step was a little long: in 695 (the Alldocube U880, 2026-12-16)
 * the klocks beside the jobs found the jobs 40.2 s after the kernel's clock at the 110th second and 53.1 at the 364th -- the
 * later the job, the later it ran (5 %). Now the deadline is the kernel's CLOCK_MONOTONIC at the start and SECONDS more, and
 * each sleep is what is left of it, rounded up by half a millisecond: a job's moment is its number's and the kernel's zero of
 * `later`'s start (klock beside it tells that), give or take the time the system takes to run it.
 */
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

static double
now(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

int
main(int argc, char **argv)
{
	double begun = now(), secs, left;

	if (argc < 3) {
		fprintf(stderr, "later: SECONDS PROGRAM [ARG ...]\n");
		return 2;
	}
	setvbuf(stdout, NULL, _IOLBF, 0);
	secs = atof(argv[1]);
	printf("later: %s s waited first, by the kernel's clock, then", argv[1]);
	for (int i = 2; i < argc; i++) {
		printf(" %s", argv[i]);
	}
	printf("\n");
	while ((left = secs - (now() - begun)) > 0) {
		useconds_t us = (useconds_t)(left * 1e6 + 500);

		if (us > 1000000) {
			us = 1000000;           /* (a look a second at most: a clock stepped underneath is seen) */
		}
		usleep(us);
	}
	execv(argv[2], argv + 2);
	fprintf(stderr, "later: %s: cannot be run\n", argv[2]);
	return 127;
}
