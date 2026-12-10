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
# with its marker text. An entry with Sha256 and GitBlob may be tracked, but
# only with exactly that content, in the working tree, the index, and every
# reachable commit, and only with its license and notice records: REUSE.toml
# must annotate the path with the License given here. An entry with
# SourceNotice is a binary Deneb has no source for: each file in
# SourceNoticeFiles must say where requests for that source go.
# Paths are compared with case: a path that differs only by letter case is a
# different file and is not allowlisted.
$publicationAllowlist = @(
    @{ Path = 'docs/ultimaker-api-v1.json'; Marker = '77,019-byte Swagger' },
    @{ Path = 'motion-controller/stock/cygnus-marlin.hex'
       Marker = '84c3fbf5247e1637520052cd298830b3f9b8fbeb3e8cc229707e5870b8fef4e5'
       Sha256 = '84c3fbf5247e1637520052cd298830b3f9b8fbeb3e8cc229707e5870b8fef4e5'
       GitBlob = '3dbda2ef40ff8adacbe65188aedd9832485f0865'
       License = 'GPL-3.0-or-later'
       SourceNotice = 'requests for the corresponding source to UltiMaker'
       SourceNoticeFiles = @(
           'motion-controller/stock/README.md',
           'THIRD_PARTY_NOTICES.md',
           'docs/SOURCE_PROVENANCE.md') }
)
$historicalAllowlist = @($publicationAllowlist | ForEach-Object { $_.Path })
$unexpectedHistoricalArtifacts = $historicalPaths | Where-Object {
    $_ -cnotin $historicalAllowlist -and (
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
    $isTracked = $tracked -ccontains $allowedPath
    if (($isTracked -or $historicalPaths -ccontains $allowedPath) -and
        ($provenance -notmatch [regex]::Escape($allowedPath) -or
         $provenance -notmatch [regex]::Escape($entry.Marker))) {
        throw "Historical publication allowlist entry is not documented: $allowedPath"
    }
    if (-not $entry.Sha256) { continue }

    # --full-history keeps a side branch whose change a merge discarded.
    $blobIds = @(git -C $repoRoot rev-list --all --full-history --objects -- $allowedPath |
        ForEach-Object {
            $parts = $_ -split ' ', 2
            if ($parts.Count -eq 2 -and $parts[1] -ceq $allowedPath) { $parts[0] }
        })
    if ($LASTEXITCODE -ne 0) { throw "git history blob scan failed: $allowedPath" }
    $indexEntry = @(git -C $repoRoot ls-files -s -- $allowedPath)
    if ($LASTEXITCODE -ne 0) { throw "git index scan failed: $allowedPath" }
    $blobIds += @($indexEntry | ForEach-Object { ($_ -split '\s+')[1] })
    foreach ($blobId in ($blobIds | Sort-Object -Unique)) {
        if ($blobId -ne $entry.GitBlob) {
            throw "Allowlisted artifact has unpinned content in Git: $allowedPath ($blobId)"
        }
    }

    # Checked whether or not the file is tracked: an untracked file at this
    # path is one `git add` away from being published.
    $allowedFile = Join-Path $repoRoot $allowedPath
    if (Test-Path -LiteralPath $allowedFile) {
        $actual = (Get-FileHash -LiteralPath $allowedFile -Algorithm SHA256).Hash
        if ($actual -ne $entry.Sha256) {
            throw "Allowlisted artifact does not match its pinned SHA-256: $allowedPath"
        }
    }
    # A copy that was committed stays published in history after it is removed.
    if ($blobIds.Count -gt 0) {
        foreach ($record in @('REUSE.toml', 'THIRD_PARTY_NOTICES.md')) {
            $recordText = Get-Content -LiteralPath (Join-Path $repoRoot $record) -Raw
            if ($recordText -notmatch [regex]::Escape($allowedPath)) {
                throw "Published allowlisted artifact is missing from ${record}: $allowedPath"
            }
        }
        $reuseText = Get-Content -LiteralPath (Join-Path $repoRoot 'REUSE.toml') -Raw
        $annotation = [regex]::Match($reuseText,
            '(?ms)^path = "' + [regex]::Escape($allowedPath) + '"\s*$(.*?)(?=^\[\[annotations\]\]|\z)')
        if (-not $annotation.Success -or $annotation.Groups[1].Value -notmatch
            ('(?m)^SPDX-License-Identifier = "' + [regex]::Escape($entry.License) + '"\s*$')) {
            throw "REUSE.toml does not license the allowlisted artifact as $($entry.License): $allowedPath"
        }
        foreach ($noticeFile in @($entry.SourceNoticeFiles)) {
            $noticePath = Join-Path $repoRoot $noticeFile
            $noticeText = ''
            if (Test-Path -LiteralPath $noticePath) {
                $noticeText = (Get-Content -LiteralPath $noticePath -Raw) -replace '\s+', ' '
            }
            if (-not $noticeText.Contains($entry.SourceNotice)) {
                throw "Published allowlisted artifact has no source-request notice in ${noticeFile}: $allowedPath"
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
