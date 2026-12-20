/*
 * openurl [wait SECONDS --] URL [URL ...]: have the system open a URL from a job of etc/rc.jobs -- through
 * LSApplicationWorkspace, as an application's own launch of another application is asked for. Settings' Wi-Fi pane
 * (App-prefs:root=WIFI) is what it is for: the pane asks wifid for a "user-interactive" scan when it appears. wifid's own
 * log (run 202, the Alldocube U880) says why nothing else makes it scan: "AUTO-JOIN: Setup not completed, allow
 * user-interactive scans"; its automatic scans look for known networks only ("autoJoinNotAllowedReason=33,
 * EmptyKnownNetworksList", "scanChannelCount=0"), and a first boot has none -- which every boot is here while nothing
 * of the system outlives a run. The pane could not be reached by touches alone: a first-launch prompt ("Wallet" would
 * like to send notifications) covers Settings some time after the unlock and takes none of the touches.
 *
 * One line for what became of each URL; the exit status 0 when one was opened.
 */
#import <Foundation/Foundation.h>
#import <objc/message.h>
#import <objc/runtime.h>
#import <unistd.h>

int
main(int argc, char **argv)
{
	@autoreleasepool {
		int arg = 1, opened = 0;

		setvbuf(stdout, NULL, _IOLBF, 0);
		/* wait SECONDS first, in steps of 100 ms: a job of etc/rc.jobs has no shell around it (as vk_test, blue_test) */
		if (argc > 3 && strcmp(argv[1], "wait") == 0) {
			int tenths = 10 * atoi(argv[2]);

			printf("openurl: %s s waited first, in steps of 100 ms\n", argv[2]);
			for (int t = 0; t < tenths; t++) {
				usleep(100000);
			}
			arg = 3;
		}
		if (arg >= argc) {
			fprintf(stderr, "openurl: no URL\n");
			return 2;
		}
		Class workspace_class = NSClassFromString(@"LSApplicationWorkspace");

		if (workspace_class == nil) {
			printf("openurl: no LSApplicationWorkspace in this process\n");
			return 3;
		}
		id workspace = ((id (*)(id, SEL))objc_msgSend)(workspace_class, sel_registerName("defaultWorkspace"));
		SEL with_options = sel_registerName("openURL:options:error:"), plain = sel_registerName("openURL:");

		if (workspace == nil || (![workspace respondsToSelector:with_options] && ![workspace respondsToSelector:plain])) {
			printf("openurl: the workspace answers neither openURL:options:error: nor openURL:\n");
			return 3;
		}
		/*
		 * The answer may never come (run 203: Settings was launched and the call did not return in eight minutes): a thread
		 * of its own ends the process eight seconds in, with what is known then said.
		 */
		dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
			sleep(8);
			printf("openurl: no answer in 8 s: ending (run 203: Settings was launched all the same)\n");
			_exit(3);
		});
		for (; arg < argc && !opened; arg++) {
			NSURL *url = [NSURL URLWithString:@(argv[arg])];
			BOOL ok;

			if (url == nil) {
				printf("openurl: not a URL: %s\n", argv[arg]);
				continue;
			}
			if ([workspace respondsToSelector:with_options]) {
				NSError *error = nil;

				ok = ((BOOL (*)(id, SEL, id, id, NSError **))objc_msgSend)(workspace, with_options, url, nil, &error);
				if (!ok) {
					printf("openurl: %s not opened: %s\n", argv[arg], error.description.UTF8String ?: "(no reason given)");
				}
			} else {
				ok = ((BOOL (*)(id, SEL, id))objc_msgSend)(workspace, plain, url);
				if (!ok) {
					printf("openurl: %s not opened\n", argv[arg]);
				}
			}
			opened |= ok;
		}
		printf("openurl: %s\n", opened ? "one of the URLs opened" : "none of the URLs opened");
		return opened ? 0 : 1;
	}
}
