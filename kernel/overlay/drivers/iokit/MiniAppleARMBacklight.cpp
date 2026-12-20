/*
 * MiniAppleARMBacklight: a stand-in for Apple's AppleARMBacklight, the service CoreBrightness sets the
 * built-in display's brightness through (the brightness slider of Control Center and of Settings).
 *
 * Ported from the K90 project's iokit/Kernel/MiniAppleARMBacklight.cpp: the same Darwin (26.6.2, 23G90), another
 * phone on the same SoC, where it is what makes the system's slider reach the panel. There the panel was sent
 * its brightness over DSI by this file; here the panel is drivers/board/backlight.c's (boot-arg backlight=2), so
 * every value Darwin asks for becomes a level of the kernel's own slider (hw.backlight.level, 0 to 1000) and the
 * display on or off (hw.backlight.power), and the kernel's thread moves the panel.
 *
 * (hakios on the Alldocube U880, 2026-12-09: taken over from the reference port unchanged but for these words. Its
 * panel is an LCD's, whose light is a PWM of a PMIC (the driver's backend lpg), and until run 322 nothing asked the
 * kernel for the display off: the power key pressed, the system turned its display off, and the light
 * stayed on -- the slider alone was reached, through libhakios-brightness.dylib. The service is what is asked.)
 *
 * What CoreBrightness of 23G90 does, as K90 read it out of its code (K90's docs/analysis/2026-11-02-brightness-
 * control.md section 3 and 9, docs/progress/2026-11-10-arch-review-execution.md section 4, docs/analysis/
 * 2026-11-16-persistent-nvram.md section 5; the addresses are CoreBrightness's in the shared cache of 23G90):
 *
 *   - it takes the service that matches {IOPropertyMatch: {backlight-control: true}} and conforms to
 *     "AppleARMBacklight" (-[BLControl findBacklight], 0x1e2705848; -[CBDisplayContaineriOS findBacklight],
 *     0x1e2736274); without one it says "Built in display/backlight driver has not been found."
 *   - from the service and, above it, its parents it reads IODisplayParameters (0x1e2742114),
 *     backlight-calibration-parameters (-[CBBacklightNode getBacklightCalibration:], 0x1e2731760) and
 *     backlight-marketing-table (copyMarketingTable, 0x1e2731ad8). Without the calibration backboardd read
 *     address 0 and was started again, over and over (K90's rate11-w3); without the table the display is not
 *     set up at all ("Failed to load marketing table", 0x1e2742d14).
 *   - then it sets the brightness, and every way it has is taken here:
 *       brightness-nits         on the backlight: nits in 16.16 (0x1e26545dc, 0x1e2654718)
 *       DisplayBrightness       on the backlight: a dictionary {Brightness, Nits, NitsPhysical,
 *                               DisplayBrightnessSliderPosition}; Nits and NitsPhysical are whole nits (0x1e273eb08)
 *       IOMFBBrightnessLevel    on the IOMobileFramebuffer: nits in 16.16, about 180 times a second while a fade
 *                               runs (0x1e2654acc): MiniIOMobileFramebuffer.cpp hands it on
 *       brightness              on the backlight: a number in the range IODisplayParameters["brightness"] names,
 *                               0 to 65536 here, the slider's position
 *     DisplayBrightnessNitsNVRAM (0x1e274544c) is iBoot's brightness for the boot logo, not the panel's: Apple's
 *     driver only keeps it for iBoot (setPropertiesGated, 0xfffffe00084b3d6c), and it is not looked at here.
 *   - what it reads back is IODisplayParameters: BrightnessMilliNits.value (BrightnessControl, 0x2294d08bc) and
 *     brightness.value, the slider's position (K90, 11-16).
 *
 * The nits are CoreBrightness's scale, not this panel's: 5 to 400, with 140 in the middle, are what CoreBrightness
 * assumes of a display without a calibration (0x1e2742248), and the marketing table -- the nits at eleven evenly
 * spaced slider positions -- runs through the same three (K90's curve, a guess: 5 + 395 x^1.55). A brightness asked
 * in nits is turned back into the slider's position with that table, and the position is the kernel's level, a
 * thousandth for every 65.536 of it. The panel's own light at each level is the kernel's curve (backlight_core.h).
 *
 * Nothing here says there is a light sensor around the phone, and nothing may: with a sensor CoreBrightness moves
 * the slider by the light (K90: a virtual sensor telling of 0.002 lux took the slider to 15 %, and the panel with
 * it). Whether Darwin has one is said by the HID services, not by this service.
 *
 * Every request is logged with all its keys, in the loader's log: at most one line in kBLLogMS, and the last of a
 * burst always. With boot-arg backlight=1 or without one (the kernel's backlight not in use) nothing is published
 * and CoreBrightness is left as it was.
 */

