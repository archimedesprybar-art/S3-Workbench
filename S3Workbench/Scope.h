#pragma once
#include <Arduino.h>
#include <WebServer.h>

// Called from the serialized workbench task after checking the saved pin layout.
struct ScopeReading { float hz; bool valid; };
int captureScope(uint8_t signal, uint8_t reference, uint32_t conversionRate, const char*& why, ScopeReading* reading = nullptr);
uint32_t scopeRevision();
const String& scopeSummary();
void serveScopeCsv(WebServer& server);
