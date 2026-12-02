[CmdletBinding()]
param([switch]$Clean)
# The recompiled game as an ARM64 Android executable run over adb (no APK, no window): the generated C, PCRecomp's
# win32hle core (without its SDL2 parts), and this port's runtime (Direct3D 8 counting backend, DirectInput 8,
# DirectSound 8, exception frames, host). Output: build/android-cli/hotd3. The generated C is compiled once
# (build/arm64/*.o) and kept.
$ErrorActionPreference = 'Stop'
Set-Location (Split-Path -Parent $PSScriptRoot)
$root = Split-Path -Parent $PSScriptRoot
$sdk = if ($env:ANDROID_HOME) { $env:ANDROID_HOME } else { Join-Path $env:LOCALAPPDATA 'Android/Sdk' }
$cc = Get-ChildItem (Join-Path $sdk 'ndk/28.2.13676358/toolchains/llvm/prebuilt') -Recurse -Filter clang.exe | Select-Object -First 1
if (!$cc) { throw 'Android NDK 28.2.13676358 not found' }
$target = '--target=aarch64-linux-android29'
$hle = Join-Path $root 'upstream/pcrecomp/runtime/win32hle'
$rt32 = Join-Path $root 'upstream/pcrecomp/runtime/recomp32'
$gen = Join-Path $root 'recomp/generated'
$out = Join-Path $root 'build/android-cli'
if ($Clean -and (Test-Path $out)) { Remove-Item -Recurse -Force $out }
$objGen = New-Item -ItemType Directory -Force -Path (Join-Path $root 'build/arm64')
$objRt = New-Item -ItemType Directory -Force -Path (Join-Path $out 'obj')
$inc = @('-I', $rt32, '-I', $hle, '-I', $gen, '-I', (Join-Path $root 'runtime/graphics'), '-I', (Join-Path $root 'runtime/input'))

# generated code: only what is missing or older than its .c (in parallel)
$jobs = @()
foreach ($f in Get-ChildItem "$gen/*.c" | Where-Object Name -ne 'recomp_part.c') {
    $o = Join-Path $objGen ($f.BaseName + '.o')
    if ((Test-Path $o) -and (Get-Item $o).LastWriteTime -gt $f.LastWriteTime) { continue }
    $jobs += Start-Job -ScriptBlock { param($cc, $t, $f, $o, $inc) & $cc $t -O1 -w -fPIC -c @inc $f -o $o 2>&1 | Select-Object -First 5 } -ArgumentList $cc.FullName, $target, $f.FullName, $o, $inc
}
if ($jobs) { $jobs | Wait-Job | Receive-Job; $jobs | Remove-Job }

# runtime: win32hle core without its SDL2 files, and this port's
$skip = 'dsound', 'gdidc', 'present', 'screen', 'host'
$sources = @(Get-ChildItem "$hle/*.c" | Where-Object { $_.Name -notmatch '_selftest' -and $_.BaseName -notin $skip }) +
           @(Get-ChildItem (Join-Path $root 'runtime') -Recurse -Filter *.c | Where-Object { $_.BaseName -notin 'android_main', 'd3d8_backend_gles' })   # (those two: the APK's, with SDL3 and GLES)
foreach ($f in $sources) {
    $o = Join-Path $objRt ($f.BaseName + '.o')
    & $cc.FullName $target -O2 -w -fPIC -c @inc $f.FullName -o $o
    if ($LASTEXITCODE) { throw "compile failed: $($f.Name)" }
}
$objs = @(Get-ChildItem "$objGen/*.o" | ForEach-Object FullName) + @(Get-ChildItem "$objRt/*.o" | ForEach-Object FullName)
& $cc.FullName $target -fPIE -pie -o (Join-Path $out 'hotd3') @objs -lm -llog '-Wl,-z,max-page-size=16384' 2>&1 |
    Select-String -Pattern 'undefined|error' | Select-Object -First 40 | ForEach-Object { $_.Line }
if ($LASTEXITCODE) { Write-Host 'build_android_cli: link failed'; exit 1 }
Write-Host "build_android_cli: $out/hotd3"
