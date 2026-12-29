# SPacked

A small runtime packer for 64-bit Windows executables. `spack.exe` compresses a native
x64 EXE, appends it as a `.sdata` section to a small loader (the stub), and the stub
maps and runs the original EXE from memory when the packed file is started.

Written in C with MinGW-w64 as a hands-on PE loader project: the interesting part is
`stub/stub.c`, which does the decompression, manual mapping, relocation, import
resolution and jump to the original entry point.

## How it works

**Packing** (`spack/spack.c`)

1. Checks the input: MZ/PE signature, machine type `AMD64`, not a DLL, not .NET.
2. Deflates the whole file with miniz (`mz_compress2`, level 9 by default).
3. Takes the stub image (embedded in `spack.exe` at build time with `objcopy -I binary`)
   and appends a new `.sdata` section holding a `SpackCfg` header plus the compressed
   original. The subsystem of the packed file is copied from the input so console and
   GUI programs both behave as before.

`SpackCfg` (`common/spack_format.h`): magic `0x81C4A77E`, flags, compressed size,
uncompressed size.

**Running a packed file** (`stub/stub/stub.c`, `stub/stub.c`)

1. Finds the `.sdata` section in its own loaded image, checks the magic.
2. Inflates the original EXE into a private buffer.
3. Manual map: `VirtualAlloc` at the original preferred base (falls back to any base),
   copies headers and sections, applies base relocations if the base changed.
4. Resolves imports with `LoadLibraryA` / `GetProcAddress` (by name and by ordinal).
5. Registers the exception directory with `RtlAddFunctionTable` so unwinding works.
6. Points `PEB.ImageBaseAddress` and the main entry of `PEB.Ldr->InLoadOrderModuleList`
   at the mapped image, then jumps to the original entry point.

## Layout

```
build.cmd            build script (MSYS2 UCRT64)
common/spack_format.h  shared payload header and section name
spack/spack.c        packer CLI
stub/stub.c          loader stub (the EXE every packed file is built on)
third_party/         miniz 3.1.2 (public domain)
tests/               tiny test programs + a MessageBox check script
dist/                prebuilt binaries and demo outputs
docs/licenses/       license texts for the runtimes linked into the binaries
```

## Build

Needs MSYS2 with the `mingw-w64-ucrt-x86_64-gcc` and `mingw-w64-ucrt-x86_64-binutils`
packages; `build.cmd` expects them in `C:\msys64\ucrt64\bin`.

```
build.cmd
```

It produces `dist/stub.exe`, `dist/spack.exe` (stub embedded), and the test programs
`dist/tests/hello.exe`, `dist/tests/imports.exe`, `dist/hello_msgbox.exe`.
`spack.exe` is the binary used in the examples below; a copy sits in the repository root.

## Usage

```
usage: spack [options] file.exe
  (default)     pack in place
  -o <out>      write result to <out>, keep input untouched
  -d            restore the original exe from a packed file
  -l            list info about the file
  -t            test a packed file (decompression check)
  --stub <f>    use a stub template file instead of the embedded one
  --level <n>   compression level 0..10 (default 9)
  -h            this help
```

`--stub` exists mainly for working on the stub itself (e.g. a stub built with
`-DSPACK_DEBUG` prints each loader stage to stderr).

## Demo

Test programs in `tests/`: `hello.c` prints `fib(20)`, `imports.c` calls `GetUserNameA`,
`GetSystemMetrics` and `GetTickCount64`, `hello_msgbox.c` shows a MessageBox.

Build and run on Windows 11, 2026-12-30:

```
$ dist\spack.exe -o dist\hello_packed.exe dist\tests\hello.exe
spack: dist\tests\hello.exe 138546 -> 68608 bytes (49.5%) [compressed 31.1%, stub 25088 bytes]
$ dist\hello_packed.exe
demo OK: fib(20) = 6765

$ dist\spack.exe -o dist\imports_packed.exe dist\tests\imports.exe
spack: dist\tests\imports.exe 140324 -> 69120 bytes (49.3%) [compressed 30.3%, stub 25088 bytes]
$ dist\imports_packed.exe
user=NgocHuong screen=1920x1080 tick>0=yes

$ dist\spack.exe -o dist\hello_msgbox_packed.exe dist\hello_msgbox.exe
spack: dist\hello_msgbox.exe 142038 -> 70144 bytes (49.4%) [compressed 31.5%, stub 25088 bytes]
$ python tests\verify_msgbox.py dist\hello_msgbox.exe dist\hello_msgbox_packed.exe
dist\hello_msgbox.exe        WINDOW FOUND: 'Demo'
dist\hello_msgbox_packed.exe WINDOW FOUND: 'Demo'

$ dist\spack.exe -d restored.exe -o out.exe   (freshly built hello.exe)
spack: restored.exe restored -> out.exe (138546 bytes)
$ sha256sum hello.exe out.exe
060a166d496bfca4219c37e9cd3ec33a3f7151fa513ff2c814dae9fbe3e8bbce *hello.exe
060a166d496bfca4219c37e9cd3ec33a3f7151fa513ff2c814dae9fbe3e8bbce *out.exe
```

Sizes on the test programs, from `spack -l`:

| file | original | packed | ratio |
|---|---|---|---|
| hello.exe | 138,546 | 68,608 | 49.5% |
| imports.exe | 140,324 | 69,120 | 49.3% |
| hello_msgbox.exe | 142,038 | 70,144 | 49.4% |
| where.exe (Windows system tool) | 65,536 | 47,104 | 71.9% |

The small test programs include DWARF debug sections, which is why they shrink to about
half; `where.exe`, which is a normal release binary, only drops to 71.9%.

## Scope and limits

- x64 native EXE only. DLLs, 32-bit binaries and .NET assemblies are rejected with a message.
- The packed file is a different binary, so it has a different hash and no Authenticode
  signature. Windows SmartScreen and antivirus products treat unknown packed programs as
  suspicious by design; expect warnings on other machines.
- No TLS callbacks of the original are run before the entry point, and resources are not
  exposed through the mapped image (the test programs do not need either).
- A program that inspects its own main module through the loader (not through the PEB
  fields patched by the stub) may still see the stub's path.

## Use

Built for learning how Windows loads PE files and how packers work. Run it only on
executables you built yourself or have permission to modify.

## License

The code in this repository (SPacked: `spack/`, `stub/`, `common/`, `tests/`, `build.cmd`)
is released under the MIT License, see `LICENSE`.

What the compiled binaries in `dist/` and the root `spack.exe` contain besides that:

- **miniz 3.1.2** (`third_party/`), public domain (Unlicense statement at the end of the
  miniz source).
- **MinGW-w64 / GCC runtime** statically linked by the build (the debug info says
  `GCC: (Rev5, Built by MSYS2 project) 16.1.0`). These parts are under the GNU GPL with
  the GCC Runtime Library Exception / MinGW-w64's permissive and public domain licenses;
  the texts are in `docs/licenses/`.