#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOService.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSCollectionIterator.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSSymbol.h>
#include <kern/clock.h>
#include <kern/thread_call.h>
#include <sys/systm.h>
#include <sys/proc.h>

#include "MiniDrivers.h"

extern "C" void hakios_tl(const char * format, ...) __printflike(1, 2);
/* (as MiniIOMobileFramebuffer.cpp: once user space owns the console the kernel's IOLog reaches no log we can read) */
#define IOLog(...) hakios_tl(__VA_ARGS__)

/*
 * The kernel's backlight (bsd/dev/board/backlight.c): what the sysctls hw.backlight.level and hw.backlight.power
 * do, from the kernel. hakios_backlight_settable: the panel's light is the kernel's to set (backlight=2 and a
 * backend). hakios_backlight_level: the slider, 0 to 1000. hakios_backlight_raw: the panel's own numbers, for its
 * lowest and its highest light, and the one the slider asks for now (0, 0, 0 where the light is not the panel's
 * own). hakios_backlight_set: the slider, and the display on (the panel at the slider's light) or off (dark).
 */
extern "C" {
bool hakios_backlight_settable(void);
uint32_t hakios_backlight_level(void);
void hakios_backlight_raw(uint32_t * raw_min, uint32_t * raw_max, uint32_t * raw_now);
void hakios_backlight_set(uint32_t level, bool on);
}

/*
 * The slider: IODisplayParameters["brightness"] is 0 to 65536, its position, and the kernel's is 0 to 1000
 * (backlight_core.h: BL_LEVEL_MAX). BrightnessMilliNits: what CoreBrightness assumes of a display without a
 * calibration, 5 to 400 nits with 140 in the middle.
 */
#define kBLSliderMax            65536u
#define kBLLevelMax             1000u
#define kBLMilliNitsMin         5000u
#define kBLMilliNitsMid         140000u
#define kBLMilliNitsMax         400000u
#define kBLLogMS                100u
/* a request's line: hakios_tl has 192 for its whole line, of which this file's prefix and "(+n)" take the rest */
#define kBLLine                 150
#define kBLKeys                 120             /* ... and of a refused framebuffer request, which is said shorter */

/*
 * backlight-marketing-table: data of 32-bit 16.16 values, the nits at evenly spaced points from 0 to 1, interpolated
 * between neighbours by CoreBrightness (0x1e2746810). Without it the display is not set up at all.
 */
static const uint32_t kBLMarketingMilliNits[] = {
	5000, 16160, 37660, 66190, 100550, 140000, 184050, 232340, 284570, 340520, 400000,
};
#define kBLPoints               (sizeof(kBLMarketingMilliNits) / sizeof(kBLMarketingMilliNits[0]))
#define kBLSegments             (kBLPoints - 1)

static inline uint64_t
fixed_nits(uint64_t millinits)
{
	return (millinits << 16) / 1000;
}

