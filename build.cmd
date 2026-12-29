@echo off
setlocal
set PATH=C:\msys64\ucrt64\bin;%PATH%
set ROOT=%~dp0
cd /d "%ROOT%"

if not exist dist mkdir dist
if not exist dist\tests mkdir dist\tests

echo [1/4] stub.exe
gcc -Os -Ithird_party -Icommon -ffunction-sections -fdata-sections ^
    -o dist\stub.exe stub\stub.c third_party\miniz_tinfl.c ^
    -Wl,--gc-sections -s
if errorlevel 1 goto fail

echo [2/4] spack.exe (with embedded stub)
pushd dist
objcopy -I binary -O pei-x86-64 -B i386:x86-64 stub.exe stub_blob.o
if errorlevel 1 goto fail
popd
gcc -O2 -Ithird_party -Icommon -o dist\spack.exe spack\spack.c ^
    third_party\miniz_tinfl.c third_party\miniz_tdef.c third_party\miniz.c ^
    dist\stub_blob.o -s
if errorlevel 1 goto fail
del dist\stub_blob.o

echo [3/4] tests
gcc -O2 -o dist\tests\hello.exe tests\hello.c
if errorlevel 1 goto fail
gcc -O2 -o dist\tests\imports.exe tests\imports.c
if errorlevel 1 goto fail
gcc -O2 -mwindows -o dist\hello_msgbox.exe tests\hello_msgbox.c
if errorlevel 1 goto fail

echo [4/4] build OK
exit /b 0

:fail
echo BUILD FAILED
exit /b 1
