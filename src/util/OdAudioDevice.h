#pragma once
// What tools/patch_raylib_audio_device.py adds to raylib's raudio.c: which
// backend and output the sound device opens on, the outputs there are, and
// miniaudio's own account of what went wrong. C linkage, like the rest of
// raylib. Platforms without raudio (DOS, Wii, 3DS, RISC OS, the dedicated
// server) link no-op versions: src/platform/dos/NoAudio.cpp and
// src/server/ServerRaylibStubs.cpp.
extern "C" {
void        OdAudioSetBackend(const char* name);   // "" = miniaudio's own order
void        OdAudioSetDevice(const char* name);    // "" = the system default
const char* OdAudioBackendName(void);              // "" when no device is open
const char* OdAudioDeviceName(void);               // "" when no device is open
int         OdAudioListDevices(char* names, int nameSize, int maxCount);
int         OdAudioListBackends(char* names, int nameSize, int maxCount);
const char* OdAudioLog(void);                      // recent warnings, one per line
}
