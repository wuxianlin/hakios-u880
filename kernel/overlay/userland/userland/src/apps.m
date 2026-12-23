/*
 * apps: the user's applications, taken into the system at every boot.
 *
 * The launcher of the hakios-u880 repository puts the applications its user gives it (hackios.py install: an .ipa or a .app, into
 * apps/ beside it) with the tablet's own files for /fw, as one tar archive in the tablet's storage (/data/hakios/fw), under
 * apps/NAME.app/...; the kernel reads the archive at its start (drivers/board/tablet_fw.c) and gives it to read whole at
 * /dev/hakios-tablet-fw.  Here each is taken into the system as an application of the user's (2026-12-23, runs 887 to 912):
 * by MobileContainerManager a container of its own, where the system keeps an application of the user's
 * (/private/var/containers/Bundle/Application), and a data one -- this program is signed with what MobileContainerManager asks of
 * who may make one (apps.entitlements: TrollStore's helper's list) --; the bundle copied into the first; and LaunchServices'
 * databases built anew, which finds every bundle there (lsd's transaction log: "registering app bundle ... Registered bundle status
 * = success").  registerApplicationDictionary: of every shape answers NO on 27.2, and no directory of staged applications is
 * scanned: the rebuilding is the way.  Then the icon cache is dropped and the notifications posted.  Our libraries go into them by
 * the kernel's @apps (kern.exec_inject: a program started from an application's bundle in /Applications or under /private/var).
 * What this program took in it writes down (OURS, kept by the kept volume): an application on that list that the archive of a
 * boot does not carry was taken out of apps/ by the user (the launcher's `put' wrote the archive without it), and goes out of the
 * system with its data at that boot.  An application of the user's that is not on the list was taken in another way (TrollStore's
 * helper, in this image too) and is left alone.
 *
 *   apps restore [ARCHIVE]   at the boot, from rc.jobs (the archive: /dev/hakios-tablet-fw unless one is named)
 *   apps list [TEXT]         what LaunchServices knows: every application, or those whose identifier, name or path holds TEXT
 *   apps open BUNDLE-ID      opens one
 *
 * The image has no tar, no mkdir of Apple's: the archive is taken out here, each entry read from where it lies in the archive
 * (a file of more than one bufferful was written with its beginning again for its end, 887 to 911: dyld then read the executable's
 * last page, the link editor's table, as the header's own bytes, and the program ended by signal 11 before its first instruction).
 */
#import <Foundation/Foundation.h>
#import <dlfcn.h>
#import <errno.h>
#import <fcntl.h>
#import <notify.h>
#import <objc/message.h>
#import <objc/runtime.h>
#import <stdio.h>
#import <stdlib.h>
#import <string.h>
#import <sys/stat.h>
#import <unistd.h>

#define ARCHIVE         "/dev/hakios-tablet-fw"
#define STAGED          "/private/var/tmp/hakios-apps"   /* of this boot only: gone when the bundles are in their containers */
#define OURS            "/private/var/db/hakios/applications"   /* the identifiers this program took in, a line each: the kept volume's */

static id
workspace(void)
{
	return ((id (*)(id, SEL))objc_msgSend)(objc_getClass("LSApplicationWorkspace"), sel_registerName("defaultWorkspace"));
}

/* LaunchServices may come late: waited for, 30 s at most */
static void
wait_for_launchservices(void)
{
	for (unsigned i = 0; i < 150; i++) {
		if (workspace() != nil) {
			return;
		}
		usleep(200000);
	}
	printf("apps: LaunchServices is not there after 30 s\n");
}

/* Every directory on the way to PATH that is not there yet, as mkdir -p makes them (the launcher's archive has entries for files
 * and links only: the directories of a bundle are made by what lies in them) */
static void
make_directories(NSString *path)
{
	NSString *made = @"";

	for (NSString *part in [path pathComponents]) {
		made = made.length ? [made stringByAppendingPathComponent:part] : part;
		mkdir(made.fileSystemRepresentation, 0755);
	}
}

/* The archive taken out under a directory: an entry "apps/NAME.app/..." (a directory is made, a file is written with its mode
 * from where it lies in the archive, a symbolic link is made to what it names); everything else in the archive is the tablet's
 * own and passed over; what was taken out is counted.  False where there was no archive to read: then nothing is known of what
 * the user carries, and nothing is taken out of the system */
