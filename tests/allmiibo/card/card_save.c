/* Host regression contracts adapted from bluecyber81/pixl.js,
 * fw/tests/de3/test_card_save_transactions_de354.c.in (GPL-2.0). */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "crc_utils.h"
#include "hf/nfc_mf1.h"

#define NRF_LOG_INFO(...) ((void)0)
#define NRF_LOG_ERROR(...) ((void)0)

static nfc_tag_mf1_information_t card;
static nfc_tag_mf1_information_t *m_tag_information = &card;
static tag_specific_type_t m_tag_type = TAG_TYPE_MIFARE_1024;
static bool card_write_unconfirmed;
static uint16_t saved_crc;
static tag_data_buffer_t buffer = {sizeof(card), (uint8_t *)&card, &saved_crc};
static uint8_t persisted[sizeof(card)];
static unsigned writes;
static bool write_fails;
static bool short_write;
static uint8_t active_slot;
static unsigned stops, starts, reloads, config_reads;
bool g_is_tag_emulating;
static struct { struct { tag_specific_type_t tag_hf; } slots[2]; } slotConfig;

#include "mf1_functions.inc"

tag_data_buffer_t *get_buffer_by_tag_type(tag_specific_type_t type) { return &buffer; }
tag_sense_type_t get_sense_type_from_tag_type(tag_specific_type_t type) { return TAG_SENSE_HF; }
static tag_datas_savecb_t get_data_savecb_from_tag_type(tag_specific_type_t type) {
    return nfc_tag_mf1_data_savecb;
}

typedef struct { uint16_t id, key; } fds_slot_record_map_t;
static void get_fds_map_by_slot_sense_type_for_dump(uint8_t slot, tag_sense_type_t sense,
                                                   fds_slot_record_map_t *record) {
    record->id = slot;
    record->key = sense;
}

typedef struct { int32_t (*write_file_data)(const char *, void *, size_t); } vfs_driver_t;
typedef struct { unsigned chameleon_slot_num; } settings_data_t;
static settings_data_t settings;
#define FDS_EMULATION_CONFIG_FILE_ID 0xff
#define VFS_MAX_PATH_LEN 64
static settings_data_t *settings_get_data(void) { return &settings; }
static void fds_map_file_name(uint16_t id, uint16_t key, char *path) {
    snprintf(path, VFS_MAX_PATH_LEN, "%u/%u", id, key);
}
static int32_t write_file_data(const char *path, void *data, size_t length) {
    char expected[VFS_MAX_PATH_LEN];
    fds_map_file_name(0, TAG_SENSE_HF, expected);
    ++writes;
    if (write_fails || strcmp(path, expected) || length != get_information_size_by_tag_type(m_tag_type))
        return -1;
    size_t written = short_write ? length - 1 : length;
    memcpy(persisted, data, written);
    return (int32_t)written;
}
static vfs_driver_t driver = {write_file_data};
static vfs_driver_t *vfs_get_default_driver(void) { return &driver; }
#include "fds_function.inc"

uint8_t tag_emulation_get_slot(void) { return active_slot; }
void tag_emulation_set_slot(uint8_t slot) { active_slot = slot; }
void tag_emulation_sense_end(void) { ++stops; }
void tag_emulation_sense_run(void) { ++starts; }
void tag_emulation_load_data(void) { ++reloads; }
static void tag_emulation_load_config(void) { ++config_reads; }
#include "save_function.inc"

static unsigned card_length(void) { return get_information_size_by_tag_type(m_tag_type); }
static uint16_t ram_crc(void) {
    uint16_t crc;
    calc_14a_crc_lut(buffer.buffer, card_length(), (uint8_t *)&crc);
    return crc;
}

static void reset(void) {
    memset(&card, 0, sizeof(card));
    card.config.mode_block_write = NFC_TAG_MF1_WRITE_NORMAL;
    memcpy(persisted, &card, card_length());
    saved_crc = ram_crc();
    writes = 0;
    write_fails = false;
    short_write = false;
    card_write_unconfirmed = false;
    active_slot = 0;
    stops = starts = reloads = config_reads = 0;
    g_is_tag_emulating = false;
    slotConfig.slots[0].tag_hf = m_tag_type;
}

#define CHECK(expr) do { if (!(expr)) { printf("  failed: %s\n", #expr); return false; } } while (0)

static bool normal_save(void) {
    card.memory[4][0] = 0x5a;
    save_data_by_tag_type(0, m_tag_type);
    CHECK(writes == 1 && memcmp(persisted, &card, card_length()) == 0 && saved_crc == ram_crc());
    save_data_by_tag_type(0, m_tag_type);
    CHECK(writes == 1);
    return true;
}

