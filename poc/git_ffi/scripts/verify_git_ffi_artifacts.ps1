<#
.SYNOPSIS
    Verify CodeReader POC-07 (libcodereader_git_ffi.so) HarmonyOS arm64-v8a deliverables on Windows.

.DESCRIPTION
    Checks MANIFEST.json, SHA256SUMS.txt, C ABI header, ELF64 AArch64 headers,
    unversioned SONAME [libcodereader_git_ffi.so], NEEDED zero glibc/libstdc++/libssl/libcrypto,
    stripped size < 25 MB, and all 11 exported `cr_git_*` dynamic symbols via both
    `llvm-nm.exe -D` and `llvm-readelf.exe --dyn-syms`.
#>
[CmdletBinding()]
param(
    [string]$ArtifactDir = "D:\dsh\协助编译\poc07_out\arm64-v8a",
    [string]$OhosNdk = ""
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$ExpectedSymbols = @(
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

$Script:Pass = $true

function Assert-Cond {
    param(
        [string]$Desc,
        [bool]$Condition
    )
    if ($Condition) {
        Write-Host "[PASS] $Desc"
    }
    else {
        Write-Host "[FAIL] $Desc"
        $Script:Pass = $false
    }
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

function Resolve-OhosLlvmBin {
    param([string]$RequestedNdk)
    $candidates = @()
    if ($RequestedNdk) { $candidates += $RequestedNdk }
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
        if ($c -and (Test-Path (Join-Path $c "llvm\bin\llvm-readelf.exe")) -and (Test-Path (Join-Path $c "llvm\bin\llvm-nm.exe"))) {
            return (Resolve-Path (Join-Path $c "llvm\bin")).Path
        }
    }
    throw "Unable to locate OHOS NDK llvm\bin (llvm-readelf.exe, llvm-nm.exe). Pass -OhosNdk <path>."
}

Write-Host "=== CodeReader POC-07 Git FFI Artifact Verifier (Windows) ==="
Write-Host "Target path: $ArtifactDir"

if (-not (Test-Path -LiteralPath $ArtifactDir)) {
    Write-Host "[FAIL] Directory not found: $ArtifactDir"
    exit 1
}

$LlvmBin = Resolve-OhosLlvmBin -RequestedNdk $OhosNdk
$ReadelfExe = Join-Path $LlvmBin "llvm-readelf.exe"
$NmExe = Join-Path $LlvmBin "llvm-nm.exe"

# Support passing either arm64-v8a/ root or arm64-v8a/poc07_git_ffi/
if (Test-Path -LiteralPath (Join-Path $ArtifactDir "lib\libcodereader_git_ffi.so")) {
    $PocDir = (Resolve-Path -LiteralPath $ArtifactDir).Path
    $RootDir = Split-Path -Parent $PocDir
}
else {
    $RootDir = (Resolve-Path -LiteralPath $ArtifactDir).Path
    $PocDir = Join-Path $RootDir "poc07_git_ffi"
}

$ManifestPath = Join-Path $RootDir "MANIFEST.json"
$ShaSumsPath = Join-Path $RootDir "SHA256SUMS.txt"
$SoPath = Join-Path $PocDir "lib\libcodereader_git_ffi.so"
$HeaderPath = Join-Path $PocDir "include\codereader_git_ffi.h"

Assert-Cond "MANIFEST.json exists" (Test-Path -LiteralPath $ManifestPath)
if (Test-Path -LiteralPath $ManifestPath) {
    $manifestValid = $false
    try {
        $null = Get-Content -LiteralPath $ManifestPath -Raw -Encoding UTF8 | ConvertFrom-Json
        $manifestValid = $true
    }
    catch {
        $manifestValid = $false
    }
    Assert-Cond "MANIFEST.json is valid JSON" $manifestValid
}

Assert-Cond "SHA256SUMS.txt exists" (Test-Path -LiteralPath $ShaSumsPath)
if (Test-Path -LiteralPath $ShaSumsPath) {
    $sumLines = Get-Content -LiteralPath $ShaSumsPath -Encoding UTF8 | Where-Object { $_.Trim() -ne "" }
    $allSumsOk = ($sumLines.Count -gt 0)
    foreach ($line in $sumLines) {
        if ($line -match "^([0-9a-fA-F]{64})\s+\*?(.+)$") {
            $expectedHash = $Matches[1].ToLowerInvariant()
            $relPath = $Matches[2].Trim()
            $targetFile = Join-Path $RootDir ($relPath.Replace('/', '\'))
            if (-not (Test-Path -LiteralPath $targetFile)) {
                Write-Host "[FAIL] SHA256SUMS target missing: $relPath"
                $allSumsOk = $false
                continue
            }
            $actualHash = (Get-FileHash -LiteralPath $targetFile -Algorithm SHA256).Hash.ToLowerInvariant()
            if ($actualHash -ne $expectedHash) {
                Write-Host "[FAIL] SHA256 mismatch for ${relPath}: expected $expectedHash, got $actualHash"
                $allSumsOk = $false
            }
        }
        else {
            Write-Host "[FAIL] Malformed SHA256SUMS line: $line"
            $allSumsOk = $false
        }
    }
    Assert-Cond "SHA256SUMS.txt checksums verified" $allSumsOk
}

Assert-Cond "codereader_git_ffi.h exists" (Test-Path -LiteralPath $HeaderPath)
if (Test-Path -LiteralPath $HeaderPath) {
    $headerText = Get-Content -LiteralPath $HeaderPath -Raw -Encoding UTF8
    $missingInHeader = @()
    foreach ($sym in $ExpectedSymbols) {
        if ($headerText -notmatch "\b$([regex]::Escape($sym))\b") {
            $missingInHeader += $sym
        }
    }
    Assert-Cond "codereader_git_ffi.h declares all 11 cr_git_* functions" ($missingInHeader.Count -eq 0)
    if ($missingInHeader.Count -gt 0) {
        Write-Host ("       Missing in header: " + ($missingInHeader -join ", "))
    }
}

Assert-Cond "libcodereader_git_ffi.so exists" (Test-Path -LiteralPath $SoPath)
if (Test-Path -LiteralPath $SoPath) {
    $sizeBytes = (Get-Item -LiteralPath $SoPath).Length
    $sizeMb = [Math]::Round($sizeBytes / 1MB, 2)
    Assert-Cond "libcodereader_git_ffi.so size < 25 MB (actual: $sizeMb MiB / $sizeBytes bytes)" (($sizeBytes -gt 0) -and ($sizeBytes -lt (25 * 1024 * 1024)))

    $elfHeader = (Invoke-Capture -Exe $ReadelfExe -ToolArgs @("-h", $SoPath)).Output
    Assert-Cond "ELF Class is ELF64" ($elfHeader -match "ELF64")
    Assert-Cond "ELF Type is DYN (Shared object)" ($elfHeader -match "DYN\s+\(Shared object file\)")
    Assert-Cond "ELF Machine is AArch64" ($elfHeader -match "Machine:\s+AArch64")

    $elfDyn = (Invoke-Capture -Exe $ReadelfExe -ToolArgs @("-d", $SoPath)).Output
    $sonameLine = (($elfDyn -split "`r?`n") | Where-Object { $_ -match "SONAME" }) -join "; "
    Assert-Cond "Unversioned SONAME is [libcodereader_git_ffi.so] (got: $sonameLine)" ($elfDyn -match "\(SONAME\).*\[libcodereader_git_ffi\.so\]")

    Write-Host "--- libcodereader_git_ffi.so NEEDED shared libraries ---"
    $neededLines = ($elfDyn -split "`r?`n") | Where-Object { $_ -match "NEEDED" }
    foreach ($nl in $neededLines) { Write-Host $nl }
    $hasForbidden = ($neededLines -join "`n") -match "libstdc\+\+|ld-linux|libc\.so\.6|libssl|libcrypto"
    Assert-Cond "Zero glibc/libstdc++/libssl/libcrypto in NEEDED" (-not $hasForbidden)

    # Check all 11 exported dynamic symbols via llvm-nm -D and llvm-readelf --dyn-syms
    $nmOut = (Invoke-Capture -Exe $NmExe -ToolArgs @("-D", "--defined-only", $SoPath)).Output
    $dynSymsOut = (Invoke-Capture -Exe $ReadelfExe -ToolArgs @("--dyn-syms", $SoPath)).Output

    $missingNm = @()
    $missingReadelf = @()
    foreach ($sym in $ExpectedSymbols) {
        if ($nmOut -notmatch "(?m)\s[TW]\s+$([regex]::Escape($sym))$") {
            $missingNm += $sym
        }
        if ($dynSymsOut -notmatch "(?m)\b$([regex]::Escape($sym))\b") {
            $missingReadelf += $sym
        }
    }
    Assert-Cond "llvm-nm -D exports all 11 cr_git_* symbols" ($missingNm.Count -eq 0)
    if ($missingNm.Count -gt 0) {
        Write-Host ("       Missing in llvm-nm -D: " + ($missingNm -join ", "))
    }
    Assert-Cond "llvm-readelf --dyn-syms exports all 11 cr_git_* symbols" ($missingReadelf.Count -eq 0)
    if ($missingReadelf.Count -gt 0) {
        Write-Host ("       Missing in llvm-readelf --dyn-syms: " + ($missingReadelf -join ", "))
    }
}

if ($Script:Pass) {
    Write-Host "=== ALL POC-07 GIT FFI ARTIFACTS VERIFIED SUCCESSFULLY ==="
    exit 0
}
else {
    Write-Host "=== POC-07 GIT FFI VERIFICATION FAILED ==="
    exit 1
}
