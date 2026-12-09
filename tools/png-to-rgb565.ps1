# SPDX-License-Identifier: MPL-2.0
#
# Convert the 320x240 Deneb boot splash PNG to the raw RGB565 little-endian
# image the ILI9341 framebuffer accepts directly, without external tools:
#
#     tools/png-to-rgb565.ps1 -PngPath deneb-boot-320x240.png -OutputPath deneb-splash.rgb565
#
# This is the Windows equivalent of tools/png-to-rgb565.c, for build hosts
# without a C compiler. Keep the output identical: alpha is ignored and each
# channel is truncated to 5/6/5 bits. Only the format of the audited splash
# is accepted: 320x240, 8-bit RGB or RGBA, non-interlaced.
# tools/png-to-rgb565-selftest.sh holds both converters to the same fixtures.

[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$PngPath,
    [Parameter(Mandatory = $true)][string]$OutputPath
)

$ErrorActionPreference = "Stop"

# .NET resolves relative paths against the process directory, not the
# PowerShell location.
$PngPath = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($PngPath)
$OutputPath = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputPath)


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

# CRC-32 table for the chunk checksums. 64-bit integers keep the arithmetic
# the same under Windows PowerShell 5.1 and PowerShell 7.
$crcTable = New-Object long[] 256
for ($i = 0; $i -lt 256; $i++) {
    [long]$entry = $i
    for ($bit = 0; $bit -lt 8; $bit++) {
        if ($entry -band 1) {
            $entry = 3988292384 -bxor ($entry -shr 1)
        }
        else {
            $entry = $entry -shr 1
        }
    }
    $crcTable[$i] = $entry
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
    # The checksum covers the chunk type and data.
    [long]$crc = 4294967295
    for ($i = $offset + 4; $i -lt $data + $length; $i++) {
        $crc = $crcTable[[int](($crc -bxor $png[$i]) -band 0xFF)] -bxor ($crc -shr 8)
    }
    $crc = $crc -bxor 4294967295
    $storedCrc = ([long]$png[$data + $length] -shl 24) -bor ([long]$png[$data + $length + 1] -shl 16) -bor
        ([long]$png[$data + $length + 2] -shl 8) -bor [long]$png[$data + $length + 3]
    if ($crc -ne $storedCrc) {
        throw "Corrupt PNG chunk $type in $PngPath"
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
