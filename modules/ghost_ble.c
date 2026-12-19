#include "../ghostkit.h"
#include <furi_hal_bt.h>
#include <furi_hal_random.h>
#include <string.h>

// ============================================
// GhostBLE — rogue BLE beacon / detection test
//
// HONEST SCOPE NOTE: the Flipper Zero's stock BLE stack can advertise, but it
// exposes no central/observer API, so general "scan nearby BLE devices" is
// not possible on stock firmware. Rather than fake a scanner, GhostBLE does
// something real and useful on an engagement: it broadcasts a rogue BLE
// advertisement with a randomized (spoofed) MAC so the operator can test
// whether the target's wireless monitoring / BLE IDS detects an unauthorized
// device in the space.
//
// Starting the beacon is logged as a GhostLog finding (MITRE T1200 — Hardware
// Additions: an unauthorized RF-emitting device introduced to the environment).
// ============================================

#define GHOST_BLE_NAME      "GhostKit"
#define GHOST_BLE_MAC_LEN   17 // "AA:BB:CC:DD:EE:FF"

typedef struct {
    bool broadcasting;
    bool logged;
    char mac_str[GHOST_BLE_MAC_LEN + 1];
} GhostBleModel;

// ============================================
// Build a spoofed, locally-administered random MAC
// ============================================
static void ghost_ble_random_mac(uint8_t mac[EXTRA_BEACON_MAC_ADDR_SIZE]) {
    furi_hal_random_fill_buf(mac, EXTRA_BEACON_MAC_ADDR_SIZE);
    // Set the locally-administered bit and clear the multicast bit so it is a
    // valid unicast random address.
    mac[0] = (mac[0] | 0x02) & 0xFE;
}

