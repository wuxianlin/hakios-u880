// SPDX-License-Identifier: MIT
//
// hakios-metal-sdk-compat.h -- what NativeMetal's Metal frontend (objc/NativeAdrenoMetalV2, written against the
// iOS 27 SDK) uses of Metal that the iPhoneOS 16.5 SDK the port builds with (theos') has not. Forced into the
// frontend's compile with -include (as tools/gpu/m2v/ios16-compat.h is for AdrenoMetal's frontend); upstream's source
// is not changed by it.
//
// What is here is of two kinds, and they do not run the same way:
//
//  1. NAMES THE SYSTEM HAS. The iOS 27 system's Metal framework has the protocols MTLAllocation and MTLResidencySet,
//     the class MTLFunctionReflection and -[MTLCommandBuffer useResidencySet:]. A protocol is bound at load by its
//     name: when the bundle's own declaration of `MTLResidencySet` meets the framework's, the ObjC runtime keeps
//     one, and the frontend's classes conform to it as they do on UniXNU. The class is a symbol the bundle imports
//     (_OBJC_CLASS_$_MTLFunctionReflection): it must be exported by the system's Metal, or the bundle does not load.
//     The method signatures below are as the frontend's own classes declare them (it implements these protocols);
//     where Apple's are wider, a method the framework calls that is not declared here is still found by selector.
//  2. NUMBERS THAT ARE GUESSED, and marked so: constants that a newer SDK adds to enumerations whose values the
//     16.5 SDK does not show. They matter only to what the frontend tells of itself (what shader language version,
//     what data types a function's arguments have): nothing of the Adreno's depends on them. They are read from a
//     real SDK's headers when there is one, and this file is then to be corrected.
//
// `MTLBindingAccess` (iOS 17) is the 16.5 SDK's `MTLArgumentAccess` under its later name: a typedef here, so the
// frontend's overrides of `-access` have the type the SDK's classes declare.

#ifndef HAKIOS_METAL_SDK_COMPAT_H
#define HAKIOS_METAL_SDK_COMPAT_H

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

// ---- 1. names the system has ---------------------------------------------------------------------------

// Metal 3 (iOS 17): the access of an argument, a pointer, a texture reference -- the 16.5 SDK's MTLArgumentAccess.
typedef MTLArgumentAccess MTLBindingAccess;
static const MTLBindingAccess MTLBindingAccessReadOnly = MTLArgumentAccessReadOnly;
static const MTLBindingAccess MTLBindingAccessReadWrite = MTLArgumentAccessReadWrite;
static const MTLBindingAccess MTLBindingAccessWriteOnly = MTLArgumentAccessWriteOnly;

// iOS 17: MTLFunctionReflection became a class (it was a protocol; the protocol remains for the class to conform to).
// Declared, not defined here: the system's is the one the frontend's subclass has for its superclass.
@interface MTLFunctionReflection : NSObject
@end

// iOS 18: everything the GPU can be given a place in (a resource, a heap, a residency set).
@protocol MTLAllocation <NSObject>
@property (nullable, copy, atomic) NSString *label;
@property (readonly, atomic) NSUInteger allocatedSize;
- (void)setPurgeableState:(MTLPurgeableState)state;
- (MTLPurgeableState)setPurgeableState:(MTLPurgeableState)state result:(nullable MTLPurgeableState *)result;
- (void)makeAliasable;
@property (readonly, atomic) BOOL isAliasable;
- (void)addOwner:(id<MTLAllocation>)owner;
- (void)removeOwner:(id<MTLAllocation>)owner;
@end

// iOS 18: a set of allocations made resident together, with one request.
@protocol MTLResidencySet <MTLAllocation>
@property (readonly, atomic) NSUInteger capacity;
@property (readonly, atomic) NSUInteger count;
- (void)addAllocation:(id<MTLAllocation>)allocation;
- (void)removeAllocation:(id<MTLAllocation>)allocation;
- (void)commit;
- (void)requestResidency;
- (void)requestResidencyWithCompletionHandler:(void (^)(id<MTLResidencySet> residencySet, NSError *_Nullable error))completionHandler;
@end