/* CoreBrightness's own: the nits at the slider's position POS (0 to kBLSliderMax), between the table's neighbours. */
static uint32_t
slider16_to_millinits(uint32_t pos)
{
	uint64_t at = (uint64_t) pos * kBLSegments;
	uint32_t i = (uint32_t) (at >> 16);

	if (pos >= kBLSliderMax) {
		return kBLMarketingMilliNits[kBLSegments];
	}
	return kBLMarketingMilliNits[i] + (uint32_t) (((uint64_t) (kBLMarketingMilliNits[i + 1] - kBLMarketingMilliNits[i]) *
	    (at & 0xffff)) >> 16);
}

/*
 * The other way round, the inverse of CoreBrightness's interpolation: MILLINITS to the slider's position, 0 to
 * kBLSliderMax (K90's millinits_to_slider16).
 */
static uint32_t
millinits_to_slider16(uint32_t millinits)
{
	if (millinits <= kBLMarketingMilliNits[0]) {
		return 0;
	}
	if (millinits >= kBLMarketingMilliNits[kBLSegments]) {
		return kBLSliderMax;
	}
	for (uint32_t i = 0; i < kBLSegments; i++) {
		uint32_t lo = kBLMarketingMilliNits[i], hi = kBLMarketingMilliNits[i + 1];

		if (millinits <= hi && hi > lo) {
			uint64_t span = hi - lo;
			uint64_t num = ((uint64_t) i * span + (millinits - lo)) * kBLSliderMax;
			uint64_t den = (uint64_t) kBLSegments * span;

			return (uint32_t) ((num + den / 2) / den);
		}
	}
	return kBLSliderMax;
}

/* The kernel's level, 0 to kBLLevelMax, of the slider's position. */
static uint32_t
level_of(uint32_t pos)
{
	return (uint32_t) (((uint64_t) pos * kBLLevelMax + kBLSliderMax / 2) / kBLSliderMax);
}

class AppleARMBacklight : public IOService
{
	OSDeclareDefaultStructors(AppleARMBacklight);

public:
	virtual IOReturn setProperties(OSObject * properties) APPLE_KEXT_OVERRIDE;
	void publish(void);
};

OSDefineMetaClassAndStructors(AppleARMBacklight, IOService);

static struct {
	AppleARMBacklight *     service;        /* (kept: the requests use it) */
	IOLock *                lock;           /* around everything below it */
	thread_call_t           later;          /* prints the last request of a burst */
	uint64_t                logged;         /* when the last line was printed */
	uint32_t                unlogged;       /* requests since then, not printed yet */
	uint32_t                slider;         /* the brightness Darwin last asked for: its slider's position, 0 to 65536 */
	uint32_t                millinits;      /* ... and in nits of its scale */
	bool                    off;            /* the display is off: a brightness of 0 was the last thing asked for */
	char                    line[kBLLine];  /* the last request, as it is printed */
} bl;

/* A 32-bit number into a property dictionary (as MiniIOMobileFramebuffer.cpp's). */
static void
setNumber(OSDictionary * dict, const char * key, uint64_t value)
{
	OSNumber * n = OSNumber::withNumber(value, 32);

	if (n != NULL) {
		dict->setObject(key, n);
		n->release();
	}
}

static OSDictionary *
range(uint64_t min, uint64_t max, uint64_t value)
{
	OSDictionary * dict = OSDictionary::withCapacity(3);

	if (dict != NULL) {
		setNumber(dict, "min", min);
		setNumber(dict, "max", max);
		setNumber(dict, "value", value);
	}
	return dict;
}

/*
 * IODisplayParameters, whole and new each time: user space may be reading the one before.
 *   brightness            {0, 65536, the slider's position}: what CoreBrightness reads back as the slider
 *   rawBrightness         {the panel's least, its most, the panel's number for the slider now}: only where the panel
 *                         has numbers of its own (the kernel's backend dcs); K90 publishes its panel's the same way
 *   BrightnessMilliNits   {5000, 400000, the nits of the brightness}: what BrightnessControl reads back
 * With bl.lock held, or before the service is registered.
 */
