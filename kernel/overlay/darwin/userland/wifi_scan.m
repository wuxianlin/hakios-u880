/*
 * wifi_scan.m -- asks wifid (through CoreWiFi's CWFInterface) for a scan and prints what it heard.
 *
 * Built as blue_test, linked against Foundation only:
 * the CoreWiFi .tbd of the 16.5 SDK is a symlink into the build container's /theos and names 16.5's symbols; a symbol
 * that 27.2 no longer has would make dyld abort the process at launch. So CoreWiFi is opened with dlopen and every
 * method is called by selector with objc_msgSend through hand-written @protocols.
 *
 * usage: wifi_scan [wait SECONDS --] [rounds] [interface]     (default 10 rounds, en0; a round is a scan and a second);
 *        prints "wifi_scan: <step>" for every step it reaches.
 *
 * DECLARATIONS INFERRED AND TO BE CHECKED ON THE FIRST RUN (selector names exist in CoreWiFi 27.2 -- read out of its
 * __objc_selrefs -- but the argument and return types are from the iOS 13-16 CoreWiFi headers, not from 27.2's code):
 *   -[CWFInterface initWithInterfaceName:]                 -> CWFInterface*
 *   -[CWFInterface performScanWithParameters:error:]       -> NSArray<CWFScanResult*>*, synchronous
 *   -[CWFScanParameters init], setUseCacheBeforeScan:, setMergeScanResults:, setMaxScanCacheAge:, setScanType:
 *   CWFScanResult: ssid (NSString), ssidData (NSData), bssid (NSString), rssi (int), channel (CWFChannel: channelNumber (int),
 *   channelBand (int)), noise (int)
 * The tool checks respondsToSelector before each call and @try/@catch around each block, and never trusts a result's class.
 */
#import <Foundation/Foundation.h>
#import <dlfcn.h>
#import <objc/message.h>
#import <objc/runtime.h>
#include <stdlib.h>
#include <unistd.h>

#define SAY(...) do { fprintf(stdout, "wifi_scan: " __VA_ARGS__); fputc('\n', stdout); fflush(stdout); } while (0)

@protocol WFObject <NSObject>
@end
@protocol WFInterface <NSObject>
- (id)init;
- (BOOL)respondsToSelector:(SEL)aSelector;
@property (readonly) NSString *interfaceName;
@end
@protocol WFParameters <NSObject>
+ (instancetype)alloc;
- (id)init;
- (void)setUseCacheBeforeScan:(BOOL)v;
- (void)setMergeScanResults:(BOOL)v;
- (void)setMaxScanCacheAge:(double)v;
- (void)setScanType:(NSInteger)t;
@end
@protocol WFResult <NSObject>
- (id)ssid;
- (id)ssidData;
- (id)bssid;
- (int)rssi;
- (id)channel;
- (int)noise;
@end
@protocol WFChannel <NSObject>
- (int)channelNumber;
- (int)channelBand;
@end
/*
 * CoreWiFi's 27.2 constructors, declared so that the compiler sees their family. An init-family selector called through a
 * cast of objc_msgSend is no init to the compiler: it keeps what the call returned and releases the alloc'd receiver as
 * well, which is one release too many when the init answered nil, having freed it (run 214, on the Alldocube U880: SIGSEGV
 * in _objc_release, the object's first word zero). Declared, the family's rule holds and nothing of the kind happens.
 */
@protocol WFXPCClient272 <NSObject>
+ (instancetype)alloc;
- (instancetype)initWithServiceType:(NSString *)type remoteXPCProxyConnection:(id)connection;
- (instancetype)initWithServiceType:(NSString *)type;
@end
@protocol WFInterface272 <NSObject>
+ (instancetype)alloc;
- (instancetype)initWithXPCClient:(id)client requestParameters:(id)parameters;
- (void)activateWithCompletion:(void (^)(id))completion;
@end
@protocol WFInterfaceNamed <NSObject>
+ (instancetype)alloc;
- (instancetype)initWithInterfaceName:(NSString *)name;
- (instancetype)initWithInterfaceName:(NSString *)name hardwareMACAddress:(id)address;
@end

