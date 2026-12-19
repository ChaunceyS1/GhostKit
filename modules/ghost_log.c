#include "../ghostkit.h"
#include <furi_hal_rtc.h>
#include <datetime/datetime.h>
#include <string.h>

#define LOG_PATH "/ext/ghostkit/findings.csv"
#define LOG_CSV_HEADER "timestamp,module,severity,cvss_base,mitre,finding\n"

// Indicative CVSS v3.1 base-score band per severity label. GhostKit assigns a
// severity from the actual weakness it observes (e.g. a broken Crypto1 card vs
// an AES DESFire card); this maps that judgement onto a numeric band so the
// exported report reads like a real assessment artifact.
static const char* ghost_log_cvss_for(const char* severity) {
    if(strcmp(severity, "HIGH") == 0) return "7.5";
    if(strcmp(severity, "MEDIUM") == 0) return "5.3";
    if(strcmp(severity, "LOW") == 0) return "3.1";
    return "0.0";
}

// ============================================
// SCREEN DRAW
// ============================================
static void ghost_log_draw(Canvas* canvas, void* ctx) {
    GhostKitApp** model = ctx;
    if(!model || !*model) return;
    GhostKitApp* app = *model;

    canvas_clear(canvas);

    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str(canvas, 2, 10, "GhostLog");
    canvas_draw_line(canvas, 0, 13, 128, 13);

    canvas_set_font(canvas, FontSecondary);
    char count_str[32];
    snprintf(count_str, sizeof(count_str),
        "Findings: %lu", app->finding_count);
    canvas_draw_str(canvas, 2, 26, count_str);
    canvas_draw_str(canvas, 2, 38, "[OK]   Log test finding");
    canvas_draw_str(canvas, 2, 50, "[Back] Return to menu");
    canvas_draw_line(canvas, 0, 54, 128, 54);
    canvas_draw_str(canvas, 2, 63, "/ext/ghostkit/findings.csv");
}

// ============================================
// BUTTON INPUT
// ============================================
static bool ghost_log_input(InputEvent* event, void* ctx) {
    GhostKitApp* app = ctx;

    if(event->type == InputTypeShort) {
        if(event->key == InputKeyOk) {
            ghost_log_write(app,
                "GhostLog",
                "Test Finding",
                "HIGH",
                "T1078");
            notification_message(
                app->notifications,
                &sequence_single_vibro);
        }
        if(event->key == InputKeyBack) {
            view_dispatcher_switch_to_view(
                app->view_dispatcher,
                GhostKitViewMainMenu);
        }
    }
    return true;
}

// ============================================
// BACK NAVIGATION
// ============================================
static uint32_t ghost_log_back(void* context) {
    UNUSED(context);
    return GhostKitViewMainMenu;
}

// ============================================
// WRITE TO SD CARD
// ============================================
void ghost_log_write(GhostKitApp* app,
                     const char* module,
                     const char* title,
                     const char* severity,
                     const char* mitre) {

    File* file = storage_file_alloc(app->storage);

    if(storage_file_open(
        file, LOG_PATH,
        FSAM_WRITE, FSOM_OPEN_APPEND)) {

        // Write the CSV header once, when the file is first created.
        if(storage_file_size(file) == 0) {
            storage_file_write(file, LOG_CSV_HEADER, strlen(LOG_CSV_HEADER));
        }

        DateTime dt;
        furi_hal_rtc_get_datetime(&dt);

        FuriString* line = furi_string_alloc();
        // timestamp,module,severity,cvss_base,mitre,"finding"
        furi_string_printf(
            line,
            "%04u-%02u-%02uT%02u:%02u:%02u,%s,%s,%s,%s,\"%s\"\n",
            dt.year, dt.month, dt.day, dt.hour, dt.minute, dt.second,
            module,
            severity,
            ghost_log_cvss_for(severity),
            mitre,
            title
        );

        storage_file_write(
            file,
            furi_string_get_cstr(line),
            furi_string_size(line)
        );

        furi_string_free(line);
        app->finding_count++;
    }

    storage_file_close(file);
    storage_file_free(file);
}

// ============================================
// ALLOC — creates the view
// ============================================
View* ghost_log_alloc(GhostKitApp* app) {
    furi_assert(app);
    View* view = view_alloc();
    view_set_draw_callback(view, ghost_log_draw);
    view_set_input_callback(view, ghost_log_input);
    view_set_context(view, app);
    view_set_previous_callback(view, ghost_log_back);
    view_allocate_model(view, ViewModelTypeLockFree, sizeof(GhostKitApp*));
    GhostKitApp** model = view_get_model(view);
    *model = app;
    view_commit_model(view, false);
    return view;
}