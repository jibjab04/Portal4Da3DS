#pragma once
#include <stdbool.h>
#include <stdint.h>

// Slot 0 = AUTOSAVE, Slots 1..3 = Manual Save Slots
#define SAVE_SLOT_AUTOSAVE   0
#define SAVE_SLOT_COUNT      4
#define SAVE_SLOT_CHECKPOINT 4 // hidden internal checkpoint for Reset Chamber (e.g. Ch 5 -> Ch 5!)
#define SAVE_FORMAT_VER      1
#define SAVE_ENGINE_BUILD    20261216

typedef struct {
    bool valid;
    int slot;
    int formatVersion;
    char mapName[48];
    char chamber[16];
    float playTimeSec;
    uint32_t saveSeq; // monotonic counter to identify the most recent save for Continue
} SaveSlotInfo;

// Initialize save directory & load campaign chamber unlocks
void save_init(void);

// Query slot metadata (for Save/Load menus & Continue button)
void save_refresh_slots(void);
const SaveSlotInfo* save_get_slot(int slot);
int save_find_latest_slot(void); // returns slot 0..3 or -1 if no saves exist

// Atomic, CRC32-verified, forward/backward-compatible Save & Load
bool save_write_slot(int slot);
bool save_load_slot(int slot);

// Chamber checkpoint for Reset Chamber (resets Ch 5 -> Ch 5 instead of back to Ch 4!)
bool save_write_chamber_checkpoint(void);
bool save_load_chamber_checkpoint(void);

// Persistent campaign chamber unlocks (stored by map name, version-safe)
bool save_is_map_unlocked(const char* mapName);
void save_unlock_map(const char* mapName);
