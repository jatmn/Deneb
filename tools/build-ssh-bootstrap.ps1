# SPDX-License-Identifier: MPL-2.0

[CmdletBinding()]
param(
    [string]$Version = "0.2.8",
    [string]$OutputDirectory = "dist"
)

$ErrorActionPreference = "Stop"

# Keep this in lockstep with tools/build-get-started.sh: first character must
# be alphanumeric so Linux and Windows builders accept the same tokens.
# The default is a stock-updater compatibility token, not a Deneb semver.
if ($Version -notmatch '^[A-Za-z0-9](?:[A-Za-z0-9._+-]*[A-Za-z0-9_+-])?$') {
    throw "Invalid -Version '$Version'. Use a token of letters, digits, '.', '_', '+', or '-' (for example 0.2.8)."
}

$repoRoot = Split-Path -Parent $PSScriptRoot
$packageDir = Join-Path $repoRoot "packages/ssh-bootstrap"
$brandingDir = Join-Path $repoRoot "assets/branding"
$rgb565DigestFile = Join-Path $brandingDir "deneb-splash.rgb565.sha256"
$distDir = Join-Path $repoRoot $OutputDirectory
$stagingRoot = Join-Path $repoRoot "build/ssh-bootstrap"
$stagingDir = Join-Path $stagingRoot "Deneb_get_started_$Version"
$artifact = Join-Path $distDir "Deneb_get_started.img"
$checksum = "$artifact.sha256"

function Write-LfFile {
    param(
        [Parameter(Mandatory = $true)][string]$Path,
        [Parameter(Mandatory = $true)][string]$Content
    )

    $utf8NoBom = [System.Text.UTF8Encoding]::new($false)
    [System.IO.File]::WriteAllText($Path, $Content.Replace("`r`n", "`n").Replace("`r", "`n"), $utf8NoBom)
}

function Normalize-LfFile {
    param([Parameter(Mandatory = $true)][string]$Path)

    Write-LfFile -Path $Path -Content ([System.IO.File]::ReadAllText($Path))
}

function Set-UnixExecuteMode {
    param([Parameter(Mandatory = $true)][string]$Path)

    $chmod = Get-Command chmod -ErrorAction SilentlyContinue
    if ($chmod) {
        & chmod 0755 $Path
        if ($LASTEXITCODE -ne 0) {
            throw "chmod 0755 failed for $Path"
        }
    }
}

function Get-UstarOctal {
    param(
        [Parameter(Mandatory = $true)][byte[]]$Bytes,
        [Parameter(Mandatory = $true)][int]$Offset,
        [Parameter(Mandatory = $true)][int]$Length
    )

    $text = [System.Text.Encoding]::ASCII.GetString($Bytes, $Offset, $Length).Trim([char]0, [char]' ')
    if ([string]::IsNullOrEmpty($text)) {
        return [int64]0
    }

    return [Convert]::ToInt64($text, 8)
}

function Set-UstarMemberUnixMode {
    param(
        [Parameter(Mandatory = $true)][string]$ArchivePath,
        [Parameter(Mandatory = $true)][string]$MemberName,
        [Parameter(Mandatory = $true)][string]$OctalMode
    )

    $bytes = [System.IO.File]::ReadAllBytes($ArchivePath)
    $offset = 0
    $modeField = $OctalMode.PadLeft(7, '0').Substring(0, 7) + [char]0

    while ($offset + 512 -le $bytes.Length) {
        $allZero = $true
        for ($i = 0; $i -lt 512; $i++) {
            if ($bytes[$offset + $i] -ne 0) {
                $allZero = $false
                break
            }
        }
        if ($allZero) {
            break
        }

        $nameLength = 0
        while ($nameLength -lt 100 -and $bytes[$offset + $nameLength] -ne 0) {
            $nameLength++
        }
        $name = [System.Text.Encoding]::ASCII.GetString($bytes, $offset, $nameLength)
        if ($name -eq $MemberName) {
            $modeBytes = [System.Text.Encoding]::ASCII.GetBytes($modeField)
            [System.Buffer]::BlockCopy($modeBytes, 0, $bytes, $offset + 100, 8)
            for ($i = 0; $i -lt 8; $i++) {
                $bytes[$offset + 148 + $i] = 32
            }
            $sum = 0
            for ($i = 0; $i -lt 512; $i++) {
                $sum += $bytes[$offset + $i]
            }
            $checksumOctal = [Convert]::ToString($sum, 8)
            if ($checksumOctal.Length -gt 6) {
                throw "ustar checksum $checksumOctal does not fit the 6-digit checksum field"
            }
            $checksum = $checksumOctal.PadLeft(6, '0') + ([char]0) + ' '
            $checksumBytes = [System.Text.Encoding]::ASCII.GetBytes($checksum)
            [System.Buffer]::BlockCopy($checksumBytes, 0, $bytes, $offset + 148, 8)
            [System.IO.File]::WriteAllBytes($ArchivePath, $bytes)
            return
        }

        $size = Get-UstarOctal -Bytes $bytes -Offset ($offset + 124) -Length 12
        $padded = [int](([Math]::Floor(($size + 511) / 512)) * 512)
        $offset += 512 + $padded
    }

    throw "tar member '$MemberName' not found in $ArchivePath"
}

