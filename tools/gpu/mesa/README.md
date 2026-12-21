# The Darwin patches of the Turnip, carried onto Mesa 26.3.2 (2026-12-17)

Mesa 25.0.7's eight (the port's working build's, not kept here) read onto the release of 2026-12-09. Each file begins with what the
carrying changed; the diffs were made by cherry-picking each patch of 25.0.7 onto pristine 26.3.2 in a git repository of the
three trees and reading every conflict. Applied by `tools/gpu/build.sh` (the step `turnip') in this order, on the archive of Mesa 26.3.2 checked by its hash, then
signed as the other libraries of the small image:

| in order | what it is | of 25.0.7 |
|---|---|---|
| `freedreno-darwin.patch` | hakios-drm (the stand-in for libdrm) in Mesa's build; three small things of gallium's freedreno | kept, three files dropped that Mesa no longer has |
| `turnip-darwin.patch` | Turnip's msm backend over hakios-drm; IOSurfaces and host pages as buffers; the driver as its own loader; `u_sync_provider.c`; the cache line on Darwin | kept, and four things of 26.3.2's own ways |
| `turnip-fbgmem.patch` | `TU_DEBUG=fbgmem`: a pass that samples its own attachment stays in tile memory (measuring) | the flag renumbered to bit 48 |
| `turnip-utrace-file.patch` | `MESA_GPU_TRACEFILE` is a file a process | reworked over Mesa's own `%p` |
| `ir3-round-default.patch` | `cov` rounds to nearest when nothing says otherwise | as it was |
| `ir3-ssbo-subdword.patch` | sub-dword SSBO access asks for dwords | as it was |

Not carried: `turnip-z-counts.patch` (sixteen flags of measuring; eight of its twelve files would not merge as they are) and
`ir3-shift-split.patch` (Mesa has no `create_shift()` any more: the folding it mended is gone).

`hakios-drm/` here is the port's, as its `xf86drm.h` and `hakios.drm.c` stood for 26.3.2 (a SET_PARAM that is not the
program's name is refused, and a submit's syncobj entry is read by its shape); the tree's own copy, under
`components/metal/plugin/tools/mesa/`, is the older one, which its compiler is built with.

With the Turnip of 26.3.2 an image goes with `gpu_bisect=0` (phone_u880's arguments do).
