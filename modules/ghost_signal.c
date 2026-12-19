#include "../ghostkit.h"
#include <furi_hal_subghz.h>
#include <lib/subghz/devices/cc1101_configs.h>
#include <string.h>

// ============================================
// GhostSignal — passive SubGHz RF recon
//
// Sweeps the common ISM frequencies a Flipper can tune to, measures RSSI on
// each, and reports the strongest active signal found. This is receive-only:
// GhostSignal never transmits. A present carrier is logged as a GhostLog
// finding (MITRE T1040 — Network Sniffing / RF signal exposure).
//
// The sweep is short and synchronous (a few ms per frequency) so it runs
// straight out of the input handler without a worker thread.
// ============================================

#define GHOST_SIGNAL_RSSI_LEN 24
#define GHOST_SIGNAL_FREQ_LEN 16

// Carrier is considered "present" above this RSSI (dBm). The CC1101 noise
// floor sits around -95 dBm, so -90 flags a real transmitter, not noise.
#define GHOST_SIGNAL_DETECT_DBM (-90.0f)
// A strong local transmitter — bump the finding severity.
#define GHOST_SIGNAL_STRONG_DBM (-60.0f)

// Per-frequency dwell time while the receiver settles before reading RSSI.
#define GHOST_SIGNAL_DWELL_MS 6

typedef struct {
    bool  scanning;
    bool  has_result;
    bool  signal_found;
    char  best_freq[GHOST_SIGNAL_FREQ_LEN];
    char  best_rssi[GHOST_SIGNAL_RSSI_LEN];
    char  severity[8];
} GhostSignalModel;

// Common ISM / remote-control frequencies (Hz). is_frequency_valid() filters
// these down to whatever the device's region actually permits.
static const uint32_t ghost_signal_freqs[] = {
    300000000,
    315000000,
    390000000,
    433920000,
    868350000,
    915000000,
};
#define GHOST_SIGNAL_FREQ_COUNT (sizeof(ghost_signal_freqs) / sizeof(ghost_signal_freqs[0]))

// ============================================
// SWEEP — runs on the GUI thread, receive only
// ============================================
static void ghost_signal_sweep(GhostKitApp* app) {
    uint32_t best_freq = 0;
    float    best_rssi = -127.0f;

    furi_hal_subghz_reset();
    furi_hal_subghz_idle();
    furi_hal_subghz_load_custom_preset(subghz_device_cc1101_preset_ook_650khz_async_regs);

    for(size_t i = 0; i < GHOST_SIGNAL_FREQ_COUNT; i++) {
        uint32_t freq = ghost_signal_freqs[i];
        if(!furi_hal_subghz_is_frequency_valid(freq)) {
            continue;
        }

        furi_hal_subghz_idle();
        furi_hal_subghz_set_frequency_and_path(freq);
        furi_hal_subghz_flush_rx();
        furi_hal_subghz_rx();

        furi_delay_ms(GHOST_SIGNAL_DWELL_MS);
        float rssi = furi_hal_subghz_get_rssi();

        if(rssi > best_rssi) {
            best_rssi = rssi;
            best_freq = freq;
        }
    }

    furi_hal_subghz_idle();
    furi_hal_subghz_sleep();

    // Build the result into the view model
    GhostSignalModel* model = view_get_model(app->signal_view);
    model->scanning = false;
    model->has_result = true;
    model->signal_found = (best_rssi >= GHOST_SIGNAL_DETECT_DBM) && (best_freq != 0);

    snprintf(
        model->best_freq,
        sizeof(model->best_freq),
        "%lu.%02lu MHz",
        best_freq / 1000000UL,
        (best_freq % 1000000UL) / 10000UL);
    snprintf(model->best_rssi, sizeof(model->best_rssi), "%d dBm", (int)best_rssi);

    const char* severity;
    if(!model->signal_found) {
        severity = "LOW";
    } else if(best_rssi >= GHOST_SIGNAL_STRONG_DBM) {
        severity = "HIGH";
    } else {
        severity = "MEDIUM";
    }
    strncpy(model->severity, severity, sizeof(model->severity) - 1);
    model->severity[sizeof(model->severity) - 1] = '\0';
    view_commit_model(app->signal_view, true);

    // Log the finding
    if(model->signal_found) {
        FuriString* title = furi_string_alloc();
        furi_string_printf(
            title,
            "SubGHz carrier present at %s (%s) - RF exposure / sniffable control signal",
            model->best_freq,
            model->best_rssi);
        ghost_log_write(app, "GhostSignal", furi_string_get_cstr(title), severity, "T1040");
        furi_string_free(title);
        notification_message(app->notifications, &sequence_single_vibro);
    }
}

