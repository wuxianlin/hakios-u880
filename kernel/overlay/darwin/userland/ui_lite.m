/*
 * libhakios-lite.dylib: the boot-arg ui_lite=1 in a process of its own -- Reduce Transparency and Reduce Motion set as
 * Settings sets them (the Accessibility preferences and their two notifications), for SpringBoard, which is given this
 * library by /etc/inject.conf. The same as libhakios-sb.dylib's ui_lite() (userland/userland/src/inject_sb.c: the two things
 * CoreAnimation blurs every frame are drawn plain instead), apart, where the SpringBoard library is another's: Darwin 26.6.2's
 * on the Alldocube U880 is the reference port's, which has not the boot-arg (2026-12-08, run 281: without it a page's swipe
 * ran at 20 to 28 frames a second).
 *
 * Built as libhakios-lite.dylib, the way inject_sb.c's is (against the SDK's Foundation).
 */
#import <Foundation/Foundation.h>
#include <notify.h>
#include <sys/sysctl.h>

/* (a constructor without a priority: it runs after Foundation's own making, which these calls need) */
__attribute__((constructor)) static void
hk_ui_lite(void)
{
	char arguments[1024] = "";
	size_t size = sizeof(arguments) - 1;
	const char *argument;
	CFBooleanRef on;

	if (sysctlbyname("kern.bootargs", arguments, &size, NULL, 0) != 0 ||
	    (argument = strstr(arguments, "ui_lite=")) == NULL || (argument != arguments && argument[-1] != ' ')) {
		return;
	}
	on = argument[8] == '0' ? kCFBooleanFalse : kCFBooleanTrue;
	CFPreferencesSetValue(CFSTR("EnhancedBackgroundContrastEnabled"), on, CFSTR("com.apple.Accessibility"),
	    kCFPreferencesCurrentUser, kCFPreferencesAnyHost);
	CFPreferencesSetValue(CFSTR("ReduceMotionEnabled"), on, CFSTR("com.apple.Accessibility"),
	    kCFPreferencesCurrentUser, kCFPreferencesAnyHost);
	CFPreferencesSynchronize(CFSTR("com.apple.Accessibility"), kCFPreferencesCurrentUser, kCFPreferencesAnyHost);
	notify_post("com.apple.accessibility.cache.enhance.background.contrast");
	notify_post("com.apple.accessibility.cache.reduce.motion");
	NSLog(@"hakios: ui_lite=%c: Reduce Transparency and Reduce Motion %@", argument[8],
	    on == kCFBooleanTrue ? @"on" : @"off");
}
