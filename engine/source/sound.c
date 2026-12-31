#include "sound.h"
#include "config.h"
#include "entity.h"
#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

typedef struct {
    int16_t* data;
    uint32_t samples;
    uint32_t rate;
} P3Sound;

static const char* s_names[SND_COUNT] = {
    "portalgun_shoot_blue1",
    "portalgun_shoot_red1",
    "portal_open1",
    "portal_fizzle2",
    "portal_invalid_surface3",
    "portal_enter1",
    "portal_exit1",
    "button3",
    "pl_fallpain3",
    "physcannon_pickup",
    "physcannon_drop",
    "concrete1",
    "concrete2",
    "concrete3",
    "concrete4",
    "energy_bounce1",
    "energy_disintegrate4",
    "toilet_flush",
    "elevator_start1",
    "elevator_move_loop1",
    "elevator_stop1",
    "portal_elevator_chime",
    // Authentic HL2/Portal Sentry Turret SFX
    "deploy",
    "retract",
    "ping",
    "shoot1",
    "shoot2",
    "shoot3",
    "die",
    // Authentic Valve Turret Voice Lines
    "turret_active_1",
    "turret_active_2",
    "turret_active_4",
    "turret_search_1",
    "turret_search_2",
    "turret_search_4",
    "turret_retire_1",
    "turret_retire_2",
    "turret_pickup_1",
    "turret_pickup_3",
    "turret_pickup_6",
    "turret_tipped_1",
    "turret_tipped_2",
    "turret_disabled_2",
    "turret_disabled_4",
    "turret_disabled_6",
    "turret_fizzler_1",
};

static P3Sound s_snd[SND_COUNT];
static ndspWaveBuf s_wbuf[6];
static int s_nextCh = 0;
static bool s_ready = false;
static bool s_paused = false;

// Dedicated looping elevator motor channel on NDSP channel 8
#define ELEV_CH 8
static ndspWaveBuf s_elevWbuf;
static bool s_elevPlaying = false;
static float s_elevVol = 0.0f;

// Streaming GLaDOS Voice state on NDSP channel 6 (22050Hz mono 16-bit PCM — authentic in-game Ellen McLain audio!)
#define VO_CH 6
#define VO_CHUNK_SAMPLES 8192
static FILE* s_voFile = NULL;
static uint32_t s_voTotalSamples = 0;
static uint32_t s_voSamplesRead = 0;
static uint32_t s_voSamplesDone = 0;
static uint32_t s_voRate = 22050;
static int16_t* s_voBuf[2] = { NULL, NULL };
static ndspWaveBuf s_voWbuf[2];
static bool s_voActive = false;
static bool s_voIs16Bit = true;
static char s_voCurScene[48] = {0};

// Dedicated streaming Personality Core channel on NDSP channel 9 (concurrent with GLaDOS VO_CH!)
#define CORE_VO_CH 9
#define CORE_VO_CHUNK_SAMPLES 4096
static FILE* s_coreVoFile = NULL;
static uint32_t s_coreVoTotalSamples = 0;
static uint32_t s_coreVoSamplesRead = 0;
static uint32_t s_coreVoRate = 22050;
static int16_t* s_coreVoBuf[2] = { NULL, NULL };
static ndspWaveBuf s_coreVoWbuf[2];
static bool s_coreVoActive = false;
static bool s_coreVoIs16Bit = true;

#define MAX_SUBS 1024
typedef struct {
    char key[40];
    uint32_t startMs;
    uint32_t endMs;
    char text[180];
} SubEntry;
static SubEntry s_subs[MAX_SUBS];
static int s_subCount = 0;
static bool s_subsLoaded = false;

