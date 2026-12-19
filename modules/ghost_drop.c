#include "../ghostkit.h"
#include <furi_hal_usb.h>
#include <furi_hal_usb_hid.h>
#include <storage/storage.h>
#include <string.h>

// ============================================
// GhostDrop — BadUSB payload launcher
//
// Lists DuckyScript payloads (*.txt) from /ext/ghostkit/payloads/, lets the
// operator pick one, confirms, then injects it over USB HID. Injection runs
// on a worker thread so the GUI stays responsive and the run can't wedge the
// dispatcher; completion is handed back via a custom event, exactly like
// GhostAccess's NFC handoff.
//
// A launched payload is logged as a GhostLog finding (MITRE T1200 — Hardware
// Additions, keystroke injection via an untrusted HID device).
//
// This is the only module that transmits. It requires physical USB access to
// the target and is for authorized engagements only.
// ============================================

#define DROP_PAYLOAD_DIR  "/ext/ghostkit/payloads"
#define DROP_DEFAULT_DELAY 5
#define DROP_LINE_MAX     256

typedef enum {
    DropStateList,     // choosing a payload
    DropStateEmpty,    // no payloads on the SD card
    DropStateConfirm,  // confirming the selected payload
    DropStateRunning,  // injecting
    DropStateDone,     // finished
} DropState;

typedef struct {
    DropState state;
    char      names[GHOSTKIT_DROP_MAX_PAYLOADS][GHOSTKIT_DROP_NAME_LEN];
    uint8_t   count;
    uint8_t   selected;
    uint8_t   scroll;      // first visible row in the list
    uint32_t  keystrokes;  // result of the last run
    bool      success;
} GhostDropModel;

#define DROP_VISIBLE_ROWS 4

// ============================================
// DUCKYSCRIPT KEY HELPERS
// ============================================
static void drop_tap(uint16_t key) {
    if(key == HID_KEYBOARD_NONE) return;
    furi_hal_hid_kb_press(key);
    furi_hal_hid_kb_release(key);
}

static void drop_type_string(const char* str) {
    for(const char* c = str; *c; c++) {
        uint16_t key = HID_ASCII_TO_KEY(*c);
        drop_tap(key);
    }
}

// Map a DuckyScript key token to a HID keycode. Returns HID_KEYBOARD_NONE for
// an unknown token.
static uint16_t drop_token_to_key(const char* tok) {
    struct {
        const char* name;
        uint16_t    key;
    } table[] = {
        {"ENTER", HID_KEYBOARD_RETURN},
        {"RETURN", HID_KEYBOARD_RETURN},
        {"TAB", HID_KEYBOARD_TAB},
        {"SPACE", HID_KEYBOARD_SPACEBAR},
        {"ESC", HID_KEYBOARD_ESCAPE},
        {"ESCAPE", HID_KEYBOARD_ESCAPE},
        {"DELETE", HID_KEYBOARD_DELETE},
        {"BACKSPACE", HID_KEYBOARD_DELETE},
        {"DEL", HID_KEYBOARD_DELETE_FORWARD},
        {"HOME", HID_KEYBOARD_HOME},
        {"END", HID_KEYBOARD_END},
        {"UP", HID_KEYBOARD_UP_ARROW},
        {"UPARROW", HID_KEYBOARD_UP_ARROW},
        {"DOWN", HID_KEYBOARD_DOWN_ARROW},
        {"DOWNARROW", HID_KEYBOARD_DOWN_ARROW},
        {"LEFT", HID_KEYBOARD_LEFT_ARROW},
        {"LEFTARROW", HID_KEYBOARD_LEFT_ARROW},
        {"RIGHT", HID_KEYBOARD_RIGHT_ARROW},
        {"RIGHTARROW", HID_KEYBOARD_RIGHT_ARROW},
    };
    for(size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
        if(strcmp(tok, table[i].name) == 0) return table[i].key;
    }
    // Function keys F1..F12
    if(tok[0] == 'F' && tok[1] >= '1' && tok[1] <= '9') {
        int n = atoi(tok + 1);
        if(n >= 1 && n <= 12) return HID_KEYBOARD_F1 + (n - 1);
    }
    // Single printable character token (e.g. GUI r)
    if(strlen(tok) == 1) {
        return HID_ASCII_TO_KEY(tok[0]);
    }
    return HID_KEYBOARD_NONE;
}

