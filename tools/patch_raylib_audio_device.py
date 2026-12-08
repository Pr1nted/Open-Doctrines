#!/usr/bin/env python3
"""
Let the game choose where raylib's sound goes, and hear why it could not.

    python3 tools/patch_raylib_audio_device.py <path to raudio.c>

WHY THIS EXISTS

A player on Arch + KDE + PipeWire (1.3.4b) had the game announce a track and
play nothing, and no stream from the game ever appeared in the system mixer. A
clean Arch + PipeWire install gets miniaudio's PulseAudio backend and a stream
in that mixer, so on that machine miniaudio did not reach the sound server --
and the game could not say why, or offer anything else, because raylib's
InitAudioDevice:

  * builds a log callback and never registers it
    (`ma_log_callback_init(OnLog, NULL);` -- the result is discarded), so
    every reason miniaudio gives for a failed backend goes nowhere;
  * always takes miniaudio's default backend order and the default device,
    with no way to ask for another.

This adds, beside InitAudioDevice:

  void        OdAudioSetBackend(const char *name)   "" = miniaudio's own order
  void        OdAudioSetDevice(const char *name)    "" = the system default
  const char *OdAudioBackendName(void)              what the device opened on
  const char *OdAudioDeviceName(void)               which output it opened
  int         OdAudioListDevices(char *names, int nameSize, int maxCount)
  int         OdAudioListBackends(char *names, int nameSize, int maxCount)
  const char *OdAudioLog(void)                      miniaudio's recent warnings

and makes InitAudioDevice honour the first two, falling back to the default
order / default device (and saying so) when the choice will not open, so a
stale config.json can never cost anyone their sound.

Idempotent, and FATAL when the anchors are missing: the game declares and
calls these, so an unpatched raudio.c is a link error. Platforms where
CMakeLists.txt replaces raudio.c with a stub (DOS, Wii, 3DS, RISC OS) are left
alone -- their stand-ins (src/platform/dos/NoAudio.cpp) answer for them.
"""

import sys

MARKER = "OdAudioSetBackend"

