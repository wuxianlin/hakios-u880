/*
 * The window server's SIGTERM to itself, and any other: not delivered (backboardd, a library of its own).
 *
 * On the Alldocube U880 backboardd ended itself by SIGTERM in some boots (runs 206, 207, 214, 221, 223, 224, 227, 229,
 * 230: "exec: signal 15 to backboardd[N] from backboardd[N] through _kill+0xb4"; in 224, 227 and 229 three times, 50 to
 * 60 s after each began), and runningboardd killed SpringBoard a moment later: the session fell back to the lock screen (a
 * respring) and the first-boot work began again. The kernel's own words (hakios_own_frames in loader_return.c): the thread
 * that calls kill() is a dispatch workloop thread running a source's handler (lr __dispatch_client_callout+16, then
 * __dispatch_continuation_pop, __dispatch_source_latch_and_call, __dispatch_source_invoke, __dispatch_root_queue_drain,
 * __dispatch_worker_thread2, __pthread_wqthread), and no signal to the process from another process and none to one of its
 * threads is logged before it (the hooks in psignal_internal(): bsd/kern/kern_sig.c). So the window server sends the
 * SIGTERM itself, from a handler that is not named yet.
 *
 * One such sender is named, the reading of 2026-12-07: every process that has
 * checked in with LaunchServices owns a signal source for SIGTERM on the queue "com.apple.lsd.sigact" (CoreServices'
 * ___listenForSigterm), whose handler logs "Received SIGTERM.", tells LaunchServices, unblocks SIGTERM, and -- "SIGTERM was
 * consumed. Taking it upon ourselves to deliver it." -- sends the SIGTERM again with kill(getpid(), 15), so that the
 * process ends by it as launchd expects. One word makes that second SIGTERM not happen: the call of kill() in the handler
 * (CoreServices 0x186e61db8) is a nop. Run 229 had that word and the window server still ended three times, the handler
 * never speaking: another sender.
 *
 * So SIGTERM is ignored in the window server from this library on, and kept ignored: nothing in a run needs the window
 * server to end by a SIGTERM (a run ends by the kernel returning to Android), and a SIGTERM that reaches it, from wherever,
 * is one the session can do without. Set again four times a second: anything of Apple's that puts a handler of its own on
 * SIGTERM later in the boot (the handler of LaunchServices is not one: it blocks the signal and owns a source) is answered
 * in 250 ms. The word in CoreServices stays made too: with SIGTERM ignored no handler of it runs at all, and without the
 * word a SIGTERM that came before this library's first setting would be delivered once more.
 *
 * The words are those of the cache the image is built from (24B119's, stripped; the same in its
 * unstripped twin): every word is compared before anything is changed, and a line says what took.
 */
#include <errno.h>
#include <fcntl.h>
#include <libkern/OSCacheControl.h>
#include <mach/mach.h>
#include <mach-o/dyld.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>
#include <time.h>
#include <unistd.h>

#define CORE_SERVICES "/System/Library/Frameworks/CoreServices.framework/CoreServices"

/* the SDK's mach/mach_vm.h is closed ("unsupported"): the trap's own declaration, its types being 64-bit words */
extern kern_return_t mach_vm_remap(vm_map_t target_task, uint64_t *target_address, uint64_t size, uint64_t mask, int flags,
    vm_map_t src_task, uint64_t src_address, boolean_t copy, vm_prot_t *cur_protection, vm_prot_t *max_protection,
    vm_inherit_t inheritance);

static void
say(const char *format, ...)
{
	char line[300];
	va_list ap;
	int fd;

	va_start(ap, format);
	vsnprintf(line, sizeof(line), format, ap);
	va_end(ap);
	fd = open("/dev/console", O_WRONLY | O_NOCTTY);
	if (fd >= 0) {
		write(fd, line, strlen(line));
		close(fd);
	}
}

/*
 * The page of `at` made a private copy and written, then read-and-execute again.
 * The page is the shared cache's text, mapped by every process: a protect with VM_PROT_COPY may be refused for it (it is
 * another map's, nested); then the page is remapped at another address (an entry of this map's own, which may be
 * copied), patched there, and mapped over the original place (the way Substitute patches a page of the cache).
 */
static bool
copy_page_and_write(uint64_t at, const uint32_t *now, uint32_t count, const char **how)
{
	vm_address_t page = (vm_address_t)(at & ~(uint64_t)(vm_page_size - 1));
	vm_size_t len = (vm_size_t)(((at + count * sizeof(now[0]) + vm_page_size - 1) & ~(uint64_t)(vm_page_size - 1)) - page);
	vm_address_t elsewhere = 0;
	vm_prot_t cur, max;
	kern_return_t kr;

	if (vm_protect(mach_task_self(), page, len, 0, VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY) == KERN_SUCCESS) {
		memcpy((void *)(uintptr_t)at, now, count * sizeof(now[0]));
		(void)vm_protect(mach_task_self(), page, len, 0, VM_PROT_READ | VM_PROT_EXECUTE);
		*how = "a private copy of the page";
		return true;
	}
	kr = mach_vm_remap(mach_task_self(), &elsewhere, len, 0, VM_FLAGS_ANYWHERE, mach_task_self(), page, FALSE, &cur, &max,
	    VM_INHERIT_NONE);
	if (kr != KERN_SUCCESS) {
		say("backboardd: the page cannot be remapped (%d): left as it is\n", kr);
		return false;
	}
	if (vm_protect(mach_task_self(), elsewhere, len, 0, VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY) != KERN_SUCCESS) {
		(void)vm_deallocate(mach_task_self(), elsewhere, len);
		say("backboardd: the remapped page cannot be made writable: left as it is\n");
		return false;
	}
	memcpy((void *)(uintptr_t)(elsewhere + (at & (vm_page_size - 1))), now, count * sizeof(now[0]));
	(void)vm_protect(mach_task_self(), elsewhere, len, 0, VM_PROT_READ | VM_PROT_EXECUTE);
	kr = mach_vm_remap(mach_task_self(), &page, len, 0, VM_FLAGS_FIXED | VM_FLAGS_OVERWRITE, mach_task_self(), elsewhere,
	    FALSE, &cur, &max, VM_INHERIT_NONE);
	(void)vm_deallocate(mach_task_self(), elsewhere, len);
	if (kr != KERN_SUCCESS) {
		say("backboardd: the patched page cannot be put back over the original (%d): left as it is\n", kr);
		return false;
	}
	*how = "a page remapped, patched and put back";
	return true;
}

