/*
 * nmtest [--frame] [--only=N] [--linear] [--vs=N] [--timeout=S] [--hold=S]
 *
 * The Adreno 732 of the Alldocube U880 drawing through NativeMetal (the port's tools/gpu/native-metal), step by step,
 * each step said on stderr as it ends: "nmtest: PASS <step>: ..." or "nmtest: FAIL <step>: <what Metal answered>", and a
 * summary at the end. It stops at the first failure. Through Metal's public API alone -- MTLCreateSystemDefaultDevice()
 * and what it makes -- so that what comes out is what the system's own programs get: the bundle by Metal's discovery,
 * the kernel's GPU service by the port's transport. Built by tools/gpu/native-metal/build.sh, step `nmtest', with the
 * port's own way of a tool of the image (the flags of ios26-ipad/build-nmprobe.sh).
 *
 * Run in a process started after the switch (metal_props on NativeAdrenoMetal NativeAdrenoMetalDevice): every process
 * that asks Metal for a device from then on loads this plug-in. In a job's list the runner passes words only, so the
 * defaults are the run: steps 1 to 5, every GPU wait bounded at 60 s, textures as an app makes them. A GPU wait is
 * the public API's bounded one (the 16.5 SDK's MTLCommandBuffer has no waitUntilDate:: that is the private
 * protocol's): the completion handler wakes a semaphore waited for until the deadline, and the status is judged.
 *
 *   1  the device: Metal's discovery and the plug-in's -initWithAcceleratorPort: (which is where the kernel's GPU
 *      service is opened and asked what the GPU is): its class, name, registry ID, the families it answers, the limits
 *      a shader needs.
 *   2  a buffer: written and read by the processor through its contents (the kernel's client memory of the buffer's
 *      handle: IOConnectMapMemory64), then copied by the GPU into another (a blit encoder: the first submission, through
 *      the transport's SUBMIT to the kernel's MSM_GEM_SUBMIT, and its wait: WAIT_FENCE to MSM_WAIT_FENCE, which the
 *      kernel caps at 5 s), and read back.
 *   3  a texture cleared on the GPU: a render pass with a clear colour and no draw, and the pixel read back
 *      (getBytes:): the render target's layout, the clear, and the copy back to the processor.
 *   4  a compute pipeline from source: newLibraryWithSource: (the first use of the compiler at run time on the tablet:
 *      Apple's Metal front end makes AIR of the source, the bundle's Mesa makes ir3 of the AIR: seconds, or minutes on
 *      the first run), the pipeline state, a dispatch that writes one value a thread, and the values read back.
 *   5  a render pipeline from source: a vertex and a fragment function, a triangle -- a third of the 64x64 texture --
 *      in a constant colour over a clear of another, and the picture read back: how many pixels are each and where the
 *      triangle's are (said first), the corners the clear, and four pixels on the triangle's axis its colour.
 *   6  (--frame) a frame at the panel's size: an IOSurface-backed texture 1488x2266 BGRA8 (IOSurfaceCreate, then
 *      newTextureWithDescriptor:iosurface:plane:: the plug-in's BO_IMPORT, which gives the kernel the
 *      IOSurface by its ID -- HAKIOS_SURFACE -- and keeps its "drawn" mark), a clear of a whole colour, the pixel read
 *      back, and the picture put on the panel the port's own way: the kernel's GPU service copies the processor's
 *      memory to the panel row by row (BoardGPU.cpp kHakiosShow, root only; components/metal/src/metal_drv_test.m's
 *      --picture does the same). That presentation is the kernel's copy and not Metal's: no compositor waits for this
 *      IOSurface, so its "drawn" mark changes nothing by itself; and the system's compositor (HakiosMetal, on this
 *      boot) may paint over the panel again.
 *
 * What a failure looks like. A submission that faults: the kernel recovers the 3D core (boot-arg gpu_recover=1) and
 * gives the lost work up as done; the transport reports the recovery as a fault in GET_STATUS, the plug-in ends the
 * command buffer in error, and that is here as "the command buffer ended in error: <NSError>". A submission that is
 * taken and never comes back, with no recovery reported, ends at nmtest's deadline: "did not end: scheduled after
 * 60 s". A refusal by the kernel (a submission not taken, a buffer not made) is the plug-in's NSError too. In every
 * case the kernel log has the other half: "HakiosGPU: submission N: ..." for the first four submissions of this
 * process, "adreno7: recovering the 3D core ..." for a hang, "HakiosGPU: ..." for a refusal (REPORT.md, section k).
 *
 *   --frame      step 6 too (the panel is root's: the job runs as root)
 *   --only=N     steps 1 and N alone (2..6): the compile of step 4 takes long, and a step is asked of again. The
 *                command queue, which step 2 makes, is made where it is wanted (run 942: --only=6 ran step 1 alone
 *                and said PASS: a step asked for and not run is a FAIL now)
 *   --linear     textures with allowGPUOptimizedContents = NO (linear, as an IOSurface's): the steps 3 and 5 against
 *                another layout of a render target
 *   --vs=1       step 5's vertex function holds the three positions itself, instead of reading them from a buffer
 *   --timeout=S  a GPU wait's bound (60)
 *   --hold=S     how long the picture of --frame stays before nmtest ends (10)
 */
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <IOSurface/IOSurfaceRef.h>	/* the 16.5 SDK has no IOSurface/IOSurface.h: this one holds the functions */
#include <IOKit/IOKitLib.h>
#include <mach/mach_time.h>
#include <objc/runtime.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* The panel, not the display: the port's panel is 1488x2266 (REPORT.md, section i). And the pixel format an
 * IOSurface is asked for in: a four-character code (IOSurfaceRef.h: "the traditional Mac OS X buffer format");
 * the SDK names none of them. */
enum { PANEL_W = 1488, PANEL_H = 2266 };
#define NMIOSurfaceBGRA 0x42475241u	/* 'BGRA' */
enum { TEX = 64, FILL_COUNT = 4096 };

/* The request of the kernel's GPU service that puts a picture on the panel (BoardGPU.cpp, struct hakios_show; the
 * selector is the port's own, kHakiosShow). Declared here, as metal_drv_test.m declares it: no header of the kernel's. */
struct hakios_show {
	uint64_t pixels;
	uint32_t width, height, rowBytes, pad;
};

