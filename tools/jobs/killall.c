/*
 * killall [-SIGNAL] NAME...: every process whose name is NAME sent the signal (9, a kill, by default), found in the kernel's
 * table of processes (KERN_PROC_ALL).  A job list's program (tools/rc.jobs): the system volume has no kill, no killall and
 * no shell of its own.
 */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>

int main(int argc, char **argv)
{
	int sig = SIGKILL, first = 1, found = 0;
	if (argc > 2 && argv[1][0] == '-') {
		sig = atoi(argv[1] + 1);
		first = 2;
	}
	int mib[3] = { CTL_KERN, KERN_PROC, KERN_PROC_ALL };
	size_t size = 0;
	if (sysctl(mib, 3, NULL, &size, NULL, 0) < 0 || size == 0) {
		perror("killall: sysctl");
		return 1;
	}
	struct kinfo_proc *procs = malloc(size);
	if (!procs || sysctl(mib, 3, procs, &size, NULL, 0) < 0) {
		perror("killall: sysctl");
		return 1;
	}
	for (size_t i = 0; i < size / sizeof(*procs); i++) {
		const char *name = procs[i].kp_proc.p_comm;
		for (int a = first; a < argc; a++) {
			if (strcmp(name, argv[a]) == 0) {
				pid_t pid = procs[i].kp_proc.p_pid;
				printf("killall: %s[%d] signal %d\n", name, pid, sig);
				kill(pid, sig);
				found++;
			}
		}
	}
	return found ? 0 : 1;
}