static id   (*wf_msgSend_id)(id, SEL)  = (id (*)(id, SEL))objc_msgSend;
static int  (*wf_msgSend_int)(id, SEL) = (int (*)(id, SEL))objc_msgSend;

static Class wf_class(const char *name)
{
	Class c = NSClassFromString(@(name));
	if (c == NULL) {
		c = (__bridge Class)dlsym(RTLD_DEFAULT, name);   /* exported _OBJC_CLASS_$_CWFInterface, if dlopen opened it */
	}
	SAY("class %s: %s", name, c ? "found" : "MISSING");
	return c;
}

static void print_result(id r)
{
	@try {
		if (![r conformsToProtocol:@protocol(WFResult)] && ![r respondsToSelector:@selector(ssid)]) {
			SAY("  result of unexpected class %s", class_getName(object_getClass(r)));
			return;
		}
		NSString *ssid = [r respondsToSelector:@selector(ssid)] ? wf_msgSend_id(r, @selector(ssid)) : nil;
		if ([ssid isKindOfClass:[NSData class]]) {
			ssid = [[NSString alloc] initWithData:(NSData *)ssid encoding:NSUTF8StringEncoding];
		}
		NSString *bssid = [r respondsToSelector:@selector(bssid)] ? wf_msgSend_id(r, @selector(bssid)) : nil;
		int rssi = [r respondsToSelector:@selector(rssi)] ? wf_msgSend_int(r, @selector(rssi)) : 0;
		int chan = 0, band = -1;
		id ch = [r respondsToSelector:@selector(channel)] ? wf_msgSend_id(r, @selector(channel)) : nil;
		if (ch && [ch respondsToSelector:@selector(channelNumber)]) {
			chan = wf_msgSend_int(ch, @selector(channelNumber));
			if ([ch respondsToSelector:@selector(channelBand)]) {
				band = wf_msgSend_int(ch, @selector(channelBand));
			}
		}
		if (![ssid isKindOfClass:[NSString class]]) {
			ssid = @"";
		}
		if (![bssid isKindOfClass:[NSString class]]) {
			bssid = @"";
		}
		SAY("network ssid=\"%s\" bssid=%s rssi=%d channel=%d band=%d class=%s", ssid.UTF8String, bssid.UTF8String, rssi, chan, band,
		    class_getName(object_getClass(r)));
	} @catch (NSException *e) {
		SAY("  printing a result threw %s: %s", e.name.UTF8String, e.reason.UTF8String);
	}
}

/* NAME in TEXT, not minding the case (no strcasestr in a command-line tool's headers here) */
static int
has_ci(const char *text, const char *name)
{
	size_t n = strlen(name);

	for (; *text; text++) {
		if (strncasecmp(text, name, n) == 0) {
			return 1;
		}
	}
	return 0;
}

/*
 * What a class answers: its class methods and its instance methods, by name -- when NEEDLE is given only the names
 * holding it (not minding the case). The selectors' types cannot be had this way (they are what the tool guesses at,
 * and says so): run 208 on the Alldocube U880 found CWFInterface not answering initWithInterfaceName:, so the class's
 * own list is what the next step is read from.
 */
static void
dump_class(const char *name, const char *needle)
{
	Class c = NSClassFromString(@(name));
	unsigned n = 0, shown = 0;
	Method *list;

	if (c == NULL) {
		SAY("class %s: not found", name);
		return;
	}
	list = class_copyMethodList(object_getClass(c), &n);
	SAY("class methods of %s (%u):", name, n);
	for (unsigned i = 0; i < n; i++) {
		const char *s = sel_getName(method_getName(list[i]));

		if ((needle == NULL || has_ci(s, needle)) && shown++ < 160) {
			SAY("  +%s", s);
		}
	}
	free(list);
	shown = 0;
	list = class_copyMethodList(c, &n);
	SAY("instance methods of %s (%u):", name, n);
	for (unsigned i = 0; i < n; i++) {
		const char *s = sel_getName(method_getName(list[i]));

		if ((needle == NULL || has_ci(s, needle)) && shown++ < 160) {
			SAY("  -%s", s);
		}
	}
	free(list);
	SAY("superclass of %s: %s", name, class_getName(class_getSuperclass(c)));
}

