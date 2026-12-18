# Update the current version without changing historical releases or changelogs.
#   ./tools/set-version.ps1 -Next [-Preview]
#   ./tools/set-version.ps1 1.1.0
[CmdletBinding()]
param(
    [Parameter(Mandatory, Position=0, ParameterSetName='Explicit')] [string] $Version,
    [Parameter(Mandatory, ParameterSetName='Increment')] [switch] $Next,
    [switch] $Preview
)
$ErrorActionPreference = 'Stop'

$root = Resolve-Path (Join-Path $PSScriptRoot '..')
$cmake = Get-Content (Join-Path $root 'CMakeLists.txt') -Raw -Encoding utf8
if ($cmake -notmatch 'project\(OpenMix VERSION (\d+\.\d+\.\d+)') { throw 'No version in CMakeLists.txt.' }
$old = $Matches[1]
if ($Next) {
    $current = [version]$old
    $Version = "$($current.Major).$($current.Minor).$($current.Build + 1)"
} else {
    $Version = $Version -creplace '^v', ''
}
if ($Version -cnotmatch '^(0|[1-9][0-9]{0,8})(\.(0|[1-9][0-9]{0,8})){2}$') {
    throw "Expected a stable version such as 1.0.0, got '$Version'."
}
if ([version]$Version -lt [version]$old) {
    throw "Refusing to reuse an earlier release ($old -> $Version)."
}
if ($Preview) { return $Version }
if ($old -eq $Version) { Write-Host "Already $Version."; return }

$files = 'CMakeLists.txt', 'mkdocs.yml', 'website/docs/index.html',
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
Write-Host "Now $Version. Still to write: CHANGELOG.md, website/docs/docs/changelog.md, the website release summary."
