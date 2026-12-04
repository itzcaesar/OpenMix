# Moves every "current version" mention from the version in CMakeLists.txt to a new one.
# Changelogs and the index.html "New in" intro are written by hand for each release.
#   ./tools/set-version.ps1 0.2.16
param([Parameter(Mandatory)] [string] $Version)
$ErrorActionPreference = 'Stop'
$Version = $Version.TrimStart('v')
if ($Version -notmatch '^\d+\.\d+\.\d+$') { throw "Version must look like 1.2.3, got '$Version'." }

$root = Resolve-Path (Join-Path $PSScriptRoot '..')
$cmake = Get-Content (Join-Path $root 'CMakeLists.txt') -Raw -Encoding utf8
if ($cmake -notmatch 'project\(OpenMix VERSION (\d+\.\d+\.\d+)') { throw 'No version in CMakeLists.txt.' }
$old = $Matches[1]
if ($old -eq $Version) { Write-Host "Already $Version."; exit 0 }

$files = 'CMakeLists.txt', 'README.md', 'mkdocs.yml', 'website/docs/index.html',
         'website/docs/docs/getting-started.md', 'website/docs/docs/index.md',
         'website/docs/docs/roadmap.md', 'website/docs/docs/troubleshooting.md'
$pattern = '(?<![\d.])' + [regex]::Escape($old) + '(?![\d])'
$utf8 = New-Object System.Text.UTF8Encoding $false
foreach ($f in $files) {
    $path = Join-Path $root $f
    $text = [IO.File]::ReadAllText($path)
    $count = ([regex]::Matches($text, $pattern)).Count
    if ($count -eq 0) { Write-Warning "$f has no $old"; continue }
    [IO.File]::WriteAllText($path, [regex]::Replace($text, $pattern, $Version), $utf8)
    Write-Host ("{0,-40} {1} replaced" -f $f, $count)
}
Write-Host "Now $Version. Still to write: CHANGELOG.md, website/docs/docs/changelog.md, the index.html 'New in' intro."
