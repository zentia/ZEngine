<#
Builds the RenderDoc **Android remote server APKs** (arm32 + arm64) that
qrenderdoc / renderdoc.dll look for when you debug on an Android device.

Why this script exists
----------------------
RenderDoc refuses to talk to an Android device unless the server APK on the
device has EXACTLY the same versionCode + versionName as the host binary
(`Android::CheckAndroidServerVersion` in renderdoc/android/android.cpp):

    host versionCode = MAJOR + MINOR   (e.g. "145" for v1.45)
    host versionName = GIT_COMMIT_HASH ("NO_GIT_COMMIT_HASH_DEFINED_AT_BUILD_TIME"
                        when the host was built without a hash)

So we can NOT ship APKs built from a different source than the host binary.
The script reads the version out of `x64\<config>\renderdoccmd.exe version`,
checks out the matching tag in a scratch worktree, builds both ABIs with that
exact version string, and drops the APKs where the search path looks first:

    <dir of renderdoc.dll>/plugins/android/org.renderdoc.renderdoccmd.arm32.apk
    <dir of renderdoc.dll>/plugins/android/org.renderdoc.renderdoccmd.arm64.apk

(arm32 is the one probed first on a 64-bit device: GetSupportedABIs() returns
{armeabi_v7a, arm64_v8a} and the folder check uses abis[0].)

Prerequisites (verified on this machine 2026-10-29)
--------------------------------------------------
  * Android NDK      - ANDROID_NDK_HOME, or D:\android-ndk-r25c-windows-x86_64
  * Android SDK      - ANDROID_HOME, or %LOCALAPPDATA%\Android\Sdk (build-tools + platforms)
  * JDK <= 17        - JAVA_HOME, or Android Studio's bundled jbr
  * ninja            - PATH, or %LOCALAPPDATA%\ZTools\ninja\ninja.exe
  * cmake            - PATH

Usage
-----
  powershell -ExecutionPolicy Bypass -File tools\build_renderdoc_android.ps1
  powershell ... -Config Release -Install     # also push+install to connected devices
  powershell ... -Clean                       # delete worktree + build dirs

Note: MIUI/HyperOS rejects `adb install -g` (SecurityException
INSTALL_GRANT_RUNTIME_PERMISSIONS) and, after the package is removed, plain
`adb install` (INSTALL_FAILED_USER_RESTRICTED). -Install therefore uses
`adb push` + `adb shell pm install`, which works.
#>
[CmdletBinding()]
param(
    [ValidateSet('Development', 'Release')] [string]$Config = 'Development',
    [string]$SourceRef = '',
    [string]$VersionHash = '',
    [switch]$Install,
    [switch]$Clean
)

# 'Continue': native tools (java -version, git, cmake) write to stderr and
# PowerShell 5.1 would turn that into a terminating NativeCommandError.
# Failures are detected explicitly via $LASTEXITCODE instead.
$ErrorActionPreference = 'Continue'

$repoRoot    = Split-Path $PSScriptRoot -Parent
$rdRoot      = Join-Path $PSScriptRoot 'renderdoc'
$binDir      = Join-Path $rdRoot "x64\$Config"
$rdcmd       = Join-Path $binDir 'renderdoccmd.exe'

function Find-Ndk {
    foreach($c in @($env:ANDROID_NDK_HOME, $env:ANDROID_NDK_ROOT, 'D:\android-ndk-r25c-windows-x86_64')) {
        if($c -and (Test-Path (Join-Path $c 'build\cmake\android.toolchain.cmake'))) { return $c }
    }
    $sdk = $env:ANDROID_HOME; if(-not $sdk) { $sdk = Join-Path $env:LOCALAPPDATA 'Android\Sdk' }
    $ndkRoot = Join-Path $sdk 'ndk'
    if(Test-Path $ndkRoot) {
        $latest = Get-ChildItem $ndkRoot -Directory | Sort-Object Name | Select-Object -Last 1
        if($latest) { return $latest.FullName }
    }
    throw "Android NDK not found - set ANDROID_NDK_HOME"
}

