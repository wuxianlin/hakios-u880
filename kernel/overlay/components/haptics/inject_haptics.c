/*
 * libhakios-haptics.dylib: UIKit's feedback on the kernel's motor, where iPadOS would play none.
 *
 * WHY (2026-12-23, the Alldocube U880). The tablet has a vibration motor (a PMIC's vibrator-LDO: drivers/board/haptic_ldo.c;
 * boot-arg haptic=3 makes /dev/hakios-haptic, which every process may write), and the loader tells Darwin it is the iPad mini
 * of A17 Pro (iPad16,1). No iPad has a motor, so iPadOS plays no haptic of its own here: what makes it play them is the device
 * tree's /product/haptics, and with that node in an iPad's tree Apple's VirtualAudio plug-in -- whose tables by product number
 * know no iPad with an actuator -- gives up its routes, and the speaker is silent (tools/chain/NOTES-HAPTICS.md: runs 450 to 455
 * and 606 to 807, no answering of its four questions giving both the speaker and a haptics device). So the node is left out,
 * sound is as it was, and UIKit's feedback is taken one step above its engines.
 *
 * WHAT. Every generator of UIKit's feedback -- impact, notification, selection, and the keyboard's, the sliders' and the
 * switches' own -- comes to one method, -[UIFeedbackGenerator
 * _playFeedback:withMinimumIntervalPassed:since:prefersRegularPace:atLocation:], which hands the feedback to the generator's
 * engines (CoreHaptics', the system sounds', backboardd's). It is replaced: a pattern of times on and off is chosen for the
 * feedback, and a thread of ours writes it to the motor's device. The engines are not asked: they would ask CoreHaptics for
 * haptics the device has not. AudioToolbox's function that plays a system sound with a vibration is interposed: the sound is
 * played as it was, and the vibration's pattern is the motor's.
 *
 * WHAT IS ASKED. On this iPad the feedback object says nothing of haptics (run 874: no name, no category of haptics, no
 * duration -- the iPad's tables have none), and of an impact, a selection and a notification of the public API there is no
 * feedback object at all: a notification and a selection come to _playFeedback: with nil, an impact stops before it (runs 879
 * and 881). So what is played is chosen by what
 * was asked of the generator, kept on it where it is asked: -[UINotificationFeedbackGenerator _playEventType:atLocation:] (the
 * public notificationOccurred:'s last step: its type is 0 success, 1 warning, 2 error, and UIKit's own 1000 to 1003 are the
 * lock's and the unlock's), -[_UIKeyboardFeedbackGenerator _playFeedbackForActionType:withCustomization:], -[UIImpactFeedbackGenerator
 * impactOccurred] with its five siblings of the impact generator (three public, two private: whichever is asked), the style being
 * the generator's _style (light, medium, heavy, soft, rigid), and -[UISelectionFeedbackGenerator selectionChanged] with its two. What
 * is kept is for the feedback UIKit
 * goes on to play; where it plays none, the ask's pattern is played from the hook. Where the feedback object does say
 * something -- a name or a category as "3DTouch", a duration -- that is taken, as on a device with haptics.
 *
 * /dev/hakios-haptic as the kernel has it (haptic_ldo.c): a write with a sample above silence is a waveform heard for 30 ms;
 * one heard after a pause starts the motor, and it stops 30 ms after the last heard once the shortest play has passed (the
 * stock's 50 ms: boot-arg haptic_tap_ms), at 1000 ms at the most whatever is written. So a time on is loud writes every 10 ms
 * until it is nearly over, and then silence.
 *
 * Each kind of feedback is said once as it comes, with the pattern it was given.
 */
#include <AudioToolbox/AudioToolbox.h>
#include <CoreFoundation/CoreFoundation.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <unistd.h>

#define DEVICE                  "/dev/hakios-haptic"
#define HEARD_MS                30      /* how long the kernel counts a loud write as a waveform */
#define SHORTEST_ON_MS          50      /* what the kernel plays at the shortest: asked for no less */
#define ONCE_MORE_MS            40      /* a second asking so soon after the last is the same feedback twice */