// A modifier token adds a KEY_MOD_* bit. Returns 0 if not a modifier.
static uint16_t drop_modifier_bit(const char* tok) {
    if(strcmp(tok, "GUI") == 0 || strcmp(tok, "WINDOWS") == 0 || strcmp(tok, "WIN") == 0)
        return KEY_MOD_LEFT_GUI;
    if(strcmp(tok, "CTRL") == 0 || strcmp(tok, "CONTROL") == 0) return KEY_MOD_LEFT_CTRL;
    if(strcmp(tok, "ALT") == 0) return KEY_MOD_LEFT_ALT;
    if(strcmp(tok, "SHIFT") == 0) return KEY_MOD_LEFT_SHIFT;
    return 0;
}

// ============================================
// DUCKYSCRIPT LINE INTERPRETER
// Returns the number of keystrokes emitted for this line.
// ============================================
static uint32_t drop_run_line(char* line, uint32_t* default_delay) {
    // Strip trailing CR/LF
    size_t len = strlen(line);
    while(len > 0 && (line[len - 1] == '\r' || line[len - 1] == '\n')) {
        line[--len] = '\0';
    }
    if(len == 0) return 0;

    // First token is the command
    char* cmd = line;
    char* rest = strchr(line, ' ');
    if(rest) {
        *rest = '\0';
        rest++;
    }

    if(strcmp(cmd, "REM") == 0) {
        return 0;
    }
    if(strcmp(cmd, "DELAY") == 0) {
        if(rest) furi_delay_ms((uint32_t)atoi(rest));
        return 0;
    }
    if(strcmp(cmd, "DEFAULTDELAY") == 0 || strcmp(cmd, "DEFAULT_DELAY") == 0) {
        if(rest) *default_delay = (uint32_t)atoi(rest);
        return 0;
    }
    if(strcmp(cmd, "STRING") == 0) {
        if(rest) {
            drop_type_string(rest);
            return strlen(rest);
        }
        return 0;
    }
    if(strcmp(cmd, "STRINGLN") == 0) {
        if(rest) drop_type_string(rest);
        drop_tap(HID_KEYBOARD_RETURN);
        return (rest ? strlen(rest) : 0) + 1;
    }

    // Otherwise treat the line as a (possibly chained) key combo:
    //   GUI r      CTRL ALT DELETE      CTRL-ALT-DEL
    // Rebuild the full line so we can tokenize on spaces and hyphens.
    char combo[DROP_LINE_MAX];
    snprintf(combo, sizeof(combo), "%s%s%s", cmd, rest ? " " : "", rest ? rest : "");

    uint16_t mods = 0;
    uint16_t key = HID_KEYBOARD_NONE;
    uint32_t emitted = 0;

    // Split combo on spaces and hyphens, in place.
    char* p = combo;
    while(*p) {
        while(*p == ' ' || *p == '-') p++; // skip separators
        if(!*p) break;
        char* tok = p;
        while(*p && *p != ' ' && *p != '-') p++;
        if(*p) *p++ = '\0';

        uint16_t mbit = drop_modifier_bit(tok);
        if(mbit) {
            mods |= mbit;
            continue;
        }
        // first non-modifier token becomes the key
        key = drop_token_to_key(tok);
        break;
    }

    if(mods || key != HID_KEYBOARD_NONE) {
        furi_hal_hid_kb_press(mods | key);
        furi_hal_hid_kb_release(mods | key);
        emitted = 1;
    }
    return emitted;
}

// ============================================
// INJECTION WORKER THREAD
// ============================================
static int32_t ghost_drop_worker(void* context) {
    GhostKitApp* app = context;
    uint32_t keystrokes = 0;
    bool ok = false;

    // Switch USB into HID keyboard mode
    FuriHalUsbInterface* usb_prev = furi_hal_usb_get_config();
    furi_hal_usb_unlock();
    furi_hal_usb_set_config(&usb_hid, NULL);

    // Give the host a moment to enumerate the new HID device
    furi_delay_ms(1500);

    File* file = storage_file_alloc(app->storage);
    uint32_t default_delay = DROP_DEFAULT_DELAY;

    if(storage_file_open(file, app->drop_payload_path, FSAM_READ, FSOM_OPEN_EXISTING)) {
        ok = true;
        char line[DROP_LINE_MAX];
        size_t pos = 0;
        char ch;

        while(storage_file_read(file, &ch, 1) == 1) {
            if(ch == '\n' || pos >= sizeof(line) - 1) {
                line[pos] = '\0';
                keystrokes += drop_run_line(line, &default_delay);
                if(default_delay) furi_delay_ms(default_delay);
                pos = 0;
                if(ch != '\n') {
                    // oversized line: swallow until newline
                    while(storage_file_read(file, &ch, 1) == 1 && ch != '\n') {
                    }
                }
            } else {
                line[pos++] = ch;
            }
        }
        // Final line without a trailing newline
        if(pos > 0) {
            line[pos] = '\0';
            keystrokes += drop_run_line(line, &default_delay);
        }
    }

    storage_file_close(file);
    storage_file_free(file);

    furi_hal_hid_kb_release_all();

    // Restore the previous USB configuration
    furi_hal_usb_set_config(usb_prev, NULL);

    app->drop_keystrokes = keystrokes;
    app->drop_success = ok;
    view_dispatcher_send_custom_event(app->view_dispatcher, GhostKitCustomEventDropDone);
    return 0;
}

