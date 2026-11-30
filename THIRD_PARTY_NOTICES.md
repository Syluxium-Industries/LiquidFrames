# Third-party notices

LiquidFrames is Copyright (c) 2026 Syluxium Industries, free software under the GNU Affero General
Public License v3.0 or later (see LICENSE). Its frame generation engine, Syluxium Motion, is Syluxium
Industries' own open-source project, used under the MIT License (below).

LiquidFrames includes the following third-party components. Each is used under the MIT License, whose
terms require the notices below to be included with copies of the software. These notices apply only
to the components they name.

## Syluxium Motion

The frame generation engine (a separate project, Copyright (c) 2026 Syluxium Industries).

```
MIT License

Copyright (c) 2026 Syluxium Industries

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## Dear ImGui

The app's user interface toolkit (`third_party/imgui`, core and Vulkan backend, unmodified). The
bundled stb headers (imstb_truetype.h, imstb_rectpack.h, imstb_textedit.h, by Sean Barrett) are used
under their MIT License alternative, and the embedded default fonts (ProggyClean, ProggyForever,
Copyright (c) 2004, 2005, 2019, 2023 Tristan Grimmer, Copyright (c) 2026 Disco Hello) are MIT-licensed.

```
The MIT License (MIT)

Copyright (c) 2014-2026 Omar Cornut

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## AMD FidelityFX Super Resolution 1

The FSR 1 upscaler (`third_party/ffx-fsr1`).

```
Copyright (c) 2021 Advanced Micro Devices, Inc. All rights reserved.

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
```

## toml11

Configuration file parsing (compiled in from https://github.com/ToruNiina/toml11).

```
The MIT License (MIT)

Copyright (c) 2017 Toru Niina

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
```

## Vulkan-Headers

The Vulkan API headers (Copyright 2015-2026 The Khronos Group Inc.), licensed "Apache-2.0 OR MIT";
LiquidFrames uses them under the MIT License.

```
MIT License

Copyright (c) 2015-2023 The Khronos Group Inc.

Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

## AppImage runtime (only in the .AppImage download)

The `.AppImage` download starts with the AppImage type 2 runtime, a separate program that mounts the
file and starts LiquidFrames (https://github.com/AppImage/type2-runtime, commit fedfad5). It is not
part of LiquidFrames' own code and is not linked with it. The runtime is licensed under the MIT
License and contains these components, each under its own license:

- AppImage type 2 runtime: MIT License (https://github.com/AppImage/type2-runtime/blob/main/LICENSE)
- libfuse: GNU Lesser General Public License, version 2.1
  (https://github.com/libfuse/libfuse/blob/master/LGPL2.txt)
- squashfuse 0.5.2: BSD 2-Clause License (https://github.com/vasi/squashfuse/blob/master/LICENSE)
- zstd: BSD License (https://github.com/facebook/zstd/blob/dev/LICENSE)
- zlib 1.3.2: zlib License (https://zlib.net/zlib_license.html)
- musl libc: MIT License (https://git.musl-libc.org/cgit/musl/tree/COPYRIGHT)

The complete source code of the runtime, including libfuse, is available from
https://github.com/AppImage/type2-runtime. Under the LGPL you may replace the runtime with a modified
version: extract the app with `./LiquidFrames-*.AppImage --appimage-extract`, then rebuild the image
with your runtime. The runtime's own license notice is printed by
`./LiquidFrames-*.AppImage --appimage-help`. The `.tar.gz` and `.run` downloads do not contain the
runtime.

## Fallback libraries (only in the .AppImage download)

The `.AppImage` download carries copies of four small libraries, used only when the system does not
have them: `libxkbcommon-x11` (libxkbcommon 1.5.0), `libxcb-xkb`, `libxcb-res` and `libxcb-shape` (libxcb 1.15). Both
projects are under MIT-style licenses; their full copyright notices and license texts are in
`usr/share/doc/liquidframes/licenses/` inside the AppImage and in `packaging/licenses/` in the source.

## System libraries (not included)

LiquidFrames uses libraries that are part of the user's operating system and are not distributed with
it: the C and C++ runtime libraries, the Vulkan loader and GPU drivers, libxcb and libxkbcommon (the
`.AppImage` download has the fallback copies named above).
