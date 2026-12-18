# Writes the GitHub release description for one version from CHANGELOG.md:
# the download list, the SmartScreen note (unsigned builds), that version's section, and a compare link.
#   ./tools/release-notes.ps1 -Version 1.0.0 -Out release-notes.md [-Signed]
param(
    [Parameter(Mandatory)] [string] $Version,
    [Parameter(Mandatory)] [string] $Out,
    [string] $Changelog = (Join-Path $PSScriptRoot '../CHANGELOG.md'),
    [switch] $Signed
)
$ErrorActionPreference = 'Stop'
$Version = $Version.TrimStart('v')
$lines = Get-Content -LiteralPath $Changelog -Encoding utf8

$start = -1; $end = $lines.Count; $previous = $null
for ($i = 0; $i -lt $lines.Count; $i++) {
    if ($lines[$i] -match '^## \[([^\]]+)\]') {
        if ($start -ge 0) {
            $end = $i
            $previous = $Matches[1]
            break
        }
        if ($Matches[1] -eq $Version) { $start = $i + 1 }
    }
}
if ($start -lt 0) { throw "CHANGELOG.md has no '## [$Version]' section." }
$section = ($lines[$start..($end - 1)] -join "`n").Trim()
if (-not $section) { throw "CHANGELOG.md section for $Version is empty." }

$notes = @(
    '## Download', '',
    "- Run **OpenMix-$Version-setup.exe** to install OpenMix on 64-bit Windows 10 (2004 or later) or Windows 11.",
    '- For a portable copy, extract **OpenMix-windows-x64.zip** and run `OpenMix.exe`.',
    '- To control OpenMix from a Stream Deck, open **OpenMix.streamDeckPlugin** with the Stream Deck app.',
    '- **SHA256SUMS.txt** lists the SHA-256 checksums for all three downloads.', ''
)
if (-not $Signed) {
    $notes += 'This build is unsigned. Windows SmartScreen may show a warning. Check the download against **SHA256SUMS.txt** before running it.'
    $notes += ''
}
$notes += $section
if ($previous) {
    $notes += ''
    $notes += "**Full changelog:** https://github.com/itzcaesar/OpenMix/compare/v$previous...v$Version"
}
Set-Content -Path $Out -Value ($notes -join "`n") -Encoding utf8
Write-Host "Release notes for $Version written to $Out"
