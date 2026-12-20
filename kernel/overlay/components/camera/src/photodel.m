/*
 * photodel: photographs of the library let go by their files' names, as an application lets go of them (PhotoKit: an
 * asset taken to "Recently Deleted", and there let go for good at once); with --list the library said first (what is in it, and what
 * is in its Recently Deleted); with --purge what is in Recently Deleted let go for good only; and with --find the media directory's
 * files of those names.
 *
 *   photodel --list
 *   photodel IMG_0040.HEIC [IMG_0044.HEIC ...]
 *   photodel --purge IMG_0040.HEIC [IMG_0044.HEIC ...]
 *   photodel --wipe IMG_0040 [IMG_0044 ...]       ... and the media directory's files of those names taken off the disk (783: "4 let go of
 *                                                 for good" by the library's public way, and nothing moved: what is in Recently Deleted is let
 *                                                 go for good by PhotoKit's own expungeAssets:, which only the Photos app has; and when the
 *                                                 library will not, the disk will)
 *   photodel --find IMG_0040 [IMG_0044 ...]       (the names without their extensions)
 *
 * (2026-12-18, the Alldocube U880: the front camera's test photographs, of a room that is not the repository's to show.
 * Before this they could only be taken out of DCIM/100APPLE by hand, which leaves the library's assets pointing at
 * nothing.) The library is photolibraryd's, asked over XPC; the process needs the Photos permission, which the entitlement
 * gives without asking (photodel.entitlements: kTCCServicePhotos), as record_test's does the microphone's.
 *
 * 780: the system asked the user's leave -- "Allow photodel to delete 4 photos?" -- and waited: photolibraryd takes a client for PhotoKit's
 * by any of com.apple.photos.bourgeoisie, com.apple.private.photos.allowmemorymutation and com.apple.private.photos.allowassetexpunge
 * (the iPad's 26.6.2: -[PLAssetsdConnectionAuthorization initWithConnection:daemonServices:]), which photodel now has.
 * 781: the four left the library, and their files stayed in DCIM/100APPLE (Recently Deleted keeps them thirty days), and the smart
 * album's fetch found none of them: what is in Recently Deleted is fetched by PHFetchOptions' private includeTrashedAssets.
 */
#import <Foundation/Foundation.h>
#import <Photos/Photos.h>     /* (the 16.5 SDK has PhotoKit under its umbrella, Photos) */
#import <objc/message.h>

/* An asset's file in DCIM: a property of PhotoKit's own (not of its header), read as a value */
static NSString *
filenameOf(PHAsset *asset)
{
	@try {
		id value = [asset valueForKey:@"filename"];

		return [value isKindOfClass:[NSString class]] ? value : nil;
	} @catch (NSException *exception) {
		return nil;
	}
}

static void
sayAsset(NSString *what, PHAsset *asset)
{
	NSDate *date = asset.creationDate;
	char when[40] = "-";

	if (date != nil) {
		NSDateFormatter *formatter = [[NSDateFormatter alloc] init];

		formatter.dateFormat = @"yyyy-MM-dd HH:mm:ss";
		strlcpy(when, [[formatter stringFromDate:date] UTF8String], sizeof(when));
	}
	printf("photodel: %s %s%s%s (%ld x %ld, %s, %s)\n", [what UTF8String], asset.mediaType == PHAssetMediaTypeImage ? "image " : "movie ",
	    [[filenameOf(asset) ?: @"?" precomposedStringWithCanonicalMapping] UTF8String],
	    (asset.mediaSubtypes & PHAssetMediaSubtypePhotoLive) != 0 ? " live" : "", (long)asset.pixelWidth, (long)asset.pixelHeight, when,
	    asset.location != nil ? "with a place" : "no place");
}

/* The library's assets: all of them, or with those in Recently Deleted too (the option is PhotoKit's own, not of its header) */
static PHFetchResult<PHAsset *> *
assetsWithTrash(BOOL withTrash)
{
	PHFetchOptions *options = [[PHFetchOptions alloc] init];

	if (withTrash) [options setValue:@YES forKey:@"includeTrashedAssets"];
	return [PHAsset fetchAssetsWithOptions:options];
}

static NSArray<PHAsset *> *
assetsNamed(PHFetchResult<PHAsset *> *assets, NSArray<NSString *> *names)
{
	NSMutableArray<PHAsset *> *found = [[NSMutableArray alloc] init];

	[assets enumerateObjectsUsingBlock:^(PHAsset *asset, NSUInteger index, BOOL *stop) {
		if ([names containsObject:filenameOf(asset) ?: @""]) [found addObject:asset];
	}];
	return found;
}