static int sub_stricmp(const char* a, const char* b) {
    while (*a && *b) {
        char ca = (*a >= 'A' && *a <= 'Z') ? (char)(*a + 32) : *a;
        char cb = (*b >= 'A' && *b <= 'Z') ? (char)(*b + 32) : *b;
        if (ca != cb) return (int)(unsigned char)ca - (int)(unsigned char)cb;
        a++; b++;
    }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

static void load_subtitles_table(void) {
    if (s_subsLoaded && s_subCount > 0) return;
    s_subsLoaded = true;
    s_subCount = 0;
    char path[256];
    snprintf(path, sizeof(path), "%s/subtitles.txt", P3_BASE_DIR);
    FILE* f = fopen(path, "r");
    if (!f) return;
    char line[512];
    while (s_subCount < MAX_SUBS && fgets(line, sizeof(line), f)) {
        char* p = line;
        if ((unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) p += 3;
        char* sep1 = strchr(p, '|');
        if (!sep1) continue;
        *sep1 = 0;
        char* rest = sep1 + 1;
        uint32_t startMs = 0, endMs = 600000;
        char* val = rest;
        // Support timed format: key|startMs|endMs|text (and legacy key|text)
        char* sep2 = strchr(rest, '|');
        if (sep2) {
            char* sep3 = strchr(sep2 + 1, '|');
            if (sep3) {
                *sep2 = 0;
                *sep3 = 0;
                startMs = (uint32_t)strtoul(rest, NULL, 10);
                endMs   = (uint32_t)strtoul(sep2 + 1, NULL, 10);
                val = sep3 + 1;
            }
        }
        size_t l = strlen(val);
        while (l > 0 && (val[l - 1] == '\n' || val[l - 1] == '\r')) val[--l] = 0;
        if (!p[0] || !val[0]) continue;
        SubEntry* e = &s_subs[s_subCount++];
        strncpy(e->key, p, sizeof(e->key) - 1);
        e->key[sizeof(e->key) - 1] = 0;
        e->startMs = startMs;
        e->endMs = endMs;
        size_t di = 0;
        for (size_t si = 0; val[si] && di + 1 < sizeof(e->text); si++) {
            if (val[si] == '[') {
                const char* end = strchr(val + si, ']');
                if (end) { si = (size_t)(end - val); continue; }
            }
            e->text[di++] = val[si];
        }
        e->text[di] = 0;
    }
    fclose(f);
}

static void lookup_subtitle(const char* sceneBase) {
    s_voCurScene[0] = 0;
    if (!sceneBase || !sceneBase[0]) return;
    if (s_subCount == 0) load_subtitles_table();
    strncpy(s_voCurScene, sceneBase, sizeof(s_voCurScene) - 1);
    s_voCurScene[sizeof(s_voCurScene) - 1] = 0;
}

const char* sound_current_subtitle(void) {
    if (!s_voActive || !s_voCurScene[0] || s_subCount == 0) return "";
    uint32_t pos = ndspChnGetSamplePos(VO_CH);
    if (pos > VO_CHUNK_SAMPLES) pos = VO_CHUNK_SAMPLES;
    uint32_t played = s_voSamplesDone + pos;
    if (played > s_voTotalSamples) played = s_voTotalSamples;
    uint32_t elapsedMs = (s_voRate > 0) ? (uint32_t)(((uint64_t)played * 1000ULL) / (uint64_t)s_voRate) : 0;

    const char* fallback = "";
    for (int i = 0; i < s_subCount; i++) {
        if (sub_stricmp(s_subs[i].key, s_voCurScene) != 0) continue;
        if (elapsedMs >= s_subs[i].startMs && elapsedMs <= s_subs[i].endMs + 450) {
            return s_subs[i].text;
        }
        if (elapsedMs >= s_subs[i].startMs) {
            fallback = s_subs[i].text;
        }
    }
    return fallback;
}

// Streaming BGM state on NDSP channel 7
#define BGM_CH 7
#define BGM_CHUNK_SAMPLES 8192
static FILE* s_bgmFile = NULL;
static uint32_t s_bgmRate = 16000;
static uint32_t s_bgmTotalSamples = 0;
static uint32_t s_bgmSamplesRead = 0;
static uint32_t s_bgmSamplesDone = 0;
static bool s_bgmLoop = true;
static bool s_bgmActive = false;
static bool s_bgmDucking = false;
static int16_t* s_bgmBuf[2] = { NULL, NULL };
static ndspWaveBuf s_bgmWbuf[2];
static char s_bgmCurTrack[64] = {0};

static inline void boost_pcm16_20pct(int16_t* buf, size_t n) {
    for (size_t i = 0; i < n; i++) {
        int32_t v = ((int32_t)buf[i] * 6) / 5; // +20% exact integer gain
        if (v > 32767) v = 32767;
        else if (v < -32768) v = -32768;
        buf[i] = (int16_t)v;
    }
}

static inline void boost_pcm8_20pct(int8_t* buf, size_t n) {
    for (size_t i = 0; i < n; i++) {
        int32_t v = ((int32_t)buf[i] * 6) / 5;
        if (v > 127) v = 127;
        else if (v < -128) v = -128;
        buf[i] = (int8_t)v;
    }
}

static bool bgm_fill_and_queue(int idx) {
    if (!s_bgmFile || !s_bgmBuf[idx]) return false;
    uint32_t remain = s_bgmTotalSamples - s_bgmSamplesRead;
    if (remain == 0) {
        if (!s_bgmLoop) return false;
        fseek(s_bgmFile, 12, SEEK_SET);
        s_bgmSamplesRead = 0;
        remain = s_bgmTotalSamples;
    }
    uint32_t toRead = remain < BGM_CHUNK_SAMPLES ? remain : BGM_CHUNK_SAMPLES;
    size_t got = fread(s_bgmBuf[idx], sizeof(int16_t), toRead, s_bgmFile);
    if (got == 0) {
        if (!s_bgmLoop) return false;
        fseek(s_bgmFile, 12, SEEK_SET);
        s_bgmSamplesRead = 0;
        got = fread(s_bgmBuf[idx], sizeof(int16_t), BGM_CHUNK_SAMPLES, s_bgmFile);
    }
    if (got == 0) return false;
    boost_pcm16_20pct(s_bgmBuf[idx], got);
    s_bgmSamplesRead += (uint32_t)got;
    DSP_FlushDataCache(s_bgmBuf[idx], got * sizeof(int16_t));
    memset(&s_bgmWbuf[idx], 0, sizeof(ndspWaveBuf));
    s_bgmWbuf[idx].data_vaddr = s_bgmBuf[idx];
    s_bgmWbuf[idx].nsamples = (uint32_t)got;
    s_bgmWbuf[idx].looping = false;
    ndspChnWaveBufAdd(BGM_CH, &s_bgmWbuf[idx]);
    return true;
}

void sound_stop_music(void) {
    if (s_ready) ndspChnWaveBufClear(BGM_CH);
    if (s_bgmFile) { fclose(s_bgmFile); s_bgmFile = NULL; }
    s_bgmCurTrack[0] = 0;
    s_bgmActive = false;
    s_bgmDucking = false;
    s_bgmSamplesDone = 0;
    s_bgmSamplesRead = 0;
    memset(s_bgmWbuf, 0, sizeof(s_bgmWbuf));
}

static bool sound_play_music_internal(const char* trackName, bool loop, bool forceRestart) {
    if (!s_ready || !trackName || !trackName[0]) return false;
    if (!forceRestart && s_bgmActive && s_bgmLoop == loop && strcmp(s_bgmCurTrack, trackName) == 0 && s_bgmFile)
        return true;

    sound_stop_music();

    char path[256];
    snprintf(path, sizeof(path), "%s/music/%s.p3b", P3_BASE_DIR, trackName);
    FILE* f = fopen(path, "rb");
    const char* actualName = trackName;
    if (!f && strcmp(trackName, "portal_youre_not_a_good_person") == 0) {
        // Fallback if user has not re-run converter after boss track was added
        actualName = "portal_you_cant_escape_you_know";
        snprintf(path, sizeof(path), "%s/music/%s.p3b", P3_BASE_DIR, actualName);
        f = fopen(path, "rb");
    }
    if (!f) return false;

    char magic[4];
    uint32_t rate = 16000, n = 0;
    if (fread(magic, 1, 4, f) != 4 || memcmp(magic, "P3B1", 4) != 0 ||
        fread(&rate, 4, 1, f) != 1 || fread(&n, 4, 1, f) != 1 || n < 100) {
        fclose(f);
        return false;
    }

    s_bgmFile = f;
    s_bgmRate = rate > 1000 ? rate : 16000;
    s_bgmTotalSamples = n;
    s_bgmSamplesRead = 0;
    s_bgmSamplesDone = 0;
    s_bgmLoop = loop;
    s_bgmActive = true;
    strncpy(s_bgmCurTrack, actualName, sizeof(s_bgmCurTrack) - 1);
    s_bgmCurTrack[sizeof(s_bgmCurTrack) - 1] = 0;

    ndspChnReset(BGM_CH);
    ndspChnSetInterp(BGM_CH, NDSP_INTERP_LINEAR);
    ndspChnSetRate(BGM_CH, (float)s_bgmRate);
    ndspChnSetFormat(BGM_CH, NDSP_FORMAT_MONO_PCM16);
    float mix[12] = { 0.45f, 0.45f, 0 };
    ndspChnSetMix(BGM_CH, mix);
    ndspChnSetPaused(BGM_CH, s_paused);

    bgm_fill_and_queue(0);
    bgm_fill_and_queue(1);
    return true;
}

void sound_play_music(const char* trackName) {
    sound_play_music_internal(trackName, true, false);
}

bool sound_play_music_oneshot(const char* trackName) {
    return sound_play_music_internal(trackName, false, true);
}

// Single-shot full-buffer Valve intro audio playback (zero SD streaming contention during video decode!)
static int16_t* s_introPcm = NULL;
static ndspWaveBuf s_introWbuf;

void sound_stop_intro_full(void) {
    if (s_ready) ndspChnWaveBufClear(BGM_CH);
    if (s_introPcm) { linearFree(s_introPcm); s_introPcm = NULL; }
    memset(&s_introWbuf, 0, sizeof(s_introWbuf));
}

float sound_play_intro_full(void) {
    if (!s_ready) return 0.0f;
    sound_stop_music();
    sound_stop_intro_full();

    char path[256];
    snprintf(path, sizeof(path), "%s/music/valve_intro.p3b", P3_BASE_DIR);
    FILE* f = fopen(path, "rb");
    if (!f) return 0.0f;

    char magic[4];
    uint32_t rate = 22050, n = 0;
    if (fread(magic, 1, 4, f) != 4 || memcmp(magic, "P3B1", 4) != 0 ||
        fread(&rate, 4, 1, f) != 1 || fread(&n, 4, 1, f) != 1 || n < 100 || n > 22050 * 20) {
        fclose(f);
        return 0.0f;
    }

    s_introPcm = (int16_t*)linearAlloc((size_t)n * sizeof(int16_t));
    if (!s_introPcm) { fclose(f); return 0.0f; }
    size_t got = fread(s_introPcm, sizeof(int16_t), n, f);
    fclose(f);
    if (got < 100) { sound_stop_intro_full(); return 0.0f; }

    // Boost Valve intro dong audio (+44%) so it's loud and clear on 3DS speakers!
    boost_pcm16_20pct(s_introPcm, got);
    boost_pcm16_20pct(s_introPcm, got);
    DSP_FlushDataCache(s_introPcm, got * sizeof(int16_t));

    ndspChnReset(BGM_CH);
    ndspChnSetInterp(BGM_CH, NDSP_INTERP_LINEAR);
    ndspChnSetRate(BGM_CH, (float)(rate > 1000 ? rate : 22050));
    ndspChnSetFormat(BGM_CH, NDSP_FORMAT_MONO_PCM16);
    float mix[12] = { 1.0f, 1.0f, 0 };
    ndspChnSetMix(BGM_CH, mix);
    ndspChnSetPaused(BGM_CH, false);

    memset(&s_introWbuf, 0, sizeof(ndspWaveBuf));
    s_introWbuf.data_vaddr = s_introPcm;
    s_introWbuf.nsamples = (uint32_t)got;
    s_introWbuf.looping = false;
    ndspChnWaveBufAdd(BGM_CH, &s_introWbuf);

    return (float)got / (float)(rate > 1000 ? rate : 22050);
}

bool sound_music_active(void) {
    return s_bgmActive;
}

float sound_music_elapsed_sec(void) {
    if (!s_bgmActive || s_bgmRate == 0) return 0.0f;
    uint32_t pos = ndspChnGetSamplePos(BGM_CH);
    if (pos > BGM_CHUNK_SAMPLES) pos = BGM_CHUNK_SAMPLES;
    uint32_t played = s_bgmSamplesDone + pos;
    if (played > s_bgmTotalSamples) played = s_bgmTotalSamples;
    return (float)played / (float)s_bgmRate;
}

float sound_music_duration_sec(void) {
    if (s_bgmRate == 0 || s_bgmTotalSamples == 0) return 0.0f;
    return (float)s_bgmTotalSamples / (float)s_bgmRate;
}

void sound_set_music_mix(float leftVol, float rightVol) {
    if (!s_ready || !s_bgmFile) return;
    float mix[12] = { leftVol, rightVol, 0 };
    ndspChnSetMix(BGM_CH, mix);
}

void sound_set_paused(bool paused) {
    if (!s_ready || s_paused == paused) return;
    s_paused = paused;
    ndspChnSetPaused(BGM_CH, paused);
    ndspChnSetPaused(VO_CH, paused);
    ndspChnSetPaused(ELEV_CH, paused);
    ndspChnSetPaused(CORE_VO_CH, paused);
    if (paused) {
        // Silence any in-flight gameplay SFX (footsteps, energy balls, etc.) while keeping UI clicks working
        for (int ch = 0; ch < 6; ch++) ndspChnWaveBufClear(ch);
    }
}

void sound_set_elevator_moving(bool moving, float volume) {
    if (!s_ready) return;
    if (volume < 0.0f) volume = 0.0f;
    if (volume > 1.0f) volume = 1.0f;
    if (moving && s_snd[SND_ELEV_MOVE].data) {
        if (!s_elevPlaying) {
            s_elevPlaying = true;
            s_elevVol = volume;
            if (!s_paused && volume > 0.05f) {
                sound_play(SND_ELEV_START, volume * 0.90f);
            }
            ndspChnWaveBufClear(ELEV_CH);
            ndspChnSetInterp(ELEV_CH, NDSP_INTERP_LINEAR);
            ndspChnSetRate(ELEV_CH, (float)s_snd[SND_ELEV_MOVE].rate);
            ndspChnSetFormat(ELEV_CH, NDSP_FORMAT_MONO_PCM16);
            float mix[12] = { volume, volume, 0 };
            ndspChnSetMix(ELEV_CH, mix);
            ndspChnSetPaused(ELEV_CH, s_paused);
            memset(&s_elevWbuf, 0, sizeof(ndspWaveBuf));
            s_elevWbuf.data_vaddr = s_snd[SND_ELEV_MOVE].data;
            s_elevWbuf.nsamples = s_snd[SND_ELEV_MOVE].samples;
            s_elevWbuf.looping = true;
            ndspChnWaveBufAdd(ELEV_CH, &s_elevWbuf);
        } else if (fabsf(volume - s_elevVol) > 0.02f) {
            s_elevVol = volume;
            float mix[12] = { volume, volume, 0 };
            ndspChnSetMix(ELEV_CH, mix);
        }
    } else if (s_elevPlaying) {
        s_elevPlaying = false;
        ndspChnWaveBufClear(ELEV_CH);
        if (!s_paused && s_elevVol > 0.05f) {
            sound_play(SND_ELEV_STOP, s_elevVol * 0.90f);
        }
        s_elevVol = 0.0f;
    }
}

void sound_update_music(void) {
    if (!s_ready || !s_bgmFile || !s_bgmActive || s_paused) return;
    // Gently duck looping chamber music while GLaDOS is speaking so every voiceline is crystal clear
    if (s_bgmLoop && strcmp(s_bgmCurTrack, "looping_radio_mix") != 0) {
        if (s_voActive && !s_bgmDucking) {
            s_bgmDucking = true;
            float mix[12] = { 0.25f, 0.25f, 0 };
            ndspChnSetMix(BGM_CH, mix);
        } else if (!s_voActive && s_bgmDucking) {
            s_bgmDucking = false;
            float mix[12] = { 0.45f, 0.45f, 0 };
            ndspChnSetMix(BGM_CH, mix);
        }
    }
    bool anyPlaying = false;
    for (int i = 0; i < 2; i++) {
        if (s_bgmWbuf[i].status == NDSP_WBUF_DONE) {
            if (s_bgmWbuf[i].nsamples > 0) {
                s_bgmSamplesDone += s_bgmWbuf[i].nsamples;
                s_bgmWbuf[i].nsamples = 0;
            }
            if (bgm_fill_and_queue(i)) anyPlaying = true;
        } else if (s_bgmWbuf[i].status == NDSP_WBUF_QUEUED || s_bgmWbuf[i].status == NDSP_WBUF_PLAYING) {
            anyPlaying = true;
        }
    }
    if (!s_bgmLoop && !anyPlaying && s_bgmSamplesRead >= s_bgmTotalSamples) {
        sound_stop_music();
    }
}

const char* sound_music_for_map(const char* mapName) {
    if (!mapName) return "portal_subject_name_here";
    if (strncmp(mapName, "testchmb_a_00", 13) == 0) return "looping_radio_mix";
    if (strncmp(mapName, "testchmb_a_01", 13) == 0 || strncmp(mapName, "testchmb_a_02", 13) == 0) return "portal_subject_name_here";
    if (strncmp(mapName, "testchmb_a_03", 13) == 0 || strncmp(mapName, "testchmb_a_04", 13) == 0 || strncmp(mapName, "testchmb_a_05", 13) == 0) return "portal_taste_of_blood";
    if (strncmp(mapName, "testchmb_a_06", 13) == 0 || strncmp(mapName, "testchmb_a_07", 13) == 0 || strncmp(mapName, "testchmb_a_08", 13) == 0) return "portal_self_esteem_fund";
    if (strncmp(mapName, "testchmb_a_09", 13) == 0 || strncmp(mapName, "testchmb_a_10", 13) == 0) return "portal_procedural_jiggle_bone";
    if (strncmp(mapName, "testchmb_a_11", 13) == 0 || strncmp(mapName, "testchmb_a_13", 13) == 0) return "portal_no_cake_for_you";
    if (strncmp(mapName, "testchmb_a_14", 13) == 0 || strncmp(mapName, "testchmb_a_15", 13) == 0) return "portal_4000_degrees_kelvin";
    if (strncmp(mapName, "escape_00", 9) == 0) return "";
    if (strncmp(mapName, "escape_01", 9) == 0) return "";
    if (strncmp(mapName, "escape_02", 9) == 0) return "";
    return "portal_subject_name_here";
}

static bool vo_fill_and_queue(int idx) {
    if (!s_voFile || !s_voBuf[idx]) return false;
    uint32_t remain = s_voTotalSamples - s_voSamplesRead;
    if (remain == 0) return false;
    uint32_t toRead = remain < VO_CHUNK_SAMPLES ? remain : VO_CHUNK_SAMPLES;
    size_t elemSz = s_voIs16Bit ? sizeof(int16_t) : 1;
    size_t got = fread(s_voBuf[idx], elemSz, toRead, s_voFile);
    if (got == 0) return false;
    if (s_voIs16Bit) {
        boost_pcm16_20pct(s_voBuf[idx], got);
        boost_pcm16_20pct(s_voBuf[idx], got); // Extra +20% GLaDOS voice volume boost
    } else {
        boost_pcm8_20pct((int8_t*)s_voBuf[idx], got);
        boost_pcm8_20pct((int8_t*)s_voBuf[idx], got);
    }
    s_voSamplesRead += (uint32_t)got;
    DSP_FlushDataCache(s_voBuf[idx], got * elemSz);
    memset(&s_voWbuf[idx], 0, sizeof(ndspWaveBuf));
    s_voWbuf[idx].data_vaddr = s_voBuf[idx];
    s_voWbuf[idx].nsamples = (uint32_t)got;
    s_voWbuf[idx].looping = false;
    ndspChnWaveBufAdd(VO_CH, &s_voWbuf[idx]);
    return true;
}

void sound_stop_voice(void) {
    if (s_ready) ndspChnWaveBufClear(VO_CH);
    if (s_voFile) { fclose(s_voFile); s_voFile = NULL; }
    memset(s_voWbuf, 0, sizeof(s_voWbuf));
    s_voActive = false;
    s_voSamplesDone = 0;
    s_voSamplesRead = 0;
    s_voCurScene[0] = 0;
}

bool sound_play_voice(const char* sceneBase) {
    if (!s_ready || !sceneBase || !sceneBase[0]) return false;

    char path[256];
    snprintf(path, sizeof(path), "%s/vo/%s.p3v", P3_BASE_DIR, sceneBase);
    FILE* f = fopen(path, "rb");
    if (!f) return false;

    char magic[4];
    uint32_t rate = 22050, n = 0;
    if (fread(magic, 1, 4, f) != 4 ||
        (memcmp(magic, "P3V2", 4) != 0 && memcmp(magic, "P3V1", 4) != 0) ||
        fread(&rate, 4, 1, f) != 1 || fread(&n, 4, 1, f) != 1 || n < 100) {
        fclose(f);
        return false;
    }

    // Only stop the previous voice clip AFTER the new clip is verified valid on SD!
    sound_stop_voice();

    s_voIs16Bit = (memcmp(magic, "P3V2", 4) == 0);
    s_voFile = f;
    s_voRate = rate > 1000 ? rate : 22050;
    s_voTotalSamples = n;
    s_voSamplesRead = 0;
    s_voSamplesDone = 0;
    s_voActive = true;
    lookup_subtitle(sceneBase);

    ndspChnReset(VO_CH);
    ndspChnSetInterp(VO_CH, NDSP_INTERP_LINEAR);
    ndspChnSetRate(VO_CH, (float)s_voRate);
    ndspChnSetFormat(VO_CH, s_voIs16Bit ? NDSP_FORMAT_MONO_PCM16 : NDSP_FORMAT_MONO_PCM8);
    float mix[12] = { 1.0f, 1.0f, 0 };
    ndspChnSetMix(VO_CH, mix);
    ndspChnSetPaused(VO_CH, s_paused);

    vo_fill_and_queue(0);
    vo_fill_and_queue(1);
    return true;
}

static bool core_vo_fill_and_queue(int idx) {
    if (!s_coreVoFile || !s_coreVoBuf[idx]) return false;
    uint32_t remain = s_coreVoTotalSamples - s_coreVoSamplesRead;
    if (remain == 0) return false;
    uint32_t toRead = remain < CORE_VO_CHUNK_SAMPLES ? remain : CORE_VO_CHUNK_SAMPLES;
    size_t elemSz = s_coreVoIs16Bit ? sizeof(int16_t) : 1;
    size_t got = fread(s_coreVoBuf[idx], elemSz, toRead, s_coreVoFile);
    if (got == 0) return false;
    if (s_coreVoIs16Bit) boost_pcm16_20pct(s_coreVoBuf[idx], got);
    else                 boost_pcm8_20pct((int8_t*)s_coreVoBuf[idx], got);
    s_coreVoSamplesRead += (uint32_t)got;
    DSP_FlushDataCache(s_coreVoBuf[idx], got * elemSz);
    memset(&s_coreVoWbuf[idx], 0, sizeof(ndspWaveBuf));
    s_coreVoWbuf[idx].data_vaddr = s_coreVoBuf[idx];
    s_coreVoWbuf[idx].nsamples = (uint32_t)got;
    s_coreVoWbuf[idx].looping = false;
    ndspChnWaveBufAdd(CORE_VO_CH, &s_coreVoWbuf[idx]);
    return true;
}

void sound_stop_core_voice(void) {
    if (s_ready) ndspChnWaveBufClear(CORE_VO_CH);
    if (s_coreVoFile) { fclose(s_coreVoFile); s_coreVoFile = NULL; }
    memset(s_coreVoWbuf, 0, sizeof(s_coreVoWbuf));
    s_coreVoActive = false;
    s_coreVoSamplesRead = 0;
}

bool sound_play_core_voice(const char* voName) {
    if (!s_ready || !voName || !voName[0]) return false;
    char path[256];
    snprintf(path, sizeof(path), "%s/vo/%s.p3v", P3_BASE_DIR, voName);
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    char magic[4];
    uint32_t rate = 22050, n = 0;
    if (fread(magic, 1, 4, f) != 4 ||
        (memcmp(magic, "P3V2", 4) != 0 && memcmp(magic, "P3V1", 4) != 0) ||
        fread(&rate, 4, 1, f) != 1 || fread(&n, 4, 1, f) != 1 || n < 100) {
        fclose(f);
        return false;
    }
    sound_stop_core_voice();
    s_coreVoIs16Bit = (memcmp(magic, "P3V2", 4) == 0);
    s_coreVoFile = f;
    s_coreVoRate = rate > 1000 ? rate : 22050;
    s_coreVoTotalSamples = n;
    s_coreVoSamplesRead = 0;
    s_coreVoActive = true;
    ndspChnReset(CORE_VO_CH);
    ndspChnSetInterp(CORE_VO_CH, NDSP_INTERP_LINEAR);
    ndspChnSetRate(CORE_VO_CH, (float)s_coreVoRate);
    ndspChnSetFormat(CORE_VO_CH, s_coreVoIs16Bit ? NDSP_FORMAT_MONO_PCM16 : NDSP_FORMAT_MONO_PCM8);
    float mix[12] = { 0.95f, 0.95f, 0 };
    ndspChnSetMix(CORE_VO_CH, mix);
    ndspChnSetPaused(CORE_VO_CH, s_paused);
    core_vo_fill_and_queue(0);
    core_vo_fill_and_queue(1);
    return true;
}

static void sound_update_core_voice(void) {
    if (!s_ready || !s_coreVoActive || s_paused) return;
    bool anyPlaying = false;
    for (int i = 0; i < 2; i++) {
        if (s_coreVoWbuf[i].status == NDSP_WBUF_DONE) {
            s_coreVoWbuf[i].nsamples = 0;
            if (core_vo_fill_and_queue(i)) anyPlaying = true;
        } else if (s_coreVoWbuf[i].status == NDSP_WBUF_QUEUED || s_coreVoWbuf[i].status == NDSP_WBUF_PLAYING) {
            anyPlaying = true;
        }
    }
    if (!anyPlaying) sound_stop_core_voice();
}

bool sound_core_voice_active(void) {
    return s_coreVoActive;
}

void sound_update_voice(void) {
    sound_update_core_voice();
    if (!s_ready || !s_voActive || s_paused) return;
    bool anyPlaying = false;
    for (int i = 0; i < 2; i++) {
        if (s_voWbuf[i].status == NDSP_WBUF_DONE) {
            if (s_voWbuf[i].nsamples > 0) {
                s_voSamplesDone += s_voWbuf[i].nsamples;
                s_voWbuf[i].nsamples = 0;
            }
            if (vo_fill_and_queue(i)) anyPlaying = true;
        } else if (s_voWbuf[i].status == NDSP_WBUF_QUEUED || s_voWbuf[i].status == NDSP_WBUF_PLAYING) {
            anyPlaying = true;
        }
    }
    if (!anyPlaying) {
        sound_stop_voice();
    }
}

bool sound_voice_active(void) {
    return s_voActive;
}

float sound_voice_remaining_sec(void) {
    if (!s_voActive || s_voRate == 0) return 0.0f;
    // Account for up to ~1 buffer currently queued in NDSP hardware
    uint32_t played = (s_voSamplesRead > VO_CHUNK_SAMPLES) ? (s_voSamplesRead - VO_CHUNK_SAMPLES) : 0;
    if (played >= s_voTotalSamples) return 0.0f;
    return (float)(s_voTotalSamples - played) / (float)s_voRate;
}

void sound_init(void) {
    memset(s_snd, 0, sizeof(s_snd));
    memset(s_wbuf, 0, sizeof(s_wbuf));
    memset(s_bgmWbuf, 0, sizeof(s_bgmWbuf));
    memset(s_voWbuf, 0, sizeof(s_voWbuf));
    memset(s_coreVoWbuf, 0, sizeof(s_coreVoWbuf));
    if (R_FAILED(ndspInit())) {
        s_ready = false;
        return;
    }
    ndspSetOutputMode(NDSP_OUTPUT_STEREO);
    for (int ch = 0; ch < 10; ch++) {
        ndspChnReset(ch);
        ndspChnSetInterp(ch, NDSP_INTERP_LINEAR);
        ndspChnSetRate(ch, 22050.0f);
        ndspChnSetFormat(ch, NDSP_FORMAT_MONO_PCM16);
    }
    s_bgmBuf[0]    = (int16_t*)linearAlloc(BGM_CHUNK_SAMPLES * sizeof(int16_t));
    s_bgmBuf[1]    = (int16_t*)linearAlloc(BGM_CHUNK_SAMPLES * sizeof(int16_t));
    s_voBuf[0]     = (int16_t*)linearAlloc(VO_CHUNK_SAMPLES * sizeof(int16_t));
    s_voBuf[1]     = (int16_t*)linearAlloc(VO_CHUNK_SAMPLES * sizeof(int16_t));
    s_coreVoBuf[0] = (int16_t*)linearAlloc(CORE_VO_CHUNK_SAMPLES * sizeof(int16_t));
    s_coreVoBuf[1] = (int16_t*)linearAlloc(CORE_VO_CHUNK_SAMPLES * sizeof(int16_t));
    load_subtitles_table();

    for (int i = 0; i < SND_COUNT; i++) {
        char path[256];
        snprintf(path, sizeof(path), "%s/snd/%s.p3s", P3_BASE_DIR, s_names[i]);
        FILE* f = fopen(path, "rb");
        if (!f) continue;
        char magic[4];
        uint32_t rate = 22050, n = 0;
        if (fread(magic, 1, 4, f) == 4 && memcmp(magic, "P3S1", 4) == 0 &&
            fread(&rate, 4, 1, f) == 1 && fread(&n, 4, 1, f) == 1 && n > 0 && n < 22050 * 8) {
            int16_t* buf = (int16_t*)linearAlloc(n * sizeof(int16_t));
            if (buf) {
                size_t got = fread(buf, sizeof(int16_t), n, f);
                boost_pcm16_20pct(buf, got);
                DSP_FlushDataCache(buf, got * sizeof(int16_t));
                s_snd[i].data = buf;
                s_snd[i].samples = (uint32_t)got;
                s_snd[i].rate = rate;
            }
        }
        fclose(f);
    }
    // Synthesize a rushing-water toilet flush sound if toilet_flush.p3s isn't on disk
    if (!s_snd[SND_TOILET_FLUSH].data) {
        uint32_t rate = 16000;
        uint32_t n = rate * 2; // 2.0 seconds
        int16_t* buf = (int16_t*)linearAlloc(n * sizeof(int16_t));
        if (buf) {
            uint32_t rng = 0x13579BDFu;
            float lp1 = 0.0f, lp2 = 0.0f;
            for (uint32_t i = 0; i < n; i++) {
                float t = (float)i / (float)n;
                rng = rng * 1664525u + 1013904223u;
                float white = ((float)(int32_t)(rng >> 16) / 32768.0f) - 1.0f;
                // Envelope: quick whoosh up, sustained swirl, gurgle tail
                float env = (t < 0.08f) ? (t / 0.08f) : ((t < 0.65f) ? 1.0f : fmaxf(0.0f, 1.0f - (t - 0.65f) / 0.35f));
                float swirl = 0.72f + 0.28f * sinf(t * 26.0f);
                // Low-pass cutoff sweeps down as water drains
                float alpha = 0.32f - 0.24f * t;
                lp1 += alpha * (white - lp1);
                lp2 += alpha * (lp1 - lp2);
                // Subtle drain gurgle bubble near end
                float gurgle = (t > 0.55f && t < 0.90f) ? (0.18f * sinf(t * 620.0f + 5.0f * sinf(t * 55.0f))) : 0.0f;
                float s = (lp2 * 2.2f * swirl + gurgle) * env;
                if (s > 1.0f) s = 1.0f;
                if (s < -1.0f) s = -1.0f;
                buf[i] = (int16_t)(s * 22000.0f);
            }
            boost_pcm16_20pct(buf, n);
            DSP_FlushDataCache(buf, n * sizeof(int16_t));
            s_snd[SND_TOILET_FLUSH].data = buf;
            s_snd[SND_TOILET_FLUSH].samples = n;
            s_snd[SND_TOILET_FLUSH].rate = rate;
        }
    }
    // Synthesize authentic Aperture Science elevator motor hum, start/stop mechanics & arrival chime if .p3s not on SD
    if (!s_snd[SND_ELEV_MOVE].data) {
        uint32_t rate = 16000;
        uint32_t n = rate * 2; // exact 2.0s seamless integer-cycle loop!
        int16_t* buf = (int16_t*)linearAlloc(n * sizeof(int16_t));
        if (buf) {
            uint32_t rng = 0x2468ACE1u;
            float lp1 = 0.0f, lp2 = 0.0f;
            const float twoPi = 6.2831853f;
            for (uint32_t i = 0; i < n; i++) {
                float t = (float)i / (float)rate; // 0..2.0s -> integer Hz frequencies loop seamlessly!
                rng = rng * 1664525u + 1013904223u;
                float white = ((float)(int32_t)(rng >> 16) / 32768.0f) - 1.0f;
                lp1 += 0.055f * (white - lp1);
                lp2 += 0.045f * (lp1 - lp2);
                // Smooth low mechanical rumble + electric hydraulic hum + gentle shaft pulse (all integer cycles in 2s)
                float pulse = 0.90f + 0.10f * sinf(twoPi * 2.0f * t);
                float hum = 0.34f * sinf(twoPi * 58.0f * t)
                          + 0.22f * sinf(twoPi * 116.0f * t)
                          + 0.11f * sinf(twoPi * 174.0f * t)
                          + 0.06f * sinf(twoPi * 290.0f * t);
                float s = (hum * pulse + lp2 * 1.45f) * 0.72f;
                if (s > 1.0f) s = 1.0f;
                if (s < -1.0f) s = -1.0f;
                buf[i] = (int16_t)(s * 20000.0f);
            }
            // Crossfade tiny tail into head for click-free loop wrap
            for (uint32_t i = 0; i < 256; i++) {
                float w = (float)i / 256.0f;
                buf[i] = (int16_t)((float)buf[i] * w + (float)buf[n - 256 + i] * (1.0f - w));
            }
            boost_pcm16_20pct(buf, n);
            DSP_FlushDataCache(buf, n * sizeof(int16_t));
            s_snd[SND_ELEV_MOVE].data = buf;
            s_snd[SND_ELEV_MOVE].samples = n;
            s_snd[SND_ELEV_MOVE].rate = rate;
        }
    }
    if (!s_snd[SND_ELEV_START].data) {
        uint32_t rate = 16000;
        uint32_t n = (rate * 3) / 4; // 0.75s latch clunk + spool-up
        int16_t* buf = (int16_t*)linearAlloc(n * sizeof(int16_t));
        if (buf) {
            uint32_t rng = 0x55AA33CCu;
            float lp = 0.0f, phase = 0.0f;
            for (uint32_t i = 0; i < n; i++) {
                float t = (float)i / (float)n;
                rng = rng * 1664525u + 1013904223u;
                float white = ((float)(int32_t)(rng >> 16) / 32768.0f) - 1.0f;
                lp += 0.14f * (white - lp);
                float clunk = (t < 0.12f) ? (expf(-t * 42.0f) * (sinf(t * 280.0f) + lp * 1.6f)) : 0.0f;
                float freq = 34.0f + 82.0f * t;
                phase += 6.2831853f * freq / (float)rate;
                float env = (t < 0.15f) ? (t / 0.15f) : (1.0f - 0.65f * ((t - 0.15f) / 0.85f));
                float s = clunk * 0.75f + (0.55f * sinf(phase) + 0.25f * sinf(phase * 2.0f) + lp * 0.6f) * env * 0.55f;
                if (s > 1.0f) s = 1.0f;
                if (s < -1.0f) s = -1.0f;
                buf[i] = (int16_t)(s * 22000.0f);
            }
            boost_pcm16_20pct(buf, n);
            DSP_FlushDataCache(buf, n * sizeof(int16_t));
            s_snd[SND_ELEV_START].data = buf;
            s_snd[SND_ELEV_START].samples = n;
            s_snd[SND_ELEV_START].rate = rate;
        }
    }
    if (!s_snd[SND_ELEV_STOP].data) {
        uint32_t rate = 16000;
        uint32_t n = (rate * 13) / 20; // 0.65s hydraulic brake + heavy stop thud
        int16_t* buf = (int16_t*)linearAlloc(n * sizeof(int16_t));
        if (buf) {
            uint32_t rng = 0x77119933u;
            float lp = 0.0f, phase = 0.0f;
            for (uint32_t i = 0; i < n; i++) {
                float t = (float)i / (float)n;
                rng = rng * 1664525u + 1013904223u;
                float white = ((float)(int32_t)(rng >> 16) / 32768.0f) - 1.0f;
                lp += 0.12f * (white - lp);
                float freq = 116.0f - 74.0f * t;
                phase += 6.2831853f * freq / (float)rate;
                float env = expf(-t * 4.5f);
                float thud = (t > 0.22f) ? (expf(-(t - 0.22f) * 28.0f) * (sinf((t - 0.22f) * 220.0f) + lp * 1.8f)) : 0.0f;
                float s = (0.45f * sinf(phase) + lp * 0.55f) * env + thud * 0.80f;
                if (s > 1.0f) s = 1.0f;
                if (s < -1.0f) s = -1.0f;
                buf[i] = (int16_t)(s * 23000.0f);
            }
            boost_pcm16_20pct(buf, n);
            DSP_FlushDataCache(buf, n * sizeof(int16_t));
            s_snd[SND_ELEV_STOP].data = buf;
            s_snd[SND_ELEV_STOP].samples = n;
            s_snd[SND_ELEV_STOP].rate = rate;
        }
    }
    if (!s_snd[SND_ELEV_CHIME].data) {
        uint32_t rate = 16000;
        uint32_t n = (rate * 17) / 20; // 0.85s Aperture Science two-note arrival chime
        int16_t* buf = (int16_t*)linearAlloc(n * sizeof(int16_t));
        if (buf) {
            const float twoPi = 6.2831853f;
            for (uint32_t i = 0; i < n; i++) {
                float ts = (float)i / (float)rate;
                float n1 = (ts < 0.45f) ? (expf(-ts * 7.0f) * (0.7f * sinf(twoPi * 880.0f * ts) + 0.25f * sinf(twoPi * 1760.0f * ts))) : 0.0f;
                float t2 = ts - 0.20f;
                float n2 = (t2 > 0.0f) ? (expf(-t2 * 5.2f) * (0.75f * sinf(twoPi * 659.25f * t2) + 0.22f * sinf(twoPi * 1318.5f * t2))) : 0.0f;
                float s = (n1 + n2) * 0.62f;
                if (s > 1.0f) s = 1.0f;
                if (s < -1.0f) s = -1.0f;
                buf[i] = (int16_t)(s * 22000.0f);
            }
            boost_pcm16_20pct(buf, n);
            DSP_FlushDataCache(buf, n * sizeof(int16_t));
            s_snd[SND_ELEV_CHIME].data = buf;
            s_snd[SND_ELEV_CHIME].samples = n;
            s_snd[SND_ELEV_CHIME].rate = rate;
        }
    }
    s_ready = true;
}

void sound_shutdown(void) {
    if (!s_ready) return;
    sound_set_elevator_moving(false, 0.0f);
    sound_stop_core_voice();
    sound_stop_voice();
    sound_stop_music();
    for (int ch = 0; ch < 10; ch++) ndspChnWaveBufClear(ch);
    for (int i = 0; i < 2; i++) {
        if (s_bgmBuf[i])    { linearFree(s_bgmBuf[i]);    s_bgmBuf[i] = NULL; }
        if (s_voBuf[i])     { linearFree(s_voBuf[i]);     s_voBuf[i] = NULL; }
        if (s_coreVoBuf[i]) { linearFree(s_coreVoBuf[i]); s_coreVoBuf[i] = NULL; }
    }
    for (int i = 0; i < SND_COUNT; i++) {
        if (s_snd[i].data) linearFree(s_snd[i].data);
        s_snd[i].data = NULL;
    }
    ndspExit();
    s_ready = false;
}

void sound_play(SoundId id, float volume) {
    if (!s_ready || (unsigned)id >= SND_COUNT || !s_snd[id].data) return;
    int ch = s_nextCh;
    s_nextCh = (s_nextCh + 1) % 6;
    ndspChnWaveBufClear(ch);
    ndspChnSetRate(ch, (float)s_snd[id].rate);
    float mix[12] = { volume, volume, 0 };
    ndspChnSetMix(ch, mix);
    memset(&s_wbuf[ch], 0, sizeof(ndspWaveBuf));
    s_wbuf[ch].data_vaddr = s_snd[id].data;
    s_wbuf[ch].nsamples = s_snd[id].samples;
    s_wbuf[ch].looping = false;
    ndspChnWaveBufAdd(ch, &s_wbuf[ch]);
}

void sound_play_3d(SoundId id, float baseVol, Vec3 srcPos, float maxDist) {
    if (!s_ready || (unsigned)id >= SND_COUNT || !s_snd[id].data || maxDist <= 1.0f) return;
    Vec3 eye = player_eye_pos();
    Vec3 d = v3_sub(srcPos, eye);
    float dist = v3_len(d);
    if (dist >= maxDist) return;
    float falloff = 1.0f - (dist / maxDist);
    float vol = baseVol * falloff * (0.45f + 0.55f * falloff);
    if (vol < 0.02f) return;
    float pan = 0.0f;
    if (dist > 8.0f) {
        Vec3 right;
        angles_to_basis(0.0f, g_player.yaw, 0.0f, NULL, &right, NULL);
        pan = clampf(v3_dot(v3_mul(d, 1.0f / dist), right), -1.0f, 1.0f);
    }
    float lVol = vol * clampf(1.0f - pan * 0.55f, 0.25f, 1.0f);
    float rVol = vol * clampf(1.0f + pan * 0.55f, 0.25f, 1.0f);
    int ch = s_nextCh;
    s_nextCh = (s_nextCh + 1) % 6;
    ndspChnWaveBufClear(ch);
    ndspChnSetRate(ch, (float)s_snd[id].rate);
    float mix[12] = { lVol, rVol, 0 };
    ndspChnSetMix(ch, mix);
    memset(&s_wbuf[ch], 0, sizeof(ndspWaveBuf));
    s_wbuf[ch].data_vaddr = s_snd[id].data;
    s_wbuf[ch].nsamples = s_snd[id].samples;
    s_wbuf[ch].looping = false;
    ndspChnWaveBufAdd(ch, &s_wbuf[ch]);
}
