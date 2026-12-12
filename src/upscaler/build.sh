#!/bin/bash
# Copyright (c) 2026 Syluxium Industries
# SPDX-License-Identifier: MIT
set -euo pipefail
SRC=$(cd "$(dirname "$0")" && pwd)
FSR="$SRC/../../third_party/fsr-sdk"
OUT=${1:-$SRC/../../build/upscaler}
mkdir -p "$OUT"
cd "$OUT"
printf 'LIBRARY kernel32.dll\nEXPORTS\nLoadLibraryA\nGetProcAddress\nGetEnvironmentVariableA\nCreateFileA\nWriteFile\nCloseHandle\nGetCurrentProcessId\nQueryPerformanceCounter\nQueryPerformanceFrequency\nGetProcessHeap\nHeapAlloc\nHeapFree\nGetModuleFileNameA\nReadFile\n' > kernel32.def
llvm-dlltool -m i386:x86-64 -d kernel32.def -l kernel32.lib
clang++ --target=x86_64-pc-windows-msvc -std=c++17 -O2 -ffreestanding -fno-builtin -fno-stack-protector -mno-stack-arg-probe \
    -fno-exceptions -fno-rtti -fno-threadsafe-statics -Wall -Wextra -Wno-unused-parameter \
    -I"$FSR/upscalers/include" -I"$FSR/api/include" -c "$SRC/xess_fsr.cpp" -o xess_fsr.obj
lld-link /nologo /dll /nodefaultlib /entry:DllMain xess_fsr.obj kernel32.lib /out:libxess.dll
echo "$OUT/libxess.dll"