// ============================================
// Called on the GUI thread once injection finishes
// ============================================
void ghost_drop_handle_done(GhostKitApp* app) {
    furi_assert(app);

    if(app->drop_thread) {
        furi_thread_join(app->drop_thread);
        furi_thread_free(app->drop_thread);
        app->drop_thread = NULL;
    }

    if(app->drop_success) {
        FuriString* title = furi_string_alloc();
        furi_string_printf(
            title,
            "BadUSB payload injected: %s (%lu keystrokes) - HID keystroke injection",
            app->drop_payload_name,
            app->drop_keystrokes);
        ghost_log_write(app, "GhostDrop", furi_string_get_cstr(title), "HIGH", "T1200");
        furi_string_free(title);
        notification_message(app->notifications, &sequence_single_vibro);
    }

    GhostDropModel* model = view_get_model(app->drop_view);
    model->state = DropStateDone;
    model->keystrokes = app->drop_keystrokes;
    model->success = app->drop_success;
    view_commit_model(app->drop_view, true);
}

// ============================================
// PAYLOAD DIRECTORY SCAN
// ============================================
static bool drop_ends_with_txt(const char* name) {
    size_t n = strlen(name);
    return n > 4 && strcasecmp(name + n - 4, ".txt") == 0;
}

static void drop_scan_payloads(GhostKitApp* app, GhostDropModel* model) {
    model->count = 0;
    model->selected = 0;
    model->scroll = 0;

    storage_common_mkdir(app->storage, DROP_PAYLOAD_DIR);

    File* dir = storage_file_alloc(app->storage);
    if(storage_dir_open(dir, DROP_PAYLOAD_DIR)) {
        FileInfo info;
        char name[128];
        while(storage_dir_read(dir, &info, name, sizeof(name))) {
            if(info.flags & FSF_DIRECTORY) continue;
            if(!drop_ends_with_txt(name)) continue;
            if(model->count >= GHOSTKIT_DROP_MAX_PAYLOADS) break;
            strncpy(model->names[model->count], name, GHOSTKIT_DROP_NAME_LEN - 1);
            model->names[model->count][GHOSTKIT_DROP_NAME_LEN - 1] = '\0';
            model->count++;
        }
    }
    storage_dir_close(dir);
    storage_file_free(dir);

    model->state = (model->count == 0) ? DropStateEmpty : DropStateList;
}

// ============================================
// VIEW ENTER — rescan payloads each time GhostDrop opens
// ============================================
static void ghost_drop_enter(void* context) {
    GhostKitApp* app = context;
    GhostDropModel* model = view_get_model(app->drop_view);
    if(model->state == DropStateRunning) {
        // don't clobber an in-flight run
        return;
    }
    drop_scan_payloads(app, model);
    view_commit_model(app->drop_view, true);
}

