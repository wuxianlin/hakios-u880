#!/usr/bin/env python3
"""Stage the identity's own camera resources -- CMCapture.framework/<the directory of its model> -- with what needs the ISP of an
iPhone or its ANE turned off.

The capture service here gives processed frames (420f, 420v, BGRA) and none of what the ISP of an iPhone makes -- the raw Bayer
frames of the sensor, semantic masks, depth, the rendering of its flash, the outputs of its temporal filter -- and nothing here
runs the E5 bundles of its ANE.  With the resources of the identity as Apple ships them the graph of a capture session is not
built: the source node's configure: answers 0 and nothing comes after it (no frame rates, no buffer pools, no start): the still
image's sensor raw output goes to the software ISP of the photo pipeline, which takes compressed Bayer frames the stream does
not have.

    camera-resources.py [--tree TREE] SYSTEM-IMAGE MODEL-DIRECTORY OUTPUT-DIRECTORY

Every file of /System/Library/PrivateFrameworks/CMCapture.framework/MODEL-DIRECTORY in the system image (read with the tree's
tools/apfs/apfs.py), its property lists with the keys below changed; the result is OUTPUT-DIRECTORY/<the file>, to go into the
small image as /cmcapture/MODEL-DIRECTORY, which init binds in place of the directory of the volume (init/init.c).  The directory
of the volume must have files alone: the bind shows the staged one in its place.  TREE: the kernel's tree, where tools/apfs is
(default: build/hakios-xnu-kernel beside this repository's root).
"""
import argparse
import collections
import pathlib
import plistlib
import re
import subprocess
import sys

PLACE = '/System/Library/PrivateFrameworks/CMCapture.framework'

# What claims the ISP of an iPhone or its ANE, and is turned off where it is found.
ISP_FEATURES = (
    "SmartStyleRenderingSupported", "SemanticRenderingSupported",
    "softISPSupported", "ConfigureForSoftISPSupport",
    "SWFRSupported", "DigitalFlashSupported", "DigitalFlashRawNightModeSupported",
    "ConfigureForDigitalFlashSupport",
    "DeepFusionSupported", "DeferredPhotoProcessingSupported",
    "LearnedFusionSupported", "LearnedNRSupported", "LearnedHRNRSupported",
    "StillImageGGMSupported", "SISSupported", "SushiRawSupported",
    "VideoSTFSupported", "VideoSTFMetadataEnabled", "VideoSTFMetadataSupported",
    "ConfigureForDepthDataDelivery", "ZeroShutterLagWithDepthSupported",
    "PortraitAutoSuggestSupported", "PortraitAutoSuggestEnabled",
    "BackgroundBlurSupported", "BackgroundReplacementSupported", "ReactionEffectsSupported",
    "StudioLightingSupported",
    "StudioAndContourPreviewRenderingSupported", "StagePreviewRenderingSupported",
    "ZeroShutterLagSupported", "IrisSupported", "IrisVideoStabilizationSupported",
    "smartCameraSupported", "LensSmudgeDetectionSupported",
    "geometricDistortionCorrection", "geometricDistortionCorrectionForSmartCropEnabled",
    "IntelligentDistortionCorrectionSupported",
)
# What is taken out altogether.
OMITTED_KEYS = (
    "stillImageDepthDataType", "SupportedDepthDataFormats",
    "DepthDataFormats", "DepthCompanionFormat", "DepthDataDeliveryConfigurations",
    "MonocularStreamingDepth", "PortraitAutoSuggest",
    "PortraitSceneMonitoringParameters", "PortraitSceneMonitoringParametersByZoomFactor",
    "PersonSemantics", "SWFRVersion",
    "ColorConstancyVersion", "ColourConstancyParameters",
    "SmartStyleRenderingVersion", "SemanticRenderingVersion",
    "SemanticDevelopmentVersion", "SubjectRelightingPreviewVersion",
    "SupportedSemanticSegmentationMatteURNs",
)


def without_isp_features(value, turned_off, omitted):
    """The value with every key of ISP_FEATURES it has made False (counted in turned_off) and every one of OMITTED_KEYS taken
    out (appended to omitted); in the lists too."""
    if isinstance(value, dict):
        wanted = {}
        for k, v in value.items():
            if k in OMITTED_KEYS:
                omitted.append(k)
                continue
            if k in ISP_FEATURES:
                if v is not False:
                    turned_off[k] += 1
                wanted[k] = False
                continue
            wanted[k] = without_isp_features(v, turned_off, omitted)
        return wanted
    if isinstance(value, list):
        return [without_isp_features(v, turned_off, omitted) for v in value]
    return value


def files_of(apfs, image, place):
    """[(name, is a directory)] of a directory of the image, by the tree's apfs.py ls."""
    listed = subprocess.run([sys.executable, str(apfs), 'ls', str(image), place], check=True,
                            capture_output=True, text=True).stdout
    names = []
    for line in listed.splitlines():
        parts = line.split(None, 4)
        if len(parts) < 5:
            continue
        names.append((re.sub(r'\s*\[decmpfs \d+\]\s*$', '', parts[4]), parts[0].startswith('d')))
    return names


def read_file(apfs, image, path):
    return subprocess.run([sys.executable, str(apfs), 'cat', str(image), path], check=True, capture_output=True).stdout


def stage(apfs, image, model, output):
    place = PLACE + '/' + model
    names = files_of(apfs, image, place)
    if not names:
        raise OSError('no files in %s of %s' % (place, image))
    if any(is_dir for _, is_dir in names):
        raise OSError('%s has a directory in it: the bind would hide it' % place)
    output.mkdir(parents=True, exist_ok=True, mode=0o755)
    for name, _ in names:
        data = read_file(apfs, image, place + '/' + name)
        if name.endswith('.plist'):
            value = plistlib.loads(data)
            turned, omitted = collections.Counter(), []
            wanted = without_isp_features(value, turned, omitted)
            if turned or omitted:
                data = plistlib.dumps(wanted, fmt=plistlib.FMT_BINARY)
            print('%s: %d turned off (%s); %d taken out (%s)' % (
                name, sum(turned.values()), ', '.join('%s x%d' % kv for kv in sorted(turned.items())) or 'nothing',
                len(omitted), ', '.join(sorted(set(omitted))) or 'nothing'))
        target = output / name
        target.write_bytes(data)
        target.chmod(0o644)
    return len(names)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('--tree', type=pathlib.Path,
                        default=pathlib.Path(__file__).resolve().parents[1] / 'build' / 'hakios-xnu-kernel',
                        help='the kernel\'s tree, for its tools/apfs (default: build/hakios-xnu-kernel beside the repository)')
    parser.add_argument('image', type=pathlib.Path, help='the system volume, an APFS image')
    parser.add_argument('model', help='the directory of the identity under CMCapture.framework (J410 for an iPad16,1)')
    parser.add_argument('output', type=pathlib.Path, help='where the staged directory is written')
    args = parser.parse_args()
    try:
        count = stage(args.tree / 'tools' / 'apfs' / 'apfs.py', args.image, args.model, args.output)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, 'camera-resources.py: %s\n' % error)
    print('camera-resources.py: %s of %s: %d files staged in %s' % (args.model, args.image, count, args.output))


if __name__ == '__main__':
    main()