/* What is in Recently Deleted let go for good, as the Photos app does: PhotoKit's own expungeAssets: (not of the 16.5 SDK's header), in one
 * transaction; where the library does not know it, deleteAssets: as before. */
static BOOL
expunge(NSArray<PHAsset *> *assets, NSString *what)
{
	if (assets.count == 0) {
		printf("photodel: nothing to let go of %s\n", [what UTF8String]);
		return true;
	}
	__block BOOL success = NO;
	__block NSError *error = nil;
	__block BOOL known = [[PHAssetChangeRequest class] respondsToSelector:NSSelectorFromString(@"expungeAssets:")];
	dispatch_semaphore_t semaphore = dispatch_semaphore_create(0);

	[PHPhotoLibrary.sharedPhotoLibrary performChanges:^{
		if (known) {
			((void (*)(id, SEL, id))objc_msgSend)([PHAssetChangeRequest class], NSSelectorFromString(@"expungeAssets:"), assets);
		} else {
			[PHAssetChangeRequest deleteAssets:assets];
		}
	} completionHandler:^(BOOL changed, NSError *failure) {
		success = changed;
		error = failure;
		dispatch_semaphore_signal(semaphore);
	}];
	dispatch_semaphore_wait(semaphore, DISPATCH_TIME_FOREVER);
	if (!success) {
		printf("photodel: %lu NOT let go of %s (%s): %s\n", (unsigned long)assets.count, [what UTF8String],
		    known ? "expungeAssets:" : "deleteAssets:, the library not knowing expungeAssets:",
		    [[error localizedDescription] ?: @"(no word of it)" UTF8String]);
	} else {
		printf("photodel: %lu let go of %s (%s)\n", (unsigned long)assets.count, [what UTF8String],
		    known ? "expungeAssets:" : "deleteAssets:");
	}
	return success;
}

/* Assets let go of, as an application lets go: one transaction. Whether it was done, and the library's word when not. */
static BOOL
letGo(NSArray<PHAsset *> *assets, NSString *what)
{
	if (assets.count == 0) {
		printf("photodel: nothing to let go of %s\n", [what UTF8String]);
		return true;
	}
	__block BOOL success = NO;
	__block NSError *error = nil;
	dispatch_semaphore_t semaphore = dispatch_semaphore_create(0);

	[PHPhotoLibrary.sharedPhotoLibrary performChanges:^{
		[PHAssetChangeRequest deleteAssets:assets];
	} completionHandler:^(BOOL changed, NSError *failure) {
		success = changed;
		error = failure;
		dispatch_semaphore_signal(semaphore);
	}];
	dispatch_semaphore_wait(semaphore, DISPATCH_TIME_FOREVER);
	if (!success) {
		printf("photodel: %lu NOT let go of %s: %s\n", (unsigned long)assets.count, [what UTF8String],
		    [[error localizedDescription] ?: @"(no word of it)" UTF8String]);
	} else {
		printf("photodel: %lu let go of %s\n", (unsigned long)assets.count, [what UTF8String]);
	}
	return success;
}

