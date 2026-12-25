#pragma once

// Route and rejection messages for a reader who only has the system log (hilog,
// tag FFmpegBridge, domain 0x4D46) of the device. Never call it per frame.
void FfuOhosLog(const char* format, ...) __attribute__((format(printf, 1, 2)));