// ============================================
// SCREEN DRAW
// ============================================
static void ghost_signal_draw(Canvas* canvas, void* model_ptr) {
    GhostSignalModel* model = model_ptr;
    if(!model) return;

    canvas_clear(canvas);

    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str(canvas, 2, 10, "GhostSignal");
    canvas_draw_line(canvas, 0, 13, 128, 13);
    canvas_set_font(canvas, FontSecondary);

    if(model->scanning) {
        canvas_draw_str(canvas, 2, 26, "Sweeping ISM bands...");
        canvas_draw_str(canvas, 2, 38, "Receive only, no TX");
        canvas_draw_str(canvas, 2, 61, "[Back] Return to menu");
    } else if(model->has_result) {
        if(model->signal_found) {
            char line[48];
            canvas_draw_str(canvas, 2, 25, "Carrier detected:");
            snprintf(line, sizeof(line), "%s  %s", model->best_freq, model->best_rssi);
            canvas_draw_str(canvas, 2, 37, line);
            snprintf(line, sizeof(line), "Severity: %s", model->severity);
            canvas_draw_str(canvas, 2, 49, line);
        } else {
            canvas_draw_str(canvas, 2, 25, "No active carrier");
            canvas_draw_str(canvas, 2, 37, "above noise floor");
            canvas_draw_str(canvas, 2, 49, "[OK] Sweep again");
        }
        canvas_draw_str(canvas, 2, 61, "[Back] Return to menu");
    } else {
        canvas_draw_str(canvas, 2, 25, "Scan nearby RF for");
        canvas_draw_str(canvas, 2, 37, "active transmitters");
        canvas_draw_str(canvas, 2, 49, "[OK]   Start sweep");
        canvas_draw_str(canvas, 2, 61, "[Back] Return to menu");
    }
}

// ============================================
// BUTTON INPUT
// ============================================
static bool ghost_signal_input(InputEvent* event, void* ctx) {
    GhostKitApp* app = ctx;
    if(!app) return false;

    if(event->type == InputTypeShort) {
        if(event->key == InputKeyOk) {
            GhostSignalModel* model = view_get_model(app->signal_view);
            model->scanning = true;
            model->has_result = false;
            view_commit_model(app->signal_view, true);

            ghost_signal_sweep(app);
        }
        if(event->key == InputKeyBack) {
            view_dispatcher_switch_to_view(app->view_dispatcher, GhostKitViewMainMenu);
        }
    }
    return true;
}

// ============================================
// ALLOC
// ============================================
View* ghost_signal_alloc(GhostKitApp* app) {
    furi_assert(app);
    View* view = view_alloc();
    view_set_draw_callback(view, ghost_signal_draw);
    view_set_input_callback(view, ghost_signal_input);
    view_set_context(view, app);
    view_set_previous_callback(view, ghostkit_back_to_menu);

    view_allocate_model(view, ViewModelTypeLockFree, sizeof(GhostSignalModel));
    GhostSignalModel* model = view_get_model(view);
    model->scanning = false;
    model->has_result = false;
    model->signal_found = false;
    model->best_freq[0] = '\0';
    model->best_rssi[0] = '\0';
    model->severity[0] = '\0';
    view_commit_model(view, false);

    app->signal_view = view;
    return view;
}
