/*
 * audio_probe: which devices the audio HAL's plug-in of ours presents, one set after the other, until the system's
 * sound plays (a job list's line: /hakios/bin/audio_probe; the plug-in: components/audio/audio_plugin.c).
 *
 *   audio_probe FIRST WAIT SET SETTLE [SET SETTLE ...]
 *                FIRST  the devices the HAL is given as the system starts it: written to
 *                        /private/var/tmp/hakios-audio-devices at once (a line of rc.jobs is among the first, before
 *                        audiomxd loads the plug-in); "-" for no file, which gives the plug-in's own choice (an iPad: no
 *                        actuator; an iPhone: all four)
 *                WAIT   seconds slept first, then sound_test: with the speaker taken, the probe is over
 *                SET    a set to try then, while the speaker is not taken: the file is written with it, audiomxd --
 *                        the process the HAL and the virtual audio device are in -- is made to end (launchd starts
 *                        it again as its clients look it up, and the plug-in reads the file again), SETTLE seconds
 *                        are slept, and sound_test runs. "-" for none of that: SETTLE seconds slept, sound_test again
 *                the devices of a set are apart by commas (a line of rc.jobs has no quoting)
 *
 * The speaker is taken when the plug-in has started its I/O, which it says by making /private/var/tmp/hakios-audio-playing
 * (the log's "hakios: audio: playing"); the file is removed before each set is tried. sound_test's words are repeated
 * as it says them. Whether what the plug-in is given reaches the kernel is the kernel's own word ("from Darwin N
 * frames came", drivers/board/sound.c).
 */
#include <errno.h>
#include <signal.h>
#include <stdbool.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define DEVICES_FILE            "/private/var/tmp/hakios-audio-devices"
#define PLAYING_FILE            "/private/var/tmp/hakios-audio-playing"
#define HAL_HOST                "audiomxd"
#define SOUND_TEST              "/hakios/bin/sound_test"

/* (not in the Darwin SDK's headers; in libSystem all the same: userland's stackof.c has them so) */
extern int proc_listallpids(void *buffer, int size);
extern int proc_name(int pid, void *buffer, uint32_t size);

static void
say(const char *format, ...)
{
	va_list ap;

	fprintf(stderr, "audio_probe: ");
	va_start(ap, format);
	vfprintf(stderr, format, ap);
	va_end(ap);
	fputc('\n', stderr);
}

static pid_t
pid_of(const char *name)
{
	pid_t pids[2048];
	int n = proc_listallpids(pids, sizeof(pids));

	for (int i = 0; i < n; i++) {
		char got[64] = "";

		if (proc_name(pids[i], got, sizeof(got)) > 0 && strcmp(got, name) == 0) {
			return pids[i];
		}
	}
	return -1;
}

/* The devices file with the set in it (its commas made ends of line), written whole: the new file renamed over the old. */
static void
write_devices(const char *set)
{
	char temporary[] = DEVICES_FILE ".new";
	FILE *file = fopen(temporary, "w");

	if (file == NULL) {
		say("could not write %s: %s", temporary, strerror(errno));
		exit(1);
	}
	for (const char *p = set; *p != '\0'; p++) {
		fputc(*p == ',' ? '\n' : *p, file);
	}
	fputc('\n', file);
	fclose(file);
	if (rename(temporary, DEVICES_FILE) != 0) {
		say("could not rename %s over %s: %s", temporary, DEVICES_FILE, strerror(errno));
		exit(1);
	}
}

static bool
taken(void)
{
	return access(PLAYING_FILE, F_OK) == 0;
}

#define HEARD                16384

/* sound_test: its words repeated as it says them, and one line of what it was answered; whether the speaker is taken */
static bool
sound_test(void)
{
	static char heard[HEARD];
	char *argv[] = { "sound_test", "0", NULL };
	const char *play;
	ssize_t n;
	size_t used = 0;
	int fds[2], status = 0;
	pid_t child;

	if (pipe(fds) != 0) {
		say("no pipe for sound_test's words: %s", strerror(errno));
		exit(1);
	}
	child = fork();
	if (child < 0) {
		say("could not start %s: %s", SOUND_TEST, strerror(errno));
		exit(1);
	}
	if (child == 0) {
		/* sound_test's words into the pipe (its standard error), and a line of why if it cannot start */
		dup2(fds[1], STDERR_FILENO);
		close(fds[0]);
		close(fds[1]);
		execv(SOUND_TEST, argv);
		dprintf(STDERR_FILENO, "audio_probe: could not start %s: %s\n", SOUND_TEST, strerror(errno));
		_exit(127);
	}
	close(fds[1]);
	while (used < sizeof(heard) - 1 && (n = read(fds[0], heard + used, sizeof(heard) - 1 - used)) > 0) {
		if (write(STDERR_FILENO, heard + used, (size_t)n) != n) {
			break;
		}
		used += (size_t)n;
	}
	heard[used] = '\0';
	close(fds[0]);
	while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
	}
	play = strstr(heard, "play: ");
	if (play != NULL) {
		const char *end = strchr(play, '\n');

		say("sound_test was answered: %.*s", (int)(end != NULL ? end - play : (long)strlen(play)), play);
	}
	if (!taken()) {
		say("the speaker is not taken: the plug-in has not started its I/O");
	}
	return taken();
}

/* audiomxd made to end (the usual signal first, the certain one after two seconds) */
static void
end_hal_host(pid_t pid)
{
	kill(pid, SIGTERM);
	for (int t = 0; t < 20 && pid_of(HAL_HOST) == pid; t++) {
		usleep(100000);
	}
	if (pid_of(HAL_HOST) == pid) {
		kill(pid, SIGKILL);
		say("audiomxd [%d] did not end when asked: killed", pid);
	}
}

int
main(int argc, char **argv)
{
	if (argc < 3 || argc % 2 == 0) {
		fprintf(stderr, "usage: audio_probe FIRST WAIT SET SETTLE [SET SETTLE ...]\n");
		return 2;
	}
	unlink(PLAYING_FILE);
	if (strcmp(argv[1], "-") != 0) {
		write_devices(argv[1]);
	}
	sleep((unsigned)strtoul(argv[2], NULL, 10));
	say("with the devices the HAL was given as the system started it (%s): sound_test", argv[1]);
	if (sound_test()) {
		say("the speaker is taken: done");
		return 0;
	}
	for (int i = 3; i + 1 < argc; i += 2) {
		pid_t pid = pid_of(HAL_HOST);

		unlink(PLAYING_FILE);
		if (strcmp(argv[i], "-") != 0) {
			write_devices(argv[i]);
			say("the devices %s: audiomxd [%d] is made to end", argv[i], pid);
			if (pid > 0) {
				end_hal_host(pid);
			}
		}
		sleep((unsigned)strtoul(argv[i + 1], NULL, 10));
		pid = pid_of(HAL_HOST);
		say("audiomxd [%d] is %s: sound_test", pid, pid > 0 ? "running" : "not running (sound_test's look starts it)");
		if (sound_test()) {
			say("the speaker is taken: done");
			return 0;
		}
	}
	say("the speaker is not taken");
	return 1;
}
