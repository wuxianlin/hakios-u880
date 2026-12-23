# Licences and third-party notices

What a release of this repository carries that is not its own, and the licence of each. The sources are not here: each is
taken at the commit the build names, and the build applies what the port adds.  NativeMetal is in a release only where `gpu native`
was asked for before its system image was made: without it the system image carries HakiosMetal's bundle alone, and a release is the
same as any other.

## TrollStore (github.com/opa334/TrollStore; here iola1999/TrollStore, branch main, at `0aa937c4a0cf3a0cf043f099f7bb5c2c67dae964`, with this repository's two patches, `tools/trollstore/patches/`)

The application installer of the images, `TrollStore.app` and its root helper `trollstorehelper`. MIT, except
`RootHelper/uicache.m`, BSD-4-Clause. Its source is not in this repository; `tools/trollstore/build.sh` fetches the commit and
applies the patches.

```
TrollStore -- https://github.com/opa334/TrollStore (iola1999/TrollStore at 0aa937c4a0cf3a0cf043f099f7bb5c2c67dae964)
TrollStore.app and trollstorehelper are built of it.

Copyright (c) 2022-2026 Lars Fröder

Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
documentation files (the "Software"), to deal in the Software without restriction, including without limitation the
rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to
permit persons to whom the Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or substantial portions of
the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO
THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF
CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS
IN THE SOFTWARE.

RootHelper/uicache.m, in trollstorehelper -- BSD-4-Clause

Copyright (c) 2019 CoolStar,
   Modified work Copyright (c) 2020-2022 Procursus Team <team@procurs.us>
   Modified work Copyright (c) 2022-2026 Lars Fröder <opa334@protonmail.com>

 Redistribution and use in source and binary forms, with or without modification, are permitted provided that the
 following conditions are met:
 1. Redistributions of source code must retain the above copyright notice, this list of conditions and the
    following disclaimer.
 2. Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the
    following disclaimer in the documentation and/or other materials provided with the distribution.
 3. All advertising materials mentioning features or use of this software must display the following
    acknowledgement:
      This product includes software developed by CoolStar.
 4. Neither the name of the copyright holder nor the names of its contributors may be used to endorse or promote
    products derived from this software without specific prior written permission.

 THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS ``AS IS'' AND ANY EXPRESS OR IMPLIED
 WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A
 PARTICULAR PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY
 DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
 PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
 CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR
 OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH
 DAMAGE.

## NativeMetal (github.com/UniXNU/NativeMetal, main, at `7b8620cbd28a257d87d67d1ce3298dd4ad7f8911`, with this repository's four patches, `tools/gpu/native-metal/patches/`)

The other Metal driver, `NativeAdrenoMetal.bundle` on the system volume: in an image, and so in a release, only where `gpu native`
was asked for before the system image was made. BSD-2-Clause-Patent. Its source is not in this repository;
`tools/gpu/native-metal/build.sh` fetches the commit and applies the patches. The same licence and the same text cover the 39
patches to Mesa that the script applies to Mesa (`adreno-compiler-inputs.json` of github.com/UniXNU/UniXNU, at the commit the
script names), whose LICENSE says the same: they are in NativeAdrenoMetal.bundle as much as the compiler they patch is.

```
NativeMetal -- https://github.com/UniXNU/NativeMetal (main at 7b8620cbd28a257d87d67d1ce3298dd4ad7f8911)
NativeAdrenoMetal.bundle is built of it, with this repository's four patches.
The 39 patches to Mesa are UniXNU's, at the commit tools/gpu/native-metal/build.sh names.

Copyright (c) 2026, UniXNU contributors. All rights reserved.

SPDX-License-Identifier: BSD-2-Clause-Patent

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice,
   this list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

Subject to the terms and conditions of this license, each copyright holder
and contributor hereby grants to those receiving rights under this license
a perpetual, worldwide, non-exclusive, no-charge, royalty-free, irrevocable
(except for failure to satisfy the conditions of this license) patent
license to make, have made, use, offer to sell, sell, import, and otherwise
transfer this software, where such license applies only to those patent
claims, already acquired or hereafter acquired, licensable by such copyright
holder or contributor that are necessarily infringed by:

