#include <Arduino.h>

#if !CONFIG_IDF_TARGET_ESP32S3
#error Select ESP32S3 Dev Module for the HW678.
#endif

// A thin Arduino entry point keeps the implementation in ordinary C++.
void startWorkbench();
void serveWorkbench();
void setup() { startWorkbench(); }
void loop() { serveWorkbench(); }