typedef struct {
	double x, y;
} point;

/* ---- saying ----------------------------------------------------------------------------------------------------------- */

static void
say(const char *format, ...)
{
	va_list list;
	char line[440];
	int at, fd;

	va_start(list, format);
	at = vsnprintf(line, sizeof(line) - 1, format, list);
	va_end(list);
	at = at < 0 ? 0 : at < (int)sizeof(line) - 2 ? at : (int)sizeof(line) - 2;
	line[at++] = '\n';
	line[at] = 0;
	fd = open("/dev/console", O_WRONLY | O_NOCTTY);
	if (fd >= 0) {
		(void)write(fd, line, (size_t)at);
		close(fd);
	}
}

static double
now_ms(void)
{
	struct timeval tv;

	gettimeofday(&tv, NULL);
	return (double)tv.tv_sec * 1000.0 + (double)tv.tv_usec / 1000.0;
}

/* ---- the motor -------------------------------------------------------------------------------------------------------- */

struct part {
	uint16_t on_ms, off_ms;           /* off_ms: 0 of the last, which simply ends */
};

struct pattern {
	uint8_t count;
	bool continuous;                  /* on until _stopFeedback: ends it */
	struct part parts[6];
};

#define QUEUE                  2       /* the one being played, and one after it: a tick that comes late is not played */

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake = PTHREAD_COND_INITIALIZER;
static struct pattern queue[QUEUE];
static unsigned queued;
static bool playing_continuous, stop_asked;
static double last_asked;            /* when the last pattern was given */

static void
write_samples(int fd, bool loud)
{
	static const int16_t sound[16] = { 0x4000, 0x4000, 0x4000, 0x4000, 0x4000, 0x4000, 0x4000, 0x4000,
	                               0x4000, 0x4000, 0x4000, 0x4000, 0x4000, 0x4000, 0x4000, 0x4000 };
	static const int16_t silence[16];

	(void)write(fd, loud ? sound : silence, sizeof(sound));
}

/* The motor on for about MS (the kernel's shortest aside), then silence */
static void
on_for(int fd, unsigned ms)
{
	double began = now_ms();

	write_samples(fd, true);
	while (!stop_asked && now_ms() - began + HEARD_MS + 5 < ms) {
		usleep(10000);
		write_samples(fd, true);
	}
	write_samples(fd, false);
}

static void *
player(void *unused)
{
	int fd = open(DEVICE, O_WRONLY);

	(void)unused;
	if (fd < 0) {
		say("hakios: haptics: no " DEVICE " (boot-arg haptic=3): nothing is played");
	}
	pthread_mutex_lock(&lock);
	for (;;) {
		struct pattern pattern;

		while (queued == 0) {
			pthread_cond_wait(&wake, &lock);
		}
		pattern = queue[0];
		queued--;
		memmove(queue, queue + 1, queued * sizeof(queue[0]));
		stop_asked = false;
		playing_continuous = pattern.continuous;
		pthread_mutex_unlock(&lock);
		if (fd >= 0) {
			for (unsigned i = 0; i < pattern.count && !stop_asked; i++) {
				on_for(fd, pattern.parts[i].on_ms);
				if (pattern.parts[i].off_ms != 0 && !stop_asked) {
					usleep(pattern.parts[i].off_ms * 1000);
				}
			}
			write_samples(fd, false);
		}
		pthread_mutex_lock(&lock);
		playing_continuous = false;
	}
	return NULL;
}

/* The pattern's turn when the one before it is played; one asked for just after the last is the same feedback twice */
static void
play(struct pattern pattern)
{
	static pthread_t thread;
	static bool begun;

	if (!begun) {
		pthread_attr_t attr;

		begun = true;
		pthread_attr_init(&attr);
		pthread_attr_set_qos_class_np(&attr, QOS_CLASS_USER_INTERACTIVE, 0);
		pthread_create(&thread, &attr, player, NULL);
	}
	pthread_mutex_lock(&lock);
	if (now_ms() - last_asked < ONCE_MORE_MS) {
		pthread_mutex_unlock(&lock);
		return;
	}
	last_asked = now_ms();
	if (queued == QUEUE) {                /* (full: the one waiting gives way) */
		queued--;
	}
	queue[queued++] = pattern;
	pthread_cond_signal(&wake);
	pthread_mutex_unlock(&lock);
}