(a) their Contribution(s) (the licensed copyrights of copyright holders and
    non-copyrightable additions of contributors, in source or binary form)
    alone; or

(b) combination of their Contribution(s) with the work of authorship to
    which such Contribution(s) was added by such copyright holder or
    contributor, if, at the time the Contribution is added, such addition
    causes such combination to be necessarily infringed. The patent license
    shall not apply to any other combinations which include the
    Contribution.

Except as expressly stated above, no rights or licenses from any copyright
holder or contributor is granted under this license, whether expressly, by
implication, estoppel or otherwise.

DISCLAIMER

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDERS OR CONTRIBUTORS BE
LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
POSSIBILITY OF SUCH DAMAGE.
```

## Mesa (gitlab.freedesktop.org/mesa/mesa, at `85fda3b36405bcaea8bffc64aa4f2651dc90770d`, with UniXNU's 39 patches)

The shader compiler linked into NativeAdrenoMetal.bundle: 14 archives of Mesa's compiler (ir3, NIR, the SPIR-V reader, the
layout and register headers, and what they need), MIT -- each of their directories says so in the SPDX line of its meson.build --,
as Mesa's own `docs/license.rst` says of the whole: the core is MIT, most of the code MIT, individual files maybe their own. (One
of the 14, `libblake3.a`, is Mesa's copy of BLAKE3, whose directory carries no SPDX line: upstream Mesa gives it out under
CC0-1.0 or Apache-2.0 with the LLVM exception -- to be written out here with the next review of licences.) The archive of the
revision is taken from the mirror the pin names (`MESA_URL=`), and proven by git's tree of the commit. Turnip, the Vulkan driver
of the GPU's user space (`gpu/build.sh`), is built of Mesa 26.3.2 under the same licence.

```
Valid-License-Identifier: MIT
SPDX-URL: https://spdx.org/licenses/MIT.html
Usage-Guide:
  To use the MIT License put the following SPDX tag/value pair into a
  comment according to the placement guidelines in the licensing rules
  documentation:
    SPDX-License-Identifier: MIT
License-Text:

MIT License

Copyright (c) <year> <copyright holders>

Permission is hereby granted, free of charge, to any person obtaining a
copy of this software and associated documentation files (the "Software"),
to deal in the Software without restriction, including without limitation
the rights to use, copy, modify, merge, publish, distribute, sublicense,
and/or sell copies of the Software, and to permit persons to whom the
Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
DEALINGS IN THE SOFTWARE.

License and Copyright
=====================

Disclaimer
----------

Mesa implements various APIs, including `OpenGL`_, `OpenGL ES`_,
`Vulkan`_ and `OpenCL`_. Even though Mesa implements these APIs, the
implementation isn't formally conformant on all combinations of drivers
and hardware. `Khronos`_ maintains lists of conformant implementations
for each of their APIs, as well as `trademark details`_.

This project is called *Mesa*, *Mesa3D*, or *The Mesa 3-D graphics library*.

.. _OpenGL: https://www.opengl.org/
.. _OpenGL ES: https://www.khronos.org/opengles/
.. _Vulkan: https://www.vulkan.org/
.. _OpenCL: https://www.khronos.org/opencl/
.. _Khronos: https://www.khronos.org/
.. _trademark details: https://www.khronos.org/legal/trademarks/

License / Copyright Information
-------------------------------

The Mesa distribution consists of several components. Different
copyrights and licenses apply to different components. For example, the
GLX client code uses the SGI Free Software License B, and some of the
Mesa device drivers are copyrighted by their authors. See below for a
list of Mesa's main components and the license for each.

The core Mesa library is licensed according to the terms of the MIT
license.

Most of the Mesa code is licensed under MIT license,
but individual files may have their own licenses.

You may find all the licenses used within this project in the licenses/ directory.

Attention, Contributors
-----------------------

When contributing to the Mesa project you must agree to the licensing
terms of the component to which you're contributing. The following
section lists the primary components of the Mesa distribution and their
respective licenses.

Mesa Component Licenses
-----------------------

In general, consult each source file SPDX identifier for license terms.
```