static BOOL opt_frame = NO, opt_linear = NO;
static int opt_vs = 0;		/* --vs: the vertex function's kind (step 5) */
static int opt_only = 0;
static double opt_timeout = 60.0, opt_hold = 10.0;
static const double compile_timeout = 900.0;
static int passed, failed, failedStep;
static const char *failedName;
static BOOL shown = NO;		/* --frame: the panel has the picture */
static id<MTLCommandQueue> g_queue;	/* made in step 2: the steps after draw through it */

/* printf's conversions alone (an object as its UTF-8 string), and the compiler holds every call's arguments to its
 * format: a misordered list gave an integer to a %s in 944 (__platform_strlen(0x3f): signal 11). */
__attribute__((format(printf, 1, 2)))
static void
say(const char *fmt, ...)
{
	/* printf's conversions alone: an object comes as its UTF-8 string (the first run on the tablet printed "@" wherever an
	 * object was passed for %@: the pixel of the clear, and the error of the compile) */
	va_list ap;

	fputs("nmtest: ", stderr);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
	fflush(stderr);
}

static double
now_ms(void)
{
	static mach_timebase_info_data_t base;

	if (base.denom == 0) {
		mach_timebase_info(&base);
	}
	return (double)mach_absolute_time() * base.numer / base.denom / 1e6;
}

static NSString *
describe(NSError *error)
{
	NSMutableDictionary *info;
	NSString *text;

	if (error == nil) {
		return @"(no NSError)";
	}
	info = [error.userInfo mutableCopy] ?: [NSMutableDictionary dictionary];
	text = [NSString stringWithFormat:@"domain %@ code %ld: %@", error.domain, (long)error.code,
	    error.localizedDescription ?: @"(no description)"];
	[info removeObjectForKey:NSLocalizedDescriptionKey];
	if (info.count != 0) {
		text = [text stringByAppendingFormat:@" %@", info];
	}
	return text;
}

static const char *
statusName(MTLCommandBufferStatus status)
{
	switch (status) {
	case MTLCommandBufferStatusNotEnqueued: return "not enqueued";
	case MTLCommandBufferStatusEnqueued: return "enqueued";
	case MTLCommandBufferStatusCommitted: return "committed";
	case MTLCommandBufferStatusScheduled: return "scheduled";
	case MTLCommandBufferStatusCompleted: return "completed";
	case MTLCommandBufferStatusError: return "error";
	}
	return "?";
}

/* One command buffer until it is done, or the deadline: what it ended in is said. The public API has no bounded
 * wait (waitUntilDate: is the private protocol's): the completion handler wakes a bounded wait, and the status is
 * what is judged, looked at before each wait too (the handler may have run before the first). */
static BOOL
waitDone(id<MTLCommandBuffer> cb, double *tookMs)
{
	dispatch_semaphore_t done = dispatch_semaphore_create(0);
	double began = now_ms();

	[cb addCompletedHandler:^(id<MTLCommandBuffer> finished) {
		dispatch_semaphore_signal(done);
	}];
	for (;;) {
		MTLCommandBufferStatus status = cb.status;
		double left;

		if (status == MTLCommandBufferStatusCompleted || status == MTLCommandBufferStatusError) {
			break;
		}
		left = opt_timeout - (now_ms() - began) / 1000.0;
		if (left <= 0.0) {
			break;
		}
		dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, (int64_t)(left * NSEC_PER_SEC)));
	}
	*tookMs = now_ms() - began;
	if (cb.status == MTLCommandBufferStatusCompleted) {
		return YES;
	}
	if (cb.status == MTLCommandBufferStatusError) {
		say("  the command buffer ended in error after %.0f ms: %s", *tookMs, describe(cb.error).UTF8String);
		say("  an error is the plug-in's answer to the kernel: a fault (the core was recovered and the work given up: "
		    "boot-arg gpu_recover=1) or a refusal of the submission; the kernel log has the other half (adreno7: "
		    "recovering the 3D core ..., HakiosGPU: ... not taken)");
	} else {
		say("  the command buffer did not end: %s after %.0f s (nmtest's deadline)", statusName(cb.status), opt_timeout);
		say("  taken and not back, and no recovery reported: the kernel log says (HakiosGPU: submission N: ..., and "
		    "whether adreno7: recovering the 3D core ... came)");
	}
	return NO;
}

/* A step ends: PASS said, or FAIL said with what was answered, and the run stops there. */
static BOOL
ok(int step, const char *name, NSString *what)
{
	if (what == nil) {
		passed++;
		return YES;
	}
	failed++;
	failedStep = step;
	failedName = name;
	say("FAIL %d (%s): %s", step, name, what.UTF8String);
	return NO;
}

/* -- only=N: steps 1 and N. */
static BOOL
wanted(int step)
{
	return opt_only == 0 || step == 1 || step == opt_only;
}

