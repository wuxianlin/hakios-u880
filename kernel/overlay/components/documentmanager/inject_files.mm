/*
 * libhakios-files.dylib: the Files app ("On My iPad") never crashes on a missing boot volume's node.
 *
 * What crashed (iPadOS 26.6.2, 23G90, on the Alldocube U880: DockFolderViewService, 8 to 26 times a run; 27.2, 24B119, the
 * same: 6 to 18): Files reopens its last
 * location, "On My iPad"; DOCRootNodeController -> DOCRootNode -> +[FILocalStorageNode sharedNodeWithDomain:] ->
 * +[FINode fiNodeFromURL:] -> +[FINode fileSystemNodeFromURL:options:] -> TNode::GetNodeFromURL -> TNode::GetNodeFromPath, signal 11
 * at far 0x10: the walk starts at TGlobalNodes::BootNode() and reads the node's info through it without a check.  BootNode() is
 * made once (dispatch_once): the boot volume ("/", this port's own system volume) is not taken by DesktopServicesPriv's making of
 * it, and the node stays nil for good.
 *
 * What this does, in every program it is put in (etc/inject.conf: the Files app and the document picker's service):
 *   - +[FINode fileSystemNodeFromURL:options:], taken by its name (method_setImplementation), first asks whether the boot volume's
 *     node is there -- what GetNodeFromPath itself asks first, on the same thread.  There: Apple's method as it is.  Missing: nil,
 *     Apple's own "not found" (its callers take it: DOCRootNode returns nil, sharedNodeWithDomain: has its nil path), said once.
 *   - TGlobalNodes::BootNode() is a private C++ function, not exported: it is FOUND IN THE CODE of the DesktopServicesPriv this
 *     process has, not taken at an offset -- its opening (the frame, x8 kept in x19, the once-token load) searched for in the
 *     image's text, once and once only; the adrp and ldr of the load are compared by their form, their immediates are each
 *     build's.  Not found, or found twice: guard OFF, the method is left as it is (the behaviour without this library).
 *   - Never a byte written, never a file: this is what replaces the port's first way, one word of the text patched at an address
 *     that was true of 23G90 alone.
 *
 * The way is ios-hyper's (melvincarroz/ios-hyper, components/files/inject_files.mm: APSL-2.0 as this tree is), with thanks; the
 * search by the instructions instead of the offset, and without the diagnosis of the missing node (the port's notes have it).
 */