/* The continuous feedback being played ends (the parts of it to come are not played) */
static void
stop(void)
{
	pthread_mutex_lock(&lock);
	if (playing_continuous) {
		stop_asked = true;
	}
	pthread_mutex_unlock(&lock);
}

/* The times of a pattern as a line: "60 on 100 off, 60 on" */
static void
times_of(struct pattern pattern, char *out, size_t room)
{
	int at = 0;

	out[0] = 0;
	for (unsigned i = 0; i < pattern.count; i++) {
		at += snprintf(out + at, room - (size_t)at, "%s%u on", i != 0 ? ", " : "", pattern.parts[i].on_ms);
		if (pattern.parts[i].off_ms != 0 && at < (int)room) {
			at += snprintf(out + at, room - (size_t)at, " %u off", pattern.parts[i].off_ms);
		}
	}
}

/* ---- the feedbacks ---------------------------------------------------------------------------------------------------- */

/* The motor is on at one voltage: a feedback is a length and a rhythm, in milliseconds. The stock's shortest play is 50 ms
 * (the kernel's haptic_tap_ms); a notification is told by its rhythm, an impact by its length. */
static struct pattern
one(unsigned on_ms)
{
	struct pattern pattern = { 1, false, { { 0, 0 } } };

	pattern.parts[0].on_ms = (uint16_t)on_ms;
	return pattern;
}

static struct pattern
rhythm(unsigned on_ms, unsigned off_ms, unsigned count)
{
	struct pattern pattern = { 0 };

	for (unsigned i = 0; i < count && i < 6; i++) {
		pattern.parts[i].on_ms = (uint16_t)on_ms;
		pattern.parts[i].off_ms = i + 1 < count ? (uint16_t)off_ms : 0;
		pattern.count++;
	}
	return pattern;
}

static struct pattern
continuous(void)
{
	struct pattern pattern = rhythm(600, 100, 6);

	pattern.continuous = true;
	return pattern;
}

/* What a generator was asked, kept on it (an associated object) for the feedback it goes on to play -- and played by us where
 * UIKit finds none for it (WHAT IS ASKED, above) */
struct asked {
	long what;              /* 0 nothing asked; NOTIFICATION, KEYBOARD, IMPACT or SELECTION */
	long type;              /* a notification's (0 success, 1 warning, 2 error; 1000 to 1003 UIKit's own: the lock's and the
	                         * unlock's) or the keyboard's action type */
	double intensity;       /* an impact's, 0 to 1; 1 where no number was given */
	bool consumed;          /* UIKit came to _playFeedback: for it */
	double played;          /* when it was played last, UIKit's way or ours */
};

enum { NOTIFICATION = 1, KEYBOARD, IMPACT, SELECTION };

static char asked_key;

