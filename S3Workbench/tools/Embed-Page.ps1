# Regenerate the compressed page after editing index.html.
$ErrorActionPreference = 'Stop'
$projectDir = Split-Path -Parent $PSScriptRoot
$source = [IO.File]::ReadAllBytes((Join-Path $projectDir 'index.html'))
$stream = [IO.MemoryStream]::new()
$zip = [IO.Compression.GZipStream]::new($stream, [IO.Compression.CompressionLevel]::Optimal, $true)
try { $zip.Write($source, 0, $source.Length) } finally { $zip.Dispose() }
$bytes = $stream.ToArray()
$stream.Dispose()
$lines = for ($i = 0; $i -lt $bytes.Length; $i += 16) {
    $last = [Math]::Min($i + 15, $bytes.Length - 1)
    '  ' + (($bytes[$i..$last] | ForEach-Object { '0x{0:X2}' -f $_ }) -join ', ') + ','
}
$header = @('// Generated from index.html by tools/Embed-Page.ps1.', '#pragma once', '#include <Arduino.h>', 'static const uint8_t webPage[] PROGMEM = {') + $lines + '};'
[IO.File]::WriteAllLines((Join-Path $projectDir 'WebPage.h'), [string[]]$header, [Text.Encoding]::ASCII)