// ============================================
// Start / stop the rogue beacon
// ============================================
static bool ghost_ble_start(GhostBleModel* model) {
    if(furi_hal_bt_extra_beacon_is_active()) {
        furi_hal_bt_extra_beacon_stop();
    }

    uint8_t mac[EXTRA_BEACON_MAC_ADDR_SIZE];
    ghost_ble_random_mac(mac);
    snprintf(
        model->mac_str,
        sizeof(model->mac_str),
        "%02X:%02X:%02X:%02X:%02X:%02X",
        mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

    GapExtraBeaconConfig config = {
        .min_adv_interval_ms = 100,
        .max_adv_interval_ms = 150,
        .adv_channel_map = GapAdvChannelMapAll,
        .adv_power_level = GapAdvPowerLevel_0dBm,
        .address_type = GapAddressTypeRandom,
    };
    memcpy(config.address, mac, EXTRA_BEACON_MAC_ADDR_SIZE);

    if(!furi_hal_bt_extra_beacon_set_config(&config)) {
        return false;
    }

    // Advertising payload: Flags AD + Complete Local Name AD
    uint8_t data[EXTRA_BEACON_MAX_DATA_SIZE];
    uint8_t len = 0;
    const char* name = GHOST_BLE_NAME;
    uint8_t name_len = (uint8_t)strlen(name);

    // Flags: LE General Discoverable + BR/EDR not supported
    data[len++] = 0x02;
    data[len++] = 0x01;
    data[len++] = 0x06;

    // Complete local name
    data[len++] = name_len + 1;
    data[len++] = 0x09;
    memcpy(&data[len], name, name_len);
    len += name_len;

    if(!furi_hal_bt_extra_beacon_set_data(data, len)) {
        return false;
    }

    return furi_hal_bt_extra_beacon_start();
}

static void ghost_ble_stop(void) {
    if(furi_hal_bt_extra_beacon_is_active()) {
        furi_hal_bt_extra_beacon_stop();
    }
}

// ============================================
// SCREEN DRAW
// ============================================
static void ghost_ble_draw(Canvas* canvas, void* model_ptr) {
    GhostBleModel* model = model_ptr;
    if(!model) return;

    canvas_clear(canvas);
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str(canvas, 2, 10, "GhostBLE");
    canvas_draw_line(canvas, 0, 13, 128, 13);
    canvas_set_font(canvas, FontSecondary);

    if(model->broadcasting) {
        canvas_draw_str(canvas, 2, 25, "Rogue beacon LIVE");
        char line[40];
        snprintf(line, sizeof(line), "MAC %s", model->mac_str);
        canvas_draw_str(canvas, 2, 37, line);
        canvas_draw_str(canvas, 2, 49, "Name: " GHOST_BLE_NAME);
        canvas_draw_str(canvas, 2, 62, "[OK]/[Back] Stop + log");
    } else {
        canvas_draw_str(canvas, 2, 24, "BLE detection test.");
        canvas_draw_str(canvas, 2, 35, "Emits rogue beacon to");
        canvas_draw_str(canvas, 2, 45, "test monitoring/IDS.");
        canvas_draw_str(canvas, 2, 62, "[OK] Broadcast  [Back] Menu");
    }
}

// ============================================
// BUTTON INPUT
// ============================================
static bool ghost_ble_input(InputEvent* event, void* ctx) {
    GhostKitApp* app = ctx;
    if(!app) return false;
    if(event->type != InputTypeShort) return true;

    GhostBleModel* model = view_get_model(app->ble_view);

    if(!model->broadcasting) {
        if(event->key == InputKeyOk) {
            if(ghost_ble_start(model)) {
                model->broadcasting = true;
                model->logged = false;
                notification_message(app->notifications, &sequence_blink_blue_100);
            }
            view_commit_model(app->ble_view, true);
            return true;
        }
        if(event->key == InputKeyBack) {
            view_commit_model(app->ble_view, false);
            view_dispatcher_switch_to_view(app->view_dispatcher, GhostKitViewMainMenu);
            return true;
        }
    } else {
        // While broadcasting, OK or Back both stop and log the finding
        if(event->key == InputKeyOk || event->key == InputKeyBack) {
            ghost_ble_stop();
            model->broadcasting = false;

            if(!model->logged) {
                FuriString* title = furi_string_alloc();
                furi_string_printf(
                    title,
                    "Rogue BLE beacon broadcast - spoofed MAC %s, name %s - tests BLE monitoring coverage",
                    model->mac_str,
                    GHOST_BLE_NAME);
                ghost_log_write(app, "GhostBLE", furi_string_get_cstr(title), "MEDIUM", "T1200");
                furi_string_free(title);
                notification_message(app->notifications, &sequence_single_vibro);
                model->logged = true;
            }

            view_commit_model(app->ble_view, true);

            if(event->key == InputKeyBack) {
                view_dispatcher_switch_to_view(app->view_dispatcher, GhostKitViewMainMenu);
            }
            return true;
        }
    }

    return true;
}

// ============================================
// EXIT — make sure we never leave the beacon running
// ============================================
static void ghost_ble_exit(void* context) {
    GhostKitApp* app = context;
    GhostBleModel* model = view_get_model(app->ble_view);
    if(model->broadcasting) {
        ghost_ble_stop();
        model->broadcasting = false;
        view_commit_model(app->ble_view, false);
    }
}

// ============================================
// ALLOC
// ============================================
View* ghost_ble_alloc(GhostKitApp* app) {
    furi_assert(app);
    View* view = view_alloc();
    view_set_draw_callback(view, ghost_ble_draw);
    view_set_input_callback(view, ghost_ble_input);
    view_set_context(view, app);
    view_set_exit_callback(view, ghost_ble_exit);
    view_set_previous_callback(view, ghostkit_back_to_menu);

    view_allocate_model(view, ViewModelTypeLockFree, sizeof(GhostBleModel));
    GhostBleModel* model = view_get_model(view);
    memset(model, 0, sizeof(GhostBleModel));
    view_commit_model(view, false);

    app->ble_view = view;
    return view;
}
