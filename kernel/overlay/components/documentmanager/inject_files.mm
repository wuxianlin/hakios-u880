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
#include <dlfcn.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <stdatomic.h>
#include <stdint.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/attr.h>
#include <sys/fsgetpath.h>
#include <sys/mount.h>
#include <unistd.h>
#include <uuid/uuid.h>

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

/* What the missing node was made of, asked once in the process, in the order DesktopServicesPriv and CoreServicesInternal
 * ask it of the system for the root URL (24B119, read 2026-12-24; fixes/files/REPORT.md has the addresses):
 *   1. the root URL is CFURLCreateWithFileSystemPath("/") (DesktopServicesPriv+0x5710); if it keeps that URL,
 *      +0x4058 asks CFURLCopyResourcePropertyForKey(url, kCFURLVolumeIdentifierKey) -- nil makes TNode::Init (+0x586c)
 *      answer -35, and no boot node is kept.  CoreServicesInternal answers that key from a record it keeps of the volume
 *      (its private key __kCFURLCheapVolumeInformationKey: 0x38 bytes, 0x48 when the volume has a UUID, whose upper-case
 *      text is the identifier; the record is made by the volume's provider, CSI+0x177fc -> CSI+0x3364: getmntinfo by the
 *      fsid, then getattrlist of the mount's name for the volume's attributes with FSOPT_PACK_INVAL_ATTRS, the UUID taken
 *      only when ATTR_VOL_UUID is in what the kernel returned);
 *   2. the same after the record is asked for by its key (what TNode::Init's __FSURLGetVolumePropertyFlags does later);
 *   3. CFURLCreateFileReferenceURL of it (the root URL is that one when it can be made), the identifier on it and on the
 *      path URL after that;
 *   4. the kernel's own answers: statfs, that getattrlist, the root's file ID and fsgetpath.
 * Said once, to the console as the other lines: the kernel's log then has the cause, in the process itself. */
static CFStringRef
described(CFTypeRef value)
{
	return value == NULL ? CFSTR("(nil)") : CFCopyDescription(value);
}

/* "domain code: description" of an error, "" for none (the caller releases it). */
static CFStringRef
described_error(CFErrorRef err)
{
	CFStringRef domain, text, out;
	CFIndex code;

	if (err == NULL) {
		return CFSTR("");
	}
	domain = CFErrorGetDomain(err);
	code = CFErrorGetCode(err);
	text = CFErrorCopyDescription(err);
	out = CFStringCreateWithFormat(kCFAllocatorDefault, NULL, CFSTR("%@ %ld: %@"), domain != NULL ? domain : CFSTR("?"),
	    (long)code, text != NULL ? text : CFSTR("?"));
	if (text != NULL) {
		CFRelease(text);
	}
	return out;
}

/* The identifier of URL, or nil: said with WHAT names the ask. */
static void
say_identifier(const char *what, CFURLRef url)
{
	CFErrorRef err = NULL;
	CFTypeRef value = NULL;
	CFStringRef text;
	Boolean answered = CFURLCopyResourcePropertyForKey(url, kCFURLVolumeIdentifierKey, &value, &err);

	text = described(value != NULL ? value : (CFTypeRef)err);
	say(@"asked: the volume identifier of / (%s): %s %@", what, answered ? "answered" : "NOT answered", text);
	if (text != NULL) {
		CFRelease(text);
	}
	if (value != NULL) {
		CFRelease(value);
	}
	if (err != NULL) {
		CFRelease(err);
	}
}

/* The record CoreServicesInternal keeps of /'s volume, by its private key: its length says whether the UUID is in it. */
static void
say_cheap_information(CFURLRef url)
{
	CFErrorRef err = NULL;
	CFTypeRef value = NULL;
	CFStringRef text;
	CFIndex length = -1;
	Boolean answered = CFURLCopyResourcePropertyForKey(url, CFSTR("__kCFURLCheapVolumeInformationKey"), &value, &err);

	if (answered && value != NULL && CFGetTypeID(value) == CFDataGetTypeID()) {
		length = CFDataGetLength((CFDataRef)value);
	}
	if (length >= 0) {
		say(@"asked: the record of /'s volume (__kCFURLCheapVolumeInformationKey): %ld bytes (%s)", (long)length,
		    length == 0x48 ? "the UUID is in it" : length == 0x38 ? "NO UUID in it: the identifier is nil" : "neither 0x48 nor 0x38");
	} else {
		text = described(value != NULL ? value : (CFTypeRef)err);
		say(@"asked: the record of /'s volume (__kCFURLCheapVolumeInformationKey): %s %@", answered ? "answered" : "NOT answered", text);
		if (text != NULL) {
			CFRelease(text);
		}
	}
	if (value != NULL) {
		CFRelease(value);
	}
	if (err != NULL) {
		CFRelease(err);
	}
}