# Convert the splash PNG to raw RGB565 little-endian without external tools.
# Keep the output identical to tools/png-to-rgb565.c: alpha is ignored and
# each channel is truncated to 5/6/5 bits. Only the format of the audited
# splash is accepted: 320x240, 8-bit RGB or RGBA, non-interlaced.
function Convert-SplashPngToRgb565 {
    param(
        [Parameter(Mandatory = $true)][string]$PngPath,
        [Parameter(Mandatory = $true)][string]$OutputPath
    )

    $width = 320
    $height = 240
    $png = [System.IO.File]::ReadAllBytes($PngPath)
    $signature = [byte[]](137, 80, 78, 71, 13, 10, 26, 10)
    if ($png.Length -lt $signature.Length) {
        throw "Not a PNG file: $PngPath"
    }
    for ($i = 0; $i -lt $signature.Length; $i++) {
        if ($png[$i] -ne $signature[$i]) {
            throw "Not a PNG file: $PngPath"
        }
    }

    $bytesPerPixel = 0
    $compressed = New-Object System.IO.MemoryStream
    $offset = $signature.Length
    while ($true) {
        if ($offset + 12 -gt $png.Length) {
            throw "PNG ends before IEND: $PngPath"
        }
        $length = ([int]$png[$offset] -shl 24) -bor ([int]$png[$offset + 1] -shl 16) -bor
            ([int]$png[$offset + 2] -shl 8) -bor [int]$png[$offset + 3]
        $type = [System.Text.Encoding]::ASCII.GetString($png, $offset + 4, 4)
        $data = $offset + 8
        if ($length -lt 0 -or $length -gt $png.Length - $offset - 12) {
            throw "Truncated PNG chunk in $PngPath"
        }
        if ($type -ceq "IHDR") {
            if ($length -ne 13) {
                throw "Invalid PNG header in $PngPath"
            }
            $pngWidth = ([int]$png[$data] -shl 24) -bor ([int]$png[$data + 1] -shl 16) -bor
                ([int]$png[$data + 2] -shl 8) -bor [int]$png[$data + 3]
            $pngHeight = ([int]$png[$data + 4] -shl 24) -bor ([int]$png[$data + 5] -shl 16) -bor
                ([int]$png[$data + 6] -shl 8) -bor [int]$png[$data + 7]
            if ($pngWidth -ne $width -or $pngHeight -ne $height) {
                throw "$PngPath is ${pngWidth}x${pngHeight}, expected ${width}x${height}"
            }
            $colorType = $png[$data + 9]
            if ($png[$data + 8] -ne 8 -or ($colorType -ne 2 -and $colorType -ne 6) -or
                $png[$data + 10] -ne 0 -or $png[$data + 11] -ne 0 -or $png[$data + 12] -ne 0) {
                throw "Unsupported PNG format in ${PngPath}: need 8-bit RGB or RGBA, non-interlaced"
            }
            if ($colorType -eq 6) { $bytesPerPixel = 4 } else { $bytesPerPixel = 3 }
        }
        elseif ($type -ceq "IDAT") {
            $compressed.Write($png, $data, $length)
        }
        elseif ($type -ceq "IEND") {
            break
        }
        $offset = $data + $length + 4
    }
    if ($bytesPerPixel -eq 0) {
        throw "PNG header not found in $PngPath"
    }

    # IDAT is a zlib stream: a 2-byte header, then raw deflate data.
    if ($compressed.Length -lt 2) {
        throw "PNG image data not found in $PngPath"
    }
    $compressed.Position = 0
    $zlibMethod = $compressed.ReadByte()
    $zlibFlags = $compressed.ReadByte()
    if (($zlibMethod -band 0x0F) -ne 8 -or ($zlibFlags -band 0x20) -ne 0) {
        throw "Unsupported PNG compression in $PngPath"
    }
    $stride = $width * $bytesPerPixel
    $filtered = New-Object byte[] (($stride + 1) * $height)
    $inflater = New-Object System.IO.Compression.DeflateStream(
        $compressed, [System.IO.Compression.CompressionMode]::Decompress)
    try {
        $filled = 0
        while ($filled -lt $filtered.Length) {
            $read = $inflater.Read($filtered, $filled, $filtered.Length - $filled)
            if ($read -le 0) {
                throw "PNG image data is truncated in $PngPath"
            }
            $filled += $read
        }
    }
    finally {
        $inflater.Dispose()
    }

    $previous = New-Object byte[] $stride
    $current = New-Object byte[] $stride
    $rgb565 = New-Object byte[] ($width * $height * 2)
    $source = 0
    $target = 0
    for ($y = 0; $y -lt $height; $y++) {
        $filter = $filtered[$source]
        [System.Array]::Copy($filtered, $source + 1, $current, 0, $stride)
        $source += $stride + 1

        # Reverse the PNG scanline filter. Bytes left of the first pixel are 0.
        for ($i = 0; $i -lt $stride; $i++) {
            $left = 0
            $upperLeft = 0
            if ($i -ge $bytesPerPixel) {
                $left = [int]$current[$i - $bytesPerPixel]
                $upperLeft = [int]$previous[$i - $bytesPerPixel]
            }
            $up = [int]$previous[$i]
            switch ($filter) {
                0 { $predicted = 0 }
                1 { $predicted = $left }
                2 { $predicted = $up }
                3 { $predicted = ($left + $up) -shr 1 }
                4 {
                    $estimate = $left + $up - $upperLeft
                    $distanceLeft = [Math]::Abs($estimate - $left)
                    $distanceUp = [Math]::Abs($estimate - $up)
                    $distanceUpperLeft = [Math]::Abs($estimate - $upperLeft)
                    if ($distanceLeft -le $distanceUp -and $distanceLeft -le $distanceUpperLeft) {
                        $predicted = $left
                    }
                    elseif ($distanceUp -le $distanceUpperLeft) {
                        $predicted = $up
                    }
                    else {
                        $predicted = $upperLeft
                    }
                }
                default { throw "Invalid PNG scanline filter $filter in $PngPath" }
            }
            $current[$i] = ([int]$current[$i] + $predicted) -band 0xFF
        }

        for ($i = 0; $i -lt $stride; $i += $bytesPerPixel) {
            $pixel = (([int]$current[$i] -shr 3) -shl 11) -bor
                (([int]$current[$i + 1] -shr 2) -shl 5) -bor ([int]$current[$i + 2] -shr 3)
            $rgb565[$target] = $pixel -band 0xFF
            $rgb565[$target + 1] = $pixel -shr 8
            $target += 2
        }

        $swap = $previous
        $previous = $current
        $current = $swap
    }

    [System.IO.File]::WriteAllBytes($OutputPath, $rgb565)
}

