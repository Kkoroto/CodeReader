<#
.SYNOPSIS
    Cross-compile CodeReader POC-07 (gitoxide -> libcodereader_git_ffi.so) for HarmonyOS arm64-v8a (musl).

.DESCRIPTION
    Windows 11 PowerShell primary build script tailored for the R5-5600 desktop:
      1. Auto-detects OHOS NDK (default D:\OpenHarmonySDK\20\native) and output directory
         (default D:\dsh\协助编译\poc07_out).
      2. Configures USTC sparse crates.io mirror (no proxy needed).
      3. Step A: Runs host `cargo test` to prove Tier 1/2/3 C ABI functions pass on real git repos.
      4. Step B: Generates an OHOS NDK clang linker wrapper enforcing `-Wl,-soname,libcodereader_git_ffi.so`
         and runs `cargo build --release --target aarch64-unknown-linux-ohos -j <Jobs>`.
      5. Strips `libcodereader_git_ffi.so` via `llvm-strip.exe --strip-unneeded`.
      6. Performs an OHOS NDK cross-link smoke test compiling `tests/c_abi_smoke_test.c` against
         `libcodereader_git_ffi.so` for `aarch64-linux-ohos`.
      7. Stages the `arm64-v8a/` artifact contract (`MANIFEST.json`, `SHA256SUMS.txt`,
         `poc07_git_ffi/lib/libcodereader_git_ffi.so`, `poc07_git_ffi/include/codereader_git_ffi.h`),
         packages `codereader-git-ffi-ohos-arm64.zip`, and runs `verify_git_ffi_artifacts.ps1`.