/* Step 1: the device. */
static BOOL
step1(id<MTLDevice> *deviceOut)
{
	id<MTLDevice> device = MTLCreateSystemDefaultDevice();
	Class cls, up;
	NSString *families;
	MTLSize threads;

	if (device == nil) {
		return ok(1, "the device", @"MTLCreateSystemDefaultDevice() answered nil: the plug-in's init returned nil "
		    "(its one line \"hakios: no device: ...\" says why, on this stderr or in the unified log as nmv2-err), "
		    "or Metal kept none of it");
	}
	*deviceOut = device;
	cls = object_getClass(device);
	say("  the device is %s; its classes:", class_getName(cls));
	for (up = class_getSuperclass(cls); up != Nil && up != [NSObject class]; up = class_getSuperclass(up)) {
		say("    %s", class_getName(up));
	}
	say("  name \"%s\" (upstream's name for every chip but the 750: a 732 reads as a 740), registryID %llu (the "
	    "IOAcceleratorES entry's)", device.name.UTF8String, device.registryID);
	families = @"";
	/* What the frontend answers on iOS, read in its source (supportsFamily:, NativeAdrenoMetalV2.mm): Apple1, Apple2,
	 * Apple3 yes (unless RenderBox asks), Apple4 and up no; Common1, Common2, Common3 yes; Metal3 only with
	 * NM_V2_ENABLE_METAL3_FAMILY=1. */
#define FAMILY(f, want) \
	families = [families stringByAppendingFormat:@" %s=%s%s", #f, [device supportsFamily:MTLGPUFamily##f] ? "yes" : "no", \
	    ([device supportsFamily:MTLGPUFamily##f] != (want)) ? "(!)" : ""];
	FAMILY(Apple1, YES)
	FAMILY(Apple2, YES)
	FAMILY(Apple3, YES)
	FAMILY(Apple4, NO)
	FAMILY(Apple5, NO)
	FAMILY(Common1, YES)
	FAMILY(Common2, YES)
	FAMILY(Common3, YES)
	FAMILY(Metal3, NO)
#undef FAMILY
	say("  supportsFamily:%s  (!: not what its source says)", families.UTF8String);
	threads = device.maxThreadsPerThreadgroup;
	say("  maxThreadgroupMemoryLength %lu, maxThreadsPerThreadgroup %lu x %lu x %lu, argumentBuffersSupport %ld, "
	    "maxBufferLength %lu, hasUnifiedMemory %s, supports32BitMSAA %s",
	    (unsigned long)device.maxThreadgroupMemoryLength, (unsigned long)threads.width, (unsigned long)threads.height,
	    (unsigned long)threads.depth, (long)device.argumentBuffersSupport, (unsigned long)device.maxBufferLength,
	    device.hasUnifiedMemory ? "yes" : "no", device.supports32BitMSAA ? "yes" : "no");
	if (device.name.length == 0) {
		return ok(1, "the device", @"the device has no name");
	}
	if (device.maxThreadgroupMemoryLength < 1024) {
		return ok(1, "the device", [NSString stringWithFormat:@"maxThreadgroupMemoryLength is %lu",
		    (unsigned long)device.maxThreadgroupMemoryLength]);
	}
	return ok(1, "the device", nil);
}

/* A texture as the steps 3 and 5 draw in: 64x64 BGRA8, a render target, as an app makes it (or linear with --linear). */
static id<MTLTexture>
newTexture(id<MTLDevice> device)
{
	MTLTextureDescriptor *descriptor = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
	                                                width:TEX height:TEX mipmapped:NO];

	descriptor.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
	descriptor.storageMode = MTLStorageModeShared;
	if (opt_linear) {
		descriptor.allowGPUOptimizedContents = NO;
	}
	return [device newTextureWithDescriptor:descriptor];
}

/* One pixel (x, y) of a texture, as BGRA: the bytes of getBytes:. */
static BOOL
pixel(id<MTLTexture> texture, NSUInteger x, NSUInteger y, uint8_t bgra[4])
{
	/* (no @try here: a handler would import _OBJC_EHTYPE_$_NSException, which the 16.5 SDK's stubs do not list,
	 * and an executable that imports what is not there does not load; an exception raised by getBytes: ends the
	 * process, and that is seen) */
	memset(bgra, 0xee, 4);
	[texture getBytes:bgra bytesPerRow:4 fromRegion:MTLRegionMake2D(x, y, 1, 1) mipmapLevel:0];
	return YES;
}

static NSString *
bgraText(const uint8_t bgra[4])
{
	return [NSString stringWithFormat:@"B %u G %u R %u A %u", bgra[0], bgra[1], bgra[2], bgra[3]];
}

/* Step 2: a buffer by the processor, and a copy of it by the GPU. */
static BOOL
step2(id<MTLDevice> device)
{
	const NSUInteger bytes = FILL_COUNT * 4;
	id<MTLBuffer> a = [device newBufferWithLength:bytes options:MTLResourceStorageModeShared];
	id<MTLBuffer> b = [device newBufferWithLength:bytes options:MTLResourceStorageModeShared];
	id<MTLCommandQueue> queue;
	id<MTLCommandBuffer> cb;
	id<MTLBlitCommandEncoder> blit;
	uint32_t *pa, *pb;
	NSUInteger i, bad = 0;
	double ms;
	BOOL waited;

	if (a == nil || b == nil) {
		return ok(2, "a buffer", [NSString stringWithFormat:@"newBufferWithLength:%lu answered nil",
		    (unsigned long)bytes]);
	}
	pa = a.contents;
	pb = b.contents;
	if (pa == NULL || pb == NULL) {
		return ok(2, "a buffer", @"contents is NULL: the kernel's client memory of the buffer was not mapped");
	}
	/* the processor writes, and reads what it wrote (the mapping itself) */
	for (i = 0; i < FILL_COUNT; i++) {
		pa[i] = 0x11110000u + (uint32_t)i;
	}
	for (i = 0; i < FILL_COUNT; i++) {
		if (pa[i] != 0x11110000u + (uint32_t)i) {
			bad++;
		}
	}
	if (bad != 0) {
		return ok(2, "a buffer", [NSString stringWithFormat:@"%lu of %lu words written through contents read back "
		    "other", (unsigned long)bad, (unsigned long)FILL_COUNT]);
	}
	say("  a buffer of %lu bytes at %p: %lu words written by the processor read back the same",
	    (unsigned long)bytes, pa, (unsigned long)FILL_COUNT);

	/* the GPU copies it: the first submission */
	queue = [device newCommandQueue];
	if (queue == nil) {
		return ok(2, "a copy by the GPU", @"newCommandQueue answered nil");
	}
	g_queue = queue;
	cb = [queue commandBuffer];
	if (cb == nil) {
		return ok(2, "a copy by the GPU", @"[queue commandBuffer] answered nil");
	}
	blit = [cb blitCommandEncoder];
	if (blit == nil) {
		return ok(2, "a copy by the GPU", @"blitCommandEncoder answered nil");
	}
	[blit copyFromBuffer:a sourceOffset:0 toBuffer:b destinationOffset:0 size:bytes];
	[blit endEncoding];
	memset(pb, 0, bytes);
	ms = now_ms();
	[cb commit];
	waited = waitDone(cb, &ms);
	if (!waited) {
		return ok(2, "a copy by the GPU", @"the command buffer did not complete (above)");
	}
	say("  the GPU copied the %lu bytes into a second buffer: the first submission, %.1f ms from commit to done",
	    (unsigned long)bytes, ms);
	for (i = 0; i < FILL_COUNT; i++) {
		if (pb[i] != 0x11110000u + (uint32_t)i) {
			bad++;
		}
	}
	if (bad != 0) {
		return ok(2, "a copy by the GPU", [NSString stringWithFormat:@"%lu of %lu words of the copy are not the "
		    "original (the first: %#x for %#x)", (unsigned long)bad, (unsigned long)FILL_COUNT, pb[0], 0x11110000u]);
	}
	say("  the %lu words of the copy are the original's", (unsigned long)FILL_COUNT);
	return ok(2, "a buffer", nil);
}

/* A command buffer with a render pass that clears `texture` to `colour` and draws nothing. */
static BOOL
clear(id<MTLCommandQueue> queue, id<MTLTexture> texture, MTLClearColor colour, double *ms)
{
	MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
	id<MTLCommandBuffer> cb = [queue commandBuffer];
	id<MTLRenderCommandEncoder> enc;
	BOOL waited;

	if (cb == nil || pass == nil) {
		return NO;
	}
	pass.colorAttachments[0].texture = texture;
	pass.colorAttachments[0].loadAction = MTLLoadActionClear;
	pass.colorAttachments[0].storeAction = MTLStoreActionStore;
	pass.colorAttachments[0].clearColor = colour;
	enc = [cb renderCommandEncoderWithDescriptor:pass];
	if (enc == nil) {
		return NO;
	}
	[enc endEncoding];
	*ms = now_ms();
	[cb commit];
	waited = waitDone(cb, ms);
	return waited;
}

/* Step 3: a texture cleared on the GPU, and the pixel read back. */
static BOOL
step3(id<MTLCommandQueue> queue)
{
	id<MTLTexture> texture = newTexture(g_queue.device);
	const MTLClearColor colour = MTLClearColorMake(0.25, 0.5, 0.75, 1.0);
	const uint8_t want[4] = { 191, 128, 64, 255 };	/* BGRA of the clear colour, to a byte */
	uint8_t bgra[4];
	double ms;
	NSUInteger i, off = 0;

	if (texture == nil) {
		return ok(3, "a clear", @"newTextureWithDescriptor: (64x64 BGRA8, a render target) answered nil");
	}
	if (!clear(queue, texture, colour, &ms)) {
		return ok(3, "a clear", @"no render command encoder, or the command buffer did not complete (above)");
	}
	say("  a render pass that clears 64x64 to (0.25 0.5 0.75 1) and draws nothing: %.1f ms from commit to done", ms);
	if (!pixel(texture, 32, 32, bgra)) {
		return ok(3, "a clear", @"getBytes: did not answer");
	}
	say("  the pixel (32, 32) read back: %s (want B 191 G 128 R 64 A 255)", bgraText(bgra).UTF8String);
	for (i = 0; i < 4; i++) {
		if (bgra[i] < want[i] ? want[i] - bgra[i] > 1 : bgra[i] - want[i] > 1) {
			off |= 1u << i;
		}
	}
	if (off != 0) {
		return ok(3, "a clear", [NSString stringWithFormat:@"the pixel (32, 32) is %@, not the clear colour %@",
		    bgraText(bgra), bgraText(want)]);
	}
	return ok(3, "a clear", nil);
}

/* A library from source, compiled on a queue of its own: bounded (the first compile may take minutes). */
static id<MTLLibrary>
compile(id<MTLDevice> device, NSString *source, NSString *what, double *ms, NSString **why)
{
	dispatch_semaphore_t done = dispatch_semaphore_create(0);
	__block id<MTLLibrary> library = nil;
	__block NSError *error = nil;
	double began = now_ms();

	dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
		library = [device newLibraryWithSource:source options:nil error:&error];
		dispatch_semaphore_signal(done);
	});
	if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, (int64_t)(compile_timeout * NSEC_PER_SEC))) != 0) {
		*ms = now_ms() - began;
		*why = [NSString stringWithFormat:@"newLibraryWithSource: (%@) did not finish in %.0f s", what, compile_timeout];
		return nil;
	}
	*ms = now_ms() - began;
	if (library == nil) {
		*why = [NSString stringWithFormat:@"newLibraryWithSource: (%@) answered nil: %@", what, describe(error)];
		return nil;
	}
	if (error != nil) {
		say("  newLibraryWithSource: (%s) made a library and an error too: %s", what.UTF8String, describe(error).UTF8String);
	}
	return library;
}