static bool retry_save(bool request_shadow) {
    const uint16_t original_crc = saved_crc;
    uint8_t original[sizeof(card)];
    bool retryable_after_failure = true;
    bool previous_bytes_preserved = true;
    memcpy(original, persisted, card_length());
    card.memory[4][0] = 0x5a;
    if (request_shadow) card.config.mode_block_write = NFC_TAG_MF1_WRITE_SHADOW_REQ;
    write_fails = true;
    for (unsigned attempt = 1; attempt <= 2; ++attempt) {
        save_data_by_tag_type(0, m_tag_type);
        if (memcmp(original, persisted, card_length()) != 0) previous_bytes_preserved = false;
        if (saved_crc != original_crc || writes != attempt ||
            (request_shadow && card.config.mode_block_write != NFC_TAG_MF1_WRITE_SHADOW_REQ))
            retryable_after_failure = false;
    }
    write_fails = false;
    save_data_by_tag_type(0, m_tag_type);
    if (!retryable_after_failure) {
        printf("  retry issued after storage recovered: %u writes in 3 attempts, persisted bytes %s\n",
               writes, memcmp(persisted, &card, card_length()) == 0 ? "current" : "stale");
    }
    CHECK(previous_bytes_preserved);
    CHECK(retryable_after_failure);
    CHECK(writes == 3 && memcmp(persisted, &card, card_length()) == 0 && saved_crc == ram_crc());
    if (request_shadow) CHECK(card.config.mode_block_write == NFC_TAG_MF1_WRITE_SHADOW);
    save_data_by_tag_type(0, m_tag_type);
    CHECK(writes == 3);
    return true;
}

#include "driver_checks.h"

typedef int mui_list_view_event_t;
typedef struct { void *p_scene_dispatcher; } app_chameleon_t;
typedef struct { void *user_data; } mui_list_view_t;
typedef struct { unsigned icon; void *user_data; } mui_list_item_t;
enum {ICON_DATA, ICON_BACK};
static unsigned previous_scenes;
static unsigned mui_list_view_get_focus(mui_list_view_t *view) { return NFC_TAG_MF1_WRITE_SHADOW; }
static void mui_scene_dispatcher_previous_scene(void *dispatcher) { ++previous_scenes; }
#include "menu_function.inc"

static bool mode_changes_on_active_slot(void) {
    app_chameleon_t app = {0};
    mui_list_view_t view = {&app};
    mui_list_item_t item = {ICON_DATA, (void *)(uintptr_t)NFC_TAG_MF1_WRITE_SHADOW};
    previous_scenes = 0;
    chameleon_scene_menu_card_write_mode_select_on_event(0, &view, &item);
    CHECK(active_slot == 0 && reloads == 0 && card.config.mode_block_write == NFC_TAG_MF1_WRITE_SHADOW_REQ);
    CHECK(previous_scenes == 1);
    return true;
}

static bool normal_retry(void) { return retry_save(false); }
static bool shadow_retry(void) { return retry_save(true); }

static bool restore_after_short_write(void) {
    const uint16_t original_crc = saved_crc;
    card.memory[4][0] = 0x5a;
    short_write = true;
    save_data_by_tag_type(0, m_tag_type);
    const bool unchanged_crc = saved_crc == original_crc;
    short_write = false;
    card.memory[4][0] = 0;
    CHECK(memcmp(persisted, &card, card_length()) != 0);
    save_data_by_tag_type(0, m_tag_type);
    CHECK(unchanged_crc && writes == 2 && memcmp(persisted, &card, card_length()) == 0);
    save_data_by_tag_type(0, m_tag_type);
    CHECK(writes == 2);
    return true;
}

static bool switch_after_failure(void) {
    card.memory[4][0] = 0x5a;
    card.config.mode_block_write = NFC_TAG_MF1_WRITE_SHADOW_REQ;
    write_fails = true;
    tag_emulation_change_slot(1, true);
    CHECK(active_slot == 0 && reloads == 0 && starts == 1 && stops == 1 && writes == 1);
    CHECK(card.config.mode_block_write == NFC_TAG_MF1_WRITE_SHADOW_REQ);
    write_fails = false;
    tag_emulation_change_slot(1, true);
    CHECK(active_slot == 1 && reloads == 1 && starts == 2 && stops == 2 && writes == 2);
    CHECK(memcmp(persisted, &card, card_length()) == 0);
    return true;
}

static bool reopen_after_failure(void) {
    card.memory[4][0] = 0x5a;
    write_fails = true;
    tag_emulation_save_data();
    tag_emulation_init();
    CHECK(reloads == 0 && config_reads == 0 && writes == 2);
    write_fails = false;
    tag_emulation_init();
    CHECK(reloads == 1 && config_reads == 1 && writes == 3 && memcmp(persisted, &card, card_length()) == 0);
    return true;
}

int main(void) {
    const struct { const char *name; bool (*run)(void); } cases[] = {
        {"changed save followed by an unchanged save", normal_save},
        {"normal write failure and retry", normal_retry},
        {"mode selection targets the active slot", mode_changes_on_active_slot},
        {"LittleFS write and CLOSE results", lfs_contract},
        {"SPIFFS write and CLOSE results", spiffs_contract},
        {"short write, RAM reverted, complete retry", restore_after_short_write},
        {"failed slot switch retains Shadow request and sensing", switch_after_failure},
        {"failed save retains RAM when reopening and retries", reopen_after_failure},
        {"shadow request across two write failures and retry", shadow_retry},
    };
    unsigned failed = 0;
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        reset();
        bool passed = cases[i].run();
        printf("%s %s\n", passed ? "PASS" : "FAIL", cases[i].name);
        if (!passed) ++failed;
    }
    return failed ? 1 : 0;
}