/* every class of this process whose name begins with CWF and holds Interface, and what it answers about making one */
static void
dump_interfaces(void)
{
	unsigned count = 0;
	Class *all = objc_copyClassList(&count);
	unsigned found = 0;

	for (unsigned i = 0; i < count; i++) {
		const char *name = class_getName(all[i]);

		if (strncmp(name, "CWF", 3) == 0 && strstr(name, "Interface") != NULL) {
			found++;
			if (found <= 12) {
				dump_class(name, "init");
				dump_class(name, "name");
				dump_class(name, "scan");
			}
		}
	}
	free(all);
	SAY("%u classes of CoreWiFi hold \"Interface\" in their name", found);
}

/* every class of CoreWiFi (CWF...), by name; and, for those that look like the maker of an interface, how they make one */
static void
dump_cwf_classes(void)
{
	unsigned count = 0, n = 0;
	Class *all = objc_copyClassList(&count);
	static char line[2048];

	line[0] = 0;
	for (unsigned i = 0; i < count; i++) {
		const char *name = class_getName(all[i]);

		if (strncmp(name, "CWF", 3) == 0 || strncmp(name, "WiFi", 5) == 0) {
			n++;
			if (strlen(line) + strlen(name) + 2 < sizeof(line)) {
				strcat(line, name);
				strcat(line, " ");
			}
			if (strstr(name, "Client") != NULL || strstr(name, "Connection") != NULL || strstr(name, "Manager") != NULL ||
			    strstr(name, "Scanner") != NULL) {
				dump_class(name, "init");
			}
		}
	}
	free(all);
	SAY("%u classes of CoreWiFi by name: %s", n, line);
}

static id g_reply1, g_reply2, g_reply3;
static volatile int g_replied;

/* what 27.2 answers to the ways of scanning that take no interface object: tried in turn, each guarded */
static int
try_manager_scans(NSString *service)
{
	Class m = NSClassFromString(@"CWFRemoteInterfaceManager");
	id manager = nil;
	SEL sel;
	int found = 0;

	if (m == NULL) {
		SAY("no CWFRemoteInterfaceManager");
		return 0;
	}
	for (sel = sel_registerName("initWithServiceType:"); [m instancesRespondToSelector:sel]; sel = NULL) {
		@try {
			manager = [[(Class<WFXPCClient272>)m alloc] initWithServiceType:service];
		} @catch (NSException *e) {
			SAY("-initWithServiceType: threw %s: %s", e.name.UTF8String, e.reason.UTF8String);
		}
		break;
	}
	SAY("CWFRemoteInterfaceManager made by initWithServiceType:: %s", manager ? "yes" : "no");
	if (manager == nil) {
		return 0;
	}
	g_replied = 0;
	sel = sel_registerName("scanAvailableNetworksWithCompletion:");
	if ([manager respondsToSelector:sel]) {
		@try {
			((void (*)(id, SEL, id))objc_msgSend)(manager, sel, ^(id a, id b) {
				g_reply1 = a, g_reply2 = b, g_replied = 1;
			});
		} @catch (NSException *e) {
			SAY("-scanAvailableNetworksWithCompletion: threw %s: %s", e.name.UTF8String, e.reason.UTF8String);
		}
		for (int t = 0; t < 200 && !g_replied; t++) {
			usleep(100000);
		}
		SAY("-scanAvailableNetworksWithCompletion: %s%s", g_replied ? "answered" : "no answer in 20 s", g_replied ? "" : "");
		if (g_replied) {
			NSArray *list = [g_reply1 isKindOfClass:[NSArray class]] ? g_reply1 : nil;

			SAY("  the answer: %s of %lu, and %s", list ? "an array" : (g_reply1 ? "something else" : "nothing"),
			    (unsigned long)list.count, g_reply2 ? class_getName(object_getClass(g_reply2)) : "nothing");
			for (id r in list) {
				print_result(r);
			}
			found |= list.count != 0;
		}
	}
	g_replied = 0;
	sel = sel_registerName("startUIScanWithReply:");
	if ([manager respondsToSelector:sel]) {
		@try {
			((void (*)(id, SEL, id))objc_msgSend)(manager, sel, ^(id a, id b, id c) {
				g_reply1 = a, g_reply2 = b, g_reply3 = c, g_replied = 1;
			});
		} @catch (NSException *e) {
			SAY("-startUIScanWithReply: threw %s: %s", e.name.UTF8String, e.reason.UTF8String);
		}
		for (int t = 0; t < 200 && !g_replied; t++) {
			usleep(100000);
		}
		SAY("-startUIScanWithReply: %s", g_replied ? "answered" : "no answer in 20 s");
		if (g_replied) {
			NSArray *list = [g_reply1 isKindOfClass:[NSArray class]] ? g_reply1 : ([g_reply2 isKindOfClass:[NSArray class]] ? g_reply2 : nil);

			SAY("  the answer: %s, %s, %s", g_reply1 ? class_getName(object_getClass(g_reply1)) : "nothing",
			    g_reply2 ? class_getName(object_getClass(g_reply2)) : "nothing", g_reply3 ? class_getName(object_getClass(g_reply3)) : "nothing");
			for (id r in list) {
				print_result(r);
			}
			found |= list.count != 0;
		}
	}
	return found;
}