function Find-Sdk {
    foreach($c in @($env:ANDROID_HOME, $env:ANDROID_SDK_ROOT, (Join-Path $env:LOCALAPPDATA 'Android\Sdk'))) {
        if($c -and (Test-Path (Join-Path $c 'build-tools'))) { return $c }
    }
    throw "Android SDK not found - set ANDROID_HOME"
}

function Find-Jdk {
    foreach($c in @($env:JAVA_HOME, 'C:\Program Files\Android\Android Studio\jbr')) {
        if($c -and (Test-Path (Join-Path $c 'bin\javac.exe'))) {
            if(-not (Test-Path (Join-Path $c 'jre\lib\rt.jar'))) {
                Write-Host "[info] JDK at $c has no jre/lib/rt.jar (JDK 9+); javac tolerates the stale -bootclasspath entry"
            }
            return $c
        }
    }
    throw "JDK not found - set JAVA_HOME"
}

function Find-Ninja {
    $onPath = Get-Command ninja -ErrorAction SilentlyContinue
    if($onPath) { return $onPath.Source }
    $c = Join-Path $env:LOCALAPPDATA 'ZTools\ninja\ninja.exe'
    if(Test-Path $c) { return $c }
    throw "ninja not found - put ninja.exe on PATH or in $c"
}

# --- clean mode -----------------------------------------------------------
if($Clean) {
    Get-ChildItem (Split-Path $repoRoot -Parent) -Directory -Filter 'build-rd*-*' -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -match '^build-rd\d+-(arm32|arm64)$' } |
        ForEach-Object { Write-Host "[clean] $($_.FullName)"; Remove-Item $_.FullName -Recurse -Force }
    $wt = Join-Path (Split-Path $repoRoot -Parent) 'renderdoc-android-src'
    if(Test-Path $wt) {
        & git -C $rdRoot worktree remove --force $wt 2>&1 | Out-Null
        if(Test-Path $wt) { Remove-Item $wt -Recurse -Force }
        Write-Host "[clean] $wt"
    }
    Write-Host "[clean] done"
    exit 0
}

# --- host version ---------------------------------------------------------
if(-not (Test-Path $rdcmd)) { throw "$rdcmd not found - build the host RenderDoc first (tools\build_renderdoc.bat)" }

$verLine = (& $rdcmd version 2>&1 | Select-Object -First 1) -join ''
# e.g. "renderdoccmd x64 v1.45 built from NO_GIT_COMMIT_HASH_DEFINED_AT_BUILD_TIME"
if($verLine -notmatch 'v(\d+\.\d+)\s+built from\s+(\S+)') { throw "Can't parse version from: $verLine" }
$hostVer    = $Matches[1]
$hostHash   = $Matches[2]
if(-not $SourceRef)   { $SourceRef   = if($hostHash -match '^[0-9a-f]{40}$') { $hostHash } else { "v$hostVer" } }
if(-not $VersionHash) { $VersionHash = $hostHash }

Write-Host "[info] host binary : $rdcmd"
Write-Host "[info] version     : $hostVer  ($hostHash)"
Write-Host "[info] source ref  : $SourceRef"

# --- toolchain ------------------------------------------------------------
$ndk   = Find-Ndk
$sdk   = Find-Sdk
$jdk   = Find-Jdk
$ninja = Find-Ninja
Write-Host "[info] NDK/SDK/JDK : $ndk | $sdk | $jdk"

$env:JAVA_HOME        = $jdk
$env:ANDROID_HOME     = $sdk
$env:ANDROID_NDK_HOME = $ndk
$env:PATH             = "$jdk\bin;$(Split-Path $ninja -Parent);$env:PATH"

# --- source worktree at the exact ref ------------------------------------
$engineRoot = Split-Path $repoRoot -Parent
$srcDir     = Join-Path $engineRoot 'renderdoc-android-src'

