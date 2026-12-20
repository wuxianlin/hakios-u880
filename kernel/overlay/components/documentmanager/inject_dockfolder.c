/*
 * DockFolderViewService (com.apple.DocumentManager.DockFolderViewService), the app SpringBoard starts for a folder of
 * the Dock, died on every launch on the Alldocube U880 (iPadOS 27.2's build 24B119; runs 221 and 224: 24 and 26 pids)
 * before its scene was made, so SpringBoard's scene-create watchdog fired -- and the first-boot work of every crash
 * report (diagnosticd) came with it.
 *
 * Its launch, on a queue of DocumentManager (application:willFinishLaunchingWithOptions: -> FINode.startIfNeeded() ->
 * -[DOCNodeStartupManager _start] -> +[FILocalStorageNode sharedNodeWithDomain:]), asks DesktopServicesPriv for the
 * tree node (TNode) of the local storage's URL: TNode::GetNodeFromURL -> the static function at 0x2111f7230. That
 * function walks the URL's components from the path's root node, and for the root it does
 *     TNode *node = TNodeFromFINode(root);    // [[static_cast<FIDSNode *>(root)] asTNode]
 *     lock(); info = node->+0x10; kept = node->+0x18; unlock();
 * with no look at node first (not a list walk: two fields of the node, read under the context's lock). Here asTNode
 * answers nil for that root (which root DesktopServicesPriv is missing is not read: the reading of 2026-12-07), so it reads
 * 0x10 and dies (far 0x10, pc = lr = 0x2111f74e4).
 *
 * The function has its own way out for "no node": the exit it takes for a path without components (0x2111f76cc),
 * which answers its error -0x1f7c, and every caller of it already answers nil for that (TNode::GetNodeFromURL,
 * +[FINode fileSystemNodeFromURL:options:], +[FINode fiNodeFromURL:], +[FILocalStorageNode sharedNodeWithDomain:]);
 * -[DOCNodeStartupManager _start] only logs and returns. One word sends a nil node there: `mov x23, x0` (0x2111f74d4)
 * becomes `cbz x0, 0x2111f76cc`. Nothing changes for a node that is there; nothing else of Apple's code is touched,
 * and only in this process (the library is injected into DockFolderViewService alone).
 *
 * The words are those of the cache the image is built from (24B119's, stripped; the same in its
 * unstripped twin): every word is compared before it is changed, and a line says what took.
 */
#include <fcntl.h>
#include <libkern/OSCacheControl.h>
#include <mach/mach.h>
#include <mach-o/dyld.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define DESKTOP_SERVICES_PRIV \
	"/System/Library/PrivateFrameworks/DesktopServicesPriv.framework/DesktopServicesPriv"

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
		say("DockFolderViewService: the page cannot be remapped (%d): left as it is\n", kr);
		return false;
	}
	if (vm_protect(mach_task_self(), elsewhere, len, 0, VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY) != KERN_SUCCESS) {
		(void)vm_deallocate(mach_task_self(), elsewhere, len);
		say("DockFolderViewService: the remapped page cannot be made writable: left as it is\n");
		return false;
	}
	memcpy((void *)(uintptr_t)(elsewhere + (at & (vm_page_size - 1))), now, count * sizeof(now[0]));
	(void)vm_protect(mach_task_self(), elsewhere, len, 0, VM_PROT_READ | VM_PROT_EXECUTE);
	kr = mach_vm_remap(mach_task_self(), &page, len, 0, VM_FLAGS_FIXED | VM_FLAGS_OVERWRITE, mach_task_self(), elsewhere,
	    FALSE, &cur, &max, VM_INHERIT_NONE);
	(void)vm_deallocate(mach_task_self(), elsewhere, len);
	if (kr != KERN_SUCCESS) {
		say("DockFolderViewService: the patched page cannot be put back over the original (%d): left as it is\n", kr);
		return false;
	}
	*how = "a page remapped, patched and put back";
	return true;
}

/*
 * One word of DesktopServicesPriv's text in this build of the shared cache (every word is compared first):
 *   0x2111f74d4  mov x23, x0  ->  cbz x0, 0x2111f76cc   (the function's own "no node" exit, 126 instructions on)
 */
static const struct {
	uint64_t vmaddr;
	uint32_t was, now;
} nilnode = { 0x2111f74d4ULL, 0xaa0003f7, 0xb4000fc0 };

static void
patch_nilnode(void)
{
	uint64_t at = 0;
	const char *how = NULL;

	for (uint32_t i = 0, n = _dyld_image_count(); i < n && at == 0; i++) {
		const char *name = _dyld_get_image_name(i);

		/* an image of the shared cache: its slide is the cache's */
		if (name != NULL && strcmp(name, DESKTOP_SERVICES_PRIV) == 0) {
			at = nilnode.vmaddr + (uint64_t)_dyld_get_image_vmaddr_slide(i);
		}
	}
	if (at == 0) {
		say("DockFolderViewService: DesktopServicesPriv is not loaded here: the node walk is left as it is\n");
		return;
	}
	if (memcmp((const void *)(uintptr_t)at, &nilnode.was, sizeof(nilnode.was)) != 0) {
		say("DockFolderViewService: not this build (%08x at %llx): the node walk is left as it is\n",
		    *(const uint32_t *)(uintptr_t)at, (unsigned long long)at);
		return;
	}
	if (!copy_page_and_write(at, &nilnode.now, 1, &how)) {
		return;
	}
	sys_icache_invalidate((void *)(uintptr_t)at, sizeof(nilnode.now));
	say("DockFolderViewService: a node DesktopServicesPriv has none (asTNode nil) is answered not-found, not walked "
	    "(one word at %llx, %s)\n", (unsigned long long)at, how);
}

__attribute__((constructor))
static void
dockfolder_init(void)
{
	const char *name = getprogname();

	if (name == NULL || strcmp(name, "DockFolderViewService") != 0) {
		return;
	}
	patch_nilnode();
}
