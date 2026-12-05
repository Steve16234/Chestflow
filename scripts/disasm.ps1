# Targeted AArch64 disassembly for libminecraftpe.so.
#
# IDA cannot open this library in reasonable time: 313 MB of code makes full
# autoanalysis run for hours, which is why this repo works with llvm-objdump
# (ships with the NDK) on narrow address windows instead.
#
#   ./scripts/disasm.ps1 -Address 0xC25A2F0 -Length 0x180
#   ./scripts/disasm.ps1 -Address 0xC25A2F0 -Length 0x80 -Out slice.txt
#   ./scripts/disasm.ps1 -Greps "ChestBlockActor","ItemStack"
#
# The library defaults to .analysis/libminecraftpe.so; run
#   python tools/build_profile.py <apk> --version <ver>
# first to learn which addresses are interesting.
param(
    [string]$Address,
    [string]$Length = "0x100",
    [string]$So = "",
    [string]$Out = "",
    [string[]]$Greps = @()
)

$ErrorActionPreference = "Stop"

$repoRoot = Resolve-Path (Join-Path (Split-Path -Parent $MyInvocation.MyCommand.Path) "..")
if (-not $So) {
    $So = Join-Path $repoRoot ".analysis/libminecraftpe.so"
}
if (-not (Test-Path $So)) {
    throw "library not found: $So`nExtract it first: python tools/build_profile.py <apk> --version <ver>"
}

$candidates = @(
    "Q:\AndroidstudioSDK\ndk\28.2.13676358\toolchains\llvm\prebuilt\windows-x86_64\bin\llvm-objdump.exe",
    "$env:LOCALAPPDATA\Android\Sdk\ndk\28.2.13676358\toolchains\llvm\prebuilt\windows-x86_64\bin\llvm-objdump.exe"
)
if ($env:ANDROID_NDK_HOME) {
    $candidates = @(Join-Path $env:ANDROID_NDK_HOME "toolchains/llvm/prebuilt/windows-x86_64/bin/llvm-objdump.exe") + $candidates
}
$objdump = $candidates | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $objdump) {
    throw "llvm-objdump.exe not found. Install the Android NDK or pass the library and use `$env:ANDROID_NDK_HOME."
}

# Accept 0xC25A2F0, C25A2F0 or decimal.
function ConvertTo-Int64([string]$value) {
    if ($value -match '^0[xX]') { return [Convert]::ToInt64($value.Substring(2), 16) }
    if ($value -match '^[0-9]+$') { return [Convert]::ToInt64($value) }
    return [Convert]::ToInt64($value, 16)
}

if ($Greps.Count -gt 0) {
    Write-Host "Searching strings (no disassembly - fast even for 300 MB):" -ForegroundColor Cyan
    foreach ($needle in $Greps) {
        Write-Host "`n=== $needle ===" -ForegroundColor Yellow
        & $objdump -s --section=.rodata $So 2>$null | Select-String -Pattern $needle | Select-Object -First 5
    }
    Write-Host "`nFor xrefs use: python tools/build_profile.py `"<apk>`" --version <ver>" -ForegroundColor DarkGray
    return
}

if (-not $Address) {
    throw "usage: ./scripts/disasm.ps1 -Address 0xC25A2F0 [-Length 0x100] [-So path] [-Out file]"
}

$start = ConvertTo-Int64 $Address
$size = ConvertTo-Int64 $Length
$stop = $start + $size
$startHex = "0x{0:x}" -f $start
$stopHex = "0x{0:x}" -f $stop

Write-Host "disassembling $startHex .. $stopHex in $So" -ForegroundColor Cyan
$lines = & $objdump -d "--start-address=$startHex" "--stop-address=$stopHex" $So 2>&1

# Drop the file-format banner and the (misleading) enclosing-symbol line.
$body = $lines | Where-Object {
    $_ -notmatch 'file format' -and $_ -notmatch '^Disassembly of section' -and
    $_ -notmatch '^$'
}

if ($Out) {
    $body | Set-Content -LiteralPath $Out -Encoding utf8
    Write-Host "wrote $($body.Count) line(s) to $Out"
} else {
    $body | ForEach-Object { Write-Host $_ }
}