void
AppleARMBacklight::publish(void)
{
	OSDictionary * parameters = OSDictionary::withCapacity(3);
	OSDictionary * brightness = range(0, kBLSliderMax, bl.slider);
	OSDictionary * nits = range(kBLMilliNitsMin, kBLMilliNitsMax, bl.millinits);
	uint32_t raw_min = 0, raw_max = 0, raw_now = 0;

	hakios_backlight_raw(&raw_min, &raw_max, &raw_now);
	if (parameters != NULL && brightness != NULL && nits != NULL) {
		OSDictionary * raw = raw_max > raw_min ? range(raw_min, raw_max, raw_now) : NULL;

		parameters->setObject("brightness", brightness);
		if (raw != NULL) {
			parameters->setObject("rawBrightness", raw);
		}
		parameters->setObject("BrightnessMilliNits", nits);
		setProperty("IODisplayParameters", parameters);
		OSSafeReleaseNULL(raw);
	}
	OSSafeReleaseNULL(nits);
	OSSafeReleaseNULL(brightness);
	OSSafeReleaseNULL(parameters);
}

/*
 * backlight-calibration-parameters and backlight-marketing-table, once: they do not change.
 *
 * The calibration is numbers in 16.16 (K90: getBacklightCalibration:, 0x1e2731760). Panel and product get the same
 * minimum, middle and maximum, the ones CoreBrightness assumes without a calibration (5, 140 and 400 nits,
 * 0x1e2742248), so that its mapping from the one to the other changes nothing. The three currents are only logged
 * there (0x1e2742388 to 0x1e2742560) and are not known for this panel: 0.
 *
 * use-AAP, use-cabal and use-new-AAP-ramp: one zero word each, as K90's file has them (K90 says nowhere what they
 * are; with them its slider works).
 */
static void
publish_calibration(IOService * service)
{
	OSDictionary * calibration = OSDictionary::withCapacity(9);
	uint32_t table[kBLPoints];
	uint32_t zero = 0;
	OSData * marketing;
	OSData * zero_data = OSData::withBytes(&zero, sizeof(zero));

	for (uint32_t i = 0; i < kBLPoints; i++) {
		table[i] = (uint32_t) fixed_nits(kBLMarketingMilliNits[i]);
	}
	marketing = OSData::withBytes(table, sizeof(table));
	if (calibration != NULL) {
		setNumber(calibration, "lMinPanel", fixed_nits(kBLMilliNitsMin));
		setNumber(calibration, "lMidPanel", fixed_nits(kBLMilliNitsMid));
		setNumber(calibration, "lMaxPanel", fixed_nits(kBLMilliNitsMax));
		setNumber(calibration, "lMinProduct", fixed_nits(kBLMilliNitsMin));
		setNumber(calibration, "lMidProduct", fixed_nits(kBLMilliNitsMid));
		setNumber(calibration, "lMaxProduct", fixed_nits(kBLMilliNitsMax));
		setNumber(calibration, "current-for-max-backlight", 0);
		setNumber(calibration, "current-for-mid-backlight", 0);
		setNumber(calibration, "hardware-max-current-limit", 0);
		service->setProperty("backlight-calibration-parameters", calibration);
	}
	if (marketing != NULL) {
		service->setProperty("backlight-marketing-table", marketing);
	}
	if (zero_data != NULL) {
		service->setProperty("use-AAP", zero_data);
		service->setProperty("use-cabal", zero_data);
		service->setProperty("use-new-AAP-ramp", zero_data);
	}
	OSSafeReleaseNULL(zero_data);
	OSSafeReleaseNULL(marketing);
	OSSafeReleaseNULL(calibration);
}

/* " key=value" for every key of DICT (a number's value, a dictionary's own keys between braces, '?' for anything
 * else) after the USED bytes of LINE, which has SIZE: where it no longer fits it stops. */