static void
diagnose_missing_node(void)
{
	CFURLRef url, ref;
	CFErrorRef err;
	CFStringRef text;
	struct attrlist al;
	struct statfs st;
	struct { CFTypeRef value; } values[4];
	CFOptionFlags flags = 0;
	char buf[0x388], uuid[40], path[1024];
	attribute_set_t *set;
	fsid_t fsid;
	uint64_t fileid;
	ssize_t n;
	int r;

	url = CFURLCreateWithFileSystemPath(NULL, CFSTR("/"), kCFURLPOSIXPathStyle, true);
	if (url == NULL) {
		say(@"asked: no URL of /");
		return;
	}
	/* 1. and 2. */
	say_identifier("as +0x4058 asks it first", url);
	say_cheap_information(url);
	say_identifier("after the record was asked for", url);
	/* 3. */
	err = NULL;
	ref = CFURLCreateFileReferenceURL(NULL, url, &err);
	if (ref != NULL) {
		text = described(ref);
		say(@"asked: a file reference URL of / (+0x5710 makes the root URL one when it can): %@", text);
		if (text != NULL) {
			CFRelease(text);
		}
		say_identifier("on the file reference URL", ref);
		CFRelease(ref);
	} else {
		text = described_error(err);
		say(@"asked: a file reference URL of /: none %@", text);
		if (text != NULL) {
			CFRelease(text);
		}
	}
	if (err != NULL) {
		CFRelease(err);
	}
	say_identifier("on the path URL after that", url);
	/* 4. */
	if (statfs("/", &st) != 0) {
		say(@"asked: statfs(/): errno %d", errno);
	} else {
		say(@"asked: statfs(/): type %s on %s from %s, fsid %08x.%08x, flags %#x", st.f_fstypename, st.f_mntonname,
		    st.f_mntfromname, st.f_fsid.val[0], st.f_fsid.val[1], st.f_flags);
		memset(&al, 0, sizeof(al));
		al.bitmapcount = ATTR_BIT_MAP_COUNT;
		al.commonattr = ATTR_CMN_CRTIME | ATTR_CMN_RETURNED_ATTRS;
		al.volattr = ATTR_VOL_INFO | ATTR_VOL_NAME | ATTR_VOL_CAPABILITIES | ATTR_VOL_UUID | ATTR_VOL_ATTRIBUTES;
		memset(buf, 0, sizeof(buf));
		r = getattrlist(st.f_mntonname, &al, buf, sizeof(buf), FSOPT_NOFOLLOW | FSOPT_PACK_INVAL_ATTRS);
		if (r != 0) {
			say(@"asked: getattrlist(%s, the volume's attributes, options 9; CSI+0x3364): errno %d", st.f_mntonname, errno);
		} else {
			set = (attribute_set_t *)(void *)(buf + 4);
			uuid_unparse_upper((unsigned char *)buf + 80, uuid);
			say(@"asked: getattrlist(%s, the volume's attributes, options 9; CSI+0x3364): returned volume %#x (%s), uuid %s (%s)",
			    st.f_mntonname, set->volattr, (set->volattr & ATTR_VOL_CAPABILITIES) ? "capabilities" : "NO capabilities",
			    uuid, uuid_is_null((unsigned char *)buf + 80) ? "NULL" : "not null");
		}
	}
	memset(&al, 0, sizeof(al));
	al.bitmapcount = ATTR_BIT_MAP_COUNT;
	al.commonattr = ATTR_CMN_FSID | ATTR_CMN_FILEID | ATTR_CMN_RETURNED_ATTRS;
	memset(buf, 0, sizeof(buf));
	r = getattrlist("/", &al, buf, 0x28, FSOPT_NOFOLLOW);
	if (r != 0) {
		say(@"asked: getattrlist(/, fsid and file ID): errno %d", errno);
	} else {
		memcpy(&fsid, buf + 24, sizeof(fsid));
		memcpy(&fileid, buf + 32, sizeof(fileid));
		memset(path, 0, sizeof(path));
		n = fsgetpath(path, sizeof(path) - 1, &fsid, fileid);
		say(@"asked: /'s file ID %llu; fsgetpath: %s", (unsigned long long)fileid, n >= 0 ? path : strerror(errno));
	}
	/* the fsid as CSI+0x177fc asks it first of every URL */
	memset(&al, 0, sizeof(al));
	al.bitmapcount = ATTR_BIT_MAP_COUNT;
	al.commonattr = ATTR_CMN_FSID;
	memset(buf, 0, sizeof(buf));
	r = getattrlist("/", &al, buf, 12, FSOPT_NOFOLLOW | FSOPT_ATTR_CMN_EXTENDED);
	say(@"asked: getattrlist(/, fsid, options 0x21; CSI+0x177fc): %s", r != 0 ? strerror(errno) : "ok");
	/* the URL's flags, as TNode::FetchInfo (DesktopServicesPriv+0x601c) asks them: only the flags, no key */
	{
		static int (*copy_values_and_flags)(CFURLRef, CFIndex, void *, CFTypeRef *, CFOptionFlags, CFOptionFlags *, CFErrorRef *);
		int i;

		copy_values_and_flags = (int (*)(CFURLRef, CFIndex, void *, CFTypeRef *, CFOptionFlags, CFOptionFlags *, CFErrorRef *))
		    dlsym(RTLD_DEFAULT, "__CFURLCopyResourcePropertyValuesAndFlags");
		if (copy_values_and_flags == NULL) {
			say(@"asked: __CFURLCopyResourcePropertyValuesAndFlags: not found by name; left alone");
		} else {
			err = NULL;
			memset(values, 0, sizeof(values));
			flags = 0;
			r = copy_values_and_flags(url, 4, values, NULL, 0x1ffff, &flags, &err);
			text = described_error(err);
			say(@"asked: /'s flags (__CFURLCopyResourcePropertyValuesAndFlags, 0x1ffff): %s, flags %#lx %@", r ? "answered" : "NOT answered",
			    (unsigned long)flags, text);
			if (text != NULL) {
				CFRelease(text);
			}
			for (i = 0; i < 4; i++) {
				if (values[i].value != NULL) {
					CFRelease(values[i].value);
				}
			}
			if (err != NULL) {
				CFRelease(err);
			}
		}
	}
	CFRelease(url);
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
		diagnose_missing_node();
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