// ============================================
// SCREEN DRAW
// ============================================
static void ghost_drop_draw(Canvas* canvas, void* model_ptr) {
    GhostDropModel* model = model_ptr;
    if(!model) return;

    canvas_clear(canvas);
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str(canvas, 2, 10, "GhostDrop");
    canvas_draw_line(canvas, 0, 13, 128, 13);
    canvas_set_font(canvas, FontSecondary);

    switch(model->state) {
    case DropStateEmpty:
        canvas_draw_str(canvas, 2, 26, "No payloads found.");
        canvas_draw_str(canvas, 2, 38, "Add .txt scripts to:");
        canvas_draw_str(canvas, 2, 50, "/ext/ghostkit/payloads");
        canvas_draw_str(canvas, 2, 62, "[Back] Return to menu");
        break;

    case DropStateList: {
        for(uint8_t row = 0; row < DROP_VISIBLE_ROWS; row++) {
            uint8_t idx = model->scroll + row;
            if(idx >= model->count) break;
            int y = 25 + row * 11;
            if(idx == model->selected) {
                canvas_draw_str(canvas, 2, y, ">");
            }
            canvas_draw_str(canvas, 10, y, model->names[idx]);
        }
        break;
    }

    case DropStateConfirm:
        canvas_draw_str(canvas, 2, 26, "Inject payload?");
        canvas_draw_str(canvas, 2, 38, model->names[model->selected]);
        canvas_draw_str(canvas, 2, 52, "[OK] Run  [Back] Cancel");
        break;

    case DropStateRunning:
        canvas_draw_str(canvas, 2, 30, "Injecting over USB...");
        canvas_draw_str(canvas, 2, 42, model->names[model->selected]);
        break;

    case DropStateDone: {
        char line[40];
        if(model->success) {
            canvas_draw_str(canvas, 2, 26, "Payload delivered.");
            snprintf(line, sizeof(line), "Keystrokes: %lu", model->keystrokes);
            canvas_draw_str(canvas, 2, 38, line);
            canvas_draw_str(canvas, 2, 50, "Logged to GhostLog");
        } else {
            canvas_draw_str(canvas, 2, 26, "Could not open payload");
        }
        canvas_draw_str(canvas, 2, 62, "[Back] Return to menu");
        break;
    }
    }
}

// ============================================
// BUTTON INPUT
// ============================================
static bool ghost_drop_input(InputEvent* event, void* ctx) {
    GhostKitApp* app = ctx;
    if(!app) return false;
    if(event->type != InputTypeShort) return true;

    GhostDropModel* model = view_get_model(app->drop_view);
    bool handled = true;

    switch(model->state) {
    case DropStateList:
        if(event->key == InputKeyUp && model->selected > 0) {
            model->selected--;
            if(model->selected < model->scroll) model->scroll = model->selected;
        } else if(event->key == InputKeyDown && model->selected + 1 < model->count) {
            model->selected++;
            if(model->selected >= model->scroll + DROP_VISIBLE_ROWS)
                model->scroll = model->selected - DROP_VISIBLE_ROWS + 1;
        } else if(event->key == InputKeyOk) {
            model->state = DropStateConfirm;
        } else if(event->key == InputKeyBack) {
            view_commit_model(app->drop_view, false);
            view_dispatcher_switch_to_view(app->view_dispatcher, GhostKitViewMainMenu);
            return true;
        }
        break;

    case DropStateConfirm:
        if(event->key == InputKeyOk) {
            // Build the full path and the display name, then start the worker
            snprintf(
                app->drop_payload_path,
                sizeof(app->drop_payload_path),
                "%s/%s",
                DROP_PAYLOAD_DIR,
                model->names[model->selected]);
            strncpy(app->drop_payload_name, model->names[model->selected], GHOSTKIT_DROP_NAME_LEN - 1);
            app->drop_payload_name[GHOSTKIT_DROP_NAME_LEN - 1] = '\0';

            model->state = DropStateRunning;
            view_commit_model(app->drop_view, true);

            app->drop_thread =
                furi_thread_alloc_ex("GhostDropWorker", 2048, ghost_drop_worker, app);
            furi_thread_start(app->drop_thread);
            return true;
        } else if(event->key == InputKeyBack) {
            model->state = DropStateList;
        }
        break;

    case DropStateRunning:
        // Ignore input while injecting
        break;

    case DropStateEmpty:
    case DropStateDone:
        if(event->key == InputKeyBack) {
            view_commit_model(app->drop_view, false);
            view_dispatcher_switch_to_view(app->view_dispatcher, GhostKitViewMainMenu);
            return true;
        }
        break;
    }

    view_commit_model(app->drop_view, true);
    return handled;
}

// ============================================
// ALLOC
// ============================================
View* ghost_drop_alloc(GhostKitApp* app) {
    furi_assert(app);
    View* view = view_alloc();
    view_set_draw_callback(view, ghost_drop_draw);
    view_set_input_callback(view, ghost_drop_input);
    view_set_context(view, app);
    view_set_enter_callback(view, ghost_drop_enter);
    view_set_previous_callback(view, ghostkit_back_to_menu);

    view_allocate_model(view, ViewModelTypeLockFree, sizeof(GhostDropModel));
    GhostDropModel* model = view_get_model(view);
    memset(model, 0, sizeof(GhostDropModel));
    model->state = DropStateEmpty;
    view_commit_model(view, false);

    app->drop_view = view;
    return view;
}