static bool
take_out(const char *archive, const char *into)
{
	int fd = open(archive, O_RDONLY);
	uint8_t block[512];
	unsigned files = 0, directories = 0, links = 0;

	if (fd < 0) {
		printf("apps: no archive at %s (%s): no application of the user's\n", archive, strerror(errno));
		return false;
	}
	mkdir(into, 0755);
	for (off_t at = 0; pread(fd, block, sizeof(block), at) == (ssize_t)sizeof(block); at += (off_t)sizeof(block)) {
		char name[320], full[320];
		uint64_t size = 0;
		off_t data_at;
		unsigned char type;
		size_t n, p;
		NSString *path;
		mode_t mode;

		if (block[0] == 0) {
			continue;                  /* (the end's blocks of zeros) */
		}
		if (memcmp(block + 257, "ustar", 5) != 0) {
			printf("apps: %s: not an archive, ustar\n", archive);
			break;
		}
		for (unsigned i = 0; i < 11 && block[124 + i] >= '0' && block[124 + i] <= '7'; i++) {   /* the length's field */
			size = size * 8 + (unsigned)(block[124 + i] - '0');
		}
		type = block[156];
		if (type == '5' || type == '2') {
			size = 0;                   /* (a directory's and a link's: their names are in the header) */
		}
		data_at = at + (off_t)sizeof(block);
		at += (off_t)((size + 511) / 512 * 512);        /* the entry after this one, whatever becomes of this one */
		n = strnlen((const char *)block, 100);
		p = type == '2' ? 0 : strnlen((const char *)block + 345, 155);
		if (p != 0) {                  /* the name, "prefix/name" as ustar has a long one */
			snprintf(full, sizeof(full), "%.*s/%.*s", (int)p, (const char *)block + 345, (int)n, (const char *)block);
		} else {
			snprintf(full, sizeof(full), "%.*s", (int)n, (const char *)block);
		}
		if (strncmp(full, "apps/", 5) != 0) {
			continue;                  /* the tablet's own files for /fw: not an application's */
		}
		strlcpy(name, full + 5, sizeof(name));         /* the user's applications ride under apps/ */
		if (name[0] == 0) {
			continue;                  /* (the entry of apps/ itself) */
		}
		path = [@(into) stringByAppendingPathComponent:@(name)];
		mode = (mode_t)(strtol((const char *)block + 100, NULL, 8) & 07777) ?: 0755;
		if (type == '5' || (size == 0 && name[strlen(name) - 1] == '/')) {     /* (GNU's tar ends a directory's name so) */
			make_directories(path);
			directories++;
		} else if (type == '2') {
			char target[108];

			snprintf(target, sizeof(target), "%.*s", (int)strnlen((const char *)block + 157, 100), (const char *)block + 157);
			make_directories(path.stringByDeletingLastPathComponent);
			unlink(path.fileSystemRepresentation);
			links += symlink(target, path.fileSystemRepresentation) == 0;
		} else if (type == '0' || type == 0) {
			int out;

			make_directories(path.stringByDeletingLastPathComponent);
			out = open(path.fileSystemRepresentation, O_WRONLY | O_CREAT | O_TRUNC, mode);
			if (out < 0) {
				printf("apps: %s: not made (%s)\n", path.UTF8String, strerror(errno));
				continue;
			}
			for (uint64_t done = 0; done < size;) {
				uint8_t data[65536];
				size_t want = size - done < sizeof(data) ? (size_t)(size - done) : sizeof(data);
				ssize_t got = pread(fd, data, want, data_at + (off_t)done);

				if (got <= 0 || write(out, data, (size_t)got) != got) {
					printf("apps: %s: not written whole (%s)\n", path.UTF8String, got < 0 ? strerror(errno) : "the archive ends");
					break;
				}
				done += (uint64_t)got;
			}
			close(out);
			chmod(path.fileSystemRepresentation, mode);
			files++;
		} else {
			continue;                  /* (what the launcher does not write: a device, a socket, a header of another format) */
		}
	}
	close(fd);
	printf("apps: %s taken out under %s: %u files, %u directories, %u links\n", archive, into, files, directories, links);
	return true;
}