#import <Foundation/Foundation.h>
#import <objc/message.h>
#import <objc/runtime.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* BootNode()'s opening as 24A437, 23G90 and 24B119 have it: the frame, the pointer it returns (through x8) kept in x19, then the
 * load of the once token: adrp x8, <page>; ldr x8, [x8, <offset>] (in 24B119's DesktopServicesPriv, read on 2026-12-22: found
 * once, at +0x40b8, and it is the walk's start in TNode::GetNodeFromPath, +0x2b4 into which the crash is) */
static const uint32_t bootnode_opening[6] = {
	0xd503237f,     /* pacibsp */
	0xd10243ff,     /* sub sp, sp, #0x90 */
	0xa9074ff4,     /* stp x20, x19, [sp, #0x70] */
	0xa9087bfd,     /* stp fp, lr, [sp, #0x80] */
	0x910203fd,     /* add fp, sp, #0x80 */
	0xaa0803f3,     /* mov x19, x8 */
};
#define IS_ADRP_X8(w)   (((w) & 0x9f00001fu) == 0x90000008u)
#define IS_LDR_X8_X8(w) (((w) & 0xffc003ffu) == 0xf9400108u)

/* What BootNode() returns: a TNodePtr, one strong FINode pointer with a destructor -- a class returned through x8, as the C++ ABI
 * has it for a type that is not trivial to return.  It is taken through a class of the same shape, which gives the reference it
 * holds back; nothing else is called while it lives, so no unwinding is ever needed (-fno-exceptions: no C++ runtime here). */
struct HKNodePtr {
	void *node;
	HKNodePtr() : node(NULL) {}
	~HKNodePtr()
	{
		if (node != NULL) {
			CFRelease((CFTypeRef)node);
		}
	}
};
typedef HKNodePtr (*boot_node_fn)(void);

static boot_node_fn boot_node;
static atomic_int boot_state;           /* 0 not asked yet, 1 there, 2 missing (BootNode() is made once: it stays so) */
static atomic_int hooked;
static IMP old_fs_node;

static void
say(NSString *format, ...)
{
	va_list list;
	NSString *line;
	char text[512];
	static int console = -2;

	va_start(list, format);
	line = [[NSString alloc] initWithFormat:format arguments:list];
	va_end(list);
	strlcpy(text, line.UTF8String, sizeof(text));
	/* The kernel's log, where the other libraries' words are, when /dev/console can be opened (a daemon's: an application's
	 * cannot, and its line is lost there); and the standard error, where a daemon of the system's has it. */
	if (console == -2) {
		console = open("/dev/console", O_WRONLY | O_NOCTTY);
	}
	if (console >= 0) {
		write(console, "libhakios-files: ", 17);
		write(console, text, strlen(text));
		write(console, "\n", 1);
	}
	write(2, "libhakios-files: ", 17);
	write(2, text, strlen(text));
	write(2, "\n", 1);
	[line release];
}

/* BootNode()'s node with the reference its TNodePtr held (NULL for none). */
static void *
copy_boot_node(void)
{
	HKNodePtr ptr = boot_node();
	void *node = ptr.node;

	ptr.node = NULL;
	return node;
}

/* 1 = the boot volume's node is there, 2 = it is missing, 0 = cannot tell (no BootNode() found: Apple's method alone).  What
 * GetNodeFromPath reads is TNodeFromFINode(node), then -asTNode: both are asked, a node without its TNode crashes the same way. */
static int
boot_node_state(void)
{
	int state = atomic_load(&boot_state), zero = 0;
	const char *what = "";
	void *held;

	if (state != 0 || boot_node == NULL) {
		return state;
	}
	held = copy_boot_node();
	if (held == NULL) {
		what = "TGlobalNodes::BootNode() is nil";
	} else if (![(id)held respondsToSelector:@selector(asTNode)]) {
		what = "BootNode()'s node has no -asTNode";
	} else if (((void *(*)(id, SEL))objc_msgSend)((id)held, @selector(asTNode)) == NULL) {
		what = "BootNode()'s node has no TNode";
	}
	state = what[0] == 0 ? 1 : 2;
	if (held != NULL) {
		CFRelease((CFTypeRef)held);
	}
	if (!atomic_compare_exchange_strong(&boot_state, &zero, state)) {
		return atomic_load(&boot_state);   /* (another thread asked at the same time and has said it) */
	}
	if (state == 1) {
		say(@"the boot volume's node: there (\"On My iPad\" is looked up as Apple's code does)");
	} else {
		say(@"the boot volume's node: MISSING (%s) -- file URLs are answered nil, not looked up (Files would crash in "
		    @"TNode::GetNodeFromPath)", what);
	}
	return state;
}

static id
new_fs_node(id self, SEL _cmd, id url, unsigned int options)
{
	if (url != nil && [url isKindOfClass:[NSURL class]] && [(NSURL *)url isFileURL] && boot_node_state() == 2) {
		return nil;
	}
	return ((id (*)(id, SEL, id, unsigned int))old_fs_node)(self, _cmd, url, options);
}

/* The text of an image of this process: where, and how long. */
static bool
text_of(const struct mach_header *header, const char **text, size_t *len)
{
	const struct segment_command_64 *seg;
	const uint8_t *at = (const uint8_t *)header + sizeof(struct mach_header_64);
	uint32_t i;

	if (header->magic != MH_MAGIC_64 || header->cputype != CPU_TYPE_ARM64) {
		return false;
	}
	for (i = 0; i < header->ncmds; i++, at += ((const struct load_command *)at)->cmdsize) {
		seg = (const struct segment_command_64 *)at;
		if (seg->cmd == LC_SEGMENT_64 && strcmp(seg->segname, SEG_TEXT) == 0) {
			/* Where the segment is in memory: __TEXT begins with the header.  Not by fileoff: in a dyld shared cache that is
			 * the segment's place in the cache's file (0xdc9000 for DesktopServicesPriv of 24B119), and the search ran through
			 * other images' text -- found 0 times, the guard off, and DockFolderViewService crashed on (runs 852 to 857). */
			*text = (const char *)header;
			*len = seg->filesize;
			return *len >= sizeof(bootnode_opening) + 8;
		}
	}
	return false;
}

/* TGlobalNodes::BootNode() in the DesktopServicesPriv this process has, by its instructions; NULL, with the reason said, where it
 * is not found once. */
static boot_node_fn
find_boot_node(char *why, size_t size)
{
	uint32_t i, n = _dyld_image_count();

	for (i = 0; i < n; i++) {
		const char *name = _dyld_get_image_name(i), *text;
		const struct mach_header *header;
		size_t len, off, found = 0;
		int hits = 0;

		if (name == NULL || strcmp(name + strlen(name) - (strlen(name) >= 20 ? 20 : 0), "/DesktopServicesPriv") != 0) {
			continue;
		}
		header = _dyld_get_image_header(i);
		if (header == NULL || !text_of(header, &text, &len)) {
			break;
		}
		for (off = 0; off + sizeof(bootnode_opening) + 8 <= len; off += 4) {
			const uint32_t *code = (const uint32_t *)(const void *)(text + off);

			if (memcmp(code, bootnode_opening, sizeof(bootnode_opening)) != 0 || !IS_ADRP_X8(code[6]) || !IS_LDR_X8_X8(code[7])) {
				continue;
			}
			hits++;
			found = off;
		}
		if (hits == 1) {
			snprintf(why, size, "DesktopServicesPriv+0x%zx", found);
			return (boot_node_fn)(uintptr_t)(text + found);
		}
		snprintf(why, size, "TGlobalNodes::BootNode()'s opening is found %d times in DesktopServicesPriv (once is wanted)", hits);
		return NULL;
	}
	snprintf(why, size, "DesktopServicesPriv is not loaded");
	return NULL;
}

static void
hook(void)
{
	Class finode;
	Method m;
	char why[200] = "";

	if (atomic_load(&hooked)) {
		return;
	}
	finode = objc_getClass("FINode");
	if (finode == Nil) {
		return;         /* (not loaded yet: the image callback tries again) */
	}
	if (atomic_exchange(&hooked, 1)) {
		return;
	}
	boot_node = find_boot_node(why, sizeof(why));
	if (boot_node == NULL) {
		say(@"guard OFF: %s; Files as without this library", why);
		return;
	}
	m = class_getClassMethod(finode, @selector(fileSystemNodeFromURL:options:));
	if (m == NULL) {
		boot_node = NULL;
		say(@"guard OFF: no +[FINode fileSystemNodeFromURL:options:]; Files as without this library");
		return;
	}
	old_fs_node = method_setImplementation(m, (IMP)new_fs_node);
	say(@"guard on (%s): +[FINode fileSystemNodeFromURL:options:] hooked, the boot volume's node asked first", why);
}

static void
image_added(const struct mach_header *header, intptr_t slide)
{
	(void)header;
	(void)slide;
	if (!atomic_load(&hooked) && objc_getClass("FINode") != Nil) {
		hook();
	}
}

__attribute__((constructor)) static void
start(void)
{
	hook();
	if (!atomic_load(&hooked)) {
		_dyld_register_func_for_add_image(image_added);
	}
}
