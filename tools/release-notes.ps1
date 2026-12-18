# Writes the GitHub release description for one version from CHANGELOG.md:
# the download list, the SmartScreen note (unsigned builds), that version's section, and a compare link.
#   ./tools/release-notes.ps1 -Version 0.1.17 -Out release-notes.md [-Signed]
param(
    [Parameter(Mandatory)] [string] $Version,
    [Parameter(Mandatory)] [string] $Out,
    [switch] $Signed
)
$ErrorActionPreference = 'Stop'
$Version = $Version.TrimStart('v')
$lines = Get-Content (Join-Path $PSScriptRoot '..\CHANGELOG.md') -Encoding utf8

$start = -1; $end = $lines.Count; $previous = $null
for ($i = 0; $i -lt $lines.Count; $i++) {
    if ($lines[$i] -match '^## \[([^\]]+)\]') {
        if ($start -ge 0) {
            if ($end -eq $lines.Count) { $end = $i }
            # Compare published releases across the archived source-only snapshot.
            if ($Matches[1].EndsWith('-unreleased')) { continue }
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
    "- **OpenMix-$Version-setup.exe**: the installer (Windows 10 2004 or later, 64-bit).",
    '- **OpenMix-windows-x64.zip**: the portable app. Unzip and run `OpenMix.exe`.', ''
)
if (-not $Signed) {
    $notes += 'This build is not code-signed yet, so Windows SmartScreen may say "Windows protected your PC". Click **More info**, then **Run anyway**.'
    $notes += ''
}
$notes += $section
if ($previous) {
    $notes += ''
    $notes += "**Full changelog:** https://github.com/itzcaesar/OpenMix/compare/v$previous...v$Version"
}
Set-Content -Path $Out -Value ($notes -join "`n") -Encoding utf8
Write-Host "Release notes for $Version written to $Out"