if (!(Test-Path -LiteralPath $packageDir)) {
    throw "Package directory not found: $packageDir"
}

if (!(Test-Path -LiteralPath $brandingDir)) {
    throw "Branding directory not found: $brandingDir"
}

if (!(Test-Path -LiteralPath $rgb565DigestFile)) {
    throw "Missing expected RGB565 digest: $rgb565DigestFile"
}

Remove-Item -LiteralPath $stagingRoot -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Path $stagingDir -Force | Out-Null
New-Item -ItemType Directory -Path $distDir -Force | Out-Null

Copy-Item -LiteralPath (Join-Path $packageDir "update.sh") -Destination (Join-Path $stagingDir "update.sh")
Copy-Item -LiteralPath (Join-Path $packageDir "README.md") -Destination (Join-Path $stagingDir "README.md")
Copy-Item -LiteralPath (Join-Path $packageDir "manifest.txt") -Destination (Join-Path $stagingDir "manifest.txt")
Copy-Item -LiteralPath (Join-Path $brandingDir "deneb-boot-320x240.png") -Destination (Join-Path $stagingDir "deneb-boot-320x240.png")
Copy-Item -LiteralPath (Join-Path $brandingDir "deneb-splash-128x102.jpg") -Destination (Join-Path $stagingDir "deneb-splash-128x102.jpg")