// iOS 18: how a residency set is asked for.
@interface MTLResidencySetDescriptor : NSObject <NSCopying>
@property (assign, nonatomic) NSUInteger initialCapacity;
@property (copy, atomic, nullable) NSString *label;
@end

// ---- 2. numbers that are guessed ------------------------------------------------------------------------

// iOS 17: shader validation of a device. (default 0, basic 1, loud 2: as the API documents their order.)
typedef NS_ENUM(NSInteger, MTLShaderValidation) {
    MTLShaderValidationDefault = 0,
    MTLShaderValidationBasic = 1,
    MTLShaderValidationLoud = 2,
};

// iOS 17: a vertex attribute's stride is the vertex descriptor's own when it is this. (GUESSED: NSUIntegerMax.)
static const NSUInteger MTLAttributeStrideStatic = ~(NSUInteger)0;

// iOS 26: sparse tiers of buffers and textures. (GUESSED: none is 0.)
typedef NS_OPTIONS(NSUInteger, MTLBufferSparseTier) {
    MTLBufferSparseTierNone = 0,
};
typedef NS_OPTIONS(NSUInteger, MTLTextureSparseTier) {
    MTLTextureSparseTierNone = 0,
};

// Metal 3.1: the 16.5 SDK's own pattern, (major << 16) + minor -- 2_1 is (2 << 16) + 1 there and 3_0 (3 << 16) --, which the
// frontend takes apart as version >> 16 and version & 0xffff for the compiler's -std=metalMAJOR.MINOR.  (A first guess,
// 0x41000000, had it ask for -std=metal16640.0: "invalid value", MTLLibraryErrorDomain 3, on the tablet: no library from source.)
typedef NS_ENUM(NSInteger, MTLLanguageVersionHakiosCompat) {
    MTLHakiosLanguageVersion3_1 = (3 << 16) + 1,
};
#define MTLLanguageVersion3_1 ((MTLLanguageVersion)MTLHakiosLanguageVersion3_1)

// iOS 26: bfloat16 in a function's argument types. (GUESSED values: after the 16.5 SDK's last, 60, by a wide gap.)
typedef NS_ENUM(NSInteger, MTLDataTypeHakiosCompat) {
    MTLHakiosDataTypeBFloat = 0x4000,
    MTLHakiosDataTypeBFloat2 = 0x4001,
    MTLHakiosDataTypeBFloat3 = 0x4002,
    MTLHakiosDataTypeBFloat4 = 0x4003,
};
#define MTLDataTypeBFloat ((MTLDataType)MTLHakiosDataTypeBFloat)
#define MTLDataTypeBFloat2 ((MTLDataType)MTLHakiosDataTypeBFloat2)
#define MTLDataTypeBFloat3 ((MTLDataType)MTLHakiosDataTypeBFloat3)
#define MTLDataTypeBFloat4 ((MTLDataType)MTLHakiosDataTypeBFloat4)

// iOS 18, on the command buffer and the device: the 16.5 SDK's protocols have them not, and a protocol cannot be
// extended from another header, so they are declared on NSObject: a compiler that knows the selector finds it on any
// receiver, and at run time the message goes to whoever implements it (the frontend's classes, as on iOS 27).
@interface NSObject (HakiosMetalSdkCompat)
- (void)useResidencySet:(id<MTLResidencySet>)residencySet;
- (void)useResidencySets:(const id<MTLResidencySet> _Nullable [_Nonnull])residencySets count:(NSUInteger)count;
- (id<MTLResidencySet>)newResidencySetWithCapacity:(NSUInteger)capacity;
- (nullable id<MTLResidencySet>)newResidencySetWithDescriptor:(MTLResidencySetDescriptor *)descriptor
                                                        error:(NSError *_Nullable *_Nullable)error;
@end

#endif /* HAKIOS_METAL_SDK_COMPAT_H */
