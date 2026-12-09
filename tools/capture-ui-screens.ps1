# SPDX-License-Identifier: MPL-2.0

[CmdletBinding()]
param(
    [string]$Distro = "Debian",
    [string]$BuildDirectory = "build-wsl-host",
    [string]$BuildType = "Release",
    [string]$Screen = "all",
    [string]$OutputDirectory = "ui-shots",
    [string]$Lang = "en",
    [switch]$NoBuild
)

$ErrorActionPreference = "Stop"

$repoRoot = Split-Path -Parent $PSScriptRoot

function ConvertTo-WslPath {
    param([Parameter(Mandatory = $true)][string]$Path)

    $fullPath = [System.IO.Path]::GetFullPath($Path)
    if ($fullPath -notmatch '^([A-Za-z]):\\(.*)$') {
        throw "Only drive-letter Windows paths are supported: $fullPath"
    }

    $drive = $Matches[1].ToLowerInvariant()
    $rest = $Matches[2].Replace('\', '/')
    return "/mnt/$drive/$rest"
}

function Quote-Bash {
    param([Parameter(Mandatory = $true)][string]$Value)
    return "'" + $Value.Replace("'", "'\''") + "'"
}

if (-not $NoBuild) {
    & powershell -ExecutionPolicy Bypass -File "$PSScriptRoot\build-ui-host.ps1" `
        -Distro $Distro -BuildDirectory $BuildDirectory -BuildType $BuildType
    if ($LASTEXITCODE -ne 0) {
        throw "host UI build failed with exit code $LASTEXITCODE"
    }
}

$repoWsl = ConvertTo-WslPath $repoRoot
$outputPath = [System.IO.Path]::GetFullPath((Join-Path $repoRoot $OutputDirectory))
$outputWsl = ConvertTo-WslPath $outputPath
$tempName = ".tmp-screen-ppm-$([Guid]::NewGuid().ToString('N'))"
$tempWsl = "$repoWsl/$tempName"

$screenArgs = ""
if ($Screen -and $Screen -ne "all") {
    $screenArgs = " --screenshot-screen $(Quote-Bash $Screen)"
}

$command = @"
cd $(Quote-Bash $repoWsl) &&
rm -rf $(Quote-Bash $tempWsl) &&
mkdir -p $(Quote-Bash $tempWsl) $(Quote-Bash $outputWsl) &&
ui/$(Quote-Bash $BuildDirectory)/deneb-ui --lang $(Quote-Bash $Lang) --screenshot-dir $(Quote-Bash $tempWsl)$screenArgs &&
sh tools/convert-ui-screenshots.sh $(Quote-Bash $tempWsl) $(Quote-Bash $outputWsl)
rc=`$?
rm -rf $(Quote-Bash $tempWsl)
exit `$rc
"@
$command = $command -replace "`r`n", "`n"

& wsl -d $Distro -- bash -lc $command
if ($LASTEXITCODE -ne 0) {
    throw "screenshot capture failed with exit code $LASTEXITCODE"
}

Write-Host "PNG screenshots written to $outputPath"
