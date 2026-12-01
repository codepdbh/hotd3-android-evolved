[CmdletBinding()]
param([switch]$Clean)
# Desktop reference build (32-bit MSVC): recomp/generated (the lifted hod3pc.exe) + PCRecomp's recomp32 and
# native32 + native/desktop/host_native32.c -> build/desktop/hotd3_ref.exe. Logs: build/desktop/build.log.
# Generated C is compiled at /Od as PCRecomp recommends (register-global code gains little from /O2 and takes far
# longer); the runtime and host at /O2.
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$pc = Join-Path $root 'upstream/pcrecomp/runtime'
$gen = Join-Path $root 'recomp/generated'
$out = Join-Path $root 'build/desktop'
if ($Clean -and (Test-Path $out)) { Remove-Item -Recurse -Force $out }
New-Item -ItemType Directory -Force -Path "$out/obj/gen", "$out/obj/rt" | Out-Null
Remove-Item "$out/obj/rt/*.obj" -ErrorAction SilentlyContinue   # (the runtime list changes; the generated objects stay)
if (!(Test-Path "$gen/recomp_dispatch.c")) { throw 'run scripts/generate_recomp.py first' }

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) { throw 'Visual Studio with C++ (x86) not found' }
$vcvars = Join-Path $vs 'VC/Auxiliary/Build/vcvars32.bat'

# native32.c #includes nine of its folder's files itself: those are not compiled on their own
$included = 'seh32', 'vb6rt', 'dinput32', 'codepage', 'cmdline32', 'palette8', 'reg32', 'eh32', 'x87crt'
# The rest of the folder is for other hosts (ntposix / w32k*posix: POSIX; syscall32 / vxd32 / csr32: an NT or Win9x
# kernel under the guest): this game needs native32.c and what the linker asks for beside it
$wanted = 'native32', 'regbox32'
$runtime = @(Get-ChildItem "$pc/native32/*.c" | Where-Object { $_.BaseName -in $wanted -and $_.BaseName -notin $included }) +
           @(Get-Item "$pc/recomp32/image_loader.c", "$pc/recomp32/recomp_trace.c", "$pc/recomp32/crash_report.c")
$common = "/nologo /c /W1 /wd4996 /wd4244 /wd4146 /wd4102 /wd4013 /wd4101 /wd4267 /wd4018 /D_CRT_SECURE_NO_WARNINGS " +
          "/DRECOMP_FLAT_MEMORY /I`"$pc/native32`" /I`"$pc/recomp32`" /I`"$gen`""
$genSources = (Get-ChildItem "$gen/*.c" | Where-Object { $_.Name -ne 'recomp_part.c' } | ForEach-Object { "`"$($_.FullName)`"" }) -join ' '
$rtSources = ($runtime | ForEach-Object { "`"$($_.FullName)`"" }) -join ' '
$host_ = Join-Path $root 'native/desktop/host_native32.c'
$bat = @"
@echo off
set "PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%PATH%"
call "$vcvars" >nul || exit /b 1
cl $common /Od /bigobj /MP /Fo"$out/obj/gen/" $genSources || exit /b 2
cl $common /O2 /MP /Fo"$out/obj/rt/" $rtSources "$host_" || exit /b 3
link /nologo /OUT:"$out/hotd3_ref.exe" /BASE:0x20000000 /DYNAMICBASE:NO /LARGEADDRESSAWARE /STACK:8388608 /SUBSYSTEM:CONSOLE "$out/obj/gen/*.obj" "$out/obj/rt/*.obj" user32.lib gdi32.lib advapi32.lib ole32.lib winmm.lib shell32.lib ws2_32.lib dbghelp.lib || exit /b 4
"@
Set-Content -Path "$out/build.bat" -Value $bat -Encoding ascii
& cmd.exe /c "`"$out/build.bat`" > `"$out/build.log`" 2>&1"
$code = $LASTEXITCODE
Get-Content "$out/build.log" | Select-String -Pattern 'error|unresolved|fatal' | Select-Object -First 40 | ForEach-Object { $_.Line }
if ($code) { Write-Host "build_desktop: failed at step $code (build/desktop/build.log)"; exit $code }
Write-Host "build_desktop: $out/hotd3_ref.exe"