/* The identifier a bundle's Info.plist names; nil where there is none */
static NSString *
identifier_of(NSString *bundle)
{
	NSDictionary *info = [NSDictionary dictionaryWithContentsOfURL:[NSURL fileURLWithPath:[bundle stringByAppendingPathComponent:@"Info.plist"]]];
	NSString *identifier = info[@"CFBundleIdentifier"];

	if (identifier == nil) {
		printf("apps: no Info.plist with an identifier in %s\n", bundle.UTF8String);
	}
	return identifier;
}

/* MobileContainerManager's container of IDENTIFIER's (the application's, or its data one): its URL, or nil where the framework
 * is not loaded, the class is not there or no container is made (CREATE) or found */
static NSURL *
container_of(const char *which, NSString *identifier, bool create)
{
	static void *manager;
	static Class classes[2];

	if (manager == NULL) {
		manager = dlopen("/System/Library/PrivateFrameworks/MobileContainerManager.framework/MobileContainerManager", RTLD_LAZY | RTLD_LOCAL);
		classes[0] = objc_getClass("MCMAppContainer");
		classes[1] = objc_getClass("MCMAppDataContainer");
	}
	unsigned kind = strcmp(which, "data") == 0;
	if (manager == NULL || classes[kind] == Nil) {
		printf("apps: MobileContainerManager is not loaded (%s) or its classes are not here\n", dlerror() ? dlerror() : "-");
		return nil;
	}
	NSError *error = nil;
	BOOL existed = NO;
	SEL make = sel_registerName("containerWithIdentifier:createIfNecessary:existed:error:");
	id container = ((id (*)(id, SEL, NSString *, BOOL, BOOL *, NSError **))objc_msgSend)(classes[kind], make, identifier, create ? YES : NO,
	    &existed, &error);

	if (container == nil) {
		if (create) {
			printf("apps: %s: no %s container of its own (%s)\n", identifier.UTF8String, kind ? "data" : "application's",
			    error ? error.description.UTF8String : "nothing said");
		}
		return nil;
	}
	return ((NSURL *(*)(id, SEL))objc_msgSend)(container, sel_registerName("url"));
}

/* An application of the user's given its place in the system, as TrollStore gives one: a container of its own by
 * MobileContainerManager and a data one, the bundle copied into the first.  True where both were made and it was copied */
static bool
install_user_app(NSString *bundle, NSString *identifier)
{
	NSURL *place = container_of("app", identifier, true), *data = container_of("data", identifier, true);

	if (place == nil || data == nil) {
		return false;
	}
	NSString *target = [place.path stringByAppendingPathComponent:bundle.lastPathComponent];
	NSError *error = nil;

	[[NSFileManager defaultManager] removeItemAtPath:target error:nil];
	if (![[NSFileManager defaultManager] copyItemAtPath:bundle toPath:target error:&error]) {
		printf("apps: %s: its bundle not copied into its container (%s)\n", identifier.UTF8String,
		    error ? error.description.UTF8String : "nothing said");
		return false;
	}
	return true;
}

/* An application of the user's taken out of the system: its bundle out of its container, the data of its data container gone */
static void
take_out_of_system(id proxy)
{
	NSString *(^get)(SEL) = ^ NSString *(SEL name) {
		return ((NSString *(*)(id, SEL))objc_msgSend)(proxy, name);
	};
	NSString *identifier = get(sel_registerName("bundleIdentifier"));
	NSURL *url = ((NSURL *(*)(id, SEL))objc_msgSend)(proxy, sel_registerName("bundleURL"));
	NSFileManager *files = [NSFileManager defaultManager];

	[files removeItemAtPath:url.path error:nil];
	{
		NSURL *data = container_of("data", identifier, false);

		if (data != nil) {
			for (NSString *one in [files contentsOfDirectoryAtPath:data.path error:nil]) {
				[files removeItemAtPath:[data.path stringByAppendingPathComponent:one] error:nil];
			}
		}
	}
	printf("apps: %s: taken out of the system: this program took it in, and the archive of this boot does not carry it\n",
	    identifier.UTF8String);
}

static NSString *identifier_of_proxy(id proxy);

/* Every application LaunchServices knows: each given to GIVEN (nil at the end of them), and the line -- its identifier, its name,
 * its type, where it is -- printed where TEXT (if any) is held */