static size_t
list_keys(char * line, size_t size, size_t used, OSDictionary * dict)
{
	OSCollectionIterator * each = OSCollectionIterator::withCollection(dict);
	OSSymbol * key;

	while (each != NULL && used < size && (key = OSDynamicCast(OSSymbol, each->getNextObject())) != NULL) {
		OSObject * obj = dict->getObject(key);
		OSNumber * n = OSDynamicCast(OSNumber, obj);
		OSDictionary * sub = OSDynamicCast(OSDictionary, obj);

		if (n != NULL) {
			used += (size_t) snprintf(line + used, size - used, " %s=%llu", key->getCStringNoCopy(),
			    (unsigned long long) n->unsigned64BitValue());
		} else if (sub != NULL) {
			used += (size_t) snprintf(line + used, size - used, " %s={", key->getCStringNoCopy());
			used = list_keys(line, size, used < size ? used : size, sub);
			if (used < size) {
				used += (size_t) snprintf(line + used, size - used, " }");
			}
		} else {
			used += (size_t) snprintf(line + used, size - used, " %s=?", key->getCStringNoCopy());
		}
	}
	OSSafeReleaseNULL(each);
	return used < size ? used : size;
}

/* With bl.lock held. */
static void
bl_print(uint64_t now)
{
	char more[16] = "";

	if (bl.unlogged > 1) {
		snprintf(more, sizeof(more), " (+%u)", bl.unlogged - 1);      /* the requests of the burst that were not printed */
	}
	IOLog("MiniAppleARMBacklight: %s%s\n", bl.line, more);
	bl.logged = now;
	bl.unlogged = 0;
}

/* With bl.lock held: bl.line printed now, or once kBLLogMS have passed since the line before. */
static void
bl_log(void)
{
	uint64_t now = mach_absolute_time(), interval;

	nanoseconds_to_absolutetime(kBLLogMS * NSEC_PER_MSEC, &interval);
	bl.unlogged++;
	if (bl.logged == 0 || now - bl.logged >= interval) {
		bl_print(now);
	} else if (bl.unlogged == 1) {
		thread_call_enter_delayed(bl.later, bl.logged + interval);
	}
}

static void
bl_log_later(thread_call_param_t, thread_call_param_t)
{
	IOLockLock(bl.lock);
	if (bl.unlogged != 0) {
		bl_print(mach_absolute_time());
	}
	IOLockUnlock(bl.lock);
}

/*
 * A request to either service, with bl.lock held.
 *
 * NITS_KEY (nits in 16.16) is taken if it is there, else VALUE_KEY: a number in IODisplayParameters["brightness"]'s
 * range, the slider's position (none for the framebuffer); else the nits of the DisplayBrightness dictionary, whole
 * ones (K90: 0x1e273eb08). Of the dictionary NitsPhysical comes before Nits, as in K90's file. (K90's file takes
 * VALUE_KEY as the panel's own number, 5 to 6750: the range it used to publish for brightness. This publishes 0 to
 * 65536, and answers in that.)
 *
 * A brightness of 0 or below is the display off: the panel is made dark and the brightness remembered, as Apple's
 * (K90: the lock screen's timeout asks for 0 nits). Anything else is a slider position, and so the kernel's level:
 * the display is on. DisplayBrightnessSliderPosition, FadePeriod and the other keys are logged, not followed.
 */
