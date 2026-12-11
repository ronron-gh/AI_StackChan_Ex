#pragma once

#include <Arduino.h>
#include <atomic>

String requestGPTLiveXangi(const char* text, const std::atomic<uint32_t>& generation,
                          uint32_t expectedGeneration);
