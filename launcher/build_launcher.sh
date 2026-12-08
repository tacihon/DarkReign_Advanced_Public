#!/bin/sh
# Builds DarkReign_Launcher.exe (32-bit, no Windows SDK needed): clang + lld-link + llvm-rc.
set -e
cd "$(dirname "$0")"
mkdir -p build
llvm-rc /FO build/app.res app.rc
clang --target=i686-pc-windows-msvc -O2 -ffreestanding -fno-builtin -fno-stack-protector -mno-stack-arg-probe \
    -Wall -Wno-incompatible-pointer-types -Wno-int-conversion -Isdk -c launcher.c -o build/launcher.obj
lld-link /subsystem:windows,5.01 /entry:Entry /nodefaultlib /out:bin/DarkReign_Launcher.exe build/launcher.obj build/app.res \
    sdk/kernel32.lib sdk/user32.lib sdk/gdi32.lib sdk/comctl32.lib sdk/uxtheme.lib sdk/advapi32.lib sdk/shell32.lib sdk/ole32.lib \
    /dynamicbase /nxcompat /largeaddressaware
echo "built bin/DarkReign_Launcher.exe"