#>
[CmdletBinding()]
param(
    [string]$OhosNdk = "",
    [string]$OutDir = "D:\dsh\协助编译\poc07_out",
    [int]$Jobs = 10,
    [string]$ZipName = "codereader-git-ffi-ohos-arm64.zip",
    [switch]$SkipHostTests
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$CrateRoot = Split-Path -Parent $ScriptDir
$Utf8NoBom = New-Object System.Text.UTF8Encoding($false)

$ExportedSymbols = @(
    "cr_git_ffi_abi_version",
    "cr_git_free_string",
    "cr_git_inspect_repo",
    "cr_git_list_commits",
    "cr_git_get_commit_detail",
    "cr_git_diff_commit_file",
    "cr_git_diff_refs",
    "cr_git_working_tree_status",
    "cr_git_diff_working_file",
    "cr_git_read_blob_at_commit",
    "cr_git_blame_file"
)

function Write-Utf8NoBomLf {
    param(
        [string]$Path,
        [string]$Content
    )
    $parent = Split-Path -Parent $Path
    if ($parent -and -not (Test-Path $parent)) {
        New-Item -ItemType Directory -Path $parent -Force | Out-Null
    }
    $lfContent = $Content -replace "`r`n", "`n"
    [System.IO.File]::WriteAllText($Path, $lfContent, $Utf8NoBom)
}

function Invoke-Capture {
    param(
        [string]$Exe,
        [string[]]$ToolArgs
    )
    $prev = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    try {
        $output = & $Exe @ToolArgs 2>&1
        $code = $LASTEXITCODE
    }
    finally {
        $ErrorActionPreference = $prev
    }
    return [pscustomobject]@{
        ExitCode = $code
        Output   = ($output | ForEach-Object { $_.ToString() }) -join "`n"
    }
}

function Resolve-OhosNdk {
    param([string]$Requested)
    $candidates = @()
    if ($Requested) { $candidates += $Requested }
    if ($env:OHOS_NDK) { $candidates += $env:OHOS_NDK }
    $candidates += "D:\OpenHarmonySDK\20\native"
    $candidates += "C:\OpenHarmonySDK\20\native"
    foreach ($ver in @("26", "25", "24", "23", "22", "21", "20")) {
        $candidates += "D:\OpenHarmonySDK\$ver\native"
        if ($env:LOCALAPPDATA) {
            $candidates += (Join-Path $env:LOCALAPPDATA "OpenHarmony\Sdk\$ver\native")
        }
    }
    foreach ($c in $candidates) {
        if ($c -and (Test-Path (Join-Path $c "llvm\bin\clang.exe")) -and (Test-Path (Join-Path $c "sysroot"))) {
            return (Resolve-Path $c).Path
        }
    }
    throw "Unable to locate OHOS NDK. Pass -OhosNdk <path> or set `$env:OHOS_NDK (default: D:\OpenHarmonySDK\20\native)."
}

function New-PosixZipFromDirectory {
    param(
        [string]$ParentDir,
        [string]$TopFolderName,
        [string]$ZipPath
    )
    Add-Type -AssemblyName System.IO.Compression
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    if (Test-Path $ZipPath) {
        Remove-Item -LiteralPath $ZipPath -Force
    }
    $sourceRoot = Join-Path $ParentDir $TopFolderName
    $baseLen = $ParentDir.TrimEnd('\', '/').Length + 1
    $zip = [System.IO.Compression.ZipFile]::Open($ZipPath, [System.IO.Compression.ZipArchiveMode]::Create)
    try {
        $files = Get-ChildItem -LiteralPath $sourceRoot -Recurse -File | Sort-Object FullName
        foreach ($file in $files) {
            $entryName = $file.FullName.Substring($baseLen).Replace('\', '/')
            [System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
                $zip,
                $file.FullName,
                $entryName,
                [System.IO.Compression.CompressionLevel]::Optimal
            ) | Out-Null
        }
    }
    finally {
        $zip.Dispose()
    }
}

Write-Host "=== CodeReader POC-07 OHOS arm64-v8a Build ==="
$ResolvedNdk = Resolve-OhosNdk -Requested $OhosNdk
$ClangExe = Join-Path $ResolvedNdk "llvm\bin\clang.exe"
$LlvmArExe = Join-Path $ResolvedNdk "llvm\bin\llvm-ar.exe"
$LlvmStripExe = Join-Path $ResolvedNdk "llvm\bin\llvm-strip.exe"
$LlvmReadelfExe = Join-Path $ResolvedNdk "llvm\bin\llvm-readelf.exe"
$LlvmNmExe = Join-Path $ResolvedNdk "llvm\bin\llvm-nm.exe"
$NdkSysroot = Join-Path $ResolvedNdk "sysroot"

foreach ($tool in @($ClangExe, $LlvmArExe, $LlvmStripExe, $LlvmReadelfExe, $LlvmNmExe)) {
    if (-not (Test-Path $tool)) {
        throw "Required OHOS NDK tool not found: $tool"
    }
}

if (-not (Test-Path (Join-Path $CrateRoot "Cargo.toml"))) {
    throw "Cargo.toml not found under $CrateRoot"
}
$HeaderSrc = Join-Path $CrateRoot "include\codereader_git_ffi.h"
if (-not (Test-Path $HeaderSrc)) {
    throw "C ABI header not found: $HeaderSrc"
}
$SmokeTestC = Join-Path $CrateRoot "tests\c_abi_smoke_test.c"
if (-not (Test-Path $SmokeTestC)) {
    throw "C ABI smoke test source not found: $SmokeTestC"
}

Write-Host "CrateRoot : $CrateRoot"
Write-Host "OHOS_NDK  : $ResolvedNdk"
Write-Host "OutDir    : $OutDir"
Write-Host "Jobs      : $Jobs"

# Configure USTC sparse crates.io mirror (fast, zero proxy required on domestic network)
$env:CARGO_REGISTRIES_CRATES_IO_PROTOCOL = "sparse"
$env:CARGO_REGISTRIES_CRATES_IO_INDEX = "sparse+https://mirrors.ustc.edu.cn/crates.io-index/"

$rustcVer = (Invoke-Capture -Exe "rustc" -ToolArgs @("--version")).Output.Trim()
$cargoVer = (Invoke-Capture -Exe "cargo" -ToolArgs @("--version")).Output.Trim()
Write-Host "Rustc     : $rustcVer"
Write-Host "Cargo     : $cargoVer"

# Ensure aarch64-unknown-linux-ohos target is installed
$installedTargets = (Invoke-Capture -Exe "rustup" -ToolArgs @("target", "list", "--installed")).Output
if ($installedTargets -notmatch "(?m)^aarch64-unknown-linux-ohos$") {
    Write-Host "[INFO] Installing Rust target aarch64-unknown-linux-ohos..."
    & rustup target add aarch64-unknown-linux-ohos
    if ($LASTEXITCODE -ne 0) {
        throw "rustup target add aarch64-unknown-linux-ohos failed (exit $LASTEXITCODE)"
    }
}

$BuildStart = [DateTimeOffset]::UtcNow

# Step A: Host unit & C ABI tests on real git repositories
$HostTestStatus = "SKIPPED"
if (-not $SkipHostTests) {
    Write-Host "`n--- Step A: Host cargo test (Tier 1/2/3 C ABI on real git repos) ---"
    Push-Location $CrateRoot
    try {
        & cargo test -j $Jobs
        if ($LASTEXITCODE -ne 0) {
            throw "Host cargo test failed (exit $LASTEXITCODE). Fix Rust internals without altering include/codereader_git_ffi.h."
        }
        $HostTestStatus = "PASS"
    }
    finally {
        Pop-Location
    }
}
else {
    Write-Host "`n--- Step A: Host cargo test skipped (-SkipHostTests) ---"
}

# Step B: Generate OHOS NDK clang linker wrapper with unversioned SONAME
Write-Host "`n--- Step B: Cross-compiling aarch64-unknown-linux-ohos release cdylib ---"
$WorkDir = Join-Path $env:TEMP "codereader_poc07_work"
New-Item -ItemType Directory -Path $WorkDir -Force | Out-Null

$LinkerWrapper = Join-Path $WorkDir "aarch64-ohos-gitffi-clang.cmd"
$WrapperBody = @"
@echo off
"$ClangExe" --target=aarch64-linux-ohos --sysroot="$NdkSysroot" -D__MUSL__ -fuse-ld=lld -Wl,-soname,libcodereader_git_ffi.so %*
exit /b %ERRORLEVEL%
"@
[System.IO.File]::WriteAllText($LinkerWrapper, ($WrapperBody -replace "`r?`n", "`r`n"), $Utf8NoBom)

$NdkSysrootForward = $NdkSysroot.Replace('\', '/')
$ClangForward = $ClangExe.Replace('\', '/')
$ArForward = $LlvmArExe.Replace('\', '/')

$env:CARGO_TARGET_AARCH64_UNKNOWN_LINUX_OHOS_LINKER = $LinkerWrapper
$env:CARGO_TARGET_AARCH64_UNKNOWN_LINUX_OHOS_AR = $ArForward
$env:CC_aarch64_unknown_linux_ohos = $ClangForward
$env:AR_aarch64_unknown_linux_ohos = $ArForward
$env:CFLAGS_aarch64_unknown_linux_ohos = "--target=aarch64-linux-ohos --sysroot=$NdkSysrootForward -D__MUSL__"
$env:CARGO_TARGET_AARCH64_UNKNOWN_LINUX_OHOS_RUSTFLAGS = "-C relocation-model=pic"

$CargoTargetDir = if ($env:CARGO_TARGET_DIR) { $env:CARGO_TARGET_DIR } else { Join-Path $CrateRoot "target" }

Push-Location $CrateRoot
try {
    & cargo build --release --target aarch64-unknown-linux-ohos -j $Jobs
    if ($LASTEXITCODE -ne 0) {
        throw "cargo build --release --target aarch64-unknown-linux-ohos failed (exit $LASTEXITCODE)"
    }
}
finally {
    Pop-Location
}

$BuiltSo = Join-Path $CargoTargetDir "aarch64-unknown-linux-ohos\release\libcodereader_git_ffi.so"
if (-not (Test-Path $BuiltSo)) {
    throw "Expected cdylib not found after build: $BuiltSo"
}
$BytesBeforeStrip = (Get-Item -LiteralPath $BuiltSo).Length

# Stage artifact contract directory
$StageRoot = Join-Path $OutDir "arm64-v8a"
$PocOutDir = Join-Path $StageRoot "poc07_git_ffi"
$LibOutDir = Join-Path $PocOutDir "lib"
$IncOutDir = Join-Path $PocOutDir "include"

if (Test-Path $PocOutDir) {
    Remove-Item -LiteralPath $PocOutDir -Recurse -Force
}
New-Item -ItemType Directory -Path $LibOutDir -Force | Out-Null
New-Item -ItemType Directory -Path $IncOutDir -Force | Out-Null

$StagedSo = Join-Path $LibOutDir "libcodereader_git_ffi.so"
$StagedHeader = Join-Path $IncOutDir "codereader_git_ffi.h"
Copy-Item -LiteralPath $BuiltSo -Destination $StagedSo -Force
Copy-Item -LiteralPath $HeaderSrc -Destination $StagedHeader -Force

Write-Host "Stripping $StagedSo with llvm-strip --strip-unneeded..."
& $LlvmStripExe --strip-unneeded $StagedSo
if ($LASTEXITCODE -ne 0) {
    throw "llvm-strip failed (exit $LASTEXITCODE)"
}

$BytesAfterStrip = (Get-Item -LiteralPath $StagedSo).Length
$MibAfterStrip = [Math]::Round($BytesAfterStrip / 1MB, 2)
Write-Host ("Size: {0:N0} -> {1:N0} bytes ({2:N2} MiB)" -f $BytesBeforeStrip, $BytesAfterStrip, $MibAfterStrip)

# Step C: OHOS NDK C ABI cross-link smoke test
Write-Host "`n--- Step C: OHOS NDK C ABI cross-link smoke test (tests/c_abi_smoke_test.c) ---"
$SmokeTestExe = Join-Path $WorkDir "c_abi_smoke_test_ohos"
& $ClangExe --target=aarch64-linux-ohos "--sysroot=$NdkSysroot" -D__MUSL__ -fuse-ld=lld `
    -Wall -Wextra -Werror `
    -I $IncOutDir `
    $SmokeTestC `
    $StagedSo `
    '-Wl,-rpath,$ORIGIN' `
    -o $SmokeTestExe
if ($LASTEXITCODE -ne 0) {
    throw "OHOS NDK C ABI smoke test link failed (exit $LASTEXITCODE)"
}

$SmokeReadelfDyn = (Invoke-Capture -Exe $LlvmReadelfExe -ToolArgs @("-d", $SmokeTestExe)).Output
if ($SmokeReadelfDyn -notmatch "\[libcodereader_git_ffi\.so\]") {
    throw "Smoke test executable does not declare NEEDED [libcodereader_git_ffi.so]"
}
if ($SmokeReadelfDyn -match "libstdc\+\+|ld-linux|libc\.so\.6|libssl|libcrypto") {
    throw "Forbidden dependency detected in C ABI smoke test executable"
}
$SmokeBytes = (Get-Item -LiteralPath $SmokeTestExe).Length
Write-Host "[PASS] C ABI smoke test linked cleanly for aarch64-linux-ohos ($SmokeBytes bytes, NEEDED libcodereader_git_ffi.so)"

# Collect ELF metadata for MANIFEST.json
$DynOut = (Invoke-Capture -Exe $LlvmReadelfExe -ToolArgs @("-d", $StagedSo)).Output
$NeededList = @()
foreach ($line in ($DynOut -split "`r?`n")) {
    if ($line -match "\(NEEDED\).*Shared library:\s*\[([^\]]+)\]") {
        $NeededList += $Matches[1]
    }
}
$SonameValue = ""
if ($DynOut -match "\(SONAME\).*Library soname:\s*\[([^\]]+)\]") {
    $SonameValue = $Matches[1]
}

$SoSha256 = (Get-FileHash -LiteralPath $StagedSo -Algorithm SHA256).Hash.ToLowerInvariant()
$HeaderSha256 = (Get-FileHash -LiteralPath $StagedHeader -Algorithm SHA256).Hash.ToLowerInvariant()

$ShaSumsPath = Join-Path $StageRoot "SHA256SUMS.txt"
$ShaSumsContent = @(
    "$SoSha256  poc07_git_ffi/lib/libcodereader_git_ffi.so",
    "$HeaderSha256  poc07_git_ffi/include/codereader_git_ffi.h"
) -join "`n"
Write-Utf8NoBomLf -Path $ShaSumsPath -Content ($ShaSumsContent + "`n")

$BuildEnd = [DateTimeOffset]::UtcNow
$ElapsedSec = [Math]::Round(($BuildEnd - $BuildStart).TotalSeconds, 1)

$ManifestObj = [ordered]@{
    schema_version    = 1
    generated_at_utc  = $BuildEnd.ToString("yyyy-MM-ddTHH:mm:ssZ")
    project           = "CodeReader HarmonyOS arm64-v8a cross-compiled prebuilt handoff (POC-07 gitoxide FFI)"
    target            = [ordered]@{
        os                 = "HarmonyOS / OpenHarmony"
        arch               = "arm64-v8a"
        triple             = "aarch64-unknown-linux-ohos"
        clang_triple       = "aarch64-linux-ohos"
        libc               = "musl"
        crate_type         = "cdylib"
        unversioned_soname = "libcodereader_git_ffi.so"
    }
    host              = [ordered]@{
        os         = [System.Environment]::OSVersion.VersionString
        cpu_jobs   = $Jobs
        build_root = $CrateRoot.Replace('\', '/')
    }
    toolchains        = [ordered]@{
        ohos_ndk      = $ResolvedNdk.Replace('\', '/')
        rustc         = $rustcVer
        cargo         = $cargoVer
        crates_mirror = "https://mirrors.ustc.edu.cn/crates.io-index/ (sparse)"
    }
    poc07_git_ffi     = [ordered]@{
        status           = "built_tested_and_link_verified"
        engine           = "gitoxide (gix) — MIT/Apache-2.0, pure-offline read-only, 0 GPL, 0 OpenSSL/network"
        abi_version      = 1
        exported_symbols = $ExportedSymbols
        elapsed_seconds  = $ElapsedSec
        host_cargo_test  = $HostTestStatus
        c_abi_link_smoke = [ordered]@{
            source = "tests/c_abi_smoke_test.c"
            result = "PASS"
            bytes  = $SmokeBytes
        }
        artifacts        = [ordered]@{
            "libcodereader_git_ffi.so" = [ordered]@{
                path               = "poc07_git_ffi/lib/libcodereader_git_ffi.so"
                bytes_before_strip = $BytesBeforeStrip
                bytes              = $BytesAfterStrip
                mib                = $MibAfterStrip
                sha256             = $SoSha256
                soname             = $SonameValue
                needed             = $NeededList
            }
            "codereader_git_ffi.h"     = [ordered]@{
                path   = "poc07_git_ffi/include/codereader_git_ffi.h"
                bytes  = (Get-Item -LiteralPath $StagedHeader).Length
                sha256 = $HeaderSha256
            }
        }
    }
    delivery          = [ordered]@{
        artifact_contract_root = "arm64-v8a/"
        zip_name               = $ZipName
        container_target       = "/vol2/1000/code/Antigravity/CodeReader/prebuilt/arm64-v8a/poc07_git_ffi"
        container_entry_lib    = "/vol2/1000/code/Antigravity/CodeReader/entry/libs/arm64-v8a/libcodereader_git_ffi.so"
    }
}

$ManifestPath = Join-Path $StageRoot "MANIFEST.json"
$ManifestJson = ($ManifestObj | ConvertTo-Json -Depth 8) + "`n"
Write-Utf8NoBomLf -Path $ManifestPath -Content $ManifestJson

$ZipPath = Join-Path $OutDir $ZipName
Write-Host "`nPackaging $ZipPath..."
New-PosixZipFromDirectory -ParentDir $OutDir -TopFolderName "arm64-v8a" -ZipPath $ZipPath
$ZipSha256 = (Get-FileHash -LiteralPath $ZipPath -Algorithm SHA256).Hash.ToLowerInvariant()
$ZipBytes = (Get-Item -LiteralPath $ZipPath).Length

Write-Host "`n--- Step D: Running Windows artifact verifier ---"
$VerifierPs1 = Join-Path $ScriptDir "verify_git_ffi_artifacts.ps1"
& $VerifierPs1 -ArtifactDir $StageRoot -OhosNdk $ResolvedNdk
if ($LASTEXITCODE -ne 0) {
    throw "Artifact verification failed (exit $LASTEXITCODE)"
}

Write-Host "`n=== POC-07 BUILD & PACKAGE COMPLETE (${ElapsedSec}s) ==="
Write-Host "Artifact Dir : $StageRoot"
Write-Host ("Zip Package  : {0} ({1:N0} bytes, sha256={2})" -f $ZipPath, $ZipBytes, $ZipSha256)
