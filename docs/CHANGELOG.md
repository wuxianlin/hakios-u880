# The changelog of the port

The port's entries as they were written into the tree's CHANGELOG.md (kept out of the patch series: a change of upstream's
changelog is no feature), newest first, as they are in the tree's.

- **The CI with an 11.5 GB image: the disk's order, theos pinned, the image's manifest -- and the run's output is its
  artifact (2026-12-24, the repository's workflow; run 51485797726).**  The first run of the whole image built it (20.9
  minutes for the step on the runner, 18 GB free before it and 3.8 after) and lost the disk making the zip: the unpacked
  IPSW was dropped in the background while the package was made, as it was with 5 GB, and 11.6 GB of zip did not wait for
  the dropping.  Now the dropping is waited for before the zip, and the zip goes once it is split (the parts are what the
  artifact carries, and its upload wants the room).  Theos, its toolchain and the SDK's repository were taken at their
  latest; they are pinned -- a commit, a release and its hash, named beside the IPSW's.  And `mkimage26.py` writes a
  manifest beside the image, every file's digest, which the run keeps as an artifact: the CI's image and a workstation's,
  of inputs thought the same, came out with two identities (B4AE1B25-... and 668B7CE4-...), and nothing said which file --
  TrollStore's application was built again with the CI's theos and was the same; the manifests will say.
  No GitHub Release is made any more (the owner's decision): the pre-release `ci-latest` of a dispatch and the Release of a
  tag are gone from the workflow, and the image job's output is its artifacts: the zip in parts of 1900 MB, an artifact
  a part (`hakios-u880-image.00`, `.01`, ...: the order of a run's artifact's entries is not promised, and of the parts of
  one zip it is everything), and `hakios-u880-image.text` with HOW-TO-JOIN.txt and SHA256SUMS -- uploaded as they are, the
  run before's gone first (the artifacts' storage is the account's, and one build is 11.6 GB; where the quota is spent
  the upload fails, and the job fails with it).  The system image is in no cache: 11.5 GB is more than a repository's 10 GB in
  `actions/cache`, and an entry of the image's size would turn the kernel's, the UEFI's and the GPU's out at every save and
  be turned out by theirs; every image run builds it.  `tools/unzip-stream.py` reads a zip's entries out of a byte stream
  that cannot be sought in -- a zip in parts, a part fetched at a time and never kept --, which is how an 11.5 GB image is
  taken off an artifact by a machine that has not the room for the parts beside it.
- **The CI: what is slow kept in caches by what it is made of, and what needs nothing of each other done at once
  (2026-12-23 and 24, the repository's workflow; the runs are named).**  The image job took 69 to 70 minutes on a runner of
  the private repository -- 2 cores and 8 GB of memory (51141214914, 51223860084; 51383036781, the workflow before on the
  tree this entry is written on) --: the kernel 8 to 11, built once more by the kernel job of the same run; the IPSW fetched
  after it and unpacked, 11; the GPU's user space 13 to 19; the system image 10 to 13; the package and the release 8.  Now
  four caches in `actions/cache`, each keyed by what its thing is made of: the kernel's tree as `kernel/build.sh` assembles
  and builds it, with its dependencies (`kernel/`, the board's two files, the container's recipe: the kernel job saves it
  and the image job restores it); the UEFI's tree, as before; the GPU's user space, by the part of the tree it is made of
  and not all of `kernel/` (a change of a driver's does not touch it; the validation corpus of metal2vulkan is not kept);
  and the system image itself, by everything `mkimage26.py` reads and named in the workflow in a plain list (our jobs,
  TrollStore's application, its own sources and the writer's, stage0's with the cross compiler's) -- the same inputs give the
  same bytes on any machine (a system image built on a workstation and one built by the CI: one sha256), so the cache gives
  what the build would.  A tree put back is verified and not rebuilt, which took two things: `.github/epoch.sh` dates what a
  run fetches at its start (theos, the tree's checkout, the container's headers) to the epoch, because make, ninja and cargo
  go by files' times and on a fresh runner the toolchain is newer than everything restored (a kernel's tree put back was
  compiled again whole: 1034 files, for the same bytes); and `tools/gpu/build.sh` writes a file again only where it differs
  (the bridge's three `.air` fixtures, the files of hakios-drm in Mesa's tree: the bridge was linked again by its LTO, nine
  minutes, for the same bytes).  What needs nothing of each other goes on at once (`.github/background.sh`): the runner's
  disk freed and the IPSW fetched from the first minute (to six tries, each from where the one before ended: the line is
  reset at times); the IPSW unpacked and its dyld cache through pacstrip under the UEFI and the kernel; the loader and the
  libraries while the cache is pacstripped; the unpacked 25 GB dropped while the package is made.  The disk of a runner is
  the narrower limit: 13 to 16 GB free as it comes (13 on Azure's, 16 on AWS's), 32 GB of software nothing here uses deleted,
  and at the unpack's fullest a gigabyte to spare -- so the IPSW goes the moment it is unpacked and not when the step that
  goes on to pacstrip has ended, the dyld cache as Apple packed it goes when pacstrip has its copy, the GPU's tree is
  restored only after the unpack, and pacstrip's cache is dropped before the system image comes from its own.  The memory is
  the other: the bridge's link-time optimisation took 7.6 GB of the runner's 8 and 2.1 GB of its swap, and twice the runner
  was lost with "a shutdown signal" and no word of why -- where the GPU's user space is built from nothing, 4 GB of the disk
  are swap until it is done.  Measured: 55.5 minutes where the GPU's user space and the system image are built from nothing
  (51389325734), and 47.0 where all four caches answer, on the slowest of the runners met, whose unpack alone took 22
  (51409533539) -- there the GPU's four steps 1.1 minute (20.0 from nothing on a runner of the same kind), the system
  image's 2.4 (12.8), the kernel's seconds --, and by the same steps 22 to 27 on the others; the kernel job of a push 5.1
  minutes, where it was 9 to 12.  The images are what the workflow before made of the same tree: by every size and count
  its log has, by the identity of the system volume's content (081071AD-0A69-5BA9-85FA-9CBB4447C8CA in both), and among the
  runs of this workflow, seven sha256 for seven between a run that built from nothing and one that took the caches.  Two
  things are to be known of a cache: it is looked up by its key and by a version hashed of the paths of its step, so a change
  of either builds from nothing; and the caches are a branch's own, so the first run on `main` after a merge builds from
  nothing.
- **NativeMetal is the road a boot takes (2026-12-27, the Alldocube U880).**  The owner's decision, after a day on it: the torn
  last frames gone (FastSync off), what a boot compiles kept for the next (the first wake 0.16 s, the camera daemon idle),
  films and the preview in colour.  The board's boot arguments name it -- `metal_plugin=NativeAdrenoMetal` beside `metal=1` in
  the defconfig the repository keeps --, and tools/boot-image.py leaves the argument out where the bundle was not built under
  $OBJ (a tree without `docker/build.sh gpu native`): then the tree's own plug-in is the road, as before, so every image
  boots; `--boot-arg metal_plugin=HakiosMetal` asks for that one by name.  The CI's images have the bundle (its image job
  builds it).  Not solved on it: in the turned layout some glyphs' strokes are broken (the entry under Fixes); scrolling was
  not verified on it by eye.

- **The system booted on NativeMetal (2026-12-24, the Alldocube U880, runs 947, 949 and 951; 948 and 946 the controls).**  The
  small image and the system volume of run 946, with one argument more in the boot image's: `metal_plugin=NativeAdrenoMetal`,
  beside the board's own `metal=1` (`BOOT_ARGS="--boot-arg metal_plugin=NativeAdrenoMetal" docker/build.sh image ... boot`,
  tools/boot-image.py's `--boot-arg`; the rest of the board's arguments as they are: `metal_m2v=1`, `metal_procs=` and
  `metal_hide=` are read by HakiosMetal's plug-in alone, and may stay).  The kernel's IOAcceleratorES named the plug-in, and
  every process that asked Metal was given a device -- the window server, SpringBoard, iconservicesagent and cameracaptured by
  the plug-in's own lines, and the widgets' renderer by the kernel's; none of them dead at the end --; 1505 submissions in the
  first of the runs, none refused while the GPU was the system's, no fault and no recovery.  Seen.  Run 947, a system
  volume's first boot (its icons being made) and an application of the repository's own opened in front: HapticsTest drawn
  entire, every control of it, the status bar right.  Run 949, the home screen in front: every icon, the calendar, the clock
  and the Notes widgets, the dock, the widgets animating.  What the system's drawing used: the window server's render passes (two
  draws each, at the panel's size; 42 frames a second while moving at the boot), the icons composed by iconservicesagent (2 to 114
  draws, three colour attachments), 12 IOSurfaces taken by their IDs as the kernel's buffers, that it knows what is drawn into
  them, compute pipeline states for the window server's blurs, 26 of the camera daemon's libraries stitched one function at a
  time and 3 of iconservicesagent's.  Not for the camera: four render pipeline states of cameracaptured's refused (two colour
  attachment formats) and three compute ones (kernels the compiler would not).  The processor's time -- the kernel's count of
  each process's, in samples of 10 s, the second half of each run --: with a still picture in front (947 against 948, the
  same jobs on HakiosMetal) the window server took 501 against 371 ms in 10 s on average, medians 300 and 236, and the
  kernel 1388 against 1343 -- no difference to see; with the widgets animating (949 against the second half of 946: one run
  against one run, their first halves differing) the window server took 1592 against 2532 ms in 10 s, medians 1556 and
  2537 -- about 1.6 s against 2.5 s --, the kernel 3027 against 3363, and the display's own count the same: 13.2 frames a second
  in both.  Not exercised: scrolling, the lock screen, the cameras and films, many applications at once, a long run's memory.
  Found in the two runs:
  buffers of the window server's own, at addresses a surface let go long before had covered, were asked of the kernel as that
  surface and refused (947: fourteen, as surface 37; 949: eleven calls, as surface 10 -- a note of the transport's had outlived
  its surface).  Mended in the transport -- a note is used from its base alone and lives as long as the buffer imported by it,
  and a kernel that says it has no such surface has the caller's pages --; run 951, the system booted on the bundle made
  after it (the same jobs as 947's, nmtest's before them: its five steps and the frame PASS again): none of those lines.
  NativeMetal stays asked for by name.