if(Test-Path $srcDir) {
    & git -C $srcDir fetch --quiet origin 2>&1 | Out-Null
    & git -C $srcDir checkout --detach $SourceRef 2>&1 | Out-Null
} else {
    & git -C $rdRoot worktree add --detach $srcDir $SourceRef
    if($LASTEXITCODE -ne 0) { throw "git worktree add failed for $SourceRef" }
}

# --- build both ABIs ------------------------------------------------------
$verTag = "rd$($hostVer -replace '\.', '')"
$apks   = @()
foreach($abi in @('armeabi-v7a', 'arm64-v8a')) {
    $short   = if($abi -eq 'arm64-v8a') { 'arm64' } else { 'arm32' }
    $buildDir = Join-Path $engineRoot "build-$verTag-$short"

    Write-Host "[build] $abi -> $buildDir"
    $cmakeArgs = @(
        '-S', $srcDir, '-B', $buildDir, '-G', 'Ninja',
        "-DCMAKE_MAKE_PROGRAM=$ninja",
        '-DCMAKE_BUILD_TYPE=Release',
        '-DBUILD_ANDROID=ON',
        "-DANDROID_ABI=$abi",
        '-DENABLE_QRENDERDOC=OFF',
        "-DBUILD_VERSION_HASH=$VersionHash"
    )
    & cmake @cmakeArgs 2>&1 | Select-Object -Last 12
    if($LASTEXITCODE -ne 0) { throw "cmake configure failed for $abi" }

    & cmake --build $buildDir --target apk 2>&1 | Select-Object -Last 6
    if($LASTEXITCODE -ne 0) { throw "apk build failed for $abi" }

    $apk = Join-Path $buildDir "bin\org.renderdoc.renderdoccmd.$short.apk"
    if(-not (Test-Path $apk)) { throw "APK not produced: $apk" }
    $apks += $apk
}

# --- install next to every renderdoc.dll that qrenderdoc may load ---------
$targets = @((Join-Path $binDir 'plugins\android'))
foreach($cfg in @('Debug', 'RelWithDebInfo', 'Release')) {
    $d = Join-Path $repoRoot "bin\$cfg"
    if(Test-Path (Join-Path $d 'renderdoc.dll')) { $targets += (Join-Path $d 'plugins\android') }
}
foreach($dir in ($targets | Select-Object -Unique)) {
    New-Item -ItemType Directory -Force -Path $dir | Out-Null
    foreach($apk in $apks) { Copy-Item $apk $dir -Force }
    Write-Host "[copy] $dir"
}

# --- optional device install ---------------------------------------------
if($Install) {
    $adb = Join-Path $sdk 'platform-tools\adb.exe'
    $devices = & $adb devices 2>&1 | Select-String -Pattern '^\S+\s+device$'
    if(-not $devices) { throw "No adb device online" }
    foreach($line in $devices) {
        $serial = ($line.ToString() -split '\s+')[0]
        Write-Host "[adb] $serial"
        foreach($apk in $apks) {
            $remote = '/data/local/tmp/' + (Split-Path $apk -Leaf)
            $pkg    = [IO.Path]::GetFileNameWithoutExtension($apk)    # org.renderdoc.renderdoccmd.armNN
            & $adb -s $serial push $apk $remote | Out-Null

            # -d allows a version-code downgrade: a device may already hold an
            # official/newer server. If that still fails (MIUI signing or the
            # downgrade is refused), drop the package first and install clean.
            $out = (& $adb -s $serial shell pm install -r -t -d --force-queryable $remote 2>&1) -join ' '
            if($out -notmatch '^Success') {
                Write-Host "[adb] clean reinstall of $pkg ($out)"
                & $adb -s $serial uninstall $pkg | Out-Null
                $out = (& $adb -s $serial shell pm install -r -t --force-queryable $remote 2>&1) -join ' '
                Write-Host "[adb] $pkg -> $out"
            } else {
                Write-Host "[adb] $pkg -> Success"
            }
            & $adb -s $serial shell rm $remote
        }
    }
}

Write-Host "[ok] APKs for RenderDoc v$hostVer built and installed:"
$apks | ForEach-Object { Write-Host "     $_" }
