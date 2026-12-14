# Combine the tested sources and embedded UI for single-sketch distribution.
param([Parameter(Mandatory)][string]$Destination)
$ErrorActionPreference='Stop'
$src=Split-Path -Parent $PSScriptRoot
$includes=[Collections.Generic.List[string]]::new()
function Body([string]$file) {
  $lines=foreach($line in [IO.File]::ReadAllLines((Join-Path $src $file))) {
    if($line -match '^#include <.+>') {
      if(!$includes.Contains($line)) { $includes.Add($line) }
    } elseif($line -notmatch '^#pragma once|^#include "') { $line }
  }
  ($lines -join "`n").Trim()
}
$sections=foreach($group in @(
  @{name='panel';files=@('Board.h','Motion.h','Motion.cpp','Logic.h','Logic.cpp','Plc.h','Plc.cpp','Project.h','Project.cpp')},
  @{name='scope';files=@('Scope.h','Scope.cpp')},
  @{name='wireless';files=@('Wireless.h','Wireless.cpp')},
  @{name='panel';files=@('WebPage.h','Workbench.cpp');imports=@('scope::ScopeReading','scope::captureScope','scope::scopeRevision','scope::scopeSummary','scope::serveScopeCsv','wireless::pollWirelessScan','wireless::startWirelessScan','wireless::wirelessRevision','wireless::wirelessSnapshot')}
)) {
  "namespace $($group.name) {"
  foreach($symbol in $group.imports) { "using $symbol;" }
  foreach($file in $group.files) { Body $file }
  "} // namespace $($group.name)"
}
$intro=@(
  '// SPDX-License-Identifier: MPL-2.0',
  '// Copyright 2026 Engineered Shielding Solutions LLC.',
  '// Original S3 Workbench source is available under https://mozilla.org/MPL/2.0/.',
  '// The release archive includes the editable source and upstream notices.',
  '// S3 Workbench for HW678 ESP32-S3-N16R8. Arduino ESP32 core 3.3.7.',
  '// ESP32S3 Dev Module, 16 MB flash, QIO 80 MHz, OPI PSRAM, 3 MB app / 9.9 MB FAT.',
  '// USB CDC On Boot disabled. Upload through COM. The web UI is embedded.',
  ($includes -join "`n"),
  '#if !CONFIG_IDF_TARGET_ESP32S3',
  '#error Select ESP32S3 Dev Module for the HW678.',
  '#endif',
  'namespace panel { void startWorkbench(); void serveWorkbench(); }',
  'void setup() { panel::startWorkbench(); }',
  'void loop() { panel::serveWorkbench(); }'
)
[IO.File]::WriteAllText([IO.Path]::GetFullPath($Destination), (($intro+$sections) -join "`n`n")+"`n", [Text.UTF8Encoding]::new($false))