static void
bl_take(OSDictionary * dict, const char * value_key, const char * nits_key)
{
	OSNumber * nits = nits_key != NULL ? OSDynamicCast(OSNumber, dict->getObject(nits_key)) : NULL;
	OSNumber * value = value_key != NULL ? OSDynamicCast(OSNumber, dict->getObject(value_key)) : NULL;
	OSDictionary * display = OSDynamicCast(OSDictionary, dict->getObject("DisplayBrightness"));
	OSNumber * inner = display != NULL ? OSDynamicCast(OSNumber, display->getObject("NitsPhysical")) : NULL;
	char who[24] = "?";
	uint64_t n16 = 0, v = 0, millinits = 0, level = 0;
	size_t used;
	bool have = false, plain = false, slider = false, off = false;

	if (inner == NULL && display != NULL) {
		inner = OSDynamicCast(OSNumber, display->getObject("Nits"));
	}
	if (nits != NULL) {
		n16 = nits->unsigned64BitValue();
		have = true;
	} else if (value != NULL) {
		n16 = value->unsigned64BitValue();
		have = slider = true;
	} else if (inner != NULL) {
		n16 = inner->unsigned64BitValue();
		have = plain = true;
	}

	proc_selfname(who, (uint32_t) sizeof(who));
	used = (size_t) snprintf(bl.line, sizeof(bl.line), "%s[%d] to the %s: ", who, proc_selfpid(),
	    value_key != NULL ? "backlight" : "framebuffer");
	if (!have) {
		used += (size_t) snprintf(bl.line + used, sizeof(bl.line) - used, "nothing taken;");
	} else if (!slider && (int64_t) n16 <= 0) {
		/* the display off: the slider and its nits are kept, for when it is lit again */
		off = true;
		used += (size_t) snprintf(bl.line + used, sizeof(bl.line) - used, "off (%lld nits), keeping %llu.%03llu nits;",
		    (long long) n16, (unsigned long long) (bl.millinits / 1000), (unsigned long long) (bl.millinits % 1000));
	} else {
		if (slider) {
			v = n16 > kBLSliderMax ? kBLSliderMax : n16;
			millinits = slider16_to_millinits((uint32_t) v);
		} else {
			v = plain ? (n16 > kBLMilliNitsMax / 1000 ? kBLMilliNitsMax / 1000 : n16) :
			    (n16 > fixed_nits(kBLMilliNitsMax) ? fixed_nits(kBLMilliNitsMax) : n16);
			millinits = plain ? v * 1000 : v * 1000 >> 16;
			millinits = millinits < kBLMilliNitsMin ? kBLMilliNitsMin : millinits > kBLMilliNitsMax ? kBLMilliNitsMax : millinits;
			v = millinits_to_slider16((uint32_t) millinits);
		}
		level = level_of((uint32_t) v);
		used += (size_t) snprintf(bl.line + used, sizeof(bl.line) - used, "%llu.%03llu nits, slider %llu, level %llu;",
		    (unsigned long long) (millinits / 1000), (unsigned long long) (millinits % 1000), (unsigned long long) v,
		    (unsigned long long) level);
	}
	used = list_keys(bl.line, sizeof(bl.line), used < sizeof(bl.line) ? used : sizeof(bl.line), dict);
	if (used >= sizeof(bl.line)) {
		bl.line[sizeof(bl.line) - 4] = '.';
		bl.line[sizeof(bl.line) - 3] = '.';
		bl.line[sizeof(bl.line) - 2] = '.';
		bl.line[sizeof(bl.line) - 1] = 0;
	}

	if (off) {
		bl.off = true;
		hakios_backlight_set(hakios_backlight_level(), false);
	} else if (have) {
		bl.slider = (uint32_t) v;
		bl.millinits = (uint32_t) millinits;
		bl.off = false;
		hakios_backlight_set((uint32_t) level, true);
		bl.service->publish();
	}
	bl_log();
}

/*
 * What CoreBrightness sets on the backlight itself. Everything in a dictionary is taken (bl_take says what it
 * found); anything else is refused.
 */
IOReturn
AppleARMBacklight::setProperties(OSObject * properties)
{
	OSDictionary * dict = OSDynamicCast(OSDictionary, properties);

	if (dict == NULL || bl.lock == NULL) {
		return kIOReturnBadArgument;
	}
	IOLockLock(bl.lock);
	bl_take(dict, "brightness", "brightness-nits");
	IOLockUnlock(bl.lock);
	return kIOReturnSuccess;
}

