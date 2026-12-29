# SPacked

A small runtime packer for 64-bit Windows executables. `spack.exe` compresses a native
x64 EXE, appends it as a `.sdata` section to a small loader (the stub), and the stub
maps and runs the original EXE from memory when the packed file is started.

Written in C with MinGW-w64 as a hands-on PE loader project: the interesting part is
`stub/stub.c`, which does the decompression, manual mapping, relocation, import
resolution and jump to the original entry point.

## Build

Needs MSYS2 with the `mingw-w64-ucrt-x86_64-gcc` and `mingw-w64-ucrt-x86_64-binutils`
packages; `build.cmd` expects them in `C:\msys64\ucrt64\bin`.

```
build.cmd
```