/* Step 4: a compute pipeline from source, and what it wrote. */
static BOOL
step4(id<MTLDevice> device, id<MTLCommandQueue> queue)
{
	static NSString *const source = @"#include <metal_stdlib>\n"
	    "using namespace metal;\n"
	    "kernel void nm_fill(device uint *out [[buffer(0)]], constant uint &count [[buffer(1)]],\n"
	    "                    uint i [[thread_position_in_grid]])\n"
	    "{\n"
	    "    if (i < count) {\n"
	    "        out[i] = i * 3u + 1u;\n"
	    "    }\n"
	    "}\n";
	id<MTLLibrary> library;
	id<MTLFunction> function;
	id<MTLComputePipelineState> pso;
	id<MTLBuffer> out = [device newBufferWithLength:FILL_COUNT * 4 options:MTLResourceStorageModeShared];
	id<MTLBuffer> count = [device newBufferWithLength:4 options:MTLResourceStorageModeShared];
	id<MTLCommandBuffer> cb;
	id<MTLComputeCommandEncoder> enc;
	uint32_t *values;
	NSUInteger i, bad = 0;
	double ms, psoMs;
	NSString *why = nil;
	MTLSize tg;

	library = compile(device, source, @"a compute kernel that writes i * 3 + 1 a thread", &ms, &why);
	if (library == nil) {
		return ok(4, "compute", why);
	}
	say("  the library compiled from source in %.0f ms (Apple's front end to AIR, the bundle's Mesa to ir3: the "
	    "compiler's first use on the tablet)", ms);
	function = [library newFunctionWithName:@"nm_fill"];
	if (function == nil) {
		return ok(4, "compute", @"newFunctionWithName:@\"nm_fill\" answered nil");
	}
	psoMs = now_ms();
	pso = [device newComputePipelineStateWithFunction:function error:NULL];
	psoMs = now_ms() - psoMs;
	if (pso == nil) {
		return ok(4, "compute", @"newComputePipelineStateWithFunction: answered nil (no NSError asked)");
	}
	say("  the pipeline state in %.0f ms: threadExecutionWidth %lu, staticThreadgroupMemoryLength %lu, "
	    "maxTotalThreadsPerThreadgroup %lu", psoMs, (unsigned long)pso.threadExecutionWidth,
	    (unsigned long)pso.staticThreadgroupMemoryLength, (unsigned long)pso.maxTotalThreadsPerThreadgroup);
	if (out == nil || count == nil) {
		return ok(4, "compute", @"a buffer for the dispatch answered nil");
	}
	((uint32_t *)count.contents)[0] = FILL_COUNT;
	memset(out.contents, 0, FILL_COUNT * 4);
	cb = [queue commandBuffer];
	enc = cb ? [cb computeCommandEncoder] : nil;
	if (enc == nil) {
		return ok(4, "compute", @"no compute command encoder");
	}
	[enc setComputePipelineState:pso];
	[enc setBuffer:out offset:0 atIndex:0];
	[enc setBuffer:count offset:0 atIndex:1];
	/* 4096 threads in 128 threadgroups of 32 (a multiple of every threadgroup the pipeline allows) */
	tg = MTLSizeMake(32, 1, 1);
	[enc dispatchThreadgroups:MTLSizeMake(FILL_COUNT / 32, 1, 1) threadsPerThreadgroup:tg];
	[enc endEncoding];
	ms = now_ms();
	[cb commit];
	if (!waitDone(cb, &ms)) {
		return ok(4, "compute", @"the command buffer did not complete (above)");
	}
	say("  %d threads in %d threadgroups of 32 dispatched: %.1f ms from commit to done", FILL_COUNT, FILL_COUNT / 32, ms);
	values = out.contents;
	for (i = 0; i < FILL_COUNT; i++) {
		if (values[i] != i * 3u + 1u) {
			bad++;
		}
	}
	if (bad != 0) {
		return ok(4, "compute", [NSString stringWithFormat:@"%lu of %lu values are not i * 3 + 1 (the first eight: "
		    "%#x %#x %#x %#x %#x %#x %#x %#x)", (unsigned long)bad, (unsigned long)FILL_COUNT, values[0], values[1],
		    values[2], values[3], values[4], values[5], values[6], values[7]]);
	}
	say("  the %d values are i * 3 + 1, the first eight %#x %#x %#x %#x %#x %#x %#x %#x", FILL_COUNT, values[0],
	    values[1], values[2], values[3], values[4], values[5], values[6], values[7]);
	return ok(4, "compute", nil);
}