/*
 * Two words of CoreServices' text in this build of the shared cache (every word is compared first):
 *   0x186e61db4  mov w1, #0xf          (SIGTERM)
 *   0x186e61db8  bl  _kill             ->  nop
 */
static const struct {
	uint64_t vmaddr;
	uint32_t was[2], now[2];
} deliver = { 0x186e61db4ULL, { 0x528001e1, 0x944b862e }, { 0x528001e1, 0xd503201f } };

static void
patch_deliver(void)
{
	uint64_t at = 0;
	const char *how = NULL;

	for (uint32_t i = 0, n = _dyld_image_count(); i < n && at == 0; i++) {
		const char *name = _dyld_get_image_name(i);

		/* an image of the shared cache: its slide is the cache's */
		if (name != NULL && strcmp(name, CORE_SERVICES) == 0) {
			at = deliver.vmaddr + (uint64_t)_dyld_get_image_vmaddr_slide(i);
		}
	}
	if (at == 0) {
		say("backboardd: CoreServices is not loaded here: its SIGTERM handler is left as it is\n");
		return;
	}
	if (memcmp((const void *)(uintptr_t)at, deliver.was, sizeof(deliver.was)) != 0) {
		const uint32_t *words = (const uint32_t *)(uintptr_t)at;

		say("backboardd: not this build (%08x %08x at %llx): CoreServices' SIGTERM handler is left as it is\n",
		    words[0], words[1], (unsigned long long)at);
		return;
	}
	if (!copy_page_and_write(at + sizeof(uint32_t), deliver.now + 1, 1, &how)) {
		return;
	}
	sys_icache_invalidate((void *)(uintptr_t)(at + sizeof(uint32_t)), sizeof(uint32_t));
	say("backboardd: LaunchServices' handler of a SIGTERM no longer delivers the SIGTERM itself (one word of CoreServices "
	    "at %llx, %s)\n", (unsigned long long)(at + sizeof(uint32_t)), how);
}

/*
 * Boot-arg m2v_env=NAME=VALUE[,NAME=VALUE...]: into the window server's environment, from here -- before the Metal plug-in
 * and its runtime are loaded, which read their switches there once (NATIVE_METAL_SKIP_DRAWS=PASS:FIRST:LAST, for one, skips
 * those draws of every command buffer's pass PASS: what a frame's draws cost the 3D core, against the pass's skeleton).
 * The plug-in passes what it knows of itself (tu_debug=); this is the way for the rest.
 */
static void
environment_from_bootargs(void)
{
	char arguments[2048], *at, *item, *save = NULL;
	size_t size = sizeof(arguments) - 1;

	if (sysctlbyname("kern.bootargs", arguments, &size, NULL, 0) != 0) {
		return;
	}
	arguments[size] = 0;
	for (at = strstr(arguments, "m2v_env="); at != NULL; at = strstr(at + 1, "m2v_env=")) {
		if (at != arguments && at[-1] != ' ') {
			continue;
		}
		at += 8;
		at[strcspn(at, " ")] = 0;
		for (item = strtok_r(at, ",", &save); item != NULL; item = strtok_r(NULL, ",", &save)) {
			char *equal = strchr(item, '=');

			if (equal == NULL || equal == item) {
				continue;
			}
			*equal = 0;
			if (setenv(item, equal + 1, 1) == 0) {
				say("backboardd: the environment has %s=%s\n", item, equal + 1);
			}
		}
	}
}

/* SIGTERM ignored, again and again (see the head of the file). */
static void *
sigterm_ignored(void *unused)
{
	struct timespec quarter = { 0, 250000000 };

	(void)unused;
	for (;;) {
		(void)signal(SIGTERM, SIG_IGN);
		nanosleep(&quarter, NULL);
	}
	return NULL;
}

__attribute__((constructor))
static void
backboardd_init(void)
{
	const char *name = getprogname();
	pthread_t thread;
	void (*was)(int);

	if (name == NULL || strcmp(name, "backboardd") != 0) {
		return;
	}
	was = signal(SIGTERM, SIG_IGN);
	if (was == SIG_ERR || pthread_create(&thread, NULL, sigterm_ignored, NULL) != 0) {
		say("backboardd: SIGTERM cannot be ignored here (%s): left as it is\n", strerror(errno));
		return;
	}
	pthread_detach(thread);
	say("backboardd: SIGTERM ignored from now on, set so again four times a second (it was %s)\n",
	    was == SIG_DFL ? "the default" : was == SIG_IGN ? "ignored already" : "a handler's");
	patch_deliver();
	environment_from_bootargs();
}
