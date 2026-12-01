[CmdletBinding()]
param([string[]]$Functions, [int]$Cases = 40)
# Differential test of lifted functions (PCRecomp difftest: the lifted C against Unicorn running the original bytes).
# Without -Functions: every lifted function that uses MMX (Sofdec's MPEG decoder and the like).
# The C compiler: the Android NDK's clang for a 32-bit Windows target, with Visual Studio's headers, libraries and
# link.exe (build/tools/cc.bat, written here); an empty m.lib answers gcc's -lm. Log: analysis/functions/difftest.log
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$game = Join-Path (Split-Path -Parent $root) 'hotd3/THE HOUSE OF THE DEAD3_EU/hod3pc.exe'
$tools = New-Item -ItemType Directory -Force -Path (Join-Path $root 'build/tools')
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath
$sdk = if ($env:ANDROID_HOME) { $env:ANDROID_HOME } else { Join-Path $env:LOCALAPPDATA 'Android/Sdk' }
$clang = Get-ChildItem (Join-Path $sdk 'ndk') -Recurse -Filter clang.exe | Where-Object FullName -match 'prebuilt' | Select-Object -First 1
if (!$vs -or !$clang) { throw 'needs Visual Studio (C++ x86) and the Android NDK' }
$vcvars = Join-Path $vs 'VC/Auxiliary/Build/vcvars32.bat'
if (!(Test-Path "$tools/m.lib")) {
    "int hotd3_empty_m;" | Set-Content "$tools/m_empty.c" -Encoding ascii
    cmd /c "set `"PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%PATH%`" && call `"$vcvars`" >nul && cl /nologo /c `"$tools\m_empty.c`" /Fo`"$tools\m_empty.obj`" >nul && lib /nologo /OUT:`"$tools\m.lib`" `"$tools\m_empty.obj`""
}
@"
@echo off
set "PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%PATH%"
call "$vcvars" >nul
set "LIB=%LIB%;$tools"
"$($clang.FullName)" --target=i686-pc-windows-msvc -fuse-ld=link -D_CRT_SECURE_NO_WARNINGS %*
"@ | Set-Content "$tools/cc.bat" -Encoding ascii
$env:RECOMP_CC = (Join-Path $tools 'cc.bat')
if (!$Functions) {
    $Functions = @()
    foreach ($f in Get-ChildItem (Join-Path $root 'recomp/generated/recomp_0*.c')) {
        $text = [IO.File]::ReadAllText($f.FullName)
        foreach ($m in [regex]::Matches($text, '(?s)\nvoid sub_([0-9A-F]{8})\(void\) \{(.*?)\n\}\n')) {
            if ($m.Groups[2].Value.Contains('_mm[')) { $Functions += $m.Groups[1].Value }
        }
    }
}
$log = Join-Path $root 'analysis/functions/difftest.log'
& python (Join-Path $root 'upstream/pcrecomp/tools/lift/difftest.py') --pe $game --gen (Join-Path $root 'recomp/generated') --cases $Cases @Functions *> $log
Get-Content $log | Select-String '^(ok|DIFF)' | ForEach-Object { $_.Line }