API_ANCHOR = "// Initialize audio device\nvoid InitAudioDevice(void)\n{"
API = r'''// ── Added by OpenDoctrines (tools/patch_raylib_audio_device.py) ──────────────
// Which backend and output the device opens on, and miniaudio's own account
// of anything that went wrong on the way. See that script for why.
static char odAudioBackend[32] = { 0 };     // "" = miniaudio's own order
static char odAudioDevice[256] = { 0 };     // "" = the system default
static char odAudioLogBuf[4096] = { 0 };    // warnings and errors, oldest first
static char odAudioDeviceBuf[256] = { 0 };
static ma_log odAudioLogObj;
static int odAudioLogReady = 0;
static ma_device_id odAudioDeviceId;

// One problem, to the log AND to what the Audio settings page shows.
static void OdAudioNote(const char *pMessage)
{
    char line[512];
    snprintf(line, sizeof(line), "%s", pMessage);
    size_t n = strlen(line);
    while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
    if (n == 0) return;
    TRACELOG(LOG_WARNING, "AUDIO: %s", line);
    // Keep the newest: drop whole lines off the front until this one fits.
    size_t have = strlen(odAudioLogBuf);
    while (have > 0 && have + n + 2 > sizeof(odAudioLogBuf)) {
        char *nl = strchr(odAudioLogBuf, '\n');
        if (nl == NULL) { odAudioLogBuf[0] = '\0'; have = 0; break; }
        memmove(odAudioLogBuf, nl + 1, strlen(nl + 1) + 1);
        have = strlen(odAudioLogBuf);
    }
    if (n + 2 <= sizeof(odAudioLogBuf)) { strcat(odAudioLogBuf, line); strcat(odAudioLogBuf, "\n"); }
}

static void OdAudioLogCallback(void *pUserData, ma_uint32 level, const char *pMessage)
{
    (void)pUserData;
    if (pMessage == NULL || level > MA_LOG_LEVEL_WARNING) return;
    char line[512];
    snprintf(line, sizeof(line), "miniaudio: %s", pMessage);
    OdAudioNote(line);
}

void OdAudioSetBackend(const char *name)
{
    snprintf(odAudioBackend, sizeof(odAudioBackend), "%s", name ? name : "");
}

void OdAudioSetDevice(const char *name)
{
    snprintf(odAudioDevice, sizeof(odAudioDevice), "%s", name ? name : "");
}

const char *OdAudioLog(void) { return odAudioLogBuf; }

const char *OdAudioBackendName(void)
{
    return AUDIO.System.isReady ? ma_get_backend_name(AUDIO.System.context.backend) : "";
}

const char *OdAudioDeviceName(void)
{
    odAudioDeviceBuf[0] = '\0';
    if (AUDIO.System.isReady) {
        ma_device_info info;
        if (ma_device_get_info(&AUDIO.System.device, ma_device_type_playback, &info) == MA_SUCCESS)
            snprintf(odAudioDeviceBuf, sizeof(odAudioDeviceBuf), "%s", info.name);
    }
    return odAudioDeviceBuf;
}

int OdAudioListDevices(char *names, int nameSize, int maxCount)
{
    if (!AUDIO.System.isReady || names == NULL || nameSize <= 0) return 0;
    ma_device_info *pPlayback = NULL;
    ma_uint32 playbackCount = 0;
    if (ma_context_get_devices(&AUDIO.System.context, &pPlayback, &playbackCount, NULL, NULL) != MA_SUCCESS) return 0;
    int count = 0;
    for (ma_uint32 i = 0; i < playbackCount && count < maxCount; i++, count++)
        snprintf(names + (size_t)count*nameSize, (size_t)nameSize, "%s", pPlayback[i].name);
    return count;
}

int OdAudioListBackends(char *names, int nameSize, int maxCount)
{
    if (names == NULL || nameSize <= 0) return 0;
    ma_backend backends[ma_backend_null + 1];
    size_t backendCount = 0;
    if (ma_get_enabled_backends(backends, ma_backend_null + 1, &backendCount) != MA_SUCCESS) return 0;
    int count = 0;
    for (size_t i = 0; i < backendCount && count < maxCount; i++) {
        if (backends[i] == ma_backend_null || backends[i] == ma_backend_custom) continue;
        snprintf(names + (size_t)count*nameSize, (size_t)nameSize, "%s", ma_get_backend_name(backends[i]));
        count++;
    }
    return count;
}

static int OdAudioBackendFromName(const char *name, ma_backend *out)
{
    if (name == NULL || name[0] == '\0') return 0;
    for (int b = 0; b <= (int)ma_backend_null; b++) {
        if (strcmp(ma_get_backend_name((ma_backend)b), name) == 0) { *out = (ma_backend)b; return 1; }
    }
    return 0;
}
// ── end of the OpenDoctrines addition ────────────────────────────────────────

'''

CTX_OLD = """    ma_context_config ctxConfig = ma_context_config_init();
    ma_log_callback_init(OnLog, NULL);

    ma_result result = ma_context_init(NULL, 0, &ctxConfig, &AUDIO.System.context);"""
CTX_NEW = """    ma_context_config ctxConfig = ma_context_config_init();
    ma_log_callback_init(OnLog, NULL);
    // OpenDoctrines: a log miniaudio actually writes to, and the chosen backend.
    if (!odAudioLogReady && ma_log_init(NULL, &odAudioLogObj) == MA_SUCCESS) {
        ma_log_register_callback(&odAudioLogObj, ma_log_callback_init(OdAudioLogCallback, NULL));
        odAudioLogReady = 1;
    }
    if (odAudioLogReady) ctxConfig.pLog = &odAudioLogObj;
    odAudioLogBuf[0] = '\\0';

    ma_backend odChosen;
    const int odForced = OdAudioBackendFromName(odAudioBackend, &odChosen);
    ma_result result = ma_context_init(odForced ? &odChosen : NULL, odForced ? 1 : 0, &ctxConfig, &AUDIO.System.context);
    if (result != MA_SUCCESS && odForced) {
        char odMsg[128];
        snprintf(odMsg, sizeof(odMsg), "The %s backend would not start; trying the others.", odAudioBackend);
        OdAudioNote(odMsg);
        result = ma_context_init(NULL, 0, &ctxConfig, &AUDIO.System.context);
    }"""