static void
applications(const char *text, void (^given)(id proxy))
{
	__block unsigned count = 0, shown = 0;
	void (^say_one)(id) = ^(id proxy) {
		NSString *(^get)(id, const char *) = ^ NSString *(id object, const char *name) {
			return ((NSString *(*)(id, SEL))objc_msgSend)(object, sel_registerName(name));
		};
		NSURL *url = ((NSURL *(*)(id, SEL))objc_msgSend)(proxy, sel_registerName("bundleURL"));
		NSString *path = ((NSString *(*)(id, SEL))objc_msgSend)(url, sel_registerName("path"));
		NSString *identifier = get(proxy, "bundleIdentifier");

		count++;
		if (given) {
			given(proxy);               /* (asked for them all: `apps list' says the lines) */
		}
		if (given != NULL || shown >= 400) {
			return;
		}
		NSString *line = [NSString stringWithFormat:@"%@\t%@\t%@\t%@", identifier, get(proxy, "localizedName"), get(proxy, "applicationType"), path];

		if (text == NULL || [line rangeOfString:@(text) options:NSCaseInsensitiveSearch].location != NSNotFound) {
			shown++;
			printf("apps: %s\n", line.UTF8String);
		}
	};

	for (unsigned type = 0; type < 2; type++) {     /* 0 the user's, 1 the system's (3 says nothing here) */
		((void (*)(id, SEL, unsigned, void (^)(id)))objc_msgSend)(workspace(), sel_registerName("enumerateApplicationsOfType:block:"),
		    type, say_one);
	}
	if (given) {
		given(nil);                    /* (the end of them) */
	} else {
		printf("apps: %u applications, %u said\n", count, shown);
	}
}

/* The identifier an application's proxy names; nil at the end of them */
static NSString *
identifier_of_proxy(id proxy)
{
	return proxy ? ((NSString *(*)(id, SEL))objc_msgSend)(proxy, sel_registerName("bundleIdentifier")) : nil;
}

/* LaunchServices' databases built anew (what uicache -u asks for): every bundle where the system keeps applications is looked at */
static bool
rebuild(void)
{
	bool ok = false;

	@try {
		ok = ((bool (*)(id, SEL, BOOL, BOOL, BOOL))objc_msgSend)(workspace(), sel_registerName(
		    "_LSPrivateRebuildApplicationDatabasesForSystemApps:internal:user:"), YES, YES, YES);
	} @catch (NSException *e) {
		printf("apps: the rebuilding threw %s: %s\n", e.name.UTF8String, e.reason.UTF8String);
	}
	return ok;
}

/* The identifiers this program took in at the boots before (ours_before), or what it carries now written down for the next */
static NSSet *
ours_before(void)
{
	NSString *text = [NSString stringWithContentsOfFile:@(OURS) encoding:NSUTF8StringEncoding error:nil];
	NSMutableSet *identifiers = [NSMutableSet set];

	for (NSString *one in [text componentsSeparatedByString:@"\n"]) {
		if (one.length != 0) {
			[identifiers addObject:one];
		}
	}
	return identifiers;
}

static void
ours_write(NSSet *identifiers)
{
	NSString *text = [[identifiers.allObjects componentsJoinedByString:@"\n"] stringByAppendingString:@"\n"];
	NSFileManager *files = [NSFileManager defaultManager];
	NSError *error = nil;
	bool directory = false;

	make_directories([@(OURS) stringByDeletingLastPathComponent]);
	/* (the boots before this one made the list's own name a directory: nothing was written, and nothing taken out at the boot
	 * after -- 913 to 917; gone, where it still is one) */
	if ([files fileExistsAtPath:@(OURS) isDirectory:&directory] && directory) {
		[files removeItemAtPath:@(OURS) error:nil];
	}
	if (![text writeToFile:@(OURS) atomically:YES encoding:NSUTF8StringEncoding error:&error]) {
		printf("apps: the list of %lu identifiers NOT written: %s\n", (unsigned long)identifiers.count, error.description.UTF8String);
	}
}