/*
 * The way 27.2 makes an interface (read from its classes' methods, run 212): a CWFXPCClient by -initWithServiceType:
 * remoteXPCProxyConnection:, then CWFInterface by -initWithXPCClient:requestParameters: (a CWFRequestParameters),
 * -activateWithCompletion:, and the scan is -performScanWithParameters:error:. Each step guarded; a step that throws or
 * answers nothing is said and the tool stops there.
 */
static id
make_interface_272(NSString *service)
{
	Class xc = NSClassFromString(@"CWFXPCClient"), rp = NSClassFromString(@"CWFRequestParameters");
	id client = nil, params = nil, iface = nil;
	SEL sel;

	if (xc == NULL || rp == NULL) {
		SAY("no CWFXPCClient or CWFRequestParameters in CoreWiFi");
		return nil;
	}
	sel = sel_registerName("initWithServiceType:remoteXPCProxyConnection:");
	if ([xc instancesRespondToSelector:sel]) {
		@try {
			client = [[(Class<WFXPCClient272>)xc alloc] initWithServiceType:service remoteXPCProxyConnection:nil];
		} @catch (NSException *e) {
			SAY("-[CWFXPCClient initWithServiceType:remoteXPCProxyConnection:] threw %s: %s", e.name.UTF8String, e.reason.UTF8String);
		}
		if (client == nil) {
			SAY("-[CWFXPCClient initWithServiceType:remoteXPCProxyConnection:] answered nil (the 2-argument form, nil for the connection)");
		}
	} else if ([xc instancesRespondToSelector:@selector(initWithServiceType:)]) {
		@try {
			client = [[(Class<WFXPCClient272>)xc alloc] initWithServiceType:service];
		} @catch (NSException *e) {
			SAY("-[CWFXPCClient initWithServiceType:] threw %s: %s", e.name.UTF8String, e.reason.UTF8String);
		}
		if (client == nil) {
			SAY("-[CWFXPCClient initWithServiceType:] answered nil");
		}
	}
	SAY("the XPC client: %s", client ? class_getName(object_getClass(client)) : "none");
	if (client == nil) {
		return nil;
	}
	@try {
		params = [[rp alloc] init];
	} @catch (NSException *e) {
		SAY("-[CWFRequestParameters init] threw %s: %s", e.name.UTF8String, e.reason.UTF8String);
	}
	SAY("the request parameters: %s", params ? class_getName(object_getClass(params)) : "none (nil is tried)");
	@try {
		iface = [[(Class<WFInterface272>)NSClassFromString(@"CWFInterface") alloc] initWithXPCClient:client requestParameters:params];
	} @catch (NSException *e) {
		SAY("-[CWFInterface initWithXPCClient:requestParameters:] threw %s: %s", e.name.UTF8String, e.reason.UTF8String);
	}
	if (iface == nil) {
		SAY("-[CWFInterface initWithXPCClient:requestParameters:] answered nil");
	}
	SAY("the interface: %s", iface ? class_getName(object_getClass(iface)) : "none");
	if (iface == nil) {
		return nil;
	}
	g_replied = 0;
	if ([iface respondsToSelector:@selector(activateWithCompletion:)]) {
		@try {
			[(id<WFInterface272>)iface activateWithCompletion:^(id a) {
				g_reply1 = a, g_replied = 1;
			}];
		} @catch (NSException *e) {
			SAY("-activateWithCompletion: threw %s: %s", e.name.UTF8String, e.reason.UTF8String);
		}
		for (int t = 0; t < 100 && !g_replied; t++) {
			usleep(100000);
		}
		SAY("-activateWithCompletion: %s (%s)", g_replied ? "answered" : "no answer in 10 s", g_reply1 ? class_getName(object_getClass(g_reply1)) : "nothing");
	}
	return iface;
}