/* Step 5: a render pipeline from source, a triangle, and the picture.
 *
 * The triangle is (-0.75, -0.5), (0.75, -0.5), (0, 0.5): a third of the square, about 768 of the 4096 pixels -- the edges'
 * own pixels are the rasterizer's to take or leave (a half-pixel's band along 128 pixels of edge) --, and it has the same
 * rows either way up (NDC -0.5 to 0.5: rows 16 to 48). The pixels asked for are left of its axis (x = 22 and 23: NDC -0.30
 * and -0.27), a fourth of the way from its base (rows 39, 40) and from its apex (rows 23, 24): there the triangle is 35
 * pixels wide at the base's rows and 6 at the apex's, so as Metal has it up (row 0 at the top, NDC y = +1) the lower four are
 * the triangle's and the upper four the clear's, and the other way about if it were drawn the other way up. (Run 945 asked
 * for the axis itself, x = 0: the triangle's at both ends, whichever way up: 4 and 4. The first nmtest asked for the
 * centre pixel of a triangle whose hypotenuse went exactly through that pixel's centre -- not a fair pixel: run 944 found
 * it the clear's, and the process died before it said how many pixels were the triangle's: the line after gave an integer,
 * TEX - 1 = 0x3f, to a %s of printf.) The count is said first now, and where the triangle's pixels are.
 *
 * --vs=1: the vertex function holds the three positions itself (a constant array), instead of reading them from the
 * buffer at buffer(0): tells a vertex fetch from a vertex shader apart, if nothing is drawn.
 */