static struct asked *
asked_of(id generator)
{
	CFMutableDataRef data = (CFMutableDataRef)objc_getAssociatedObject(generator, &asked_key);
	struct asked * a;
	bool fresh = false;

	if (data == NULL) {
		data = CFDataCreateMutable(NULL, sizeof(struct asked));
		if (data == NULL) {
			return NULL;
		}
		CFDataSetLength(data, sizeof(struct asked));
		objc_setAssociatedObject(generator, &asked_key, (id)data, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
		CFRelease(data);
		fresh = true;
	}
	a = (struct asked *)CFDataGetMutableBytePtr(data);
	if (fresh) {
		memset(a, 0, sizeof(*a));
	}
	return a;
}

/* A generator was asked: kept for the feedback UIKit goes on to play from it */
static void
noted(id generator, long what, long type, double intensity)
{
	struct asked * a = asked_of(generator);

	if (a != NULL) {
		a->what = what;
		a->type = type;
		a->intensity = intensity;
		a->consumed = false;
	}
}

/* The value of an instance variable of the generator's by name, where there is one: -1 where there is not */
static long
variable(id generator, const char *name)
{
	Ivar variable = class_getInstanceVariable(object_getClass(generator), name);

	return variable ? *(const long *)((const char *)generator + ivar_getOffset(variable)) : -1;
}

static id
ask(id object, const char *name)
{
	return object != nil ? ((id (*)(id, SEL))objc_msgSend)(object, sel_registerName(name)) : nil;
}

static bool
responds(id object, const char *name)
{
	return object != nil && ((bool (*)(id, SEL, SEL))objc_msgSend)(object, sel_registerName("respondsToSelector:"),
	    sel_registerName(name));
}

/* A string, a number or an array of them as text; "" where it is none of these (or nothing) */
static const char *
text_of(id object)
{
	static __thread char text[4][160];
	static __thread unsigned next;
	char *out = text[next++ % 4];

	out[0] = 0;
	if (responds(object, "componentsJoinedByString:")) {
		object = ((id (*)(id, SEL, id))objc_msgSend)(object, sel_registerName("componentsJoinedByString:"), (id)CFSTR(" "));
	}
	if (responds(object, "UTF8String")) {
		snprintf(out, sizeof(text[0]), "%s", ((const char *(*)(id, SEL))objc_msgSend)(object, sel_registerName("UTF8String")));
	} else if (responds(object, "stringValue")) {
		id string = ask(object, "stringValue");

		if (responds(string, "UTF8String")) {
			snprintf(out, sizeof(text[0]), "%s", ((const char *(*)(id, SEL))objc_msgSend)(string, sel_registerName("UTF8String")));
		}
	}
	return out;
}

/* An object's answer to a getter it has, as text; "" where it is nothing, has the getter not, or answers nothing of text. (Every
 * message to an object of a class not known is asked for first: an unknown selector is an exception, and an exception in a hook
 * is the process's end -- run 878, SpringBoard: a notification generator's configuration has no hidFeedbackPatternName.) */
static const char *
text_from(id object, const char *name)
{
	return responds(object, name) ? text_of(ask(object, name)) : "";
}

static double
double_of(id object, const char *name)
{
	return responds(object, name) ? ((double (*)(id, SEL))objc_msgSend)(object, sel_registerName(name)) : 0;
}

static long
count_of(id object, const char *name)
{
	return responds(object, name) ? ((long (*)(id, SEL))objc_msgSend)(object, sel_registerName(name)) : 0;
}

/* What a feedback is by what its generator was asked and what UIKit says of it: the pattern, and a description for the log. The
 * ask is spent here (a play of it came: the next play finds no ask waiting) */
static struct pattern
pattern_for(id feedback, id generator, char *description, size_t room)
{
	static const char *const styles[] = { "light", "medium", "heavy", "soft", "rigid" };
	static const uint16_t lengths[] = { SHORTEST_ON_MS, 65, 90, 55, SHORTEST_ON_MS };
	const char *kind = feedback ? class_getName(object_getClass(feedback)) : "(no feedback object)";
	const char *whose = class_getName(object_getClass(generator));
	const char *name = text_from(feedback, "_name"), *category = text_from(feedback, "_category");
	id configuration = ask(generator, "_configuration");       /* (of UIFeedbackGenerator's own: every generator's) */
	const char *named = text_from(configuration, "hidFeedbackPatternName"), *paths = text_from(configuration, "feedbackKeyPaths");
	long ms = (long)(double_of(feedback, "_effectiveDuration") * 1000);
	struct asked * a = asked_of(generator);
	long style = variable(generator, "_style");
	struct pattern pattern = one(65);
	const char *by = "as any other";

	*description = 0;
	if (feedback != nil) {
		snprintf(description, room, "%s of %s: name \"%s\", category \"%s\", pattern \"%s\", key paths \"%s\", event type %ld, %ld ms",
		    kind, whose, name, category, named, paths, count_of(feedback, "_effectiveEventType"), ms);
	} else {
		snprintf(description, room, "no feedback object, for %s", whose);
	}
	if (feedback != nil && strstr(kind, "Continuous") != NULL) {
		by = "continuous, until stopped";
		pattern = continuous();
	} else if (a != NULL && a->what != 0) {
		long asked = a->what;              /* (spent: the next play finds no ask waiting) */

		a->consumed = true;
		a->what = 0;
		switch (asked) {
		case NOTIFICATION:
			snprintf(description + strlen(description), room - strlen(description), "; asked notification type %ld", a->type);
			if (a->type == 0) {
				by = "success";
				pattern = rhythm(60, 100, 2);
			} else if (a->type == 1) {
				by = "warning";
				pattern = rhythm(80, 100, 2);
			} else if (a->type == 2) {
				by = "error";
				pattern = rhythm(90, 90, 3);
			} else {
				by = "a tap, as the lock's";
				pattern = one(70);
			}
			break;
		case KEYBOARD:
			snprintf(description + strlen(description), room - strlen(description), "; asked keyboard action %ld", a->type);
			by = "a key's";
			pattern = one(SHORTEST_ON_MS);
			break;
		case IMPACT:
			if (style >= 0 && style < (long)(sizeof(lengths) / sizeof(lengths[0]))) {
				snprintf(description + strlen(description), room - strlen(description), "; asked an impact, style %s, intensity %g",
				    styles[style], a->intensity);
				by = styles[style];
				pattern = one(lengths[style]);
			} else {
				snprintf(description + strlen(description), room - strlen(description), "; asked an impact of no style said");
			}
			break;
		default:
			snprintf(description + strlen(description), room - strlen(description), "; asked a selection");
			by = "a tick";
			pattern = one(SHORTEST_ON_MS);
			break;
		}
	} else if (strstr(name, "Success") != NULL || strstr(category, "Success") != NULL) {
		by = "success";
		pattern = rhythm(60, 100, 2);
	} else if (strstr(name, "Warning") != NULL || strstr(category, "Warning") != NULL) {
		by = "warning";
		pattern = rhythm(80, 100, 2);
	} else if (strstr(name, "Error") != NULL || strstr(category, "Error") != NULL) {
		by = "error";
		pattern = rhythm(90, 90, 3);
	} else if (style >= 0 && style < (long)(sizeof(lengths) / sizeof(lengths[0]))) {
		snprintf(description + strlen(description), room - strlen(description), "; style %s", styles[style]);
		by = styles[style];
		pattern = one(lengths[style]);
	} else if (strstr(whose, "Selection") != NULL) {
		by = "a tick";
		pattern = one(SHORTEST_ON_MS);
	} else if (ms > 150) {
		by = "as long as it asks";
		pattern = one(ms < 1000 ? (unsigned)ms : 1000);
	}
	snprintf(description + strlen(description), room - strlen(description), " -> %s", by);
	return pattern;
}

/* Each kind once in the log, with its pattern */
static void
said_once(const char *description, struct pattern pattern)
{
	static pthread_mutex_t said_lock = PTHREAD_MUTEX_INITIALIZER;
	static char known[64][320];
	static unsigned count;
	char times[160];
	unsigned i;
	bool fresh = false;

	pthread_mutex_lock(&said_lock);
	for (i = 0; i < count; i++) {
		if (strncmp(known[i], description, sizeof(known[i])) == 0) {
			break;
		}
	}
	if (i == count) {
		fresh = true;
		if (count < 64) {
			snprintf(known[count++], sizeof(known[0]), "%s", description);
		}
	}
	pthread_mutex_unlock(&said_lock);
	if (fresh) {
		times_of(pattern, times, sizeof(times));
		say("hakios: haptics %s[%d]: UIKit's feedback played: %s -> %s", getprogname(), getpid(), description, times);
	}
}

/* ---- UIKit ------------------------------------------------------------------------------------------------------------ */

static void (*play_original)(id, SEL, id, double, double *, BOOL, point);

static void
play_hook(id self, SEL selector, id feedback, double passed, double *since, BOOL pace, point at)
{
	char description[320];
	struct pattern pattern = pattern_for(feedback, self, description, sizeof(description));

	(void)selector;
	(void)passed;
	(void)since;
	(void)pace;
	struct asked * a = asked_of(self);
	double now = now_ms();

	(void)selector;
	(void)passed;
	(void)since;
	(void)pace;
	(void)at;
	if (a != NULL && now - a->played < ONCE_MORE_MS) {
		return;                             /* (ours, from the hook of the ask, a moment ago: not twice) */
	}
	if (a != NULL) {
		a->played = now;
	}
	said_once(description, pattern);
	play(pattern);
}

static void (*stop_original)(id, SEL, id);

static void
stop_hook(id self, SEL selector, id feedback)
{
	stop();
	stop_original(self, selector, feedback);
}

/* After UIKit was given an ask: where it did not come to _playFeedback: for it (no feedback object for it on this iPad),
 * what was asked is played from here */
static void
unanswered(id generator)
{
	struct asked * a = asked_of(generator);
	double now = now_ms();

	if (a != NULL && a->what != 0 && !a->consumed && now - a->played > ONCE_MORE_MS) {
		char description[320];
		struct pattern pattern = pattern_for(nil, generator, description, sizeof(description));

		a->played = now;
		said_once(description, pattern);
		play(pattern);
	}
}

/* -[UINotificationFeedbackGenerator _playEventType:atLocation:]: the type is kept for the feedback it goes on to play (the
 * public notificationOccurred:'s last step: every path comes here) */
static void (*notification_original)(id, SEL, long, point);

static void
notification_hook(id self, SEL selector, long type, point at)
{
	noted(self, NOTIFICATION, type, 1);
	notification_original(self, selector, type, at);
	unanswered(self);
}

/* -[_UIKeyboardFeedbackGenerator _playFeedbackForActionType:withCustomization:]: the keyboard's action type, the same way */
static void (*keyboard_original)(id, SEL, long, id);

static void
keyboard_hook(id self, SEL selector, long type, id customization)
{
	noted(self, KEYBOARD, type, 1);
	keyboard_original(self, selector, type, customization);
	unanswered(self);
}

/* An ask's hook: the ask is kept on the generator, UIKit's own is called, and where UIKit played nothing for it the pattern is
 * played from here.  EACH SELECTOR HAS ITS OWN ORIGINAL: two that share one recurse where UIKit's one calls the other's
 * selector (run 882: selectionChangedAtLocation: and _selectionChangedAtLocation: share one, and selectionChanged ends in both). */
#define HOOK_PLAIN(name, what)																		\
	static void (*name##_original)(id, SEL);															\
	static void name(id self, SEL selector)																\
	{																								\
		noted(self, what, 0, 1);																		\
		name##_original(self, selector);																\
		unanswered(self);																				\
	}
#define HOOK_INTENSITY(name, what)																	\
	static void (*name##_original)(id, SEL, double);													\
	static void name(id self, SEL selector, double intensity)											\
	{																								\
		noted(self, what, 0, intensity);																\
		name##_original(self, selector, intensity);													\
		unanswered(self);																				\
	}
#define HOOK_PLACE(name, what)																		\
	static void (*name##_original)(id, SEL, point);													\
	static void name(id self, SEL selector, point at)													\
	{																								\
		noted(self, what, 0, 1);																		\
		name##_original(self, selector, at);															\
		unanswered(self);																				\
	}
#define HOOK_BOTH(name, what)																		\
	static void (*name##_original)(id, SEL, double, point);											\
	static void name(id self, SEL selector, double intensity, point at)								\
	{																								\
		noted(self, what, 0, intensity);																\
		name##_original(self, selector, intensity, at);												\
		unanswered(self);																				\
	}

/* -[UIImpactFeedbackGenerator impactOccurred] and its five siblings, the public three and the private two (which of them ends
 * in which is Swift's here, of no list read from the cache: all six are taken; of an ask nested in another, one plays) */
HOOK_PLAIN(impact_plain_hook, IMPACT)                 /* impactOccurred */
HOOK_INTENSITY(impact_intensity_hook, IMPACT)         /* impactOccurredWithIntensity: */
HOOK_PLACE(impact_place_hook, IMPACT)                 /* impactOccurredAtLocation: */
HOOK_BOTH(impact_both_hook, IMPACT)                   /* impactOccurredWithIntensity:atLocation: */
HOOK_INTENSITY(impact_private_intensity_hook, IMPACT) /* _impactOccurredWithIntensity: */
HOOK_BOTH(impact_private_both_hook, IMPACT)           /* _impactOccurredWithIntensity:atLocation: */

/* -[UISelectionFeedbackGenerator selectionChanged] and its two siblings: a tick */
HOOK_PLAIN(selection_plain_hook, SELECTION)           /* selectionChanged */
HOOK_PLACE(selection_place_hook, SELECTION)           /* selectionChangedAtLocation: */
HOOK_PLACE(selection_private_place_hook, SELECTION)   /* _selectionChangedAtLocation: */

/* A method replaced where its encoding is this build's. False, and said, where it is there with another encoding, or (REQUIRED)
 * not here at all; false and unsaid where one that may be absent is (a process of no UIKit, a build of no such method) */
static bool
replace(Class cls, const char *which, const char *types, IMP replacement, void **original, bool required)
{
	Method method = cls ? class_getInstanceMethod(cls, sel_registerName(which)) : NULL;
	const char *has = method ? method_getTypeEncoding(method) : NULL;

	if (has == NULL || strcmp(has, types) != 0) {
		if (required || has != NULL) {
			say("hakios: haptics: -[%s %s] is not this build's (%s): left alone", cls ? class_getName(cls) : "?", which,
			    has ? has : "not here");
		}
		return false;
	}
	*original = (void *)method_getImplementation(method);
	method_setImplementation(method, replacement);
	return true;
}

/* ---- AudioToolbox ----------------------------------------------------------------------------------------------------- */

/* AudioToolbox's: of no public header (it was till iOS 9), in the framework still */
extern void AudioServicesPlaySystemSoundWithVibration(SystemSoundID sound, CFDictionaryRef options);

typedef void (*with_vibration_fn)(uint32_t, CFDictionaryRef);

/* "VibePattern" of the options: an array, on (Intensity, Duration in seconds) and off (Duration) by turns */
static struct pattern
vibration_of(CFDictionaryRef options)
{
	struct pattern pattern = { 0 };
	CFArrayRef vibe = options != NULL ? CFDictionaryGetValue(options, CFSTR("VibePattern")) : NULL;
	CFIndex count = vibe != NULL ? CFArrayGetCount(vibe) : 0;

	for (CFIndex i = 0; i < count && pattern.count < 6; i++) {
		CFDictionaryRef part = (CFDictionaryRef)CFArrayGetValueAtIndex(vibe, i);
		CFNumberRef intensity = part ? CFDictionaryGetValue(part, CFSTR("Intensity")) : NULL;
		CFNumberRef duration = part ? CFDictionaryGetValue(part, CFSTR("Duration")) : NULL;
		double seconds = 0, loudness = 1;
		unsigned ms;

		if (duration != NULL) {
			CFNumberGetValue(duration, kCFNumberDoubleType, &seconds);
		}
		if (intensity != NULL) {
			CFNumberGetValue(intensity, kCFNumberDoubleType, &loudness);
		}
		ms = (unsigned)(seconds * 1000);
		if (loudness > 0) {
			pattern.parts[pattern.count].on_ms = (uint16_t)(ms == 0 ? SHORTEST_ON_MS : ms < 1000 ? ms : 1000);
			pattern.count++;
		} else if (pattern.count != 0) {
			pattern.parts[pattern.count - 1].off_ms = (uint16_t)(ms == 0 ? 100 : ms < 1000 ? ms : 1000);
		}
	}
	return pattern.count != 0 ? pattern : rhythm(SHORTEST_ON_MS, 100, 2);
}

static void
play_with_vibration(uint32_t sound, CFDictionaryRef options)
{
	static with_vibration_fn original;
	struct pattern pattern = vibration_of(options);
	char description[80], times[160];

	if (original == NULL) {
		original = (with_vibration_fn)dlsym(RTLD_NEXT, "AudioServicesPlaySystemSoundWithVibration");
	}
	times_of(pattern, times, sizeof(times));
	snprintf(description, sizeof(description), "AudioServicesPlaySystemSoundWithVibration %u", sound);
	said_once(description, pattern);
	play(pattern);
	if (original != NULL) {
		original(sound, options);
	}
}

__attribute__((used)) static struct {
	const void *replacement;
	const void *original;
} interpose[] __attribute__((section("__DATA,__interpose"))) = {
	{ (const void *)play_with_vibration, (const void *)AudioServicesPlaySystemSoundWithVibration },
};

/* ---- the start -------------------------------------------------------------------------------------------------------- */

__attribute__((constructor))
static void
haptics_init(void)
{
	Class generator = objc_getClass("UIFeedbackGenerator");

	if (generator == Nil || !replace(generator, "_playFeedback:withMinimumIntervalPassed:since:prefersRegularPace:atLocation:",
	    "v60@0:8@16d24^d32B40{CGPoint=dd}44", (IMP)play_hook, (void **)&play_original, true)) {
		return;                             /* (a process without UIKit's feedback: nothing to play) */
	}
	replace(generator, "_stopFeedback:", "v24@0:8@16", (IMP)stop_hook, (void **)&stop_original, false);
	replace(objc_getClass("UINotificationFeedbackGenerator"), "_playEventType:atLocation:", "v40@0:8q16{CGPoint=dd}24",
	    (IMP)notification_hook, (void **)&notification_original, false);
	replace(objc_getClass("_UIKeyboardFeedbackGenerator"), "_playFeedbackForActionType:withCustomization:", "v32@0:8q16@?24",
	    (IMP)keyboard_hook, (void **)&keyboard_original, false);
	Class impact = objc_getClass("UIImpactFeedbackGenerator"), selection = objc_getClass("UISelectionFeedbackGenerator");
	unsigned impacts = 0, selections = 0; /* how many of the asks' hooks were taken */

	impacts += replace(impact, "impactOccurred", "v16@0:8", (IMP)impact_plain_hook, (void **)&impact_plain_hook_original, false);
	impacts += replace(impact, "impactOccurredWithIntensity:", "v24@0:8d16", (IMP)impact_intensity_hook,
	    (void **)&impact_intensity_hook_original, false);
	impacts += replace(impact, "impactOccurredAtLocation:", "v32@0:8{CGPoint=dd}16", (IMP)impact_place_hook,
	    (void **)&impact_place_hook_original, false);
	impacts += replace(impact, "impactOccurredWithIntensity:atLocation:", "v40@0:8d16{CGPoint=dd}24", (IMP)impact_both_hook,
	    (void **)&impact_both_hook_original, false);
	impacts += replace(impact, "_impactOccurredWithIntensity:", "v24@0:8d16", (IMP)impact_private_intensity_hook,
	    (void **)&impact_private_intensity_hook_original, false);
	impacts += replace(impact, "_impactOccurredWithIntensity:atLocation:", "v40@0:8d16{CGPoint=dd}24", (IMP)impact_private_both_hook,
	    (void **)&impact_private_both_hook_original, false);
	selections += replace(selection, "selectionChanged", "v16@0:8", (IMP)selection_plain_hook, (void **)&selection_plain_hook_original,
	    false);
	selections += replace(selection, "selectionChangedAtLocation:", "v32@0:8{CGPoint=dd}16", (IMP)selection_place_hook,
	    (void **)&selection_place_hook_original, false);
	selections += replace(selection, "_selectionChangedAtLocation:", "v32@0:8{CGPoint=dd}16", (IMP)selection_private_place_hook,
	    (void **)&selection_private_place_hook_original, false);
	say("hakios: haptics %s[%d]: UIKit's feedback is played on " DEVICE " from here (stopped %s); the asks taken: an impact's "
	    "%u of 6, a selection's %u of 3", getprogname(), getpid(), stop_original ? "as it is stopped" : "not: _stopFeedback: is of "
	    "another type", impacts, selections);
}
