#pragma once

#include <Arduino.h>

// Called by the HTTP task. Discovery itself runs on a worker task.
int startWirelessScan(const String& kind, const char*& error);
void pollWirelessScan();
uint32_t wirelessRevision();
String wirelessSnapshot();