static BOOL
step5(id<MTLDevice> device, id<MTLCommandQueue> queue)
{
	static NSString *const sourceOf[] = {
		/* 0: the positions in a buffer, as an app's vertex function usually reads them */
		@"#include <metal_stdlib>\n"
		"using namespace metal;\n"
		"vertex float4 nm_vertex(uint vid [[vertex_id]], constant float2 *positions [[buffer(0)]])\n"
		"{\n"
		"    return float4(positions[vid], 0.0, 1.0);\n"
		"}\n"
		"fragment float4 nm_fragment()\n"
		"{\n"
		"    return float4(1.0, 0.0, 0.0, 1.0);\n"
		"}\n",
		/* 1: the positions in the shader */
		@"#include <metal_stdlib>\n"
		"using namespace metal;\n"
		"constant float2 nm_positions[3] = { float2(-0.75, -0.5), float2(0.75, -0.5), float2(0.0, 0.5) };\n"
		"vertex float4 nm_vertex(uint vid [[vertex_id]])\n"
		"{\n"
		"    return float4(nm_positions[vid], 0.0, 1.0);\n"
		"}\n"
		"fragment float4 nm_fragment()\n"
		"{\n"
		"    return float4(1.0, 0.0, 0.0, 1.0);\n"
		"}\n",
	};
	/* in NDC, for the buffer: A, B, C */
	const float positions[3][2] = { { -0.75f, -0.5f }, { 0.75f, -0.5f }, { 0.0f, 0.5f } };
	const MTLClearColor colour = MTLClearColorMake(0.0, 0.0, 1.0, 1.0);
	const uint8_t clearBgra[4] = { 255, 0, 0, 255 }, redBgra[4] = { 0, 0, 255, 255 };
	const NSUInteger wantRed = 768;		/* the triangle's area, 0.75 of NDC's 4, in pixels of 1/32 a side */
	/* the columns a third of the way in from the left edge (NDC x = -0.3 and -0.27: 22, 23) and the rows a fourth of the way
	 * from the base as Metal has it up (NDC y = -0.25: rows 39, 40) and from the apex (NDC y = +0.25: rows 23, 24): there the
	 * triangle is 35 pixels wide at the base's rows and 6 at the apex's, so these are the triangle's below and the clear's above
	 * (run 945: on the axis itself both ends are the triangle's) */
	const NSUInteger side[2] = { 22, 23 }, low[2] = { 39, 40 }, high[2] = { 23, 24 };
	id<MTLLibrary> library;
	MTLRenderPipelineDescriptor *descriptor;
	id<MTLRenderPipelineState> pso;
	id<MTLBuffer> vertices;
	id<MTLTexture> texture = newTexture(device);
	MTLRenderPassDescriptor *pass;
	id<MTLCommandBuffer> cb;
	id<MTLRenderCommandEncoder> enc;
	uint8_t *picture;
	NSUInteger x, y, red = 0, blue = 0, other = 0, redLow = 0, redHigh = 0;
	NSUInteger minX = TEX, minY = TEX, maxX = 0, maxY = 0;
	double ms, psoMs;
	NSString *why = nil;

#define AT(px, py) bgraText(picture + ((py) * TEX + (px)) * 4).UTF8String
#define ISRED(px, py) (memcmp(picture + ((py) * TEX + (px)) * 4, redBgra, 4) == 0)
#define ISBLUE(px, py) (memcmp(picture + ((py) * TEX + (px)) * 4, clearBgra, 4) == 0)
	library = compile(device, sourceOf[opt_vs], @"a vertex and a fragment function", &ms, &why);
	if (library == nil) {
		return ok(5, "a draw", why);
	}
	say("  the library compiled from source in %.0f ms%s", ms, opt_vs ? " (the vertex function holds the positions)" : "");
	descriptor = [[MTLRenderPipelineDescriptor alloc] init];
	descriptor.vertexFunction = [library newFunctionWithName:@"nm_vertex"];
	descriptor.fragmentFunction = [library newFunctionWithName:@"nm_fragment"];
	descriptor.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
	psoMs = now_ms();
	pso = [device newRenderPipelineStateWithDescriptor:descriptor error:NULL];
	psoMs = now_ms() - psoMs;
	if (pso == nil) {
		return ok(5, "a draw", @"newRenderPipelineStateWithDescriptor: answered nil");
	}
	say("  the pipeline state in %.0f ms", psoMs);
	if (texture == nil) {
		return ok(5, "a draw", @"newTextureWithDescriptor: answered nil");
	}
	vertices = [device newBufferWithLength:sizeof(positions) options:MTLResourceStorageModeShared];
	if (vertices == nil) {
		return ok(5, "a draw", @"a buffer for the vertices answered nil");
	}
	memcpy(vertices.contents, positions, sizeof(positions));
	pass = [MTLRenderPassDescriptor renderPassDescriptor];
	pass.colorAttachments[0].texture = texture;
	pass.colorAttachments[0].loadAction = MTLLoadActionClear;
	pass.colorAttachments[0].storeAction = MTLStoreActionStore;
	pass.colorAttachments[0].clearColor = colour;
	cb = [queue commandBuffer];
	enc = cb ? [cb renderCommandEncoderWithDescriptor:pass] : nil;
	if (enc == nil) {
		return ok(5, "a draw", @"no render command encoder");
	}
	[enc setRenderPipelineState:pso];
	if (opt_vs == 0) {
		[enc setVertexBuffer:vertices offset:0 atIndex:0];
	}
	[enc setViewport:(MTLViewport) { 0, 0, TEX, TEX, 0, 1 }];
	[enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
	[enc endEncoding];
	ms = now_ms();
	[cb commit];
	if (!waitDone(cb, &ms)) {
		return ok(5, "a draw", @"the command buffer did not complete (above)");
	}
	say("  a triangle of three vertices drawn over a clear of blue: %.1f ms from commit to done", ms);

	/* the picture, all of it: every pixel either the triangle's red, the clear's blue, or other; and where the red is
	 * (said first: it is what tells a triangle drawn from one that is not) */
	picture = malloc(TEX * TEX * 4);
	if (picture == NULL) {
		return ok(5, "a draw", @"no memory for the picture");
	}
	memset(picture, 0xee, TEX * TEX * 4);
	[texture getBytes:picture bytesPerRow:TEX * 4 fromRegion:MTLRegionMake2D(0, 0, TEX, TEX) mipmapLevel:0];
	for (y = 0; y < TEX; y++) {
		for (x = 0; x < TEX; x++) {
			const uint8_t *p = picture + (y * TEX + x) * 4;

			if (memcmp(p, redBgra, 4) == 0) {
				red++;
				if (x < minX) minX = x;
				if (x > maxX) maxX = x;
				if (y < minY) minY = y;
				if (y > maxY) maxY = y;
			} else if (memcmp(p, clearBgra, 4) == 0) {
				blue++;
			} else {
				other++;
			}
		}
	}
	if (red != 0) {
		say("  the picture: %lu pixels the triangle's red, %lu the clear's blue, %lu other; the red from (%lu, %lu) to "
		    "(%lu, %lu) (about %lu red and %lu blue, none other; x 8 to 55, y 16 to 48)", (unsigned long)red,
		    (unsigned long)blue, (unsigned long)other, (unsigned long)minX, (unsigned long)minY, (unsigned long)maxX,
		    (unsigned long)maxY, (unsigned long)wantRed, (unsigned long)(TEX * TEX - wantRed));
	} else {
		say("  the picture: no pixel the triangle's red; %lu the clear's blue, %lu other", (unsigned long)blue,
		    (unsigned long)other);
	}
	say("  the corners: (0, 0) %s   (%d, 0) %s   (0, %d) %s   (%d, %d) %s (want B 255 G 0 R 0 A 255)",
	    AT(0, 0), TEX - 1, AT(TEX - 1, 0), TEX - 1, AT(0, TEX - 1), TEX - 1, TEX - 1, AT(TEX - 1, TEX - 1));
	say("  left of the axis, a fourth of the way up as Metal has it (NDC y = -0.25): (22, 39) %s, (23, 39) %s, (22, 40) %s, "
	    "(23, 40) %s", AT(side[0], low[0]), AT(side[1], low[0]), AT(side[0], low[1]), AT(side[1], low[1]));
	say("  left of the axis, a fourth of the way from the other end (NDC y = +0.25): (22, 23) %s, (23, 23) %s, (22, 24) %s, "
	    "(23, 24) %s", AT(side[0], high[0]), AT(side[1], high[0]), AT(side[0], high[1]), AT(side[1], high[1]));
	for (x = side[0]; x <= side[1]; x++) {
		redLow += ISRED(x, low[0]) + ISRED(x, low[1]);
		redHigh += ISRED(x, high[0]) + ISRED(x, high[1]);
	}
	/* the four of one end the triangle's and the four of the other the clear's: the picture is looked at no further
	 * once it is let go */
	{
		const BOOL cornersBlue = ISBLUE(0, 0) && ISBLUE(TEX - 1, 0) && ISBLUE(0, TEX - 1) && ISBLUE(TEX - 1, TEX - 1);

		free(picture);
		if (other != 0) {
			return ok(5, "a draw", [NSString stringWithFormat:@"%lu pixels are neither the triangle's nor the clear's "
			    "colour", (unsigned long)other]);
		}
		if (!cornersBlue) {
			return ok(5, "a draw", @"a corner is not the clear's colour: the triangle is drawn past where it should be, "
			    "or the clear is not kept");
		}
		if (redLow == 4 && redHigh == 0) {
			say("  drawn as Metal has it up: its base (NDC y = -0.5, row 48) below its apex (row 16)");
		} else if (redHigh == 4 && redLow == 0) {
			say("  drawn the other way up: its base at row 16 and its apex at row 48 -- Metal's framebuffer has its origin at "
			    "the top left, and the plug-in's viewport is to look at (not a failure of the draw)");
		} else {
			return ok(5, "a draw", [NSString stringWithFormat:@"of the eight pixels left of the triangle's axis, %lu below and "
			    "%lu above are its colour: not the four of one end alone (%lu red pixels in all, the count above)",
			    (unsigned long)redLow, (unsigned long)redHigh, (unsigned long)red]);
		}
	}
	if (red < wantRed - 64 || red > wantRed + 64) {
		return ok(5, "a draw", [NSString stringWithFormat:@"the triangle is there, but %lu pixels are its colour: about "
		    "%lu (the edges' own pixels aside, %lu to %lu)", (unsigned long)red, (unsigned long)wantRed,
		    (unsigned long)(wantRed - 64), (unsigned long)(wantRed + 64)]);
	}
	return ok(5, "a draw", nil);
#undef AT
#undef ISRED
#undef ISBLUE
}

/* Step 6 (--frame): an IOSurface-backed texture at the panel's size, a clear, the pixel, and the panel. */
static BOOL
step6(id<MTLDevice> device, id<MTLCommandQueue> queue)
{
	const MTLClearColor colour = MTLClearColorMake(0.0, 0.8, 0.0, 1.0);
	const uint8_t want[4] = { 0, 204, 0, 255 };
	NSDictionary *properties = @{
		(__bridge id)kIOSurfaceWidth: @(PANEL_W),
		(__bridge id)kIOSurfaceHeight: @(PANEL_H),
		(__bridge id)kIOSurfaceBytesPerRow: @(PANEL_W * 4),
		(__bridge id)kIOSurfaceBytesPerElement: @4,
		(__bridge id)kIOSurfacePixelFormat: @(NMIOSurfaceBGRA),
	};
	IOSurfaceRef surface = IOSurfaceCreate((__bridge CFDictionaryRef)properties);
	MTLTextureDescriptor *descriptor;
	id<MTLTexture> texture;
	uint8_t *picture;
	uint8_t bgra[4], direct[4];
	double ms;
	io_service_t service;
	io_connect_t connect = 0;
	struct hakios_show show;
	kern_return_t kr;

	if (surface == NULL) {
		return ok(6, "a frame", @"IOSurfaceCreate (1488x2266 BGRA8) answered NULL");
	}
	say("  an IOSurface of %dx%d BGRA8: ID %u, %zu bytes a row, %llu bytes", PANEL_W, PANEL_H, IOSurfaceGetID(surface),
	    IOSurfaceGetBytesPerRow(surface), (unsigned long long)IOSurfaceGetAllocSize(surface));
	descriptor = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:PANEL_W height:PANEL_H mipmapped:NO];
	descriptor.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
	descriptor.storageMode = MTLStorageModeShared;
	texture = [device newTextureWithDescriptor:descriptor iosurface:surface plane:0];
	if (texture == nil) {
		CFRelease(surface);
		return ok(6, "a frame", @"newTextureWithDescriptor:iosurface:plane: answered nil (the kernel's "
		    "surface buffer: HakiosGPU: surface ... for pid ... in the kernel log says why)");
	}
	say("  a texture of it: the plug-in's import gave the kernel the IOSurface by its ID (HAKIOS_SURFACE: the kernel "
	    "log's \"HakiosGPU: surface %u for pid %d: 0x0 ...\")", IOSurfaceGetID(surface), getpid());
	if (!clear(queue, texture, colour, &ms)) {
		CFRelease(surface);
		return ok(6, "a frame", @"no render command encoder, or the command buffer did not complete (above)");
	}
	say("  a render pass that clears the %dx%d to green (0 0.8 0 1): %.1f ms from commit to done", PANEL_W, PANEL_H, ms);

	/* the pixel by Metal's way */
	if (!pixel(texture, PANEL_W / 2, PANEL_H / 2, bgra)) {
		CFRelease(surface);
		return ok(6, "a frame", @"getBytes: did not answer");
	}
	say("  the pixel (%d, %d) by getBytes:: %s (want B 0 G 204 R 0 A 255)", PANEL_W / 2, PANEL_H / 2, bgraText(bgra).UTF8String);

	/* and the IOSurface's own memory, read by the processor: said, not judged (a cached mapping of the
	 * surface's pages could read old) */
	if (IOSurfaceLock(surface, kIOSurfaceLockReadOnly, NULL) == kIOReturnSuccess) {
		const uint8_t *base = IOSurfaceGetBaseAddress(surface);
		const size_t row = IOSurfaceGetBytesPerRow(surface);

		memcpy(direct, base + (PANEL_H / 2) * row + PANEL_W / 2 * 4, 4);
		IOSurfaceUnlock(surface, kIOSurfaceLockReadOnly, NULL);
		say("  the pixel (%d, %d) of the IOSurface's own memory: %s", PANEL_W / 2, PANEL_H / 2, bgraText(direct).UTF8String);
	} else {
		say("  the IOSurface's memory would not be locked for reading");
		direct[0] = direct[1] = direct[2] = direct[3] = 0xee;
	}
	{
		NSUInteger i, off = 0;

		for (i = 0; i < 4; i++) {
			if (bgra[i] < want[i] ? want[i] - bgra[i] > 1 : bgra[i] - want[i] > 1) {
				off |= 1u << i;
			}
		}
		if (off != 0) {
			CFRelease(surface);
			return ok(6, "a frame", [NSString stringWithFormat:@"the pixel (%d, %d) is %@, not the clear colour",
			    PANEL_W / 2, PANEL_H / 2, bgraText(bgra)]);
		}
	}

	/* the panel, the port's own way: the kernel copies the processor's memory to it */
	service = IOServiceGetMatchingService(0, IOServiceMatching("HakiosGPU"));
	if (service != 0) {
		kr = IOServiceOpen(service, mach_task_self(), 0, &connect);
		IOObjectRelease(service);
		if (kr != KERN_SUCCESS) {
			connect = 0;
		}
	}
	if (connect == 0) {
		CFRelease(surface);
		return ok(6, "a frame", @"the kernel's GPU service (HakiosGPU) is not opened for the panel's copy: the frame "
		    "is drawn and read back, nothing will be seen");
	}
	picture = malloc((size_t)PANEL_W * PANEL_H * 4);
	if (picture == NULL) {
		CFRelease(surface);
		return ok(6, "a frame", @"no memory for the frame");
	}
	[texture getBytes:picture bytesPerRow:PANEL_W * 4 fromRegion:MTLRegionMake2D(0, 0, PANEL_W, PANEL_H) mipmapLevel:0];
	memcpy(bgra, picture + ((PANEL_H / 2) * PANEL_W + PANEL_W / 2) * 4, 4);
	say("  the frame read back by getBytes: (%llu bytes): its pixel (%d, %d) %s", (unsigned long long)((size_t)PANEL_W * PANEL_H * 4),
	    PANEL_W / 2, PANEL_H / 2, bgraText(bgra).UTF8String);
	show.pixels = (uint64_t)(uintptr_t)picture;
	show.width = PANEL_W;
	show.height = PANEL_H;
	show.rowBytes = PANEL_W * 4;
	show.pad = 0;
	kr = IOConnectCallStructMethod(connect, 0x7f, &show, sizeof(show), NULL, NULL);
	IOServiceClose(connect);
	if (kr != KERN_SUCCESS) {
		free(picture);
		CFRelease(surface);
		return ok(6, "a frame", [NSString stringWithFormat:@"the kernel answered %#x to the panel's copy (kHakiosShow: "
		    "root only; the kernel's \"HakiosGPU: ...\" line says)", kr]);
	}
	shown = YES;
	say("  ON THE PANEL: the kernel's copy of the frame (%#x): green, if the GPU's clear is right", kr);
	CFRelease(surface);
	free(picture);
	return ok(6, "a frame", nil);
}