/* an interface object, the way 27.2 makes one: the class methods that take the interface's name, tried in turn */
static id
find_interface(Class ci, NSString *ifname)
{
	static const char * const one[] = { "interfaceWithName:", "fetchInterfaceWithName:", "interfaceNamed:", "fetchInterfaceNamed:", NULL };
	static const char * const two[] = { "interfaceWithName:error:", "fetchInterfaceWithName:error:", "interfaceNamed:error:", NULL };
	SEL meta;

	for (int i = 0; one[i]; i++) {
		meta = sel_registerName(one[i]);
		if ([ci respondsToSelector:meta]) {
			id got = nil;

			@try {
				got = ((id (*)(id, SEL, id))objc_msgSend)(ci, meta, ifname);
			} @catch (NSException *e) {
				SAY("+%s threw %s: %s", one[i], e.name.UTF8String, e.reason.UTF8String);
			}
			SAY("+%s: %s", one[i], got ? class_getName(object_getClass(got)) : "nothing");
			if (got != nil) {
				return got;
			}
		}
	}
	for (int i = 0; two[i]; i++) {
		meta = sel_registerName(two[i]);
		if ([ci respondsToSelector:meta]) {
			id got = nil;
			NSError *err = nil;

			@try {
				got = ((id (*)(id, SEL, id, NSError **))objc_msgSend)(ci, meta, ifname, &err);
			} @catch (NSException *e) {
				SAY("+%s threw %s: %s", two[i], e.name.UTF8String, e.reason.UTF8String);
			}
			SAY("+%s: %s%s%s", two[i], got ? class_getName(object_getClass(got)) : "nothing", err ? " (" : "",
			    err ? err.description.UTF8String : "");
			if (got != nil) {
				return got;
			}
		}
	}
	/* (the 13-16 way with the hardware address too: nil for it) */
	SEL with_mac = sel_registerName("initWithInterfaceName:hardwareMACAddress:");

	if ([ci instancesRespondToSelector:with_mac]) {
		id got = nil;

		@try {
			got = [[(Class<WFInterfaceNamed>)ci alloc] initWithInterfaceName:ifname hardwareMACAddress:nil];
		} @catch (NSException *e) {
			SAY("-initWithInterfaceName:hardwareMACAddress: threw %s: %s", e.name.UTF8String, e.reason.UTF8String);
		}
		if (got != nil) {
			SAY("-initWithInterfaceName:hardwareMACAddress: (nil): made a %s", class_getName(object_getClass(got)));
			return got;
		}
	}
	return nil;
}