int
main(int argc, char **argv)
{
	@autoreleasepool {
		BOOL list = argc == 2 && strcmp(argv[1], "--list") == 0;
		BOOL find = argc >= 3 && strcmp(argv[1], "--find") == 0;
		BOOL purge = argc >= 3 && strcmp(argv[1], "--purge") == 0;
		BOOL wipe = argc >= 3 && strcmp(argv[1], "--wipe") == 0;

		if (argc < 2 || (argv[1][0] == '-' && !list && !find && !purge && !wipe)) {
			fprintf(stderr, "photodel: --list, --find NAME..., --purge FILE..., --wipe NAME..., or the files' names\n");
			return 2;
		}
		NSMutableArray<NSString *> *names = [[NSMutableArray alloc] init];

		for (int i = 1; i < argc; i++) {
			if (!list && !find) [names addObject:[NSString stringWithUTF8String:argv[i]]];
		}

		if (find || wipe) {
			/* (no word to the library: the disk's own) */
			NSFileManager *manager = [NSFileManager defaultManager];
			NSMutableArray<NSString *> *wanted = [[NSMutableArray alloc] init];
			NSMutableArray<NSURL *> *hits = [[NSMutableArray alloc] init];

			for (int i = 2; i < argc; i++) [wanted addObject:[NSString stringWithUTF8String:argv[i]]];
			NSDirectoryEnumerator<NSURL *> *files = [manager enumeratorAtURL:[NSURL fileURLWithPath:@"/var/mobile/Media" isDirectory:YES]
			    includingPropertiesForKeys:@[NSURLFileSizeKey, NSURLIsDirectoryKey] options:0 errorHandler:nil];
			unsigned long looked = 0, found = 0, gone = 0;

			for (NSURL *url in files) {
				if ([wanted containsObject:[[url lastPathComponent] stringByDeletingPathExtension]]) [hits addObject:url];
			}
			for (NSURL *url in hits) {
				NSNumber *size = nil, *directory = nil;

				looked++;
				[url getResourceValue:&size forKey:NSURLFileSizeKey error:NULL];
				[url getResourceValue:&directory forKey:NSURLIsDirectoryKey error:NULL];
				printf("photodel: %s: %s (%lld bytes%s)\n", wipe ? "wipe" : "find", [[url path] UTF8String],
				    (long long)(size ? [size longLongValue] : -1), [directory boolValue] ? ", a directory" : "");
				found++;
				if (!wipe) continue;
				BOOL ok = [directory boolValue] ? [manager removeItemAtURL:url error:NULL] : unlink([[url path] UTF8String]) == 0;
				if (!ok) {
					printf("photodel: wipe: %s NOT taken off: %s\n", [[url path] UTF8String], strerror(errno));
					continue;
				}
				gone++;
				printf("photodel: wipe: %s is off the disk\n", [[url path] UTF8String]);
			}
			(void)looked;
			printf("photodel: %s: %lu of the names found%s\n", wipe ? "wipe" : "find", found, wipe ? [NSString stringWithFormat:@", %lu taken off the disk", gone].UTF8String : "");
			return wipe ? (gone == found ? 0 : 1) : 0;
		}

		dispatch_semaphore_t semaphore = dispatch_semaphore_create(0);
		__block PHAuthorizationStatus status = PHAuthorizationStatusNotDetermined;

		[PHPhotoLibrary requestAuthorizationForAccessLevel:PHAccessLevelReadWrite handler:^(PHAuthorizationStatus answered) {
			status = answered;
			dispatch_semaphore_signal(semaphore);
		}];
		dispatch_semaphore_wait(semaphore, DISPATCH_TIME_FOREVER);
		if (status != PHAuthorizationStatusAuthorized && status != PHAuthorizationStatusLimited) {
			printf("photodel: the Photos permission is not given (status %ld)\n", (long)status);
			return 1;
		}

		PHFetchResult<PHAsset *> *whole = assetsWithTrash(false);
		PHFetchResult<PHAsset *> *all = assetsWithTrash(true);
		NSMutableSet<NSString *> *inLibrary = [[NSMutableSet alloc] init];

		[whole enumerateObjectsUsingBlock:^(PHAsset *asset, NSUInteger index, BOOL *stop) {
			[inLibrary addObject:asset.localIdentifier];
		}];
		printf("photodel: the library has %ld assets, %ld more in Recently Deleted; the permission %s\n", (long)whole.count,
		    (long)all.count - (long)inLibrary.count, status == PHAuthorizationStatusLimited ? "limited" : "whole");
		if (list) {
			[whole enumerateObjectsUsingBlock:^(PHAsset *asset, NSUInteger index, BOOL *stop) {
				sayAsset(@"has", asset);
			}];
			[all enumerateObjectsUsingBlock:^(PHAsset *asset, NSUInteger index, BOOL *stop) {
				if (![inLibrary containsObject:asset.localIdentifier]) sayAsset(@"has (in Recently Deleted)", asset);
			}];
			return 0;
		}

		int result = 0;
		if (!purge) {
			/* out of the library: to Recently Deleted (the library keeps them thirty days there otherwise) */
			if (!letGo(assetsNamed(whole, names), @"(to Recently Deleted)")) result = 1;
		}
		/* and out of Recently Deleted: for good */
		all = assetsWithTrash(true);
		NSMutableArray<PHAsset *> *trashed = [[NSMutableArray alloc] init];

		[assetsNamed(all, names) enumerateObjectsUsingBlock:^(PHAsset *asset, NSUInteger index, BOOL *stop) {
			if (![inLibrary containsObject:asset.localIdentifier] || purge) [trashed addObject:asset];
		}];
		if (!expunge(trashed, @"for good (of Recently Deleted)")) result = 1;

		/* said again: what is left of the names, and where their files are */
		PHFetchResult<PHAsset *> *again = assetsWithTrash(true);

		[assetsNamed(again, names) enumerateObjectsUsingBlock:^(PHAsset *asset, NSUInteger index, BOOL *stop) {
			sayAsset(@"STILL", asset);
		}];
		return result;
	}
}