static void
restore(const char *archive)
{
	NSMutableSet *carried = [NSMutableSet set];         /* what this boot's archive carries: taken in, and nobody's to take out */
	NSSet *before = ours_before();

	bool read = take_out(archive, STAGED);
	NSArray *bundles = [[NSFileManager defaultManager] contentsOfDirectoryAtPath:@(STAGED) error:nil];
	wait_for_launchservices();
	for (NSString *one in bundles) {
		if (![one hasSuffix:@".app"]) {
			continue;
		}
		NSString *bundle = [@(STAGED) stringByAppendingPathComponent:one];
		NSString *identifier = identifier_of(bundle);

		if (identifier != nil && install_user_app(bundle, identifier)) {
			[carried addObject:identifier];
		}
	}
	/* LaunchServices' databases built anew: it finds each bundle in its container, and misses each one taken out.  Right after
	 * SpringBoard it may be busy: again, 5 s apart, until each is known, two minutes at most */
	NSMutableSet *waiting = [carried mutableCopy];

	for (unsigned round = 0; waiting.count != 0 && round < 24; round++) {
		rebuild();
		applications(NULL, ^(id proxy) {
			NSString *identifier = identifier_of_proxy(proxy);

			if (identifier != nil && [waiting containsObject:identifier]) {
				printf("apps: %s: taken into the system as an application of the user's\n", identifier.UTF8String);
				[waiting removeObject:identifier];
			}
		});
		if (waiting.count != 0) {
			sleep(5);
		}
	}
	/* One this program took in at a boot before, that this boot's archive does not carry: out of the system (where the archive
	 * was read at all).  What was taken in another way is not on the list, and is not looked at.  Asked of LaunchServices only
	 * now: at the boot's start it has not read its database, and knows nothing (914: nothing was taken out, for that) */
	__block unsigned taken_out = 0;

	if (read) {
		applications(NULL, ^(id proxy) {
			NSURL *url = proxy ? ((NSURL *(*)(id, SEL))objc_msgSend)(proxy, sel_registerName("bundleURL")) : nil;
			NSString *identifier = identifier_of_proxy(proxy);

			if (url != nil && [url.path hasPrefix:@"/private/var/containers/Bundle/Application/"] &&
			    [before containsObject:identifier] && ![carried containsObject:identifier]) {
				take_out_of_system(proxy);
				taken_out++;
			}
		});
		ours_write(carried);
		if (taken_out != 0) {
			rebuild();                 /* LaunchServices looks again, and misses each one taken out */
		}
	}
	((void (*)(id, SEL, id))objc_msgSend)(workspace(), sel_registerName("invalidateIconCache:"), nil);
	notify_post("com.apple.LaunchServices.ApplicationsChanged");
	notify_post("com.apple.LaunchServices.applicationRegistered");
	for (NSString *identifier in waiting) {
		printf("apps: %s: in its container, but LaunchServices does not know it after two minutes\n", identifier.UTF8String);
	}
	printf("apps: %lu application%s of the user's taken in, %lu not known to LaunchServices, %u taken out (%lu on the list of the boots "
	    "before)\n", (unsigned long)carried.count, carried.count == 1 ? "" : "s", (unsigned long)waiting.count, taken_out, (unsigned long)before.count);
	/* the bundles as taken out are of this boot only: they are in their containers now, and the kept volume keeps /private/var
	 * (not twice the bytes of them) */
	for (NSString *one in bundles) {
		[[NSFileManager defaultManager] removeItemAtPath:[@(STAGED) stringByAppendingPathComponent:one] error:nil];
	}
}

int
main(int argc, char **argv)
{
	@autoreleasepool {
		setvbuf(stdout, NULL, _IONBF, 0);
		if (argc == 1 || (argc == 2 && strcmp(argv[1], "restore") == 0)) {
			restore(ARCHIVE);
		} else if (argc == 3 && strcmp(argv[1], "restore") == 0) {
			restore(argv[2]);
		} else if ((argc == 2 || argc == 3) && strcmp(argv[1], "list") == 0) {
			applications(argc == 3 ? argv[2] : NULL, NULL);
		} else if (argc == 3 && strcmp(argv[1], "open") == 0) {
			bool opened = ((bool (*)(id, SEL, NSString *))objc_msgSend)(workspace(), sel_registerName("openApplicationWithBundleID:"),
			    @(argv[2]));

			(void)opened;
			printf("apps: openApplicationWithBundleID: %s -> %d\n", argv[2], opened);
		} else {
			printf("apps: restore [ARCHIVE] | list [TEXT] | open BUNDLE-ID\n");
			return 1;
		}
	}
	return 0;
}
