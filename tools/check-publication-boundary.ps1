# SPDX-License-Identifier: MPL-2.0

[CmdletBinding()]
param()

$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent $PSScriptRoot
$tracked = @(git -C $repoRoot ls-files)
if ($LASTEXITCODE -ne 0) { throw "git ls-files failed" }

$forbidden = $tracked | Where-Object {
    (Test-Path -LiteralPath (Join-Path $repoRoot $_)) -and (
        $_ -match '(?i)(^|/)(rootfs|extracted[-_]?firmware)(/|$)' -or
        $_ -match '(?i)\.(img|iso|qcow2|vdi|vmdk|key|pem|p12|pfx)$' -or
        $_ -eq 'docs/ultimaker-api-v1.json'
    )
}
if ($forbidden) {
    $forbidden | ForEach-Object { Write-Error "Forbidden publication artifact is tracked: $_" }
    exit 1
}

$historyOutput = @(git -C $repoRoot log --all --name-only --format=)
if ($LASTEXITCODE -ne 0) { throw "git history path scan failed" }
$historicalPaths = @($historyOutput | Where-Object { $_ } | Sort-Object -Unique)
# Each allowlisted path must be documented in docs/SOURCE_PROVENANCE.md together
# with its marker text. An entry with Sha256 may be tracked, but only with
# exactly that content.
$publicationAllowlist = @(
    @{ Path = 'docs/ultimaker-api-v1.json'; Marker = '77,019-byte Swagger' },
    @{ Path = 'motion-controller/stock/cygnus-marlin.hex'
       Marker = '84c3fbf5247e1637520052cd298830b3f9b8fbeb3e8cc229707e5870b8fef4e5'
       Sha256 = '84c3fbf5247e1637520052cd298830b3f9b8fbeb3e8cc229707e5870b8fef4e5' }
)
$historicalAllowlist = @($publicationAllowlist | ForEach-Object { $_.Path })
$unexpectedHistoricalArtifacts = $historicalPaths | Where-Object {
    $_ -notin $historicalAllowlist -and (
        $_ -match '(?i)(^|/)(rootfs|extracted[-_]?firmware)(/|$)' -or
        $_ -match '(?i)\.(img|iso|qcow2|vdi|vmdk|key|pem|p12|pfx|hex|deneb|tar|tar\.gz|zip)$'
    )
}
if ($unexpectedHistoricalArtifacts) {
    $unexpectedHistoricalArtifacts | ForEach-Object {
        Write-Error "Unexpected forbidden artifact exists in Git history: $_"
    }
    exit 1
}

$provenance = Get-Content -LiteralPath (Join-Path $repoRoot 'docs/SOURCE_PROVENANCE.md') -Raw
foreach ($entry in $publicationAllowlist) {
    $allowedPath = $entry.Path
    $isTracked = $tracked -contains $allowedPath
    if (($isTracked -or $historicalPaths -contains $allowedPath) -and
        ($provenance -notmatch [regex]::Escape($allowedPath) -or
         $provenance -notmatch [regex]::Escape($entry.Marker))) {
        throw "Historical publication allowlist entry is not documented: $allowedPath"
    }
    if ($entry.Sha256 -and $isTracked) {
        $allowedFile = Join-Path $repoRoot $allowedPath
        if (Test-Path -LiteralPath $allowedFile) {
            $actual = (Get-FileHash -LiteralPath $allowedFile -Algorithm SHA256).Hash
            if ($actual -ne $entry.Sha256) {
                throw "Allowlisted artifact does not match its pinned SHA-256: $allowedPath"
            }
        }
    }
}

$license = Get-Content -LiteralPath (Join-Path $repoRoot 'LICENSE') -Raw
if ($license -notmatch 'Mozilla Public License Version 2\.0' -or
    $license -notmatch 'Exhibit B - .*Incompatible With Secondary Licenses.*Notice') {
    throw "Root LICENSE is not the complete canonical MPL-2.0 text"
}

$catalog = Get-Content -LiteralPath (Join-Path $repoRoot 'web/src/api_cluster_materials.h') -Raw
$records = [regex]::Matches($catalog, '\\"guid\\":\\"[0-9a-f-]+\\",\\"version\\":\d+')
if ($records.Count -ne 280) {
    throw "Expected 280 provenance-audited material records; found $($records.Count)"
}

$curaWorkflow = Get-Content -LiteralPath (Join-Path $repoRoot '.github/workflows/cura-plugin.yml') -Raw
if ($curaWorkflow -notmatch 'bash tools/inspect-cura-plugin-package\.sh' -or
    $curaWorkflow -notmatch 'File tools/inspect-cura-plugin-package-selftest\.ps1') {
    throw "cura-plugin release wrapper must run the Cura package inspector and its self-test"
}

& (Join-Path $PSScriptRoot 'check-markdown-links.ps1')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$siteLinkSelftest = Join-Path $repoRoot 'website/scripts/check-site-links-selftest.sh'
$siteLinkCheck = Join-Path $repoRoot 'website/scripts/check-site-links.sh'
$bash = Get-Command bash -ErrorAction SilentlyContinue
if (-not $bash) {
    throw "bash is required to validate public wiki site-root links"
}
& $bash.Source $siteLinkSelftest
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $bash.Source $siteLinkCheck
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Output "Publication boundary: PASS"