# Convert the 320x240 PNG splash to raw RGB565 for direct /dev/fb0 writes during early boot.
# The ILI9341 framebuffer is 320x240 RGB565 LE = 153,600 bytes.
$rgb565Output = Join-Path $stagingDir "deneb-splash.rgb565"
$pngSource = Join-Path $stagingDir "deneb-boot-320x240.png"
Convert-SplashPngToRgb565 -PngPath $pngSource -OutputPath $rgb565Output
if ((Get-Item $rgb565Output).Length -ne 153600) {
    throw "RGB565 output size mismatch: expected 153600 bytes, got $((Get-Item $rgb565Output).Length)"
}
$expectedRgbHash = ((Get-Content -LiteralPath $rgb565DigestFile | Select-Object -First 1) -split '\s+')[0].ToLowerInvariant()
if ($expectedRgbHash -notmatch '^[0-9a-f]{64}$') {
    throw "Invalid expected RGB565 SHA256 in $rgb565DigestFile"
}
$actualRgbHash = (Get-FileHash -LiteralPath $rgb565Output -Algorithm SHA256).Hash.ToLowerInvariant()
if ($actualRgbHash -ne $expectedRgbHash) {
    throw "RGB565 digest mismatch: expected $expectedRgbHash, got $actualRgbHash"
}

$manifestPath = Join-Path $stagingDir "manifest.txt"
$manifestContent = ([System.IO.File]::ReadAllText($manifestPath) -replace '(?m)^version=.*$', "version=$Version")
Write-LfFile -Path $manifestPath -Content $manifestContent

Normalize-LfFile -Path (Join-Path $stagingDir "update.sh")
Normalize-LfFile -Path (Join-Path $stagingDir "README.md")
Set-UnixExecuteMode -Path (Join-Path $stagingDir "update.sh")

$publishId = [Guid]::NewGuid().ToString("N")
$tempArtifact = Join-Path $distDir ".Deneb_get_started.img.$publishId.tmp"
$tempChecksum = Join-Path $distDir ".Deneb_get_started.img.sha256.$publishId.tmp"
$expectedMembers = @(
    "update.sh",
    "README.md",
    "manifest.txt",
    "deneb-boot-320x240.png",
    "deneb-splash-128x102.jpg",
    "deneb-splash.rgb565"
)

try {
    Push-Location $stagingDir
    try {
        & tar -cf $tempArtifact @expectedMembers
        if ($LASTEXITCODE -ne 0) {
            throw "tar failed with exit code $LASTEXITCODE"
        }
    }
    finally {
        Pop-Location
    }

    # Windows tar does not store Unix execute bits from NTFS. Force update.sh
    # to 0755 so stock firmware can run /tmp/update/update.sh.
    Set-UstarMemberUnixMode -ArchivePath $tempArtifact -MemberName "update.sh" -OctalMode "755"

    $actualMembers = @(& tar -tf $tempArtifact)
    if ($LASTEXITCODE -ne 0) {
        throw "tar validation failed with exit code $LASTEXITCODE"
    }
    if ((Compare-Object -ReferenceObject $expectedMembers -DifferenceObject $actualMembers -SyncWindow 0)) {
        throw "Bootstrap archive member validation failed"
    }

    $hash = (Get-FileHash -LiteralPath $tempArtifact -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($hash -notmatch '^[0-9a-f]{64}$') {
        throw "Get-FileHash returned an invalid SHA256 digest"
    }
    Write-LfFile -Path $tempChecksum -Content "$hash  $(Split-Path -Leaf $artifact)`n"

    # The checksum is the publication marker. Keep it absent until the
    # validated image is at its final path so interruption cannot expose a
    # mismatched pair.
    Remove-Item -LiteralPath $checksum -Force -ErrorAction SilentlyContinue
    Move-Item -LiteralPath $tempArtifact -Destination $artifact -Force
    $tempArtifact = $null
    Move-Item -LiteralPath $tempChecksum -Destination $checksum -Force
    $tempChecksum = $null
}
finally {
    if ($tempArtifact -and (Test-Path -LiteralPath $tempArtifact)) {
        Remove-Item -LiteralPath $tempArtifact -Force
    }
    if ($tempChecksum -and (Test-Path -LiteralPath $tempChecksum)) {
        Remove-Item -LiteralPath $tempChecksum -Force
    }
}

Write-Output "Built $artifact"
Write-Output "SHA256 $hash"