- **NativeMetal, the other Metal driver, asked for by name (2026-12-23 and 24, the Alldocube U880, runs 927 to 946).**  A
  Metal driver written for the Adreno itself, UniXNU's ([UniXNU/NativeMetal](https://github.com/UniXNU/NativeMetal),
  BSD-2-Clause-Patent, at the commit `tools/gpu/native-metal/build.sh` names, with four patches of the port's beside it and its
  files over them): Apple's AIR, made of the shader source by Apple's own compiler service, to the Adreno's shaders by Mesa's
  compiler, and command streams of its own to the kernel -- no Vulkan, no Turnip, no metal2vulkan, the three the GPU's user space
  goes through today.  The kernel it was written for is UniXNU's; this one speaks Linux msm's requests through its GPU service, so
  between the two is a crate of the port's (`tools/gpu/native-metal/overlay/rust/backend-hakios-adreno7`) that answers NativeMetal's
  21 kernel calls on the HakiosGPU user client, whose protocol is not changed; the numbers that are the Adreno 732's and not the
  740's (half the GMEM, three CCUs, five registers) are a patch of the port's.  The kernel's part: with metal=1 its IOAcceleratorES
  names either plug-in, HakiosMetal's or NativeMetal's, as the boot-arg `metal_plugin=` says (HakiosMetal's without it), and
  setProperties takes either pair, so a running system is switched without a boot (`metal_props on NativeAdrenoMetal
  NativeAdrenoMetalDevice`: the processes that ask Metal from then on load it).  The bundle is not in an image made without it
  (the CI's has it since 2026-12-26: the image job builds it after the GPU's user space, under build/gpu with it, and its
  checks look for it on the system volume):
  `docker/build.sh gpu native` builds it (build/ios27/obj/NativeAdrenoMetal.bundle), and the system image, made again, carries it on
  the system volume itself (`darwin/tools/mkimage26.py`: /System/Library/Extensions/NativeAdrenoMetal.bundle, where Metal opens it;
  the small image has no room for both plug-ins: with them its payload was 68760840 bytes, and the loader takes 66060288 over USB).
  `nmtest`, built by name (`tools/gpu/native-metal/build.sh nmtest`), draws through Metal's public API alone, step by step, each
  said on stderr.
  Seen.  Runs 927 to 931: the pair taken by `metal_props`, the bundle loaded by Metal's discovery, and
  `MTLCreateSystemDefaultDevice()` nil with not one line of the plug-in's -- the transport's first call of IOKit looked for the
  GPU's service through a port of nobody's where IOKit takes its default (kIOMainPortDefault, 0; read in 27.2's IOKit: a value that
  is not 0 is used as it is).  A probe of the port's own ended by signal 11 at the same time, by its own second release of the
  receiver of its call to the plug-in's init.  Mended: the GPU's being found and opened is one function over the calls of IOKit,
  tested on the build host against a model of them, and it keeps its last error for the plug-in to say.  Run 934, with the
  diagnostic bundle (each step of a device's making on stderr): every line from the bundle's loading to "device: made: ... handed to
  Metal", and `MTLCreateSystemDefaultDevice() = NMV2MetalDevice`; the kernel asked what the GPU is: chip 0x43030b00, GMEM 1572864
  bytes; the system's _MTLDevice: 56 ivars, an instance of 656 bytes, its limits struct at 8, 46 fields of it filled (264 bytes).
  Runs 941 and 942, nmtest (`nmtest --timeout=30`, after the switch): the device -- NMV2MetalDevice, named for a 740 as the plug-in
  names every chip but a 750; Apple1 to Apple3 and Common1 to Common3 answered yes, Apple4, Apple5 and Metal3 no.  A buffer of 16384
  bytes written and read by the processor through its mapping, then copied by the GPU: the first submission through the plug-in's
  command streams and the transport to the kernel's MSM_GEM_SUBMIT ("submit #1 rc=0"), 7.6 ms and 14.6 ms from commit to done, the
  4096 words the original's.  A render pass clearing 64x64: 1.2 ms and 1.3 ms, the pixel (32, 32) read back B 191 G 128 R 64 A 255,
  the clear colour to a byte.  Step 4 failed: `newLibraryWithSource:` answered "domain MTLLibraryErrorDomain code 3: error: invalid
  value 'metal16640.0' in '-std=metal16640.0'" -- the plug-in had reached Apple's compiler ("MTLCompiler init
  path=/System/Library/PrivateFrameworks/MTLCompiler.framework/Versions/32023/MTLCompiler"), which refused the -std: the plug-in
  takes a language version apart as major and minor for it, and the port's header that stands in for what the 16.5 SDK has not of
  Metal's had guessed MTLLanguageVersion3_1 as 0x41000000, where the SDK's own constants are (major << 16) + minor.  Mended, (3 <<
  16) + 1 (the plug-in's own test asks `-std=metal3.1` of it; the value is nowhere handed to the system's Metal, only printed into
  the -std), and the plain bundle built again.  In 941 nmtest had printed every object of its own as "@" -- its printf given a
  format of Cocoa's: mended; and `--only=6`, which ran step 1 alone and said PASS, now makes the command queue where it is wanted
  and counts a step asked for and not run as a failure.
  Run 944, the plain bundle made again with the mended header: the device, the copy (169 ms) and the clear (153 ms, its pixel right)
  -- the first boot of a new image, its icons being made; 7.6 and 1.2 ms in 941 --; step 4: the library compiled from source in
  6063 ms -- Apple's front end to AIR, the bundle's Mesa to ir3: the compiler's first use on the tablet --, the pipeline state in
  11 ms, 4096 threads dispatched in 0.4 ms, the 4096 values read back i * 3 + 1.  Step 5: its library in 22 ms, the pipeline in
  3 ms, a triangle committed and done in 0.6 ms, and the centre pixel the clear's blue, not the triangle's red; then nmtest ended
  by signal 11 in Metal's own code (a load from a second argument that was no pointer: 0x30), under two frames of nmtest's: not
  read yet.  `nmtest --only=6`, a frame at the panel's size: an IOSurface-backed texture of 1488x2266 (the kernel given the
  IOSurface by its ID), cleared to green in 17.7 ms, the pixel right by getBytes: and in the IOSurface's own memory, and the
  picture put on the panel by the kernel's copy.
  Both faults of step 5 in 944 were the test's own: the centre pixel of its first triangle lay exactly on the triangle's edge (a
  rasterizer leaves a pixel-centre on the line to the clear: not a fair pixel to ask for), and the line after gave TEX - 1, 63, to
  a %s of printf, which ended the process in libc's strlen -- under frames that read as the cache's, and so were taken for
  Metal's.  Mended: a triangle of a third of the square, the count of its pixels said first, say() declared printf's so that
  the compiler checks every call, and --vs=1 (the vertex function holds the positions itself: a vertex fetch from a vertex
  shader apart).  Run 945: "768 pixels the triangle's red, 3328 the clear's blue, 0 other; the red from (8, 17) to (55, 47)" --
  as the geometry puts them --, with the positions read from a buffer and with linear textures alike; its eight pixels of
  orientation were asked on the axis, where the triangle is the triangle's at both ends: mended to be asked left of it.  Run
  946: every step PASS -- the device, the copy (10.3 ms), the clear (1.7 ms), the compute (the library in 5018 ms, its 4096 values
  right), the draw (the library in 15 ms, the pipeline in 4 ms, the triangle in 0.7 ms: 768 pixels, "drawn as Metal has it up:
  its base below its apex"), and, asked again by name, the positions held by the vertex function (the library in 93 ms, the
  same 768 pixels), linear textures (the same), and the frame on the panel.  Not yet: the system's own drawing on NativeMetal.
- **TrollStore, the application installer, in the images (2026-12-23, the Alldocube U880, runs 932 to 940).**  An application of the
  user's comes in by the launcher ("The user's applications, taken into the system at every boot", below): with the
  computer, before the boot.  To install one on the tablet itself, from
  its own screen, the images carry TrollStore ([opa334/TrollStore](https://github.com/opa334/TrollStore), MIT -- here
  [iola1999's branch](https://github.com/iola1999/TrollStore), which follows iPadOS 26 and keeps the first generation's interface, at
  the commit `tools/trollstore/build.sh` names, with two patches of the port's beside it: one makes it compile with the container's
  clang, "initializer element is not a compile-time constant" on a dictionary literal; the other has an installed application registered
  with 27.2's LaunchServices, whose `registerApplicationDictionary:` answers NO, so its databases are built anew instead, as
  `/hakios/bin/apps` has it).  It is built of this repository as the port's own programs are (`tools/trollstore/build.sh`: fetch,
  helper, app, sign; `tools/ios-build.sh`'s step `trollstore`, after `gpu`): `TrollStore.app` goes into the system volume's
  `/Applications` (`darwin/tools/mkimage26.py`), where LaunchServices finds the system's applications when it builds its databases, and
  its root helper `trollstorehelper` into the small image's `/hakios/bin` (`darwin/userland/root26-darwin.sh`: 49152 bytes more, of
  the 1.2 MB the payload has to spare), for a job or a shell as root.  A copy of the helper is in TrollStore's own bundle, and that is
  the one it starts when it has work for it -- as root by a persona spawn (`Shared/TSUtil.m`: `spawnRoot`, with the entitlement
  `com.apple.private.persona-mgmt`, which the kernel's patch asks no persona of and allows to a task whose signature says it).  It has
  no launchd job of its own, and none is made for it: the reference port's is for a bundle in a directory LaunchServices does not scan,
  and its command reads two paths of that port's.  What it installs is a decrypted bundle: an `.ipa` opened in Files and shared to it,
  or given as `apple-magnifier://install?url=...`.  An application as the App Store delivers it is encrypted for FairPlay, which runs
  only where Apple's FairPlay kexts are, and the reference port's conclusion stands: neither Apple's FairPlay nor the App Store's own
  login is to be reproduced.  The licences of what a release carries that is not its own are in NOTICE.md.
  Seen.  Run 932: the helper from a job as root, `/hakios/bin/trollstorehelper install`, "[installApp] replacing existing app with new
  version", returning 0 after 21 s.  Run 933: the kernel's answer to the persona spawn, asked by a program of ours -- mobile, with that
  entitlement: its child uid 0.  Those runs and 935 to 938 opened a copy the launcher's archive had taken in as a user's application
  (a build of the morning, the same bundle identifier, at a container's path), not the system's own: LaunchServices answered the
  identifier with it.  That was seen in 939, where the archive no longer carried it: `apps` took it out at the boot, and the list said
  `com.opa334.TrollStore  TrollStore  System  /Applications/TrollStore.app`; `apps open` started it from there (`ps`:
  /Applications/TrollStore.app/TrollStore).  Launched by the URL, TrollStore fetches the `.ipa` (the host's server saw it every time)
  and asks first -- an alert with the application's name, identifier, version, size and capabilities, "Cancel" and "Install" (its
  setting "Show Install Confirmation Alert", 0 by default: always).  A job's touch did not answer that alert in 938 to 940 -- a tap of
  60 ms at 12 s; taps at 20, 30 and 40 s; presses of 300 ms and of 1200 ms; a touch still for 150 ms with its samples --, where the
  same touches work on a button of an application (run 912); whether a finger's does was not seen: the owner's to try.  The setting
  answers it for a job: with `installAlertConfiguration` 2 in TrollStore's defaults -- the suite named by a path under its home
  (main.m: `trollStoreUserDefaults`), the data container MobileContainerManager made for it as a system application's, under
  /private/var/mobile/Containers/Data/Application --, written as mobile through cfprefsd, the same URL again in 940 installed without a
  question: TrollStore started the helper in its own bundle as root, and 45 s later the helper's list had `org.hakios.tabtest2
  /private/var/containers/Bundle/Application/.../TabTest2.app`, `apps list` had it as User, and `apps open` started it (FrontBoard:
  1; the picture at the end of the run: its window on the panel).
- **The second application no longer ends backboardd where CoreAnimation draws with its software renderer (2026-12-23, the
  Alldocube U880, runs 913 to 927).**  Where the window server has no Metal renderer -- a boot with gpu=0, or an image without
  the Metal plug-in: the local builds of runs 913 to 926 had lost it, which was not seen until 927 --, a second application
  opened after backboardd's start ended backboardd -- never the first, whichever it was -- by an assertion of QuartzCore's own: "Assertion failed: (found != slist->end ()), function push_surface, file ogl-context.cpp, line 1309", backboardd
  by signal 6, and RunningBoard ends SpringBoard, its extensions and the applications in front: the owner saw the screen go black
  and the home screen come back.  Seen in 835 with the home screen's own animation while the GPU's bring-up was wrong.
  What it is (runs 924 and 925, a probe in the not-found path, a page of QuartzCore's text replaced in backboardd): the window
  server renders the display's context -- the first made, of QuartzCore's client class -- by the software renderer into a new
  IOSurface, a snapshot; a layer of it more than thirty deep is drawn into a surface of its own first (QuartzCore+0x17d228: an
  IOSurface made and locked, and a CA::Surface of its memory made by the context's QuartzCore+0x2e539c: base address, bytes per
  row, width, height, flags 0xf -- add_surface is never called on it --), and that surface is pushed: CA::Context::push_surface
  (QuartzCore+0x7b83c) asserts that a pushed surface is in one of the context's two lists (its transient one held the two
  surfaces of the frame around it), and this one is in neither.  The renderer that made it lets it go itself: nothing of it
  waits in a list.
  Found by halving the window's elements first (914 to 916: a tab bar alone, a PSListController in a tab, a toolbar at the
  bottom ended it; the iPad's own layout, a navigation controller alone and a blur anywhere did not), which was the order of
  opening in disguise (917 to 920: each that "ended it" was the second application of its backboardd, each that "did not" the
  first, or the first after a restart).
  What is done: libhakios.dylib in backboardd (userland/userland/src/inject.c, push_surface_as_found) makes the debug function
  the not-found path calls before its assert (QuartzCore+0x7b8f0's, +0x29642c) go into a stub with push_surface's registers; a
  surface of the kind above (flags 0xf, a base address, no texture, no next) is taken as found -- the stub returns to where
  push_surface goes on once it has found the surface --; anything else is as it was, the assert included.  The page of the text
  cannot be made writable here (921: vm_protect's copy answers success and the page is gone), and the 16.5 SDK's mach_vm_remap
  has not the inheritance argument the kernel of 27.2 asks (922, 923: MigTypeCheck's 0x1000000a): the page is read into memory
  of the task's own, patched there, its place taken by vm_allocate(VM_FLAGS_OVERWRITE) and filled back at once, in backboardd's
  initializers, before its other threads are started (924 on; 924's two deaths of backboardd were the probe's own, a function
  of IOSurface called on a field that was not a pointer).
  Seen: run 925 (the probe linking the surface): backboardd lived through the second, third and fourth applications; run 926
  (the fix itself, no probe): "hakios: CoreAnimation's push_surface: a surface of the software renderer's, in none of the
  context's lists, taken as found" once, at the second application's window, and TrollStore, TabTestI, TrollStore, TabTestI
  opened one over another with backboardd's one life.  Run 927, the plug-in's bundle in the small image again but with no
  GPU's user space behind it (no device: Turnip's library was missing with it), and run 929 with all of it (tools/gpu/build.sh's
  every step: HakiosMetal's device Turnip's Adreno 735 under metal2vulkan, the plug-in's 372 lines of backboardd and
  SpringBoard): TrollStore then TabTestI, the second's window shown, and this path not taken once.  So this was never the
  release's: its images are made with those steps.  A clean $IOS/obj without them makes an image whose window server draws with
  the software renderer, which is how 913 to 926 went, unseen until 927 said the plug-in had made no device.
- **The user's applications, taken into the system at every boot (2026-12-23, the Alldocube U880, runs 887 to 912).**  The launcher
  of the hakios-u880 repository puts the applications its user gives it (`hackios.py install`: an .ipa or a .app) with the tablet's
  own files for /fw, under `apps/` of the archive of `/data/hakios/fw` -- no image carries one, and the system volume is read
  only --, and three things of this tree take them in.  `drivers/board/tablet_fw.c`: /dev/hakios-tablet-fw gives the archive to
  read whole (the files of /fw alone are indexed: what is under apps/ is not theirs), and the archive may be 1 GB (TABLET_FW_MAX).
  `userland/userland/src/apps.m`, /hakios/bin/apps, the first job of the list (`apps restore &`, in the background; built by
  root26-darwin.sh and signed with apps.entitlements): the bundles are taken out of the archive under /private/var/tmp (the image
  has no tar: each entry is read from where it lies in the archive); MobileContainerManager makes each its application's
  container (/private/var/containers/Bundle/Application, where iPadOS keeps an application of the user's) and a data one; the
  bundle is copied in; LaunchServices' databases are built anew (_LSPrivateRebuildApplicationDatabasesForSystemApps:internal:user:),
  which finds it there -- lsd's transaction log: "registering app bundle ... Registered bundle status = success" --, asked again
  every 5 s while LaunchServices does not know it yet, two minutes at most; then the icon cache is dropped and the notifications
  posted.  What answers nothing on 27.2, each tried: registerApplicationDictionary: (NO, of every shape: it is not needed),
  installApplication:withOptions:error: (NSOSStatusErrorDomain -4), a bundle under /private/var/staged_system_apps (no scan
  looks there), MobileContainerManager without the entitlement container-manager (MCMErrorDomain 55).
  `kern.exec_inject` (kernel/patches/0006-bsd-process.patch): the word @apps of a group names every program started from an
  application's bundle in /Applications or under /private/var -- the system's two hundred without being named in etc/inject.conf
  (1301 bytes where 4 KB were nearly full), and the user's with them --; not /System's (SpringBoard is a bundle too, and is
  named where it is meant).  What apps took in it writes down (/private/var/db/hakios/applications, a line an identifier,
  kept by the kept volume): one on that list that a boot's archive does not carry is taken out of the system at that boot --
  its bundle out of its container, the data of its data container --, which is how one taken out of apps/ goes; an application
  taken in another way is not on the list, and is not looked at.  Seen, run 919: TabTest2 left out of apps/ -- "apps: org.hakios.tabtest2: taken
  out of the system: this program took it in, and the archive of this boot does not carry it", "3 applications of the user's taken
  in, 0 not known to LaunchServices, 1 taken out" -- and the list of the boot before, four identifiers, read again.  Seen: `apps list` -- "org.hakios.hapticstest  Haptics  User  /private/var/containers/Bundle/
  Application/4DA38CA4-.../HapticsTest.app" --, `apps open` -> 1 and FrontBoard launches it with DYLD_INSERT_LIBRARIES of ours;
  run 912, the launcher's own way (install, put: "/data/hakios/fw: made, 401408 bytes ... the network to join and 1 application
  of yours"): the application's window is shown, and each of the nine buttons a job taps asks its feedback, played on the motor by
  libhakios-haptics ("asked an impact, style heavy -> 90 on"; "haptic: play 4: ... the motor after 98 ms").  Run 913: three
  applications of one archive of 86704128 bytes -- the test program, MAME4iOS 2022.5 (an .ipa of its GitHub release: arm64, a
  44 MB executable, bundles and storyboards in directories of its own), and an application installer --, 125 files taken out and
  each taken in, on the home screen with its own icon; MAME4iOS opened by FrontBoard: dyld loads it, our libraries are in it, its
  UIKit is up and its surfaces are made (MiniIOSurface: opened by MAME4iOS).
  The second application opened after backboardd's start ended backboardd by an assertion of QuartzCore's own, CA::Context::
  push_surface (a surface pushed that is in neither of the context's lists), in 913 to 920 -- in images that had no Metal
  plug-in, as was found in 927 --: the account, and what was done, are in the entry above this one (926: four applications
  opened one over another, backboardd's one life).  The installer's helper
  from a job, as root, does its work (913: it installed an .ipa).
  The account of the taking out (913 to 919), for whoever meets the like: nothing was ever taken out, for the list was never
  written -- ours_write had make_directories() make every directory of the list's path, its own name among them, so
  /private/var/db/hakios/applications was a directory, and writeToFile answered "Is a directory" (NSPOSIXErrorDomain 21) into an
  error nobody looked at; thought a matter of timing first (the taking out was moved after LaunchServices' rebuilding: no
  change).  Found in 917 by saying the write's outcome; the directory is removed where it still is one.
  The account of 887 to 911, for whoever meets the like: every program of the user's ended by signal 11 in dyld, at its link
  editor's table (far = the executable's __LINKEDIT + 0xc, as the report's x3 = the chained fixups' size agreed): its last page
  held the file's first bytes, for take_out read each piece after the first from the archive's start again (a file of more than
  one bufferful: the test programs were 69376 and 70880 bytes, one bufferful 65536).  Ruled out on the way, each by a
  controlled run: our libraries (902, 907, 908), the code directory's version (ldid's says 0x20400 with the 0x20100 layout:
  harmless -- 903, 908), the memory file system (904), `.app/` in the path (909), the launching by FrontBoard (899), the file's
  being looked at by LaunchServices (911).  (The crash report's pc is where the thread stood when its signal was noticed, an
  `eor` in dyld's SHA-512 each time: not the faulting instruction.)
  Not yet: the archive stays in the kernel's memory for the run, and its applications again in /private/var (the kept volume's):
  an application of 300 MB costs 600 MB until the kernel is told to give the archive's applications back.  And an application as
  the App Store delivers it (encrypted for FairPlay) runs only where Apple's FairPlay kexts are.
- **UIKit's feedback on the kernel's motor, where iPadOS would play none (2026-12-23, the Alldocube U880, runs 874 and 879 to
  882).**  The tablet has a vibration motor -- a PMIC's vibrator-LDO (`drivers/board/haptic_ldo.c`; boot-arg `haptic=3`, the
  defconfig's now, makes `/dev/hakios-haptic`, which every process may write) -- and is an iPad to Darwin (iPad16,1): no iPad has a
  motor, so UIKit plays no haptic of its own.  What makes it play them is the device tree's `/product/haptics`, and with that node in
  an iPad's tree Apple's VirtualAudio plug-in gives up its routes and the speaker is silent (Documentation/drivers.md, the haptics: no
  answering of its four questions gives both).  So the node is left out, and the feedback is taken one step above its engines:
  `libhakios-haptics.dylib` (components/haptics/inject_haptics.c; `darwin/userland/inj26.sh`), in SpringBoard and every
  application (etc/inject.conf), replaces -[UIFeedbackGenerator
  _playFeedback:withMinimumIntervalPassed:since:prefersRegularPace:atLocation:], to which the generators' feedbacks come: a
  pattern of times on and off is chosen, and a thread of ours writes it to the motor (loud writes every 10 ms for a time on; the
  kernel's shortest play is the stock's 50 ms).  The engines are not asked -- they would ask CoreHaptics for haptics the device has
  not --; AudioServicesPlaySystemSoundWithVibration is interposed (the sound as it was, the vibration's pattern the motor's).
  **What is asked.**  On this iPad the feedback object says nothing of haptics (874: no name, no category of haptics, no
  duration), and of an impact, a selection and a notification of the public API there is none at all: the last two come to
  _playFeedback: with nil, an impact stops before it (879, 881).  So what is played is chosen by what was asked of the generator,
  kept on it where it is asked and played from the hook where UIKit plays nothing: the type a notification was given
  (-[UINotificationFeedbackGenerator _playEventType:atLocation:]: 0 success, 1 warning, 2 error; UIKit's own 1000 to 1003 are the
  lock's and the unlock's, a tap), the keyboard's action (-[_UIKeyboardFeedbackGenerator _playFeedbackForActionType:withCustomization:]:
  a tick), an impact's style (impactOccurred and its five siblings; the generator's `_style`: light and rigid 50 ms, soft 55,
  medium 65, heavy 90), a selection (selectionChanged and its two: a tick); a continuous feedback is on until _stopFeedback: ends
  it.  Where the feedback object does say something -- a name or a category as "3DTouch" (the long press's), a duration -- that is
  taken.  Every method is found by its name and replaced only where its encoding is 27.2's (the start's line says which were
  taken); every getter of an object of a class not known is asked for first (878: a notification configuration has no
  hidFeedbackPatternName, and the unknown selector ended SpringBoard four times).  Seen: 874, the motor started 11 to 30 us after
  the first write, three plays in SpringBoard (a notification's at 60 s, two of the long press's), no new crash; 881, of
  hapticscheck's asks (the public API's every one) the notification's three rhythms, the tick of a selection and of the
  keyboard's twelve action types, each once in the log with its pattern; 882, the five impact styles (light 50, soft 55,
  medium 65, heavy 90, rigid 50 ms) -- and the end of hapticscheck by a recursion: two hooked selectors shared one original
  (each has its own now); 883, all of it in one run and no crash but the two daemons' of every boot.
- **A live send right is a use of its surface: the first picture of every film was the second's (2026-12-23, the Alldocube U880,
  runs 821, 875 and 878).**  The account was taken on 2026-12-21 (Documentation/drivers.md, "the first picture by the decode way"):
  mediaplaybackd made a surface for picture 0, raised its use count, made a port of it (the sample on its way to the reader) and
  lowered the count at once; the pool, asking IOSurfaceIsInUse, saw 0 and gave the surface to picture 1 while the reader -- which
  raises its own count some milliseconds after its lookup -- still held picture 0's.  Both decoders had it, and what was not known
  was what Apple's IOSurface counts there.  Its own header says it (IOSurfaceRef.h): "Any live mach ports created from an
  IOSurfaceRef implicitly increase the IOSurface's global use count by one until the port is deleted", and IOSurfaceIsInUse is the
  call a pool asks -- it reads the 64-bit use count of the shared page straight (IOSurfaceClientIsInUse of 27.2: `ldr x8, [x8,
  #24]; cmp x8, #0`).  MiniIOSurface counted the processes only.  Now `sendRights` is kept of a surface (`makeSendRight()` takes
  one, `IOSurfaceSendRight::free()` gives it back) and is part of what the clients read (`usesOf()`: the first category's count
  and the ports'), of the zero-use edge and of the idle count; a traced surface says when a port of it is gone.  Run 878
  (surftrace_of=mediaplay, vtcheck decode): "lowers use 0 by one: use 0/0, ports 1" -- the pool kept the surface --, "vtcheck
  raises use 0 by one: use 1/0, ports 1", "a port of surface 146 is gone: 0 live, use 1/0" (the port outlives the reader's raise, as
  the stock's count asks), and of H.264 and of HEVC "12 pictures read, 12 as they are to be: EVERY PICTURE OF THEM AS IT IS TO BE"
  (875: 11 of 12, picture 0 with picture 1's numbers).  The hardware decoder's first real decode in this repository is that of
  875: a session opened for 1280x720, the decode calls answered in 6 to 13 ms, and every picture from the second on bit for bit
  as ffmpeg decodes the film (mk-iris-stream.py's).
- **A join asked for from Settings on iPadOS 27.2: the request is read as 27.2 writes it, and joins (2026-12-22, the Alldocube
  U880, runs 864, 866, 869).**  The user chose the network and typed its passphrase; wifid scanned and asked ASSOCIATE (20) --
  in 656 bytes, where Darwin 16 asks in 592: IO80211.framework of 27.2 gives its two words of authentication 32 bits each,
  and everything after them lies four bytes further on (read out of `_performAssociation`: the name's length at 16, the key's
  kind at 68, the key at 76).  Read the old way, the lower word (1) was taken for the upper, and `set_join()` refused it three
  times as WPA with 802.1X.  Now the request is read as the layout its length says ("a join of 656 bytes, read as 27.2 writes
  it: a name of 4 bytes, any access point, authentication 0x1/0x8, a key of 32 bytes of kind 6"), and the station joined both
  of run 869's in a third of a second; the link came up and had an address.  The numbers of the kinds of authentication are
  27.2's too (`apple80211_authtype_uppertoStr`): 8021X (0x40) is refused with the enterprise kinds, FT_SAE (0x2000) with SAE's.
  DEAUTH (29), which wifid asks for as soon as the association's event has come, is answered (16 bytes: the version, the
  reason, the access point's address; nothing of a deauthentication is kept, so zeros -- IO80211 of 27.2 makes the word at 4
  DEAUTH_REASON and the six bytes at 8 DEAUTH_EA, and wifid reads a deauthentication only of the access point joined).
  **Settings said "failed to join" of the join that was up: the association's event was posted empty.**  IO80211 of 27.2
  reads the event (code 9) as 540 bytes: ten records of 52 (`JOIN_STATUS_SUBSTATE_INFO`: the access point's address,
  JOIN_STATUS_SUBSTATE_FLAGS, the AUTHEVENT/ASSOCEVENT/SETSSID/SUPPLICANTEVENT status and reason, JOIN_AGE_IN_MS, JOIN_RSSI),
  then two words, a reason (1000 to 1010 are Apple's own numbers of a join refused), the outcome as ASSOCIATE_RESULT numbers
  it and a flag saying the outcome is here rather than to be asked for; posted empty, it read past the event what it found.
  A join asked for as 27.2 writes it is told as 27.2 reads it now (`struct apple80211_assoc_event`: the access point joined at
  the start of the first record, the rest zeros, the outcome and its flag); one asked for as Darwin 16 writes it as before.
  (UniXNU-uke's WifiNet.cpp posts the same of 24A446.)  Every join is said by its shape, whatever the run's budget of lines.
  budget of lines.  `apple80211_test` builds again (the fake kernel's `thread_set_thread_name` was not declared) and has
  `join_as_27_writes_it` and `deauth`; what is said is looked for in the loader's log; its `capabilities` is the 23 bytes the
  iPad's wifid is answered: 22 of 22.
- **The network the radio joins can be the tablet's own file (2026-12-22).**  `board/wifi.c` read it from fw/network of the small
  image alone, which a release cannot carry (a network is its owner's): in the CI's releases the radio came up and waited to be
  asked.  `hakios_wifi_network()` takes the tablet's own file first (`board/tablet_fw.c`: what the launcher of the hakios-u880
  repository puts beside the image, in /data/hakios/fw), then the small image's; the log says which, and how long the name and
  the passphrase are, as before.  `wifi_driver_test`'s `network_of_the_tablet`.
- **Camera ended on each launch on iPadOS 27.2 (2026-12-22, the Alldocube U880, run 864): fixed.**  The hook that says what
  Camera asks its preview layer (`libhakios-camapp.dylib`, components/camera/src/inject_camera_app.c) printed, of a method
  with fewer than four arguments, the words of the registers that were not given: the walk of the method's type encoding came
  to its end with the count equal to the next place's, and took that place for an object -- `setSinkID:` said its argument
  twice, and on the fifth call the leftover word was read as a class: signal 11 in `object_getClassName`, on every launch.
  The same on 26.6.2, by luck not met (runs 544 and 545 were of it).  Two things are mended: the walk (`type_words.h`, with
  `workbench/type_words_test.c`) gives a place an argument only where the types reach it, and reads quoted classes, protocols
  and blocks as the runtime writes them; and `readable()` -- which asks the kernel whether a word can be an object's address
  -- no longer takes XNU's answer for a word outside the task's range, where `vm_read_overwrite` succeeds with nothing
  written (an empty copy: `vm_map_copyin_internal` makes a virtual copy of a range its map does not hold): the word is read
  twice, into buffers filled differently.
- **The tablet's own files for /fw (2026-12-22, the Alldocube U880's sensors).**  An image has what is every tablet's of a
  board; the registry of its sensors hub is each tablet's own (Android's hub wrote it of that tablet's chips and their
  calibration), and no release could carry it, so in a release the hub knew no sensor.  Now `board/tablet_fw.c` keeps such
  files for the run from a tar archive in a pinned file of userdata's that the liblp metadata names `hakios_fw` beside
  `hakios_var`: `board/ufs.c` reads it where it reads the data volume's file (`ufs_var=1`, `var_lp_parse` by the partition's
  name); `hakios_adsp_fw_file()` answers the tablet's own first, then the small image's, then the root's; `board/fastrpc.c`
  joins the names to its manifest (`manifest_whole`).  The launcher of the hakios-u880 repository makes the file (it reads
  `/mnt/vendor/persist/sensors/` off the tablet at `put`).  Seen on the tablet (run 863): the registry's files opened, and the
  hub's lookups answer the accelerometer (QST qmi8658, 50 Hz), the gyroscope, the magnetometer and the light sensor (JSA1130)
  -- more than the registry in the image had given at the first lookups.  `workbench/tablet_fw_test`: the archive as the
  launcher writes it, and what is refused of another.
- **`inject_files.mm`: the guard in DockFolderViewService on 27.2, and the search by the header (2026-12-22, the Alldocube U880).**
  On 27.2 (24B119) DockFolderViewService crashed 6 to 18 times a run in `TNode::GetNodeFromPath` as it had on 26.6.2, and the
  library was not in it: the kernel inserts by the executable's file name, and that program is
  `/Applications/DockFolderViewService.app/DockFolderViewService` (the file name is in the hakios-u880 repository's list
  now).  In it the search would have found nothing: `text_of` took the segment's `fileoff`, which in a dyld shared cache is
  the segment's place in the cache's file (0xdc9000 for DesktopServicesPriv of 24B119), and the pattern ran through other
  images' text -- by the header now.  With both: "guard on (DesktopServicesPriv+0x40b8)", "the boot volume's node: MISSING",
  and no crash (run 860).  `say` writes to /dev/console as well, where the other libraries' words are.
- **The unlock without a hand on iOS 27 (2026-12-22, the Alldocube U880).**  `unlockUIFromSource:withOptions:` answers no on 27.2
  unless the manager's `allowUILockUnlock` byte is set, which nothing of that SpringBoard sets (not one caller of the setter in
  the cache); the lock screen asks its own way there: an `SBLockScreenUnlockRequest` of source 1024 and intent 1 to
  `unlockWithRequest:completion:`.  `inject_sb.c` asks so when the old way answers no, each by its name (run 851 of the
  Alldocube U880: the old way answered no and the lock screen stood).
- **`inj26.sh`: SpringBoard's methods of 27.2 where the iPad's cache has them (2026-12-22, the Alldocube U880).**  The one line
  of 24B119 gave addresses at which the tablet's SpringBoard had none of the five: every method of SpringBoard lay 0x6ab000
  lower there and the snapshot's format 0x4c5000 lower -- the layout of another cache.  So each hook was left alone, the setup
  assistant was not refused, and a tablet never set up stood at "hello" (run 850).  A line for 24B119.j410ap now carries the
  addresses the running SpringBoard named, read in the cache to be those methods (`_setSetupRequiredReason:` keeps its reason
  at +0x38; the switcher's is a BOOL with the explanation through the third argument).
- **`mkimage26.py --shaders`: the system's Metal libraries without the frameworks' resources (2026-12-22, the Alldocube U880).**
  `--metal` is the image for a flash with 8.4 GB of room: the Metal libraries (0.3 GB) and the frameworks' resources whole
  (2.6 GB more) -- 7.4 GB in all with iPadOS 27.2 by its own account, 7.9 GB as it came out here.  The tablet's loader proves
  a system image on its storage by reading it whole into a window of its own, about 7 GB at the most: `oem dsu load` answered
  FAIL for that image, and nothing ran (run 849).  `--shaders` takes the libraries alone -- the size of `--prune`'s image and
  0.3 GB, the image the port's 27.2 had when it saw every icon of the home screen (run 185).  With it `fips26.py` knows the
  iPad's dyld cache of 27.2: the pair read off run 140 (2026-12-06), by which an image of 27.2 is built without a boot to
  read it.
- **`fb_gdsc_any=1` is the display's argument, not the GPU's (2026-12-21, the Alldocube U880).** It was taken for one of the GPU's
  switches and left out of an image drawn in software (`gpu=0`): `scan_start` answered "off" (`drivers/board/adreno.c`: the switch
  reads 0x104 while the panel scans), the kernel's framebuffer did not take the display over ("the display block's registers have
  no clock: off"), and backboardd, SpringBoard and locationd crashed -- signal 11, a read through zero -- and were started again
  every ten seconds as long as the run lasted: the home screen never whole.  With the argument the same image boots as it
  should.  Said beside the read now.
- **A system image's identity is of its content (2026-12-21, the Alldocube U880).** `darwin/tools/mkimage26.py` wrote into
  `System/Library/CoreServices/HakiosImageID` a UUID made anew at every build, and `var_store` keeps LaunchServices' database
  across boots only under the identity it was made with (`init/var_store.c`, `launchservices_settle`, as Darwin makes the
  database again after an update and not otherwise): every build was an update to Darwin, and the first boot of every image its
  minutes without icons while `lsd` made the database again.  The identity is now a UUID of a hash over every file's path and
  bytes of the image as it stands finished (`image_identity()`: in an order of the names, whatever the file system's): the same
  files give the same identity on any machine, and an image made again is no update.
- **AV1 by software: dav1d in the VideoToolbox plug-in (2026-12-20, the Alldocube U880).** The tablet's video decoder makes no AV1 session
  (its firmware's, and the SoC's: `devices/u880/tools/chain/NOTES-AV1.md`, 16), so the reference port's plug-in (`userland/userland/src/
  videotoolbox_iris.c`) decodes 'av01' itself with dav1d 1.5.5 -- built for iOS, linked into the plug-in by its build
  with `IRIS_VT_DAV1D`; without that flag the source is as it was -- and fills the session's pixel buffers as
  the hardware's are filled (`videotoolbox_iris_sw.inc`, `videotoolbox_iris_pack.h`; the host's test of the packing against ffmpeg:
  `userland/userland/src/videotoolbox_iris_pack_test.sh`). Seen on the tablet: a film with sound in AV1 plays to its end in Safari's own player;
  the pictures of films of 320x240, 1280x720, ten bits, monochrome, reordered and 322x242 are as they are to be, picture by picture, save each
  film's first (the decode way's old defect, the hardware's too). A picture costs the decode thread about 10 ms at 720p and at 1080p in Safari's player (videocodecd 5 to 8 ms of CPU a picture over four threads). The reference port read the 'av1C' record's bits one place
  off (a film of ten bits taken for one of eight): read as the specification has them since.
- **The live log: a run that hangs leaves its log (2026-12-19, the Alldocube U880).** Boot-arg `klog=N`: the kernel's message buffer is
  written, as it stands, into the `logdump` partition by the kernel's own UFS driver while the run lasts -- every N seconds (5 in the run's
  first two minutes), as the way out begins and once more before the storage is let go -- into a second window of the driver's beside the
  data volume's (those blocks of `logdump`'s own unit, and nowhere else: `ufshc_set_log_window`, `drivers/board/ufshc.c`). Two slots in turn,
  the bytes first and the head last, the numbers going on from run to run, so that the reader takes the highest number whose sum is right and
  never the run before's last for the newest (`devices/u880/tools/logdump.sh` and `klog.py` read it back from Android after a reset by hand).
  It needs the data volume's file (`ufs_var=1`) and `ufs_native=1`; where `klog=` is not asked for, nothing of it runs. The run that asked
  for it: 799, which stayed on its boot logo for seven minutes and took its log with the reset. Its first kernel on the tablet, in run 800,
  wrote none: the write list's self-test, which the driver makes before it takes a window, had a case expecting the refusal of a write inside
  the window -- and no host test ran that self-test. Both are mended (`workbench/ufs_whitelist_test.c`: `write_list`). Seen working in run
  801: two whole snapshots read back after the run, the last one holding the way out's last lines.
- **The Wi-Fi of the Alldocube U880: no assert (2026-12-07, run 191).** The firmware of the WCN6750 asserted 0.2 s into every scan in its
  receive path (runs 101 to 125) while the radio's addresses began at 0xa0000000, the first phone's; at the stock tree's own pool for this tablet,
  0xb0000000 (`qcom,iommu-dma-addr-pool`), it scanned 99 channels whole and heard 28 access points ("lx: THE SCAN HEARD 28 NETWORKS").
  `board/wifi.c`: `RADIO_ADDRESSES` is 0xb0000000 (`wifi_iova_base=N` names another). With `wifi=1` (run 193) the radio is the link behind en0 beside the system's start and wifid asks the
  kernel's Apple80211 -- but never for a scan: its automatic scans look for known networks only and a first boot has none (wifid's own log,
  run 202: "autoJoinNotAllowedReason=33, EmptyKnownNetworksList", "Setup not completed, allow user-interactive scans"); a scan of what
  is near is asked for by Settings' Wi-Fi pane (`devices/u880/drivers.md`, the Wi-Fi section). `darwin/userland/openurl.m` opens it by
  URL (`ios27/obj-u880-tools/build-openurl.sh`).
- **Bluetooth: the stack opens the transport (2026-12-07, runs 190 to 195).** bluetoothd opens the transport only once BlueTool has answered its
  "boot": BlueTool's stand-in (`darwin/userland/inject_bluetool.c`, built by `ios27/obj-u880-tools/build-bluetool.sh`, given to BlueTool by
  `etc/inject.conf`) answers by `kern.hakios.bt_state`, and that word is now written by the UART controller's driver too (`board/bt_uart.c`: not
  static in `bt_wcn6750.c` -- it keeps its name: a `#define` of it would go through `SYSCTL_INT`'s argument as the new name); when the sysctl
  is not to be read the stand-in asks the IOKit service "bluetooth" by its name. The controller's in-band sleep words are answered
  (`bt_uart.c`). With that: "bt: com.apple.uart.sk.bluetooth connected by bluetoothd", 366 packets each way in a session. `bt_trace=N` says
  the first N packets of every session (it said those of the first only before) and one line a vendor command. The Broadcom command
  every session ended on (0xfd23, 0x0a) is answered as bluetoothd of 27.2 matches an answer: with an echo of the sub-opcode in the
  first byte (`_BCM_SubOpcodeChecker` reads it for 0xfd23 and 0xfce9), then what its parser reads (run 201: one session for the
  whole run, the stack on into the LE scan's set-up).
- **The GPU service of the U880: what its calls take, how late the core comes and how late its end is seen, the waits' sleeps, and the
  caller's clock (2026-12-07, runs 187 to 196; `drivers/iokit/BoardGPU.cpp`, `drivers/board/adreno7.c`).** Boot-arg `gpu_spin_us=2000`: the first
  two milliseconds of a wait are spent looking. The five-second lines now say what the submit and the wait calls took and who asks with no time to
  wait; how long after the doorbell the core came to a submission and how long after its last word its end was first seen
  (`hakios_gpu_lateness`); and once a submission whose end is late, where the command processor's two threads stand (the render thread
  through everything, the visibility thread's number written, the submission's not: the render thread's last event, `CACHE_CLEAN`, is
  what waits). A wait's deadline is read in the caller's CLOCK_MONOTONIC from run 196 -- here that is the calendar less the boot time,
  46 s behind `mach_absolute_time()`, by which every deadline was "past" and every blocking wait a busy one. A surface is pushed out of the
  cache once in 16 ms, not once a submission; a program's own pages are pushed whole with one barrier at the end
  (`hakios_flush_physical`, `board/cache.h`: XNU's `flush_dcache64` ended every page's range with one; 3 GB/s before, 12 after). The core at
  736 MHz (`sgpu_speed=6`) is seen on the tablet (run 190: no recovery).
- **`m2v/tools/vk_test.c`: the three calls timed apart, and `vk_test SECONDS`** waits first (`m2v/build-vk-test.sh` builds it alone).
- **TrustZone's calls one at a time (2026-12-07, runs 194 to 199; `board/scm.h`, `board/board.c`).** With `wifi=1` the Wi-Fi DSP's image, the audio DSP's and
  the GPU's zap shader are loaded in one boot, each on its own thread; in two of the four runs with all three (194, 196) TrustZone refused two -- and by the
  loader's uptime-stamped log, in both the audio DSP's request was made while the Wi-Fi DSP's was in flight, was refused at once ("the call returns 2"), and
  the one in flight failed with it ("the call returns 3"); with a DSP not there, the kernel then took an external abort 40 s on. `hakios_scm_call` now holds a
  flag (`hakios_scm_take`/`hakios_scm_give`, weak, defined in `board/board.c`) for the length of a call. Runs 198 and 199 took all three.
- **`keep_words=` is read until the boot arguments are there (arch/arm64/kernel/loader_return.c).** The list was read once, on the log's
  first line -- which the cores' bring-up writes, possibly before the kernel has its arguments -- and a list read as empty then stayed empty
  for the boot; it is read again until it is there. It keeps only what goes through the loader's channel (a driver's `say`, user space's
  console output): the kernel's `printf` does not go there after the kernel's first second, which is the next entry.
- **The Apple80211 lines through the loader's log (2026-12-07, run 201; `board/apple80211.c`).** The kernel's `printf` is not in the
  live log after its first second (the console's screen; the message buffer's last part is appended at the end), so wifid's requests
  and the events were never to be read where they begin; they are said with `hakios_say` now, one line a request.
- **`ui_lite=1` and `auto_deny=1` in SpringBoard's library (`userland/userland/src/inject_sb.c`).** `ui_lite=1` is the reference port's hook: the
  system's own "Reduce Transparency" and "Reduce Motion" for the boot (on the Alldocube U880's iPad, 27.2: a commit's way to its completion
  60 ms before, 50 with it, run 200). `auto_deny=1` refuses the notification permission prompt ("... Would Like to Send You Notifications")
  without showing it: `-[SBUserNotificationAlert willActivate]` lets the alert item start and cancels it on the next turn of the main loop
  (run 203: the prompt comes within seconds of Settings opening, and touches injected through the kernel's digitizer do not press its buttons;
  the method is at 0x226d32354 in the iPad's SpringBoard, read by a background task and corrected by the tablet in run 205).
- **A kept data volume needs a clock that moves: `epoch=` on the Alldocube U880 (2026-12-07, runs 214 to 220).** With the volume kept the boot was
  a first boot's still -- 31 to 34 s of CPU in every 10 s, the most of it new: BackgroundShortcutRunner (WorkflowKit's XPC service for App
  Shortcuts) at one and a half cores from the sixth look to the end, its store under mobile/Library/Shortcuts 1.2 MB to 31.4 MB in one boot.
  The clock was the difference: "rtc: ... the calendar reads 1796234664" at every boot since 203 (the image's stamp, Wed 2 Dec 18:04:24) while
  the PMIC's count grows in real time -- a kept volume came back from the future, and what expires by date or is keyed by the boot was made
  again. The reference port's host scripts pass their time as `epoch=SECONDS`; given it (run 220): "wall clock set to 1796629301: ok", the
  difference from the PMIC's count kept in `/private/var/db/rtc-offset` (in the volume: every boot after has the real time), and
  BackgroundShortcutRunner in no look's five most; from the eighth look 20 to 21 s of CPU in 10 s (a first boot: 35 to 39 s), kernel_task's
  5 s the most of it, the image's own oslog next. **Give a kept volume the time** (`--boot-arg epoch=$(date +%s)`: the chain scripts of
  `devices/u880/drivers.md` do). What the frames wait on is not that: with the processors quiet a commit is still 50 to 60 ms to its
  completion while the Wallet alert is over the home screen (the window server's submissions there: 17.5 ms of the GPU each, against 1.4 ms
  for the lock screen's).
- **`kern.hakios.ddr_vote`: the memory's bandwidth vote cast from a run's middle (2026-12-07, runs 217 to 219).** The feature `ddr-rpmh` is in
  the U880's board.dts. `ddr=2`'s vote at the kernel's start stopped the kernel there (run 217: it never came back and said nothing; the
  tablet by the loader's own timer), while the same write from a run's middle -- the sysctl, written by `sysset`
  (`darwin/userland/sysset.c`: a 32-bit sysctl written; `later SECONDS /hakios/bin/sysset kern.hakios.ddr_vote 16383`) -- is done and
  harmless ("ddr: vote 16383 cast by kern.hakios.ddr_vote on MC0 (0x50000) and SH0 (0x50004)"; "memory bandwidth vote 1024 for the loader:
  done"). It gains a tenth: the GPU's copy 8.3 GB/s at best against 7.2 to 7.6 before, its fill 14.8 as before -- the memory's vote is not
  what the frames wait on. `ddr=1` looks (the command database's bus clock managers, and the slot set's commands: read with the sequencer's
  own layout), `ddr=3` only prepares the sysctl, `ddr=2` casts at the start as before.
- **The var disk (/dev/md2): the data volume kept between runs on the Alldocube U880, carried by the host over USB (2026-12-07, runs 211 to 213).**
  Nothing of iPadOS outlived a run there (`/private/var` a RAM filesystem made anew at every boot: every run a first boot, 45 per cent of the
  eight cores in first-boot work for the whole of a 215 s session). The loader places a third RAM disk above the boot arguments
  (`arch/arm64/boot/src/conventions.h`: `VAR_DISK_BYTES`, 768 MB; `run.c`: `top` moves above it; the device tree's "RAMDisk2"), takes
  `oem var [OFFSET]` (the next download goes into it, zeroed first unless an upload of the session is in it already), `oem var crc` and
  `oem var fetch OFFSET LENGTH` (staged for `get_staged`); the kernel makes `/dev/md2` of the property (`IOKitBSDInit.cpp`, its place told
  to `board/ufs.c`) and asks the saver on the way out for a store that is the RAM disk too, then writes every line of the disk back to
  memory (the stub turns the MMU off: dirty lines do not survive it); `init/var_store.c` takes its store's place from `var_store_dev=md2`
  (`kern.hakios.var_disk_bytes` says the size: two slots of half), and says what its archive is made of. `devices/u880/tools/dsu-run.sh`
  uploads (`VAR_PUT=FILE`, the loader's CRCs against the file's) and fetches (`VAR_KEEP=1`: `var-check.py` reads the header, proves the
  archive's CRC, keeps `logs/var/latest.bin`). The host puts an archive back at its slot's offset
  (`oem var OFFSET`, from `logs/var/latest.at`: run 216 put slot 1's archive at the disk's start, where its header names no slot that is,
  and the load found no store). Runs 211 to 213: the save whole ("slot 0: generation 1, 27793 entries, 265997800 bytes"),
  written back in 20 to 33 ms, fetched and proved on the host. An image for fastboot boot takes the loader made with
  `PAYLOAD_BASE=0xBFA00000 docker/build.sh loader` (runs 209 and 210: the default looks at 0xEE000000 and finds no payload).
- **The loader keeps the payload's first page** (`payload.c`): put back if the header is found damaged at "oem run", with what was there said.
- **Who sends a SIGTERM is said** (`bsd/kern/kern_sig.c`, psignal_internal: the first sixty of a run, with the sender's name and the kernel address
  the signal came through; the SIGKILL line as before). The window server of the Alldocube U880 ended by one six seconds after an application asked
  bluetoothd for a scan, twice (runs 206 and 207), and not once without Settings or taps on the screen (run 208).
- **The Bluetooth bridge counts what goes each way, by kind, every ten seconds** (`board/bt_host.c`: the controller's events by code, advertising reports
  apart; the commands by opcode, the scan's apart), and a scan opens its own window of the trace: the 160 packets around bluetoothd's 0xfe37/0xfe29,
  advertising reports among them. Run 208: the scan reaches the controller (LE Set Extended Scan Parameters/Enable, status 0) and the controller
  sends LE Extended Advertising Reports; bluetoothd does not give them to the application.
- **`darwin/userland/wifi_scan.m`** (`ios27/obj-u880-tools/build-wifi-scan.sh`, `wifi_scan.entitlements`): asks wifid for a scan as a client does
  (CoreWiFi's `CWFInterface` by dlopen; wifid's check asks the entitlement `com.apple.wifi.manager-access`) and prints what it heard; `wait SECONDS` first;
  it says what CoreWiFi's classes answer when the interface cannot be made the iOS 13-16 way (run 208: no `initWithInterfaceName:` on 27.2).
- **`darwin/userland/later.c`** (`ios27/obj-u880-tools/build-later.sh`): `later SECONDS PROGRAM [ARG...]`, a program without a wait of its own run at its time.
- **`darwin/userland/openurl.m`** (`ios27/obj-u880-tools/build-openurl.sh`): a URL opened through `LSApplicationWorkspace` from a job of
  `etc/rc.jobs` (`openurl wait SECONDS URL...`); the answer may never come (run 203), so the process ends itself eight seconds in.
- **`darwin/userland/blue_test.m`: `wait SECONDS` first, and the entitlements bluetoothd of 27.2 asks of a client**
  (`blue_test.entitlements`: `com.apple.bluetooth.system` and `com.apple.bluetooth.internal`; without one of them
  `-[CBDaemonXPCConnection _entitledAndReturnError:]` says "### CoreBluetooth denied" and the client's manager never reports its state).
- **`board/net.c`: each ioctl number asked of a radio's interface is said once, by who asks it first**, through the loader's log.
  **`board/apple80211.c`:** COUNTRY_BAND_SUPPORT (423) answered with 0 (the radio has 2.4 and 5 GHz); the types 255, 256, 470 and 575 named
  as 27.2 names them (BTCOEX_PROFILE, BTCOEX_PROFILE_ACTIVE, DHCP_RENEWAL_DATA, OS_ELIGIBILITY: read out of IO80211's table of names).
- **TrustZone's gate waits a second at most** (`board/board.c`): a call that must not wait forever -- on the way back to the loader, or after
  a thread that held it died -- goes on without it.
- **locationd's bundle check (2026-12-07, run 197 and every run before; `components/location/inject_locationd.c`).** locationd died at its first client's
  registration in every run -- `strlen(NULL)` on the bundle path of a nil NSBundle (libsystem_platform's `__platform_strlen`, the "far 0" of every crash line) --
  because the client's path named a directory that is no bundle and nothing in the registration checks for nil. The silo library the image injects now puts the
  two words there that the reference port's `inject_locationd_gnss.c` has ("bundlecheck": no C string is "no"), each compared before it is changed, and says
  once which path named no bundle. Run 201: one launch, no crash (it was 6 to 12 a run).

- **The loader tells the firmware's stage that it is alive (Alldocube U880, Mu-Silicium's firmware).** The "alive" protocol was
  installed with `EFI_ABSTRACT_PROTOCOL` where the specification's DxeCore takes `EFI_NATIVE_INTERFACE` only, and the status was not
  looked at: the stage's watchdog stayed armed through every run. It is a UEFI timer: it did not cut a kernel that ran past 240 s
  from the firmware's start, it reset the tablet the first moment the firmware's code ran again -- the kernel's return to the
  loader (run 145: the image written in 188 s, then the kernel's 150 s; the log was in `logdump`, nothing was had over USB). The
  loader passes the right type now and says the status on its first lines. Sessions of 300 s run (runs 157 to 159). The loader of a
  board whose payload is not at the default place is built with `PAYLOAD_BASE=...` (`docker/build.sh loader` takes it from the
  environment): without it the same sources give a loader 33 bytes wrong.
- **`dsu-run.sh` (a device package's tool, `devices/<device>/tools/`): a check that could not be made is no longer taken for a difference.** The read-back's CRC check answers
  0 (the image's), 3 (another image: nothing is run, the sha256 is dropped, the tablet is rebooted) or anything else (the check
  itself failed -- run 147's was `/tmp` without room for its one line: the image's sha256 is kept). And a session that wrote the
  image and cannot have the kernel back in time reboots the tablet and makes the run in a new one.
- **The iPad's own system volume on a tablet that is an iPad** (iPad16,1's IPSW of 27.2, built as the reference's iPhone volume is;
  `devices/u880/README.md`, "The iPad's own system volume"): FIPS in two boots, the five SpringBoard addresses of the iPad's dyld
  cache found by the libraries' own check (`found ... expected ...; left alone`) and built into `libhakios-sb.dylib`, the lock screen,
  and the home screen by a swipe replayed from `etc/rc.jobs` -- the unlock SpringBoard is asked for ten seconds after it began is
  refused on the iPhone too.
- **The GPU of the U880 (an Adreno 732 behind a GMU), step by step** (`drivers/board/adreno7.c`, `sgpu=N` with `sgpu_write=1
  sgpu_rails=1`; `devices/u880/drivers.md`, "The GPU"): through run 154 the GMU's firmware runs and answers five messages, the 3D
  core has power and answers, its memory is the SMMU's, TrustZone has started the zap shader, the core's command processor
  takes commands, and it leaves secure mode and writes our memory on command (run 162). Every step was one run that came back
  to Android by itself. The first drawing (run 163) hung the thread on an unwatched register read of the core: the ring is
  now waited for in the page of ours, and the core's registers are read under the bus-hang watch only. The 2D engine's
  writes are in its colour cache first (freedreno's `fd6_resolve_tile`: "CP_BLIT writes to the CCU"), so a row looked at
  after a wait alone was 0 (runs 164 and 166); let out with `CCU_FLUSH_COLOR` and a cache clean, the three bands of colour
  are in memory and given to the panel (run 167), and the triangle by the 3D pipeline, with a vertex and a fragment
  shader of ours, is drawn with its colours blended (run 171): **the ladder's 23 steps are all seen on the U880.** Step
  23 has what turnip sends around a command buffer and around a pass drawn straight into memory, which the reference's
  board driver did not: the thread control, the caches cleaned before they are invalidated, the draw states disabled.
  With `gpu=1 sgpu_write=1 sgpu_rails=1` the GPU stays on for the system and the service HakiosGPU is published (run 175);
  `gpu=1` alone stops at step 3 there, the boot loader leaving the clock controller's register clock off. The Metal plug-in
  built for Darwin 27 loads in iPadOS 27.2 on the tablet and its class is taken for a device's (run 176), and refuses this
  chip by its table ("the tables of this driver are the Adreno's of chip ID 0x6030500 (a6xx.hpp)"): hakios-metal's
  commands are the a6xx family's. For an a7xx the road is Metal over Turnip: Mesa's Vulkan driver, built for Darwin with
  the reference port's patches and its `hakios-drm` over `HakiosGPU`, drives the Adreno 732 on the tablet (run 177: Vulkan
  1.4.305, a 4 MB fill by the GPU checked word by word, 100 fills at 10.4 ms each), and Metal over it -- UniXNU's AdrenoMetal
  frontend and `metal2vulkan`, built as the reference builds them -- is a Metal device on the tablet (run 178: a blit, a
  render pass and IOSurfaces right, a full-screen clear in 1.2 to 1.8 ms), and **the window server composites the home screen
  on it (run 180: wallpaper, icons, the dock's glass, the status bar).**
- **`drivers/board/adreno7.c`: the submission ring is Linux's `a7xx_submit`.** It named both of the command processor's threads
  before every buffer; Mesa's command buffers name the thread themselves in a Vulkan command buffer's first buffer (`CP_THREAD_CONTROL`,
  BR with concurrent binning off) and expect it to stay named for the later ones, as it does under Linux, which puts nothing between
  them. With both named again, the BV thread ran every later buffer as well, and the window server's 13th submission never came back
  (run 179: BV stopped in a blit, BR waiting at the next buffer's first command). The end of a submission is Linux's too: a number of
  BV's own, and BR waiting for it before the submission's.
- **The cores' frequency on the Alldocube U880 (`cpufreq-epss`)**: `board.dts` lists the feature now, and `cpufreq=1` asks the
  three EPSS groups for their top rows (1900, 2611 and 2803 MHz: the boot loader had left the four A720 and the X4 there
  already, and the three A520 four rows lower) and then leaves them to their load.
- **The identity carries `/product/audio` (blob version 2).** iPadOS's virtual audio device names the folder of its tunings
  "AID" + MobileGestalt's `AcousticID` -- the device tree's `/product/audio` `acoustic-id` (the iPad mini's: 2019) -- and
  with no answer looks in "AID0", whose configurations are nowhere, and is not initialized: nothing has a route. The loader
  writes the node from the identity now (built in or from the payload), and a blob of version 1 is not read.
- **The loader writes `/product/haptics` only where the device tree has one.** It wrote a placeholder for every identity,
  and with it the iPad's virtual audio device (`audiomxd`) takes the iPad for one with an actuator, asks for the actuator's
  settings of its product, and is thrown "Invalid Product Type": its initialization never completes, nothing has a route, and
  the iPad is silent. An iPad has no such node; without it the iPad plays (the Alldocube U880, run 173: "where the session's
  sound goes: Speaker", "555008 frames came, 555008 went to the DSP").
- **The audio HAL plug-in presents an iPad no actuator** (`components/audio/audio_plugin.c`; an iPad has none). Which devices
  are presented can be said by a file, `/private/var/tmp/hakios-audio-devices`; `darwin/userland/audio_probe.c` plays
  `sound_test` and tries sets of devices in one run; `oslog @FILE` takes a predicate from a file (the iPad's virtual audio
  device was found by reading `audiomxd`'s log with one).
- **`wifi_self_peer=1`: a look at whether the Wi-Fi firmware of the U880 misses the self peer the stock driver makes for every
  vdev.** It does not take the one it is sent (the peer never appears to the host), and asserts where it did: at the deletion of a
  vdev that has just scanned (`wal_monitor.c`), or in its receive path when a frame is heard (`whal_recv.c:whalRxMpduPop:6920`).
- **Linux started by the loader, `oem linux`.** A phone's mainline Linux kernel (with its EFI stub), its device tree, a
  ram disk and its command line travel as one bundle, placed and read as the Darwin system image is (`oem dsu load`).
  `oem linux` says what the loader makes of it, with the firmware's memory map; `oem linux go [SECS]` starts it as the
  firmware starts any application: the device tree as a configuration table, the ram disk behind a LoadFile2 protocol on
  the device path the stub asks for, the command line as the image's load options (`hakios_secs=SECS` at its end). The
  kernel is started only with the hypervisor's watchdog armed, and with it set to its longest time first: the stub's
  `ExitBootServices()` is the first this loader has asked a firmware for, and the watchdog is what a hang there gets;
  the kernel is expected to have a driver that feeds it. ([the loader's README](arch/arm64/boot/README.md),
  `workbench/loader_linux_test.c`.)
- **The way back from a hang, tried on its own: `oem wdtest`.** The hypervisor's watchdog, which the loader arms for itself
  and every run's way back rests on, set to MS milliseconds, fed once and then by nobody until it bites -- or, if it does
  not, for 2.2 times that and then again: the tablet gone from USB and back in Android is the bite; a line in the log and
  the tablet still on USB is its absence, and neither can leave it waiting for the power key (2026-12-05, an Alldocube
  U880: 15 s set, the tablet gone 21 s after the last feeding, Android up 36 s after it).
- **A DSU image replaced no longer leaves the loader refusing the place.** The metadata that says where the image lies is a
  file on the tablet's `/metadata`, and a file written over stays on the partition until f2fs uses its blocks again: of two
  copies of different content the loader chose nothing ("two different copies of the metadata"). The packer's `lpmeta.py`
  now writes a generation in the padding of the geometry's block, one that grows from a placing to the next, and the loader
  (`oem dsu`) keeps, of copies that differ, the one of the highest -- a copy without a number is the oldest there is; two of
  the highest generation that differ are still none. "dsu: the copy kept: ..." is said of the one gone by.
- **A touch screen driver for the Novatek controllers of the NT36xxx family on I2C (`touch-nvt`).** The bus is driven by
  hand on two of the SoC's pins (`touch-i2c { }`), from Novatek's own Linux driver for the family: the controller's reset
  state, its firmware's information, its reports. Nothing is written into the chip but the page it is read through and,
  if need be, its reset command; `nvt_fw` asks what its flash holds only when `firmware` is named.
  ([drivers.md](Documentation/drivers.md))
- **A line of the hand-driven I2C is released before its value is written (`board/i2c_gpio.h`).** `i2c_gpio_line()` wrote
  the pin's output value first and its direction after. On pins that the firmware before the kernel left as outputs
  driving high -- the Alldocube U880's chain leaves the touch controller's two so -- the value 0 reached a pad that still
  drove, and every transaction began with the line low for the width of one write: a start and a stop a microsecond
  before the start that was meant. The controller there, a Novatek NT36523N, holds to the bus's free time and answered
  nothing, at either of its addresses, in every run of three days; the other controllers behind the same header did not
  mind it. The line is released first now, and its value written after, while nothing is driven. The header's model of
  the pins has a scenario for it (`driving_high` of workbench/i2c_gpio_test.c): with the writes the other way round it
  counts two starts and two stops in one transaction. A driver whose chip holds the clock longer than the header's 100
  half bits can say so (`i2c_gpio_stretch_most`; the touch driver's `nvt_stretch=N`), and the longest hold is kept in
  `i2c_gpio_stretched`.
- **The Alldocube U880's touch screen comes up (`touch-nvt`).** With the line fixed, the standard bring-up goes through
  with no experiment switch: the chip answers at 0x01 one millisecond after its reset, its reset state is read, its
  firmware's information is read, and it reports -- "touch screen ready, 1599 x 2559, 10 fingers", 6219 reports in 6219
  looks in a 75-second run (2026-12-05, runs 37 to 40; with the interrupt's line pulled up at the reset, and pulled down
  with `nvt_int=0` alike). What was put right on the way, each seen on the tablet: the baseline is waited for after the
  reset (the reset state 0xA1 is still making it: a report read then is 0xFF's; 0xA2 on is ready); the chip's page is put
  back to the event buffer's when its firmware's information is not found on the pages the driver tries (it was left on
  the last one tried, and a second of 0xFF and a needless reset followed); the NT36523N's event buffer's page is 0x2FD00,
  the first tried now (0x2FE00 is the NT36523's, without the N, whose map was taken for the N's); the firmware's
  information is decoded from its first byte, with no index before the version (it was one off, on every page), as the
  mainline port's driver reads it and as the stock module does, whose buffer keeps the index in its first byte -- on this
  chip version 248, 32 by 50, 1600 x 2560, 10 touch points, no buttons --, and its two sizes are the panel's, the largest
  coordinate one less (1599 x 2559: the mainline driver's `width - 1`, the stock module's input device's, the board
  file's); the board's address is not asked for a register where it is the family's hardware address (0x62, the reset
  command's, read back as 0xAA: the host test's model has a chip coming up between the two probes of a look, twice in
  thirty runs, and the driver took its answer there for the chip's).
- **The touch reports are read as the mainline port's driver reads them (`touch-nvt`), and a finger on the glass is
  seen.** With nobody touching, every run read a report at every look; the first with a finger on the glass (2026-12-05,
  run 59) read nothing but 0xff's from the first touch on, and reset the chip for it three times. This driver had been
  written from Novatek's generic one: a byte of handshake at index 0x00, the fingers' records from 0x01 on, thirteen bytes
  read at a time, a finger lifted after a quarter of a second without a report, and the chip reset after a while without
  one. The mainline port's driver, whose touch works on the tablet, reads six-byte records from 0x00 on -- the first the
  chip's own, its number 0 --, the frame of 65 bytes whole at every interrupt, with its checksum, tells only of the slots a
  frame tells of, and never resets the chip while it runs. So does this one now (run 60: the frame's first byte with a
  finger down is `0a`, number 1, moving -- lost as "handshake" before --; two taps near the corners read at 123, 86 and
  1434, 108; 360 frames with a finger in them, every one with its checksum whole; and between them, with the chip in its
  normal run and its line low, all ones: nothing pending, which had been taken for trouble). The reads are gated on the
  chip's line as there, with a look on a timer as well; what is left of this driver's own rules is for a chip that stops
  answering on the bus. (`workbench/touch_nvt_test.c`: `report_frame`, `report_decode`, `nothing_is_due`.)
- **The Wi-Fi DSP of an Alldocube U880 starts, and stops in order (`wifi-wcn6750`).** Nothing in the driver is the first
  phone's but its constants, and on this tablet every one of them is right: image 6 at TrustZone, IPCC client 24 with
  signal 2 for SMP2P and 0 for GLINK, processor 13, the crash reason's item 626, and the SMP2P pair -- ours 616, the DSP's
  617, as the binding says ("Two identifiers of the inbound and outbound smem items used for this edge": the DSP's first;
  the tablet's tree has `<0x269 0x268>`). Seen on the tablet (2026-12-05): the image written and read back; "THE WI-FI DSP
  SAYS IT IS UP" 26 ms after TrustZone starts it, its item with four entries ("smp2p", "slave-kernel" 0x6, "wlan",
  "wlan_soc_wake"); "THE DSP ACKNOWLEDGES THE STOP" 2.6 ms after it is asked, and TrustZone shuts it down, 0 (runs 54 and
  55); GLINK's channel "IPCRTR" open both ways in 76 ms, QRTR's hello from node 13, and the firmware's service 0x45 at
  node 13 port 8 (run 55). The pair was taken once for the other way round, from a remembered binding, and the board
  file was given the numbers: the DSP then wrote its own item's header over "ours" and said nothing more, and the
  shutting-down of a DSP so started reset the tablet (runs 50 and 51: a reset by itself to Android, not a hang; run 52,
  the DSP left running, showed the item). The numbers are the constants again, with the binding's words beside them.
- **The DSP's two rails are asked for while it boots (`board/wifi.c`), as the audio DSP's and the modem's are.** Linux's
  `qcom_pas_start()` begins with the proxy request: `cliffs_wpss_resource` has `proxy_regulator_level =
  RPMH_REGULATOR_LEVEL_TURBO`, 384, of the node's `cx-supply` and `mx-supply`, given back at the handover and at the stop.
  `board/adsp.c` and `board/mpss.c` have it, each with a copy of the request of its own; `board/wifi.c` did not, and does
  now through `board/rpmh.h`, in the layout of the sequencer's own version (the Alldocube U880's says 3), each rail by the
  position of that level in the command database's list. On that tablet "RPMh says done" for both, and again for the
  giving back (runs 52 to 54); whether its start stands or falls by them is not told apart, a run without them and one
  with them having ended alike. (`rails_of_the_dsp` of workbench/wifi_driver_test.c.)
- **The header of a firmware split into files is the first segment's file, the hashes included (`board/mdt.h`).**
  `mdt_header_whole()` took a header only if the hash segment's offset was the table's end: the first phone's layout, the
  hashes in the mdt alone. Mainline's `qcom_mdt_read_metadata()` hands TrustZone the first segment's file size and the
  hash segment's from the start of the file ("the hash is found directly following the ELF header, rather than at
  p_offset described by the second program header"). So it is now: one segment of hashes; the first segment the header's
  own, not one that is loaded; the file ending with the hashes; the offset not looked at. The Alldocube U880's `wpss.mdt`
  is its `wpss.b00` and `wpss.b12` end to end, 4844 bytes, and TrustZone takes it from this kernel (run 46).
  (`workbench/mdt_test.c`, and `firmware_in_files` of workbench/wifi_driver_test.c.)
- **The radio's interrupt doorbell and its first SPI are the board's (`wifi { msi-register; first-spi; }`).** With
  `wifi_irq=1` the radio raises an interrupt by writing the number of its SPI to the GIC distributor's SETSPI_NSR, through its
  SMMU context -- as mainline's `ath11k_ahb_setup_msi_resources()` has a "hybrid bus" device do it. The address stood in
  `board/wifi.c` as the first phone's, 0x17a10040. The Alldocube U880's is 0x17110040 (its tree's `qcom,pcie0_msi@0x17110040`:
  the distributor at 0x17100000 and 0x40), its SPIs the same 768 to 799; with the first phone's address there the tablet was reset
  at the radio's first interrupt (2026-12-05, run 62: a reset by itself to Android, no log), and with its own the driver runs
  with the radio's interrupts (run 63).
- **The serial engine's FIFO depths are read with the fields of its version (`bt-uart`).** Linux's `geni-se.h`: "For QUP HW
  Version >= 3.10 Tx fifo depth support is increased to 256 bytes and corresponding bits are 16 to 23" -- eight bits from 3.10
  and on a 4.x, six before. The driver read six on every engine; the Alldocube U880's engine says 3.13, and its `SE_HW_PARAM_0`
  is 0x208029e4: a hundred and twenty-eight words in eight bits, none in six, so "unsupported TX FIFO geometry" ended the
  Bluetooth there (2026-12-04). The mask is the engine's now (`engine_313` of workbench/bt_uart_test.c): seen on the tablet
  (2026-12-06, runs 66 to 68: "UART 115200 8N1, CTS/RTS, sampling 16 divider 4, RX started").
- **The serial engine's RCG word, read aright (`bt-uart`).** The word written for the engine's source is the divider in its low
  eight bits, the source in bits 10 to 8 and the mode in bits 12 to 13: `1 | (6 << 8) | (2 << 12)` is a divider of 1 and
  GPLL0_OUT_EVEN, whose number 6 is the same in the parent maps of the SM7325, the SM8750 and the SM7675 (`gcc_parent_map_0` of
  gcc-cliffs.c) -- the driver's own word was right for the Alldocube U880. For six runs (68 to 73 of 2026-12-06) a
  "clock-parent" of the board's was written into the divider's field instead, it having been taken for the source's: a
  half-integer divider of 3.5, and the engine spoke 32,900 for 115,200 -- measured in run 73, the TX pad read every few
  microseconds while the first reset went (low in 371 of 521 looks, the last low 1221 us after the first, done at 1312 us; four
  bytes take 347 us at 115200 baud). So runs 66 and 67 had the rate and not the packing, runs 68 to 73 the packing and not the
  rate. The key `bluetooth { clock-parent; }` is gone, with the entry that told of it.
- **The UART's bytes are packed as mainline packs them, an ELF patch is sent as mainline sends it, and the configuration is made
  to say what this driver speaks (`bt-uart`).** Each read from Linux's text and from the reference port's overlay, where it was
  found on its phone:
  - *The packing.* `geni_se_config_packing(8, 4, false, true, true)` (qcom-geni-se.c) writes 0x0004380e and 0x000c3e0e: the first
    bit sent of each byte at 0, 8, 16 and 24. The driver wrote 0x0007b8ee and 0x000fbeee -- each byte's last bit for its
    first --, and its own loopback, which unpacks as it packs, passed with them; on the reference port's phone the controller was
    sent what it could not read, and answered nothing (2026-11-24).
  - *An ELF patch.* Linux's `qca_tlv_check_data()` sets `QCA_SKIP_EVT_VSE_CC` for `ELF_TYPE_PATCH`: neither a vendor event nor a
    Command Complete for a segment, the last excepted. The driver had every segment answered, and would have waited two seconds
    at the first of the Alldocube U880's 464 (`msbtfw12.mbn`).
  - *The configuration.* Linux's `qca_tlv_check_data()` turns the in-band sleep and the deep sleep on and writes its own baud
    rate into the NVM's tags 17 and 27; this driver, at 115200 without the sleep protocol, wants the opposite of the three
    (`bt_qca_nvm_steady`). The Alldocube U880's msnv12.bin asks for 3.2 Mbaud and deep sleep as it is.
  - *The unasked answers.* A chip may answer the segments its download mode leaves unanswered (the reference port's phone does,
    the last included): they are taken and dropped, said a few times, and a look has an end (`take_the_unasked`,
    `bt_qca_quiet_answer`); a transmit has a patience in time where a count of tries stood.
  - *The read.* `uart_stop_rx()` waits for the cancel and aborts when it is not acknowledged, as `qcom_geni_serial_stop_rx_fifo()`
    and `qcom_geni_serial_abort_rx()` do; a read that does not start cleanly is said to; and the driver starts before any other
    driver's thread (bsd/dev/board/drivers.c), so its flag is up first.
  On the tablet (2026-12-06, run 69, at the wrong rate of the entry before): "after setup: ... lines CTS 0 RFR 0 TX 1 RX 1",
  "loopback: 5 of 5 bytes back, the same", and no answer to HCI_Reset in each of the four ways.
- **With nothing at all to HCI_Reset, the vendor's version command is asked in the same configuration (`bt-uart`)**, as Linux's
  `hci_qca` asks a WCN6750's ROM first; an answer that is not the reset's is a fault, as ever (`rom_no_reset` of
  workbench/bt_uart_test.c). The driver says sw-ctrl's level before the controller's reset ends and the enable pad's after
  (`sleep_clock_pin`). On the tablet (2026-12-06, run 70, at the wrong rate): "sw-ctrl 0 with BT_EN low", "BT_EN high (the pad
  reads high)", "sw-ctrl high after wait" -- and "getver response timed out" after "reset response timed out" in each of the
  four ways. The
  Alldocube U880's board file brings its rails up io first, as the stock's own power driver and Linux's `hci_qca` do.
- **The chip's 32 kHz sleep clock, from PMK8550 GPIO3 (`bt_sleepclk=1`).** The Alldocube U880's stock device tree binds the pin
  by a hog (`alt_sleep_clk_default`, under `pinctrl@b800` of `qcom,pmk8550@0`: function 1, an output, the input off, no pull,
  VIN0), which the Android kernel applies when it probes that controller; the reference port's OnePlus 13 has the same hog on
  the same pin, and under this kernel the pin was found an input with a pull-down there (2026-11-25). With the boot-arg the
  driver makes the pin that output before any supply is voted, saying the pin's registers as found first (the reference port's
  values, in Linux `pinctrl-spmi-gpio.c`'s order). Run 71 of 2026-12-06 had the argument and not the writes: the lookup sat in
  the PMIC GPIO's way of enabling the controller, and the Alldocube U880's is a pin of the SoC -- it is at the inspection now,
  for both ways (`sleep_clock`, `sleep_clock_absent`, `sleep_clock_pin` of workbench/bt_uart_test.c). Run 72 looked for GPIO0's
  number (0x0b8): each GPIO of a PMIC is a peripheral of its own, and GPIO3's is 0x0ba -- said then with the PMIC's channels
  around it and whose they are. On the tablet (2026-12-06, run 73): "the sleep clock's pin as found: MODE_CTL 0, VIN 0, PULL 0x4,
  IN 0, OUT_SRC 0, 0x1, EN 0x80" -- an input with a pull-down there too --, made an output (MODE_CTL 0x1 read back); the
  controller silent all the same, at the wrong rate.
- **The Alldocube U880's Bluetooth controller answers, takes its firmware, and is Darwin's (`bt_ask=version`).** Seen on the
  tablet, 2026-12-06:
  - *Run 74, with the rate right at last:* "the TX pad while the reset went: low in 108 of 150 looks, the first low at 12 us, the
    last at 359 us, done at 375 us (four bytes: 347 at 115200 baud)", the sleep clock's pin made an output -- and nothing to
    HCI_Reset, nor to the version command asked half a second after it.
  - *Run 75, in board/bt_wcn6750.c's order* (the kernel's own WCN6750 driver, which ran on a phone; Linux's `hci_qca`'s): the
    supplies with BT_EN low, the engine set up and tried on its loopback under the controller's reset, BT_EN low then high 50 ms
    each, the read restarted, EDL_PATCH_GETVER the first it hears -- "H4 event +0: 04 0e 12 01 00 fc 00 19 0c 15 00 00 00 39 56 02",
    "product id 0x150c19, patch version 0, ROM version 0x5639, SoC id 0x1200102"; `msbtfw12.mbn` (an ELF patch, 463 segments,
    the last answered) and `msnv12.bin` (26 segments, its two tags made over) taken -- and where HCI_Reset's Command Complete
    was looked for, "unexpected H4 packet type 0x2".
  - *Run 76, with Linux's order about the firmware* (`qca_uart_setup()` of btqca.c): "the patch's configuration: taken (cresp 0,
    rtype 0x28)", the patch and the configuration taken, "an H4 packet of type 0x2, 336 bytes in it ...: passed over (the
    controller's own log)", "the controller's logging off", "sending HCI_Reset after the firmware" answered -- "identification
    complete; the firmware taken", "the Qualcomm controller on the UART is Darwin's: service "bluetooth", /dev/btwake, the
    Skywalk pipe and com.apple.uart.sk.bluetooth made", and bluetoothd's "Got local-mac-address: <the tablet's>", "Server
    attached, going into msg loop."
  What kept it silent for ten runs, each found by the one before it: the packing (runs 66, 67), the RCG's word (68 to 73), the
  order (75: the ROM answers no HCI_Reset, and its engine is to be set up before its reset ends), and its log (76: ACL packets
  on handle 0x2edc, passed over whole by their header, and turned off by Linux's `qca_disable_soc_logging()`). The board says
  the last two now (`bluetooth { ask = "version"; sleep-clock = <0x0ba>; }`); the boot-args `bt_ask=version` and `bt_sleepclk=1`
  say the same for any board.
- **The audio DSP is brought up from this kernel on a SoC of the newer audio, and the battery is read from it (the
  Alldocube U880, 2026-12-06, runs 77 to 83).** The DSP of the SM7675 -- `remoteproc-adsp@03000000`, `qcom,cliffs-adsp-pas` --
  is loaded as Android loads it, with a device tree of its own first (`adsp2_dtb.mdt`, TrustZone's image 36) and then its image
  (`adsp2.mdt`, image 1), through `adsp { } dtb-memory, dtb-memory-size, dtb-pas, file, dtb-file`, and spoken to as its audio
  services want (`audio = "apm"`: AudioReach's, over GPR on `adsp_apps`). One run one step further, each with the way back the one
  before had proven:
  - *Run 77 (`adsp_step=2`, reads only):* the partition we and the DSP share is there with GLINK's descriptor and our queue and
    nothing of the DSP's; both images whole in the small image -- `adsp2_dtb` one segment of 104012 bytes, `adsp2` 52 of
    18,368,847, exactly the 0x3200000 at 0x9d400000.
  - *Run 78 (steps 3 to 7):* the mailbox to the always-on processor, TrustZone's two signatures and two places, 52 segments
    written and read back equal, our SMP2P entry made, `lcx.lvl` and `lmx.lvl` at level 384 in 156 us, "THE AUDIO DSP SAYS IT IS
    UP: "slave-kernel" says 0x2, 203.788 ms after TrustZone started it", our vote given back when it asks for its own; then,
    the steps over, asked to stop and shut down in order.
  - *Run 79 (8 to 11):* GLINK taken up; `IPCRTR`, `adsp_apps`, `fastrpcglink-apps-dsp` and `PMIC_RTR_ADSP_APPS` opened;
    "HELLO BOTH WAYS; the DSP is node 5 and has told of 13 services"; "THE AUDIO SERVICES ARE UP after 613 ms".
  - *Run 80 (`adsp=1 battmgr=2`):* up and linked at 18.5 s and left on the whole session; every property of the battery manager
    read once; "it stopped when asked, and TrustZone has shut it down" in the loader's return path.
  - *Run 81:* "THE AUDIO DSP DID NOT COME UP: step 7 failed", nothing said of why -- the steps' lines go to the kernel's own
    log, which the loader's has from a minute in; the tablet came back as every run does. Runs 82 and 83 came up.
- **With `adsp=1` the steps' own words are kept (`board/adsp.c`).** The last eighty lines said quietly are kept and told when
  the bring-up fails, and the failure says how long after the kernel began on it: run 81's one line said which step, not which of
  its ways.
- **The battery is the audio DSP's battery manager's (`adsp { } battery-temp, -charge, -cycles, -design, -full`).** The charger
  and the gauge are behind the PMIC glink the DSP carries; the firmware's own charger protocols give nothing on this tablet (the
  loader's "hakios: battery: SOC=-1% battery=-1 charger=-1 charging=-1" in every run), and the manager answers: read with
  `battmgr=2` against Android at the same moment (run 80), this firmware's numbers are Linux's own -- the temperature 12 (3200
  where Android's `temp` says 320), the charge counter 14 (7608432 uAh where its `charge_counter` says 7640000; no divisor), the
  cycles 15, the designed charge 16, the learnt full charge 17 -- where the driver's defaults are the SM7325's (13 and 15 to 18).
  "battery: the audio DSP's battery manager's readings are passed on from here: 100%, 4297 mV, -611 mA, 30 C, ..." (a line of
  `battery.c`'s own now: the power source's word is an IOLog's, which the loader's log has not), the status bar's battery at the
  DSP's figure, and IOPMPowerSource's "notify clients" before every later round (runs 82 and 83). The manager's learnt values
  are not ready the moment it comes up (7613000 and 0 read at once in 82 and 83, 7640000 and 1 after the forty-four questions of
  run 80): they are read every round while they settle, and an optional property is asked again when not answered.
- **The sound on a DSP that speaks AudioReach, as a phone whose sound's interface is the audio island's own has it (the
  Alldocube U880, 2026-12-06, runs 84 to 87).** The reference port's AudioReach way of `board/sound.c` is in this tree, and what is
  the phone's is the board's (`speaker { }`): `sound-pins-lpi` with `sound-functions-lpi` (the pins are the LPASS pin controller's,
  each with its function -- the Alldocube U880's primary MI2S of the VA block on gpio6 to 9 --, and the SoC file's `lpass { } lpi`);
  `graph = "mainline"` (the stream without the logger modules, the volume control mainline's 0x0700101b); `bit-width`, `lpaif` (the
  LPAIF block and the interface), `data-line`, `island-clock` (the PRM's number of a clock of the island's, asked at mainline's
  19.2 MHz), `i2s-clock` (the interface's bit clock's number; 0: not asked of the PRM); `sound-window = "kernel"`.  Before the pins,
  the island's two cores and its clock are asked of the PRM (`PARAM_ID_RSC_HW_CORE`, `PARAM_ID_RSC_AUDIO_HW_CLK`, as mainline's
  `q6prm.c` sends them); at the sound's end all that was asked is given back, the pins back first.  Seen on the tablet, one run one
  step:
  - *Run 84 (`sound=1`, the island and the pins):* the LPASS pins read 0x401 on each of the four and written as the MI2S; the PRM's
    own answer to a core is eight bytes, the parameter's id then the status (the request was taken, and read refused).
  - *Run 85 (`sound=2 sound_step=3`):* the SMMU's context 5 for the audio streams with our page tables; the manager takes the map of
    the kernel's memory behind 0x10000000; the sink's subgraph and its interface (LPAIF VA's primary, data line SD1, sixteen bits)
    taken; the stream's subgraph refused with every link at port 1 at both ends (mainline's are from port 1 into port 2).
  - *Run 86 (`sound=3`):* **"THE AUDIOREACH PLAYBACK RUNS: the sink and the stream are open and fed"** -- the whole graph up and fed.
    The amplifier's chip ID and fuses over I2C; after its soft reset every read all ones.
  - *Run 87:* the I2C line's rise under a microsecond with the pin's pull and with none; the chip back at twelve milliseconds; 0x03 to
    0x0f as written, 0x10 not read back as written (0xffff, then 0x6bff).
  The PRM takes the two cores and refuses every clock with "failed" (sixteen bytes: the parameter's id, the status, the clock's
  number twice); mainline's card asks the island's clock at the same rate and would not probe without it -- asked otherwise from
  here on, and at the sound's end.
- **The amplifiers' bus: a read the chip takes for a write (`board/speaker.c`).** On the Alldocube U880 (2026-12-06, runs 86 to 91)
  the amplifiers' registers read wrong in bursts -- all ones, and then the read address with all ones after it (0x6bff, 0x69ff) --,
  and the register held that from then on: a repeated start that comes at once after the chip's acknowledge is to the chip no start;
  the read address is a byte of data to it, the master's read clocks the next, and it writes the two where the index said.  The ID
  register read right six hundred times while the others read so a quarter of the time (run 91, after run 89's preamble), and the
  reads with a pause after the acknowledge read right 720 times in each of three ways.  Every transaction with them now holds the
  clock low 200 us after each acknowledge and leaves the bus free 200 us after; a read that comes back all ones has the bus set right
  (a stop, nine clocks with the data line let go, a stop) and is read again, twice at most; a status that reads all ones is not a
  locked PLL.  `speaker_probe=3`, `4` and `5` look at the bus as these did.
- **The Wi-Fi radio of the Alldocube U880 hears the room (2026-12-06, run 103).** The firmware's assert of runs 61 to 66 was its
  idle power save: with `wifi_no_imps=1` (ath11k's `idle_ps` off: not Linux's way, kept until the sleep path is understood) the
  driver gets through the vdev create and its scans and access points are heard on channels 1 and 2; a second assert, in the
  receive path (`whal_recv.c:whalRxMpduPop:6920`), is what is left.  `wifi_xo=1` holds the DSP's oscillator as mainline's remoteproc
  does (`xo.lvl = 3`): kept, though it did not stop the first assert.  (Anything under `kernel/lx/` is built by
  `kernel/lx/build.sh` into `out/ath11k.o`, which the kernel build only links: run 102 was made with the old object.)
- **The touch screen of the Alldocube U880 lifts a finger when its owner does (2026-12-06, run 100).** Four things, each of them
  mainline's and each needed: the bus at 400 kHz by the hand's fast way (mainline's card: "the 100 kHz default could not keep up
  with ~350 IRQs/s x 60 bytes"); a report without a finger lifts it (INPUT_MT_DROP_UNUSED); the chip's frame of no finger -- sixty
  bytes of 0xff and the checksum of them -- is a report (this driver's own rule since c4405f27 threw it away); and the line's
  rising edges latched by the pin's interrupt detector.  Eight gestures in the run, eight lifted by that frame, none by a fallback.
  The speakers heard too (run 98): the test tone 2 dB under Android's level.
- **The speakers of the Alldocube U880 play (2026-12-06, run 95).** With the resource manager's clocks asked by its own numbers, the
  LPASS pins muxed by the numbers mainline's driver writes, and the bus to the amplifiers as below: both AW88261s locked to the
  interface's bit clock at the first try, the test tone played for three seconds, 158 periods written and given back with no error
  ("the DSP took 48024 frames a second"), everything stopped and given back in order.  What `sound=3` does; `sound=4` is Darwin's.
- **The interface's bit clock is not asked of the resource manager (2026-12-06, run 96).** `i2s-clock = <0>`, as mainline's card
  for the Alldocube U880 asks none: the DSP starts the clock with the stream, the amplifiers lock at the first try and the tone
  plays as with the clock asked (runs 94 and 95).  The board's way from here.
- **The resource manager's clocks are asked by its own numbers (`prm_clocks[]` of `board/sound.c`).** On the Alldocube U880 (2026-12-06,
  runs 85 to 92) the resource manager took the two cores and answered every clock with "failed", in sixteen bytes that gave the clock's
  number back: the number sent was mainline's binding's (the device trees' `LPASS_CLK_ID_*`: 56 for the VA core's MCLK), and what goes
  to the DSP is the resource manager's own (mainline's `q6prm.h`: 56 is 0x307, 1 is 0x100, 71 is 0x500; the stock's `audio_prm.h`
  has the same).  The driver keeps mainline's table and asks by the resource manager's number; the board file's numbers stay the
  binding's; a number mainline's q6prm has no clock for is not asked, and said; `tools/boards.py check` wants those numbers.  Taken at
  the first ask since (run 93).
- **Darwin's own sound plays through the speakers of the Alldocube U880 (2026-12-06, run 117).** `sound=4`: what the HAL plug-in
  writes (`/dev/hakios-audio`) goes to the audio DSP and the amplifiers start when it is not silence: "from Darwin 456704 frames
  came, 456704 went to the DSP, 0 were dropped", "the amplifiers were started 1 times, Darwin set the volume 1 times", and the
  plug-in's own count "9.51 s written at 47726 frames a second, 0.89 s of it sound".  With the lock screen up and nobody at the
  tablet: the sound is Darwin's own at its start.  (`sound=3` is the kernel's test tone, as before.)
- **The touch screen as its owner feels it (2026-12-06, runs 97 to 100, 112, 113).** The bus at 400 kHz by hand (`nvt_i2c_khz`), the
  interrupt's line latched by the SoC's own edge detector so that a touch shorter than a look is not missed (`nvt_latch`), a report
  without its finger taken as the finger lifted (`INPUT_MT_DROP_UNUSED`), the all-0xff frame taken as a report: run 112 had 1997
  reports and 24 gestures, every one lifted, with Settings opened as far as its ring tones and no crash of backboardd; run 113
  2196 reports and 34.  The defaults since: `nvt_i2c_khz=400 nvt_latch=1`.
- **The Settings crash of the Alldocube U880: a lock waited on with a dead owner (`5673117d`).** backboardd died where the kernel's
  `__ulock_wait()` answered 105, `EOWNERDEAD`, of a lock whose owner word was not a thread: the wait is made without promotion now,
  and what it was is said with it (`hakios_task_threads_by_id()`, `arch/arm64/kernel/loader_return.c`).  Not seen again in runs 106
  to 113.
- **The Wi-Fi firmware of the Alldocube U880 asserts at its sleep, and what its rings say then (2026-12-06, runs 104 to 124).**
  The firmware hears the room and 0.4 s after its first frames stops in its receive path's leak detection -- three places of one
  machinery (`whalRxMpduPop:6920`, `whalRecvDmaLeakRecovery:1747`, `whalRecvDmaLeakDetect:1483`), the last the step of the sequence
  by which it puts the WLAN block to sleep (its own strings: `whal_power_config_seq.c:DmaLeakDetect`, the "ring empty" ones of
  `whal_recv_recovery.c`).  Not the host's parameters: polling 1 ms or 100 ms, the memory cached or not, the DSP's memory shown
  or not, the radio's addresses at 0xa0000000, 0xfd000000 or 0x1000; and not the kernel's memory over the DSPs' -- a reading of
  nine-hex-digit addresses as eight, corrected the same day (`0528c963`; `wifi_dsp_fence=1` stays as a guard that takes nothing
  here).  What was added to see it: `wifi_dbg_dp=1` (`b1b612ba`: ath11k's own data-path debugging, which says nothing on a frame's
  way in); `wifi_dbglog=1` (`753c6907`: the firmware's own log asked of it, every module, and its WMI "diag" events printed word by
  word as their buffers are given back; 134 records in run 121, each `[0x07000000][time][id][args]` with the id carrying the
  number of args -- the numbers of the texts are not the strings' order in the image, so they are kept, not read);
  `wifi_pulse=MS` (`3c446bbb`, `fbe264a1`: a line whenever a ring's pointer moves, what each of the driver's ring handlers did, and
  with `wifi_irq=1` the hardware's own ring registers); and at the firmware's death the rings as they stand (`rings_say()`: the
  driver's own dump and each ring's pointers).  What they say: the firmware takes 1055 of the host's 4095 receive buffers when it
  starts and never another; the monitor status ring never flows (its tail 0 from the start to the death, where in Linux it moves
  with every PPDU); no frame ever comes down the data path -- those the host hears are WMI management events --; the copy engines'
  interrupts arrive with `wifi_irq=1` (run 124), the data path's never.  The next look is the hardware's own registers while the
  firmware lives.  (`ath11k_dp_process_rxdma_err()` answers 1 for nothing: `quota--` before it looks.  A curiosity, noted.)
- **A GPU driver begun for the Alldocube U880's Adreno 732 (`drivers/board/adreno7.c`), and its ladder's first six steps seen
  (2026-12-06, runs 114 to 123).** The reference port's 23-step bring-up of an a7xx with this GPU's values, each read in mainline
  and quoted beside its define (`adb21874`); nothing runs without `sgpu=N`, and the first run is read-only by construction.  One
  run a step, every run back in Android by itself: GCC's GPU clocks and the command database (step 1); the GPU clock controller's
  28 registers (3, `sgpu_write=1` for the one bit that lets it answer); CX on (4); GPLL0 voted, PLL 1 configured, calibrated,
  locked at 440 MHz, the GMU's 220 MHz and the hub's 200 MHz on (5 -- after `fc2c1974` took out the two clocks no node asks for,
  which had stopped run 119: the "memnoc" of the GMU's, the GPU's and the SMMU's nodes is GCC's); and the first words from the GPU
  block itself (6): **the GMU's always-on counter counts at 19,199,092 Hz, the crystal.**  Run 114's data abort was the port's
  own (`a6978389`).  `sgpu_rails=1` (`d80ced55`) has step 5 hold the rails as Linux's GPUCC probe holds them.  The facts:
  [drivers.md](../devices/u880/drivers.md).
- **The "iPad16,1" identity is Apple's own; what the iPad interface lacks is the iPad's system volume (2026-12-06).** The identity
  the loader builds without one is the iPad mini (A17 Pro)'s tree of 27.2, made from the IPSW's `DeviceTree.j410ap.im4p` as
  `identity-iphone121.bin` is the iPhone 11's.  But the system volume the tablet is given is still the reference port's iPhone 11
  one, and on it the iPad identity finds none of the iPad's files: PosterBoard aborts at `Collections.plist`'s `order` (the iPhone
  volume has `Collections~iphone.plist`, the iPad one `Collections~ipad.plist`: a black wallpaper), there is no logo at boot, and
  Darwin sends its audio plug-in nothing (run 113), where with the iPhone 11 identity all three are right (run 117).  Until the
  iPad system volume is built from the iPad IPSW, runs that are looked at use the iPhone 11 identity.  (bluetoothd's "No
  bluetooth on this device" is on both identities: its first launch, before the kernel has published the service; the relaunch
  ten seconds later is the one that stays.)
- **The amplifiers configured on the tablet (2026-12-06, run 92).** With the bus as above, all 57 registers of the Music profile were
  written and read back as written on both AW88261s, the fuses read twice alike: "BOTH AMPLIFIERS ARE CONFIGURED".  The bit clock was
  still not there for them to lock to (sixty tries, status 0x0020).
- **The LPASS pins' function numbers, as mainline's `lpi_gpio_set_mux()` writes them (`speaker { } sound-functions-lpi`).** On the
  Alldocube U880 (2026-12-06, runs 84 to 94) the four pins had 11, 13 and 12: the `pinctrl-lpass-lpi` driver's indexes of i2s1_clk,
  i2s1_ws and i2s1_data in its table of functions.  What it writes is the function's place in the pin's own list -- 2 for each of them
  on gpio6 to gpio9.  The pins were on other functions for eleven runs, and no bit clock reached the pads while the resource manager's
  clocks were taken and the DSP drove the interface.  The template, `tools/boards.py` and `board.h` say which number it is.
- **The interface's clock at the pins with the graph fed (`interface_clock_looked_for()`, boot-arg `sound_clocks=N`).** Said once,
  read only; where it does not change and N says so, the TX and RX cores' clocks are asked besides (as mainline's macro drivers hold
  them), the VA QAIF's bit clock with N of 2, the pins looked at between.  Run 94 took the interface's bit clock as the stock asks it
  (`i2s-clock = <12>`, the resource manager's 0x10b), and the cores' clocks; the pins showed nothing until they were muxed right.
- **The periods where the shared memory's second megabyte is not free (`speaker { } sound-window = "kernel"`).** The reference port's
  phone has the AudioReach periods there; the Alldocube U880's table of partitions fills it (0x81d01000 to 0x81eff000, and 0x81e00000
  is in the apps-modem partition), and the way begins by making the window silence.  Where the board says so the periods are memory
  of the kernel's own, behind the DSP's addresses from 0x10000000 through a context of ours -- as the APR's way has them and as
  mainline's dma-buf is mapped (`qcom,iommu-dma-addr-pool` of `qcom,msm-audio-ion`); the manager took the map (run 85).
- **The amplifiers as mainline's driver has them on a tablet whose bit clock comes late (`board/speaker.c`).** Before the soft reset
  each chip's registers are read against the file and said; after it the chip is asked its ID, 0x01, 0x04 and 0x10 until they read
  (it comes back register by register); a register that does not read back as written is looked at again and again, written a second
  time, and the next one after it; boot-arg `speaker_blind=1` goes on from it, as the stock's driver and mainline's write the profile
  without reading it back.  A start whose PLL does not lock is tried again, powered down between the tries, sixty times fifty
  milliseconds: mainline's driver for the tablet starts it in `mute_stream` that way, the DSP starting the bit clock half a second
  to a second after the graph (the mainline port's patch 0014).  The LPASS pin controller's register is read and changed as
  mainline's driver does, every bit but the ten of the sound kept.
- **A panel switched off and on and initialised from the kernel, with the boot loader's own sequence
  (`nvt_scan=28`, an experiment switch; off by default).** On the Alldocube U880 the picture is whole afterwards (seen
  on the tablet, 2026-12-05). The sequence is the boot loader's file for the panel, which is the stock device tree's and
  the mainline port's byte for byte; what was sent before, and garbled the picture, was another panel's node's. The
  command engine's packet buffer is taken in the loader's low DMA memory (below 4 GB: the kernel is above it), each packet
  is sent on link 0 then link 1, and a soft reset of the DSI controllers is not made (it leaves the lanes in stop for good
  on the boot loader's live PHY). ([drivers.md](Documentation/drivers.md))
- **The display's clock controller is the SoC file's to say (`clocks { dispcc; dispcc-mdss-gdscr; dispcc-mdss-ahb-cbcr }`
  of `soc.dtsi`)**, as the other blocks are; the touch driver had the Alldocube U880's written in it, which the
  repository's own check forbids.
- **The Bluetooth controller's enable can be a pin of the SoC (`enable-pin`) as well as a PMIC GPIO's (`enable-ppid`),
  and a controller whose radio's clock is its own names none (`bluetooth { }` of `bluetooth-wcn-uart`).**
  ([features.md](Documentation/features.md))
- **The loader asks for the display's rails again, as XBL's own display driver did (`arch/arm64/boot/src/pmic.c`).**
  Through the firmware's NPA protocol, a client of "/pmic/client/disp_prim" asked for state 2 before the kernel starts:
  in a firmware started after XBL, as Mu-Silicium is by `fastboot boot`, that client is not there any more.
  `pmic_client=NAME` asks for another resource, `pmic_client=0` for nothing, `pmic_state=N` for another state; the
  rails' enables are read where the loader starts and said.
- **The kernel feeds the hypervisor's watchdog (`hv_wdt_pet=1`).** The loader arms it for itself; with the argument the
  kernel feeds it every 10 s from a timer, so that a healthy kernel runs as long as it likes and a hung one is reset all
  the same.
- **A pin's control word keeps what the drivers here do not set (`board/tlmm.h`).** On cliffs a pad's word has an
  eGPIO's two bits, 11 and 12; a word written whole cleared 12 on those pads, and the panel's reset (gpio177) and the
  Bluetooth controller's enable (gpio156) were no longer driven from the moment each was first "driven" (an Alldocube
  U880, 2026-12-04). `gpio_cfg()` keeps `[15:10]` of what it finds and sets 12 where 11 is.
- **The window server's frames are shown by the display controller itself: no copy of a frame by the processor
  (2026-12-25, the Alldocube U880; runs 971 without, 974 to 979 by steps, 981 the image built of the repository's
  patches).**  Every frame was copied into a buffer of the display driver's by kernel threads -- 4.2 ms of processor
  time a frame, 2.40 s of kernel_task in every 10 over a run -- although the driver shows a surface as it is where the
  kernel's memory has pages below 4 GB (`fb_scanout`, `MiniIOSurfaceSetScanout`): on the Alldocube U880 the kernel's
  memory is one block from 36 GB up, and "no piece of 13680 KB below 4 GB" was all it had to say.  Now the four pieces
  are cut out of the loader's low DMA memory (128 MB below 4 GB, the boot-args `lowdma=`, `lowdma_mb=`): under the
  flipping buffers and above the first 24 MB, where the devices' 32-bit buffers are taken from; mapped Normal
  non-cacheable as those are (the pmap's second range, widened); and made buffer descriptors over a physical range
  (`MiniIOSurfaceLowMemory`, `MiniIOSurfaceSetScanoutLow`).  They are made when the window server's first frame says how
  big it is -- iPadOS 27.2 asks 14221312 bytes of a 1488 x 2266 frame whose rows take 13987840 --: four of 13904 KB, the
  first at 0xb6000000.  The pipes fetch the surface and their scalers stretch it to the panel; every frame of the home
  screen and of Settings is shown so, with no underrun and no crash.
  Measured by the job list of continuous movement with `touch_lat=1` (four flicks across the home screen, the same each
  time): the copy is gone (a frame's ready to done 4.2 ms to 0.013 ms), kernel_task 2.40 s to 1.7-1.8 s in every 10,
  backboardd as before; the flicks 14.3 frames a second to 15.4-17.0 (one frame to the next p50 45 ms to 37-39, p10 23
  to 17), the boot's first home screen 3.7 frames a second to 4.8-5.1.  The same on NativeMetal (980): every frame by
  address, one frame to the next p50 19.5 ms while the flicks move, 6.4 s of the processors in every 10 against 13.7.
  What is left of a frame's time on the Metal-over-Vulkan road is the window server's own: its GPU's fence (12 ms a
  frame) and 15 ms between its swaps.
  Two things were found on the way, and the second is why the first runs were slower with scanout than without (10.4 to
  11.0 frames a second of the flicks, runs 974 to 976).  (1) iPadOS 27.2's window server turns three surfaces in a
  strict order (1, 3, 4), and the driver kept the one on the panel until the next swap came: it is let go at the refresh
  that takes the next frame now (`flipRetire`, a thread call at the first readout after the flush; armed for a surface
  of the window server's only -- a frame copied by the processor is let go at the next swap, as it always was).  (2) The GPU's
  service waits a submission while a surface it draws into is being copied to the panel (`shownReading`, 30 ms at the
  most), and the hold of a scanout surface was counted so too.  Turnip names every buffer of the device in every
  submission, each READ and WRITE (`tu_knl_drm_msm.cc`: the list is there for the kernel to pin, not to say what is
  drawn into), so every submission of the window server waited for the surface on the panel -- which is let go only by
  the next frame, the one that submission draws: 858 waits of a run, every one to its 30 ms.  The hold of a scanout
  surface is `MiniIOSurfaceCopy`'s alone now (which it already was, for its memory's sake), and `shownReading` counts a
  copy, as its comment says.  A boot-arg of the step, `fb_scanout_nc`, mapped the pieces cacheable for a comparison and
  made no difference (runs 975 and 976): it is gone.  (3) The panel is not fed by one pipe: a panel on two DSI links
  is fed by two interfaces, each by its mixer and its pipe, and each pipe has a window of half of the panel (the Alldocube
  U880's 1600 x 2560: two of 800 x 2560, as the firmware left them).  The first runs set one pipe for the surface; the
  other went on fetching it with the firmware's geometry, and the owner, looking at the panel in a run of the evening,
  saw the picture only at the bottom and the rest grey.  Each pipe fetches the part of the surface under its own window
  and stretches it to the window with its own scaler now (744 x 2266 to 800 x 2560 on each side), as Linux shares a
  plane too wide for one pipe between two (`dpu_plane.c`); once the first of the window server's frames is on the
  panel every pipe is read back, and one that does not hold what was set for it turns scanout off for the boot (the
  frames copied, as before); a second rectangle of a pipe's among the fetchers leaves scanout off.  Runs 1018 to 1020:
  both pipes hold what was set, no underrun, and the panel, by eye, is the picture whole (which no screenshot could
  have said).
- **The system image is the IPSW's system volume whole -- every language, font, sound and application (2026-12-24, the
  Alldocube U880, run 958).**  The image was pruned by rules carried over from 16.5's, 62,712 of the volume's 248,678
  files: every `.lproj` but the English, every font over 25 MB, whole directories of `/System/Library`, the sounds of
  `/Library`, the web fonts.  What that cost was seen in the owner's first evening with the CI's image (run 953): the
  keyboard crashed six times (kbd, signal 5: "Lexicon creation failed: Lexicon resources not found" -- the Chinese
  keyboard's lexicon is in `/System/Library/LinguisticData`, one of the directories left out).  Now `mkimage26.py --whole`
  takes the volume as it is, with its two cryptexes; left out is only what the image has another form of, or what must
  not run (`WHOLE_LEFT_OUT`: the volume's own /private/var, the dyld caches as Apple packed them, Apple's own job lists,
  the Setup Assistant), and every `.lproj` directory is made, empty or not (191,232 of them: how CoreFoundation knows a
  bundle's languages).  11,509,317,632 bytes, 11.6 minutes to build on eight cores.  The image is kept on the tablet's
  storage and read from there as a page is wanted, so its size is the storage's to hold and not the RAM's; the rules of
  the smaller images (`--prune`, select-system.py's) stay in the tree for a phone that loads an image into memory.
  `tools/apfs/mkapfs.py` keeps the compressed pieces in the image's own file while it lays the image out (its `Staging`:
  beyond the most the image can take, cut back as each piece is put in its place), never a second file of the image's
  size beside it -- the images it made before are byte for byte what they were.  On the tablet: the system comes up as
  with the pruned image (the kernel starts 18 s into the session), the keyboard's daemon starts and stays up, and what
  the owner found besides the keyboard is not the pruning's: Settings' icons and the Files app's "On My iPad" are as
  they were, and Safari's film and the camera's preview still stand after their first pictures (their diagnostics
  follow).
- **The loader proves an image where it lies: `oem dsu crc` (2026-12-24, the Alldocube U880, runs 956 to 958).**  An
  image written into the tablet's storage was proved by being read whole into the kernel's window (`oem dsu load`) and
  checksummed there (`oem ramdisk crc`): a window of about 7 GB on a tablet of 8, which the whole image does not fit.
  The loader now reads the image's blocks where they lie -- whole blocks into a buffer of 8 MB of its own, through the
  image's extents -- and says a CRC-32 of every 256 MB into its log, the pieces the launcher compares (`crc_check`; the
  CRC is the one of `oem ramdisk crc`, one table for both: `arch/arm64/boot/src/dsu_crc.c`): 43 pieces of 11.5 GB in
  about a minute.  The first two tries reset the tablet: the hypervisor's watchdog bites 30 s after its last pet, and
  the loader pets it where it waits for the host; a pet before every read of the buffer now.  The launcher proves so
  wherever the image is not read into memory, and when the loader will not, says what it answered and shows its log
  (`--resident` keeps the old way, which reads first).  `workbench/loader_dsu_test.c` holds the reading against a
  bit-at-a-time CRC-32 over an image of two extents, in reads no larger than the buffer (the sanitizers caught a first
  draft reading past a buffer that was not a multiple of a block).
- **The light of an LCD panel whose brightness is a PWM of a PMIC (Qualcomm's LPG), the `lpg` backend of
  `board/backlight.c`.** `backlight { type = "lpg"; lpg = ...; lpg-slave = ...; lpg-gpio = ...; max = ...; }`: the LPG's
  registers through the PMIC arbiter, as Android's `pwm-qti-lpg` driver leaves them (the words are read from the PMIC in
  Android: [backlight.md](Documentation/backlight.md)), and the PMIC's own GPIO the PWM goes out on made the PWM's
  (its output's source the LPG). As the boot loader leaves that GPIO its output is a constant high, so such a panel's
  light was full on and could not be switched off -- the side button turned the picture black with the light still on.
  Now the slider, the display off and the run's end reach the light (seen on an Alldocube U880, 2026-12-03: 480 units at
  full, `PWM_TYPE_CONFIG` `0x20` and `ENABLE_CONTROL` `0x80` only while on; the GPIO's `DIG_OUT_SOURCE_CTL` `0x02` for
  the PWM, `0x80` as found). `tools/boards.py new --dts` reads the section from the panel's `pwms` and the PMIC's
  "pwm" pinctrl group; the test board `phone-lpg` and three scenarios in `workbench/backlight_driver_test.c`.
  (The first version of this backend wrote the LPG but made a pin *of the SoC* the PWM's -- a misreading of the
  group `lcd_backlight_pwm_default`, whose "gpio9" is the PMIC's: the light did not change. Corrected the same day.)

- **Settings' icons on the tree's road: the icon service has the device, fourteen blank rows to three (2026-12-29, the
  Alldocube U880; runs 1085 to 1090).**  The owner's "many icons of the left sidebar are not shown" (2026-12-24) was of
  Metal over Vulkan, where the board's argument `metal_hide=iconservicesagent` kept iconservicesagent off the device --
  written in the port's first week, when with the device every icon of the home screen was a placeholder -- and on the
  processor the service composes half of Settings' 28 graphic icons as tiles with no glyph.  On NativeMetal, the road by
  default since 2026-12-27, the argument is not read: in the default boot (1085) every row of the sidebar and of the
  detail pane has its icon.  On the tree's road with the service shown the device (1086 and 1087, by boot-args
  `metal_plugin=HakiosMetal metal_hide=nobody`): the home screen's icons whole -- the first week's placeholders are gone
  --, nothing crashes, and four of the 28 plain squares: Wi-Fi, Multitasking & Gestures, Control Center, iPad Storage.
  So the argument is out of the board's configuration (`phone_u880_defconfig`); `metal_hide=NAME` stays a boot-arg to
  hide one again.  Seen on boots of the changed configuration (1089, 1090): the home screen whole; Settings with three
  plain squares -- Wi-Fi, Multitasking & Gestures, Control Center -- and in one of them a corner only of Bluetooth's
  glyph; and in one boot of the two (1089) the label of one row came out a black bar, the other boot's labels whole: a
  flake of that road, not met again.
- **NativeMetal's FastSync is off unless asked for: it tore the last frame of a burst (2026-12-26, the Alldocube U880; runs
  1021, 1023 and 1025 with it on; 1024, 1035, 1036 and 1037 with it off).**  A frame now and then came with the rows under a
  horizontal seam from the frame before, and the last frame of a burst stayed so until another came (1023: the home
  screen's, torn for 57 s): 4 of 25 pictures with FastSync on, none of 28 with it off.  The screenshots read the surface,
  not the panel, and nobody had looked at NativeMetal by eye.  FastSync is the plug-in's way of fewer barriers in a frame
  and a cheaper end of a submit; two of its assumptions are not this kernel's (board/adreno7.c, adreno7_gpu_submit): the
  ring has no prologue that invalidates UCHE between submissions, which its fast static init assumes, and its epilogue
  invalidates the CCU without cleaning it, which its submit-end sync leans on its model of the dirty domains for
  (tools/gpu/native-metal/patches/0005-hakios-fastsync-opt-in-and-cache-contract.patch says it all).  Off by default now;
  `NATIVE_METAL_FAST_SYNC=1` (`exec_env=NAME:VAR=VALUE`, a boot-arg a process) turns it on with both mended -- the first
  segment's init keeps its CACHE_INVALIDATE7, the end of a submit cleans all three CCU domains --, and
  `NATIVE_METAL_KERNEL_RING_PROLOGUE=1` with `NATIVE_METAL_SLIM_SUBMIT_END=1` gives upstream's back for a comparison.
  What it costs: the lock screen's animation when the display wakes 51 frames a second with it off against 58 with it on
  (1024 against 1023); the pages' flicks, the unlock and the lock screen's drawing as before (57 to 66 a second, 1035 and
  1037).  With it on the camera daemon took a processor from the boot to the end of every run; with it off from the first
  wake only, and for a minute or more still (the entry on its pipelines, below).  Not yet: the mended, opted-in way on the
  tablet.

- **NativeMetal's compiled variants are kept from boot to boot (2026-12-26, the Alldocube U880; runs 1042 to 1044).**
  Nothing of a boot's compiles was kept: every pipeline was compiled again by every boot, the camera daemon's 324 among
  them (the entry under For whoever works on the project), and the plug-in's own cache keeps Apple's AIR alone, in /var/tmp,
  which the store leaves out.  Mesa's compiler has a disk cache of compiled variants (ir3_disk_cache.c), never asked for
  here: it is built now (shader-cache: zlib is the SDK's own), and each of the plug-in's six compilers is given a directory
  of its own (no two compile a shader to the same instructions), tools/gpu/native-metal/patches/0006, over a patch on Mesa
  beside it (patches/mesa/0002: a compiler names its cache's place, and the cache is made when the compiler first compiles
  -- a compiler that compiles nothing leaves nothing; made eagerly, the three that never compiled left a 2 MB index each,
  per user, in the archive).  Where: /private/var/db/native-adreno-metal-cache/UID/COMPILER/, the image's var.skel making
  the first root's and sticky for every user, each user's own made inside it, 0700 -- the way of the other two GPU caches'
  (root26-darwin.sh), which the store keeps.  The kind is the database, 64 MiB a compiler.  NATIVE_METAL_IR3_CACHE=0 turns
  it off, NATIVE_METAL_IR3_CACHE_DIR= names the place, NATIVE_METAL_IR3_CACHE_LOG=1 says where each went.  Seen: a boot on
  a cold cache, then one on the warm: no compile of over 200 ms in the second (seventeen in the last 140 s of the first),
  cameracaptured idle after a short burst where it took a processor to 205 s before, the cache the same at the end (154
  files, 12.7 MB, mobile's; the window server's, uid 276, beside it).  flock, which the database kind is held together by,
  was tried on the data volume's files first (flocktest: taken, refused to a second descriptor and to another process).
  Not changed: the lowering of AIR to NIR is done again at every boot (what the cache is keyed by) -- and the first wake of a
  boot is of it (the next entry).

- **On the Metal-over-Vulkan road too, compiled variants are kept from boot to boot (2026-12-26, the Alldocube U880; runs
  1047 and 1048).**  Turnip, the Vulkan driver there, was built without Mesa's disk cache; it is built with it now
  (shader-cache: zlib is the SDK's own; tools/gpu/build.sh keeps Turnip's options as one sum, a tree configured with others
  made again), and the Metal plug-in names its place before the Vulkan device is made (HakiosMetalCA.m, where it names
  TU_DEBUG): /private/var/db/turnip/UID/, the image's var.skel making the first root's and sticky for every user, each
  user's own made inside it -- as the caches beside it, and not under db/m2v, where the store keeps the newest 24 MB alone.
  The database kind, 64 MiB; what the environment names already is left to it.  Seen: a boot on the cold cache,
  cameracaptured a processor's whole to the end, as in every run before; the next boot: 17 s of it in twenty, idle after;
  the cache the same at the end (153 files, 10.9 MB).

- **Some glyphs' strokes were broken on NativeMetal in the turned layout: no fragment shader of these GPUs gets (ei) any
  more (2026-12-27 and 28, the Alldocube U880; runs 1053 to 1084; the owner's eye first).**  Only with the interface
  turned 90 degrees (the lock screen landscape, the clock's digits vertical in the panel's frame): upright the same
  clock had no hole in three runs; turned, 150 to 230 against 56 on the other road (a count of the digits' pixels whose
  colour is far from their neighbours').  The holes sat on one native row in four.  Of 85 fragment shaders in a frame,
  five read a varying through the perspective barycentric (the lock screen's glass shaders, the home affordance, a
  downsample) and they were the broken ones.  By boot-args, one a run: the texture prefetch, the end-of-quad, the hoisted
  early discard, fine derivatives, half precision, anisotropy, an explicit level 0, wave-128, a wait-for-idle after
  every draw, the perspective division with the viewport transform off, and a varying slot made odd or even (the erratum
  QCTDD08049535's count) -- none of them; every non-flat input through the no-perspective interpolator: whole; and the
  (ei) taken off the fragment shaders' inputs: whole every time (0 to 9 in three runs).  So it was the other half of
  that erratum, which Mesa wrote down on 2026-10-26 for a7xx gen1 and gen2: varyings loaded behind an (ei) placed right
  after the barycentric come back garbage unless the (ei) is removed or moved much later; our Mesa (2026-03) and upstream
  NativeMetal, which has nothing on it (22 commits since our pin), predate that, and a sibling port carries a boot-arg
  for it (hakios-alioth, metal_fd_nonpos_pad).  The fix: tools/gpu/native-metal/patches/mesa/0003 -- on gen 7 without
  the A750 a fragment shader gets no (ei) at all (every fragment shader is given the perspective barycentric's system
  value, so "the ones that read it" is all of them), the dummy bary.f that unblocks the varying storage kept, without the
  flag; NM_V2_FS_EI=persp|none|dummy|stock for an A/B, and patch 0009 keeps that choice in the key of the pipelines the
  disk cache keeps.  Seen: the holes 5 and 5 on the two wakes of a boot (1083), and in the next run the home screen's
  pages, Settings' list, a film in Safari and the camera whole, with no crash (1084).  The way there cost three crashing
  images: both first ways of taking the flag off built that dummy bary.f without its register (a null dereference in the
  compiler, ir3_collect_info: every process that compiled such a shader died at it, 15 times in 200 s -- a call through
  garbage it looked like, until the crash records were read: every frame right after a call, for one load base of the
  bundle).
- **The launcher's giving-up crashed where the kernel did not start (2026-12-27).**  A boot image whose line of arguments was
  1214 bytes long (fifteen `exec_env=` variables for each of two processes, a bisect's all-on run) left the kernel unstarted;
  the launcher said so and then, in `give_up()`, handed it the loader's log where a path was wanted: a TypeError, before
  its own `fastboot reboot` -- the tablet came back by the loader's watchdog instead (run 1061).  The second argument is
  the loader's DSU log now, as at every other call.  Why the kernel did not start is not known: the length is the
  suspicion (every shorter line started it), so boot arguments are kept short.

- **A film's and the camera's frames were drawn as raw YCbCr on NativeMetal: converted now (2026-12-26, the Alldocube U880;
  runs 1053 to 1055; the owner's eye first).**  The Adreno's texture unit gives a two-plane YCbCr format back as (Y, Cb, Cr)
  and converts nothing: the plug-in bound a '420v' surface as that format, and no shader, sampler word or the Rust plan turned
  it into colour, so CoreAnimation drew luma as red and chroma as green and blue -- a film's cyan bar (Y, Cb, Cr of 180, 170,
  2) came out (169, 164, 16), its blue bar as green.  The other road is right because its plug-in serves the format as a copy
  converted on the processor (HakiosMetalCA.m); tools/gpu/native-metal/patches/0008 brings the same into this one, through
  its own shadow-root machinery: a texture of Apple's private format 500 over a '420v' or '420f' surface is an RGBA8 copy
  converted from both planes when the surface's seed moves, the range by the FourCC and the matrix by the surface's
  (IOSurfaceYCbCrMatrix: 709, 2020, else 601), sampled only; the single-plane R8 and RG8 views stay as they were.  Seen:
  the film's bars as on the other road, to the value (1055 against 1054), and the camera's preview by the owner's eye.  The
  cost: 2 to 6 ms a frame for 640 x 360, 4 ms warm for 1280 x 720, in the thread that commits -- a fifth of a processor at
  thirty frames of 720p, and 13 to 33 ms for a preview the size of the panel.  NATIVE_METAL_YCBCR_CONVERT=0 is the raw planes
  again (the plug-in's line of each conversion stays), =always converts at every commit, for a producer that never moves
  the seed.

- **The plug-in's cache of whole pipelines is kept from boot to boot: the first wake of a boot 0.16 s after the key
  (2026-12-26, the Alldocube U880; runs 1049 and 1050).**  The plug-in has a disk cache of its own, of whole pipelines
  (air_cache.cpp: a pipeline's IR3 and its reflection, keyed by the function's AIR and the compile's options), which the
  entries above took for a cache of AIR alone: by the frontend's choice of its directory it went to /var/tmp, empty at
  every boot, so every pipeline was lowered to NIR again by every boot -- and with the IR3 variants' cache warm the first
  wake still waited 4.4 to 4.8 s for the lock screen's backdrop pipelines to be lowered.  tools/gpu/native-metal/patches/0007:
  the cache beside the compilers' ones, /private/var/db/native-adreno-metal-cache/UID/air/, the bundle's identity in its key
  (the revision of the compiler ends in the image's LC_UUID, as Mesa's own cache is told of a build), 64 MiB a user and the
  oldest entries out first.  NATIVE_METAL_AIR_CACHE_KEPT=0 leaves the choice upstream's, NATIVE_METAL_AIR_CACHE_MAX_MB=
  names the bound, NATIVE_METAL_AIR_CACHE_LOG=1 says each found and stored.  Seen: a boot on the cold cache (1049: 12.7 MB
  in 154 files before it, 23.0 MB in 1628 after), then one on the warm (1050): the lock screen's first frame 0.16 s after
  the key, no compile of over 200 ms, cameracaptured idle from the first look at it, and in the log's last 140 s
  seventeen pipelines found and none stored.

- **The first wake of a boot: the lock screen 4.4 to 4.8 s after the key, the second wake's under a second -- found where it
  went, and solved by the entry before it (2026-12-26, the Alldocube U880; runs 1036, 1037 and 1044 to 1046; 0.16 s in
  1050).**  backboardd's thread of
  CoreAnimation takes 2.8 to 3.5 s of a processor at the first wake alone.  Not the wallpaper's stripes: the window server
  draws those by the path renderer when SwiftUI shows them (libhakios-wallpaper turns them into pictures by a timer's
  look, every five seconds after its first minute); looked at before every commit instead (a run loop observer ahead of
  CoreAnimation's), the first wake was the same 4.8 s, and that is not kept.  The kernel's profiler on the window server
  (hakios_prof=backboardd, hakios_prof_secs=1, the second before the lock screen's first frame): its hottest code is the
  plug-in's own, Mesa's NIR at work -- nir_opt_peephole_select, nir_algebraic_impl, copy_prop_vars_cf_node,
  nir_remove_dead_variables, nir_lower_global_vars_to_local, the hash tables under them --: the lowering of AIR to NIR and
  its optimization, a second and more for each of the lock screen's backdrop pipelines
  (CS-TPG-SPEC fn=backdrop_capture_compute_tile_lph), made as the frame that first needs them is drawn.  The disk cache
  of IR3 variants is keyed by the NIR this leaves, so it covers none of it; the second wake finds the pipelines made.  The
  plug-in's own cache of whole pipelines was the lever all along (the entry before this one).

- **rwtouch says which frame its positions are in (2026-12-25, the Alldocube U880; run 982).**  Its comment promised fractions
  of the screen, 0 0 the top left corner.  The node takes the touch screen's own frame, and on the Alldocube U880 UIKit's
  picture is turned 180 from it (the event server sets GraphicsOrientation 2 on the touch service, and the screenshots of
  the window server's surfaces come out upside down): a tap written for a point of the screen landed at the point turned
  half round, a drag written for Settings' list fell in the twenty points between the sidebar and the cards, where nothing
  scrolls, and "swipe up from the bottom edge" pulled the notification centre down.  A tap written (0.594, 0.374) opened
  the camera, whose icon lies at (0.406, 0.626) of the screen as UIKit shows it; with the positions turned, a drag in
  Settings' list moved it (527 frames in 20 s, run 983).  The comment says so now; the tool is as it was.
- **A film in Safari plays on and the camera's preview moves: the window server is told of each frame shown (2026-12-24,
  the Alldocube U880; runs 953, 954, 955, 958 and 961 without, 962 with).**  The owner's first evening with the CI's image:
  Safari's video and the camera's preview stood still.  The decoder answered 120 calls in 1.4 s and dropped every picture
  after ("40 of the session's surfaces were still held by others after 40 ms"); the 40 were held by backboardd and
  mediaplaybackd with every use count at 0 -- Apple's image queue: the player registers each picture with the window server
  (QuartzCore's `CAXPCImageQueue`), which keeps it until the player unregisters it, and the player waits for the queue's
  word that the picture was shown.  The word never came: the window server ends a frame only when the display tells it that
  the frame is on the glass -- IOMobileFramebuffer's frame information, notification type 3, for which QuartzCore takes a
  run loop source only when the connection answers which entries it has (selector 74) --, and this port's driver answered
  "none" (run 961: selector 74 answered 0, no port of type 3, callbacks for types 7 and 9 only; read in
  IOMobileFramebuffer.framework 27.2 at 0x18451d784 and 0x22cc1eea8).  The driver now answers three entries
  (`Presentation_time`, `Requested_presentation`, `Last_Fence_or_Event_Time`) and, at the first refresh after each swap,
  tells the window server the swap's number and its times in the framework's shape (64-bit words: the mask of the entries,
  the swap, a word an entry).  The callback that reaches (0x184307ab4) is the one caller of `Render::ImageQueue::did_display`,
  which reports pictures shown ("IQDidPresent"): the player and the camera's sink let theirs go.  A second thing kept
  Apple's pools from taking a buffer back: the port a pixel buffer pool makes of each of its buffers (its wiring assertion,
  `IOSurfaceClientCreateMachPortWithOptions` with option 1) was counted a use, as every other port is, and a pool asks
  `IOSurfaceIsInUse` before it takes a buffer back; that port is a hold and no use now.  Run 962: the film at 5.867 s,
  10.167 s and 14.567 s in three pictures (176, 305 and 437: thirty a second), the pool's ten buffers going round where 82
  surfaces were made before, the camera's preview moving, the queue's own log (CA_LOG_IMAGE_QUEUE_FRAMES, in the process
  that owns the queue: mediaplaybackd) 456 pictures "used 1", and nothing crashed.  A diagnostic stays with it, behind
  `surftrace_of=`: the user stack of whoever makes a port of a traced surface, and the process a port's last right dies in.
  (The test page's HEVC film carries the tag `hev1`, which Safari does not play: it showed that it cannot before and
  after.)
- **The Metal-on-Vulkan road's shader cache has its directory (2026-12-24, the Alldocube U880; runs 963 to 965).**
  `HakiosMetalCA.m` keeps each process's compiled stages in `/private/var/db/m2v/UID` when that directory is root's and
  01777 (the reasons of `hm_own_cache_dir()`), and var_store keeps those across boots; the skeleton of `/private/var`
  never made it -- its line was there for the other road's directory (`db/hakios-metal-cache`) only --, so every process
  went to `/private/var/tmp/m2v`, root's and empty at every boot, and iconservicesagent, of the user `_iconservices`, was
  refused there and had no device at all: it composed the graphic icons of Settings' rows on the processor, and of its 28
  rows 14 came out with no pixel that has any alpha (Wi-Fi, Bluetooth, Battery, Camera, Control Center, Home Screen & App
  Library, Multitasking & Gestures, About, iPad Storage, AppleCare & Warranty, Picture in Picture, Dictionary, Fonts,
  Keyboard) -- the owner's "many icons of the left sidebar are not shown".  The line is in
  (`darwin/userland/root26-darwin.sh`).  With it, and the agent shown the device on both gates (boot-args `metal_all=1
  metal_hide=nobody`), its cache is `/private/var/db/m2v/276`, it opens the device, and 24 of the 28 rows come out whole
  (`gicons`, a tool of the runs, asks the agent for each row's picture as Settings does and counts the pixels); four are
  still blank on that road -- Wi-Fi, Multitasking & Gestures, Control Center, Home Screen & App Library --, and by default
  the agent is still hidden from the device (`metal_procs=SpringBoard metal_hide=iconservicesagent` in the board's
  configuration), so Settings shows the fourteen.
- **The launcher waits for Android with the host's adb server kept honest (2026-12-24, run 959).**  After a run the tablet
  was up as a whole and the launcher said it was not: `adb devices` held it "offline" for minutes, after the tablet had been
  the loader, the firmware's fastboot and Android in one session; a new adb server sees it at once.  When the state is
  offline for a minute, the launcher starts the server again and goes on waiting.
- **The Files app's "On My iPad" lists what is there (2026-12-24, the Alldocube U880; runs 953 and 958 without, 960
  with).**  The page said "content unavailable: the connection to the server timed out", and the port's own hook said why
  at every boot: "the boot volume's node: MISSING (TGlobalNodes::BootNode() is nil) -- file URLs are answered nil, not
  looked up" (it keeps the Files app's service from crashing in `TNode::GetNodeFromPath` instead).  The node is made once
  by DesktopServicesPriv from the root URL's volume identifier, which CoreServicesInternal answers from a record it keeps of
  the volume, with its UUID only when the kernel gives `ATTR_VOL_UUID` back; read in the dyld cache of 24B119, two things of
  the port stood in the way.  The read-only APFS root did not say what a volume has -- `f_attributes` was left to the VFS
  layer's defaults --, and CoreServicesInternal, at its start in every process, reads the root's `ATTR_VOL_ATTRIBUTES` and
  drops from every URL's resource properties what the root does not list: a creation date or an entry count was never
  asked of a file on /private/var either, whose RAM filesystem has both.  The root now reports every attribute valid, as
  the volume that is written and the RAM filesystem do (`fs/apfs/apfs_vfsops.c`).  And the RAM filesystem did not answer
  what FileProvider's LocalStorage domain -- the "On My iPad" -- asks of a volume it is told is APFS (`fs/ramfs/ramfs.c`;
  the reference port met the same on its own /private/var): `FSIOC_CAS_BSDFLAGS`, with which revisiond marks every item the
  domain's extension makes `UF_TRACKED` (without it the making of an item fails), the sync roots ('J' 72 and 'J' 74: the
  domain marks its "File Provider Storage" directory and checks every item against it), and "maintain directory stats"
  ('J' 2, asked before an identifier is handed out).  The hook is as it was and says what the system answered when the
  node is missing again.  Run 960: "the boot volume's node: there", a folder of the owner's listed under "On My iPad", and
  fileproviderd's log without an error but iCloud Drive's (no account).
- The kernel's address space on a phone whose system image lies in its static region (`0004-mach.patch`,
  `ZONE_MAP_VA_SIZE`): the zone maps took 24 GB of it before anything else, the compressor 7 GB, and the rest was cut
  into the pointer, the private data and the shared data ranges -- with a 4 GB image in the region, 223 MB each. The
  shared range keeps the files' pages of the memory filesystem and the data of Mach messages; on eight cores (an
  Alldocube U880, 2026-12-03) it was full a minute into the boot: the reads of the system image failed and daemons
  died of SIGBUS on its pages, `nearbyd`'s code signature could not be loaded and launchd panicked the kernel; the
  files' writes failed after it (`ramfs: the kernel's shared data range refuses a slab`). The zone maps take 12 GB
  now: the zones never hold more pages than `ZONE_MAP_MAX`, 8 GB, and each range has 4.2 GB. `kmem:` lines in the log
  say what the map holds, by tag, for the first two minutes of a run.
  It also wrote every piece without its first four bytes: the payload's header, at the start of the area a piece is
  received in, was zeroed to say that no payload is there any more before the piece was written to the storage
  (2026-12-03, on an Alldocube U880: every 32 MB of a 4 GB system image, found by a CRC of what was read back);
  the header is zeroed after the piece is written.
- **The camera daemon's pipelines: a processor whole for a minute or more after the first wake, on both roads (2026-12-26,
  the Alldocube U880; runs 1026 to 1038).  Solved on both roads by disk caches of compiled variants, a boot later (the two
  entries under Fixes: NativeMetal's, 1043 and 1044 after it; Turnip's on the Metal-over-Vulkan road, 1047 and 1048).**
  cameracaptured took one processor whole: on NativeMetal from the
  first wake on, for 22 s in one run (1035), 60 in another (1036), 100 in a third (1037); on the Metal-over-Vulkan road for
  the run's whole length (1020, 1026, 1028); with FastSync on, from the boot (1029) -- there a kernel's wrong result was
  being retried, as well.  The kernel's stack dumper on it (boot-arg stacks=cameracaptured, one name): a thread of the
  plug-in's in Mesa's compiler, `_ir3_shader_get_variant` by `_ir3_compile_shader_nir`, `_ir3_cf`, `_ir3_find_ssa_uses`.
  A line of the compiler's for a compile that takes a while (tools/gpu/native-metal/patches/mesa/0001: the shader, its
  instructions, the time of each stage; the port's patches on Mesa have their place there, applied after UniXNU's), and
  for a day marks of every stage (not kept): every compile ends.  The daemon makes pipelines of the camera's raw processing
  (H13FastDemosaic, H13FastRawScale, H13FastBayerProc, ChromaticAberrationRecovery: 85 kernels, 60 to 18800 NIR
  instructions), most in 30 to 300 ms; one, H13FastDemosaic::ispQDEMGreenStage (13500 instructions), 95 times and more in
  variants, the first two of them 12 s each (the registers 4.6 s), the rest 200 to 600 ms; six kernels it cannot have (AIR
  compile failed: an imageblock copy the front end has not; IR3 spill-matrix complexity).  `__ulock_wait`, which the
  plug-in's executor threads wait on, was tried by a program of a day (ulocktest, four thread policies): it blocks, is woken
  and times out as it should.  Not known still: what asks for the pipelines at the wake, and why one kernel in so many
  variants.

- **The tablet's data volume, repaired by hand after a day of SpringBoard trapping at boot: the system containers of a
  volume's first boot have no access entries (2026-12-25, the Alldocube U880; runs 985 to 1016).**  After a run on NativeMetal
  (984) every boot of the Metal-over-Vulkan road trapped SpringBoard as it started -- a `brk #0` in BaseBoardUI by
  PosterUIFoundation and PaperBoardUI, 13 to 48 times a boot, the screen black with a spinner.  Not the display path (as many
  with scanout off and with it on) and not of the day's changes to the kernel: the data volume's.  Found by halves, with
  `var_store_skip` and short boots that save nothing (992 to 1012), down to one container: `containers/Data/System/98AAE69E…`,
  SpringBoard's own system container as the volume's first boot had made it -- its directories root's and of mode 0, owner
  -2, with no access entries, so that SpringBoard, which runs as mobile, cannot enter it.  The container manager, making it
  again in a later boot (1013: the saved one left out at the load, the volume then saved by hand), puts two entries on its
  directories, and SpringBoard has lived through every boot since, on both roads (1014 to 1016, after a NativeMetal run
  with the same gestures as 984).  Not known: what of a first boot leaves the entries out, and what since 984 makes
  SpringBoard's wallpaper system want that container.  Twelve of the 28 system containers of that first boot are made the
  same way (root's, no entries: apsd's, lsd's, backboardd's among them) and are kept in the volume.  Nothing of this is in
  the tree: the store was read from the host by tools written for the day (`hakios-pin map` for the pinned file's blocks;
  the archive's entries: header, path, attributes, contents, each entry padded to 8).
- `make check` lints again, and the CI's check job runs the tree's lint (`tools/lint.sh`) on the tree it assembles:
  three failures had collected that nobody ran (the check job parsed the scripts only) -- the userland's copy of
  `board/audio.h` did not say `TABLET_FW_MAX`; five comments named the device repository's launcher by the project's
  old name, which `check-publishable.sh` refuses; `metal-plugin.md` named a path of the device repository as the
  tree's (2026-12-24).  `make docs-check` still fails, on `boot-args.md`: `tools/bootargs.py` takes the first comment
  that says "boot-arg NAME=" for the argument's own, and the text it makes differs between two checkouts of one tree
  -- to be mended in the tool.