int
main(int argc, char **argv)
{
	id<MTLDevice> device = nil;
	int i, total = 0, asked = 0;

	setvbuf(stderr, NULL, _IONBF, 0);
	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--frame") == 0) {
			opt_frame = YES;
		} else if (strncmp(argv[i], "--only=", 7) == 0) {
			opt_only = atoi(argv[i] + 7);
		} else if (strcmp(argv[i], "--linear") == 0) {
			opt_linear = YES;
		} else if (strncmp(argv[i], "--vs=", 5) == 0) {
			opt_vs = atoi(argv[i] + 5);
		} else if (strncmp(argv[i], "--timeout=", 10) == 0) {
			opt_timeout = atof(argv[i] + 10);
		} else if (strncmp(argv[i], "--hold=", 7) == 0) {
			opt_hold = atof(argv[i] + 7);
		} else {
			say("no such argument: %s (nmtest [--frame] [--only=N] [--linear] [--vs=N] [--timeout=S] [--hold=S])", argv[i]);
			return 2;
		}
	}
	if (opt_only != 0 && (opt_only < 2 || opt_only > 6)) {
		say("--only=N: N is 2..6 (1 is always run)");
		return 2;
	}
	if (opt_only == 6) {
		opt_frame = YES;
	}
	if (opt_hold < 0) {
		opt_hold = 0;
	}
	if (opt_vs < 0 || opt_vs > 1) {
		say("--vs=N: N is 0 (the positions in a buffer) or 1 (in the shader)");
		return 2;
	}
	if (opt_timeout < 1.0) {
		opt_timeout = 1.0;
	}
	total = 5 + (opt_frame ? 1 : 0);
	for (i = 1; i <= total; i++) {
		asked += wanted(i) ? 1 : 0;
	}
	say("nmtest: pid %d, uid %d, %s; %d step%s of %d; every GPU wait bounded at %.0f s, a compile at %.0f s; the "
	    "plug-in's own lines ([NM-V2 ...]) come with these", getpid(), getuid(),
	    opt_linear ? "linear textures" : "textures as an app makes them",
	    asked, asked == 1 ? "" : "s", total, opt_timeout, compile_timeout);

	@autoreleasepool {
		if (wanted(1) && step1(&device)) {
			say("PASS 1: the device: Metal's discovery and the plug-in's init (the kernel's GPU service opened and "
			    "asked what the GPU is)");
		}
		if (device != nil && failed == 0 && wanted(2) && step2(device)) {
			say("PASS 2: a buffer: the processor's mapping of it, and the GPU's copy of it (the first submission: "
			    "SUBMIT to MSM_GEM_SUBMIT, WAIT_FENCE to MSM_WAIT_FENCE)");
		}
		/* the queue the steps after 2 draw through: step 2 made it; with step 2 not asked for, it is made here */
		if (device != nil && failed == 0 && g_queue == nil && asked > (wanted(1) ? 1 : 0) + (wanted(2) ? 1 : 0)) {
			g_queue = [device newCommandQueue];
			if (g_queue == nil) {
				ok(opt_only ? opt_only : 3, "a command queue", @"newCommandQueue answered nil");
			} else {
				say("  a command queue made (step 2, which makes it, is not asked for)");
			}
		}
		if (g_queue != nil && failed == 0 && wanted(3) && step3(g_queue)) {
			say("PASS 3: a clear: a render pass on the GPU, its pixel read back");
		}
		if (g_queue != nil && failed == 0 && wanted(4) && step4(device, g_queue)) {
			say("PASS 4: compute: the compiler at run time, a dispatch, its values");
		}
		if (g_queue != nil && failed == 0 && wanted(5) && step5(device, g_queue)) {
			say("PASS 5: a draw: a vertex and a fragment function, a triangle, the picture counted");
		}
		if (g_queue != nil && failed == 0 && opt_frame && wanted(6) && step6(device, g_queue)) {
			say("PASS 6: a frame: an IOSurface-backed texture at the panel's size, cleared, read back, and on the panel");
		}
	}
	if (shown && opt_hold > 0) {
		say("the compositor (HakiosMetal, on this boot) may paint over the panel: a screenshot wants to be quick; "
		    "nmtest holds the picture %.0f s", opt_hold);
		sleep((unsigned)opt_hold);
	}
	/* a step asked for and not run is not a pass (run 942: --only=6 ran step 1 and said PASS) */
	if (failed == 0 && passed != asked) {
		failedStep = opt_only ? opt_only : passed + 1;
		failedName = "asked for and not run";
		say("FAIL %d (%s): %d step%s passed of %d asked for", failedStep, failedName, passed, passed == 1 ? "" : "s", asked);
		return 1;
	}
	if (failed != 0) {
		say("SUMMARY: FAIL at step %d (%s): %d step%s passed, the rest not run", failedStep, failedName, passed,
		    passed == 1 ? "" : "s");
		return 1;
	}
	say("SUMMARY: PASS: %d step%s%s", passed, passed == 1 ? "" : "s",
	    opt_only ? "" : (opt_frame ? " (the frame too)" : " (the frame not asked: --frame)"));
	return 0;
}