/*
 * IOMobileFramebuffer::setProperties (MiniIOMobileFramebuffer.cpp): a request with IOMFBBrightnessLevel is taken;
 * any other is refused, as it is without this, and said the first times. Without the backlight published, refused too.
 */
IOReturn
MiniAppleARMBacklightFramebufferProperties(OSObject * properties)
{
	OSDictionary * dict = OSDynamicCast(OSDictionary, properties);
	static unsigned said;

	if (dict == NULL || bl.service == NULL || OSDynamicCast(OSNumber, dict->getObject("IOMFBBrightnessLevel")) == NULL) {
		if (dict != NULL && said++ < 8) {
			char line[kBLKeys] = "", who[24] = "?";

			list_keys(line, sizeof(line), 0, dict);
			proc_selfname(who, (uint32_t) sizeof(who));
			IOLog("MiniIOMobileFramebuffer: %s[%d] sets properties, refused:%s\n", who, proc_selfpid(), line);
		}
		return kIOReturnUnsupported;
	}
	IOLockLock(bl.lock);
	bl_take(dict, NULL, "IOMFBBrightnessLevel");
	IOLockUnlock(bl.lock);
	return kIOReturnSuccess;
}

/*
 * GenericARMPE::start calls this, once the registry is up, after the framebuffer's. The service is published only
 * where the kernel's backlight is in use: with boot-arg backlight=2 (and a backend that sets the panel).
 */
void
MiniAppleARMBacklightStart(IOService * provider)
{
	AppleARMBacklight * backlight;
	uint32_t level, raw_min = 0, raw_max = 0, raw_now = 0;

	if (!hakios_backlight_settable()) {
		IOLog("MiniAppleARMBacklight: the kernel's backlight is not in use (boot-arg backlight=2 asks for it): no display brightness is published\n");
		return;
	}
	bl.lock = IOLockAlloc();
	bl.later = thread_call_allocate(bl_log_later, NULL);
	backlight = OSTypeAlloc(AppleARMBacklight);
	if (bl.lock == NULL || bl.later == NULL || backlight == NULL || !backlight->init()) {
		OSSafeReleaseNULL(backlight);
		IOLog("MiniAppleARMBacklight: cannot create the service\n");
		return;
	}
	/* where the kernel's slider is now, in Darwin's two scales */
	level = hakios_backlight_level();
	bl.slider = (uint32_t) ((uint64_t) (level > kBLLevelMax ? kBLLevelMax : level) * kBLSliderMax / kBLLevelMax);
	bl.millinits = slider16_to_millinits(bl.slider);
	bl.off = false;
	hakios_backlight_raw(&raw_min, &raw_max, &raw_now);
	backlight->setProperty("backlight-control", kOSBooleanTrue);
	backlight->publish();
	publish_calibration(backlight);
	if (!backlight->attach(provider)) {
		backlight->release();
		IOLog("MiniAppleARMBacklight: cannot attach the service\n");
		return;
	}
	backlight->setName("backlight");
	if (!backlight->start(provider)) {
		backlight->detach(provider);
		backlight->release();
		return;
	}
	bl.service = backlight;         /* (kept: the requests use it) */
	backlight->registerService();
	IOLog("MiniAppleARMBacklight: AppleARMBacklight published (backlight-control, IODisplayParameters): slider %u of %u, the kernel's level %u, %llu.%03llu nits, panel %u to %u\n",
	    bl.slider, kBLSliderMax, level, (unsigned long long) (bl.millinits / 1000), (unsigned long long) (bl.millinits % 1000),
	    raw_min, raw_max);
	IOLog("MiniAppleARMBacklight: calibration 5/140/400 nits and a marketing table of %u points, CoreBrightness's scale for a display without one (not measured); nothing of a light sensor\n",
	    (unsigned) kBLPoints);
}