int main(int argc, char **argv)
{
	@autoreleasepool {
		int arg = 1;
		/* wait SECONDS first, in steps of 100 ms: a job of etc/rc.jobs has no shell around it (as vk_test, blue_test) */
		if (argc > 2 && strcmp(argv[1], "wait") == 0) {
			int tenths = 10 * atoi(argv[2]);

			printf("wifi_scan: %s s waited first, in steps of 100 ms\n", argv[2]);
			for (int t = 0; t < tenths; t++) {
				usleep(100000);
			}
			arg = 3;
		}
		int seconds = argc > arg ? atoi(argv[arg]) : 10;
		NSString *ifname = @(argc > arg + 1 ? argv[arg + 1] : "en0");
		SAY("start: %d s on %s, pid %d uid %d", seconds, ifname.UTF8String, getpid(), getuid());

		void *h = dlopen("/System/Library/PrivateFrameworks/CoreWiFi.framework/CoreWiFi", RTLD_LAZY);
		if (h == NULL) {
			SAY("dlopen CoreWiFi FAILED: %s", dlerror());
			return 1;
		}
		SAY("step 1: CoreWiFi opened");

		Class ci = wf_class("CWFInterface");
		Class cp = wf_class("CWFScanParameters");
		if (ci == NULL || cp == NULL) {
			SAY("classes missing, stopping");
			return 1;
		}
		__unsafe_unretained id iface = nil;
		SEL initSel = @selector(initWithInterfaceName:);
		if ([ci instancesRespondToSelector:initSel]) {
			@try {
				iface = [[(Class<WFInterfaceNamed>)ci alloc] initWithInterfaceName:ifname];
			} @catch (NSException *e) {
				SAY("step 2: initWithInterfaceName: threw %s: %s", e.name.UTF8String, e.reason.UTF8String);
			}
		} else {
			SAY("step 2: CWFInterface does not respond to initWithInterfaceName: (the 13-16 way): what 27.2 answers");
			dump_class("CWFXPCClient", NULL);
			dump_class("CWFUIScanManager", NULL);
			dump_class("CWFRequestParameters", NULL);
			dump_class("CWFInterface", "init");
			/* (run 211: CWFInterface is made with -initWithXPCClient:requestParameters:, and CWFRemoteInterfaceManager
			 * -initWithServiceType: scans by -scanAvailableNetworksWithCompletion: or -startUIScanWithReply:) */
			iface = make_interface_272(@"com.apple.private.corewifi-xpc");
			if (iface == nil) {
				if (try_manager_scans(@"com.apple.private.corewifi-xpc")) {
					SAY("done (through CWFRemoteInterfaceManager)");
					return 0;
				}
				iface = find_interface(ci, ifname);
			}
		}
		if (iface == nil) {
			SAY("step 2: no CWFInterface for %s, stopping", ifname.UTF8String);
			return 1;
		}
		SAY("step 2: CWFInterface made (%s)", class_getName(object_getClass(iface)));

		for (int round = 1; round <= seconds; round++) {
			@try {
				id params = [[(Class<WFParameters>)cp alloc] init];
				if (params == nil) {
					SAY("round %d: no CWFScanParameters", round);
					break;
				}
				if ([params respondsToSelector:@selector(setUseCacheBeforeScan:)]) {
					((void (*)(id, SEL, BOOL))objc_msgSend)(params, @selector(setUseCacheBeforeScan:), NO);
				}
				if ([params respondsToSelector:@selector(setMergeScanResults:)]) {
					((void (*)(id, SEL, BOOL))objc_msgSend)(params, @selector(setMergeScanResults:), NO);
				}
				if ([params respondsToSelector:@selector(setMaxScanCacheAge:)]) {
					((void (*)(id, SEL, double))objc_msgSend)(params, @selector(setMaxScanCacheAge:), 0.0);
				}
				SAY("step 3 (round %d): parameters made; asking for a scan", round);
				NSError *err = nil;
				id results = nil;
				if ([iface respondsToSelector:@selector(performScanWithParameters:error:)]) {
					results = ((id (*)(id, SEL, id, NSError **))objc_msgSend)(iface, @selector(performScanWithParameters:error:), params, &err);
				} else {
					SAY("step 4: CWFInterface does not respond to performScanWithParameters:error:, stopping");
					break;
				}
				if (err != nil) {
					SAY("step 4: scan returned error %s/%ld: %s", err.domain.UTF8String, (long)err.code,
					    err.localizedDescription.UTF8String);
				}
				NSArray *list = [results isKindOfClass:[NSArray class]] ? results : nil;
				SAY("step 4 (round %d): scan returned %s (%lu networks)", round, list ? "an array" : (results ? "something else" : "nothing"),
				    (unsigned long)list.count);
				for (id r in list) {
					print_result(r);
				}
			} @catch (NSException *e) {
				SAY("round %d threw %s: %s", round, e.name.UTF8String, e.reason.UTF8String);
			}
			sleep(1);
		}
		SAY("done");
	}
	return 0;
}