DEV_OLD = """    config.playback.pDeviceID = NULL;  // NULL for the default playback AUDIO.System.device"""
DEV_NEW = """    config.playback.pDeviceID = NULL;  // NULL for the default playback AUDIO.System.device
    // OpenDoctrines: the output the player picked, by name, if it is still there.
    if (odAudioDevice[0] != '\\0') {
        ma_device_info *pPlayback = NULL;
        ma_uint32 playbackCount = 0;
        if (ma_context_get_devices(&AUDIO.System.context, &pPlayback, &playbackCount, NULL, NULL) == MA_SUCCESS) {
            for (ma_uint32 i = 0; i < playbackCount; i++) {
                if (strcmp(pPlayback[i].name, odAudioDevice) == 0) {
                    odAudioDeviceId = pPlayback[i].id;
                    config.playback.pDeviceID = &odAudioDeviceId;
                    break;
                }
            }
        }
        if (config.playback.pDeviceID == NULL) {
            char odMsg[320];
            snprintf(odMsg, sizeof(odMsg), "Output \\"%s\\" is not there; using the default.", odAudioDevice);
            OdAudioNote(odMsg);
        }
    }"""

INIT_OLD = """    result = ma_device_init(&AUDIO.System.context, &config, &AUDIO.System.device);
    if (result != MA_SUCCESS)
    {
        TRACELOG(LOG_WARNING, "AUDIO: Failed to initialize playback device");"""
INIT_NEW = """    result = ma_device_init(&AUDIO.System.context, &config, &AUDIO.System.device);
    if (result != MA_SUCCESS && config.playback.pDeviceID != NULL)
    {
        // OpenDoctrines: the chosen output would not open; the default might.
        char odMsg[320];
        snprintf(odMsg, sizeof(odMsg), "Output \\"%s\\" would not open; using the default.", odAudioDevice);
        OdAudioNote(odMsg);
        config.playback.pDeviceID = NULL;
        result = ma_device_init(&AUDIO.System.context, &config, &AUDIO.System.device);
    }
    if (result != MA_SUCCESS)
    {
        OdAudioNote("No playback device would open.");
        TRACELOG(LOG_WARNING, "AUDIO: Failed to initialize playback device");"""


CTXFAIL_OLD = """    if (result != MA_SUCCESS)
    {
        TRACELOG(LOG_WARNING, "AUDIO: Failed to initialize context");"""
CTXFAIL_NEW = """    if (result != MA_SUCCESS)
    {
        OdAudioNote("No audio backend would start (no sound server, no sound card).");
        TRACELOG(LOG_WARNING, "AUDIO: Failed to initialize context");"""

# Applied on its own (own marker), so a raudio.c patched before it was added
# still gets it rather than being skipped as "already patched".
NULL_MARKER = "silent Null backend"
NULL_OLD = CTX_NEW
NULL_NEW = CTX_NEW + """
    // miniaudio's last resort is its Null backend: a device that opens, reports
    // success and plays into nothing. A 32-bit build on a 64-bit Linux without
    // the 32-bit libpulse/libasound lands here, and raylib calls it a success.
    if (result == MA_SUCCESS && AUDIO.System.context.backend == ma_backend_null)
        OdAudioNote("No sound system could be loaded (PulseAudio, ALSA, ...), so miniaudio fell back to its silent Null backend.");"""


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    path = sys.argv[1]
    src = open(path, encoding="utf-8").read()
    if MARKER in src:
        if NULL_MARKER in src:
            print("audio device choice: already patched")
            return 0
        if src.count(NULL_OLD) != 1:
            sys.stderr.write("patch_raylib_audio_device: raudio.c has an older form of this patch that "
                             "cannot be brought up to date; restore raudio.c and reconfigure\n")
            return 1
        open(path, "w", encoding="utf-8").write(src.replace(NULL_OLD, NULL_NEW))
        print("audio device choice: added the Null-backend note to an earlier patch")
        return 0
    if "void InitAudioDevice(void)" not in src:
        print("audio device choice: raudio.c is a stub on this platform, nothing to patch")
        return 0
    for name, old in (("API", API_ANCHOR), ("context", CTX_OLD), ("device", DEV_OLD), ("init", INIT_OLD), ("context failure", CTXFAIL_OLD)):
        if src.count(old) != 1:
            sys.stderr.write(f"patch_raylib_audio_device: the {name} anchor is not in raudio.c exactly once "
                             "(raylib changed?); update tools/patch_raylib_audio_device.py\n")
            return 1
    src = src.replace(API_ANCHOR, API + API_ANCHOR)
    src = src.replace(CTX_OLD, NULL_NEW).replace(DEV_OLD, DEV_NEW).replace(INIT_OLD, INIT_NEW).replace(CTXFAIL_OLD, CTXFAIL_NEW)
    open(path, "w", encoding="utf-8").write(src)
    print("audio device choice: patched raudio.c (backend, output, miniaudio log)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
