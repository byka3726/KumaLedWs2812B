#include "../kuma_led_service/kuma_led_service.h"

#include <furi.h>
#include <gui/gui.h>
#include <gui/view.h>
#include <gui/view_dispatcher.h>
#include <gui/modules/submenu.h>
#include <gui/modules/variable_item_list.h>

#define TAG "KumaLedApp"

typedef enum {
    KumaLedViewMenu,
    KumaLedViewSettings,
} KumaLedView;

typedef enum {
    KumaLedMenuStart,
    KumaLedMenuStop,
    KumaLedMenuSettings,
} KumaLedMenuItem;

typedef struct {
    ViewDispatcher* dispatcher;
    Submenu* menu;
    VariableItemList* settings;
    KumaLedService* service;
    uint16_t led_count;
    uint8_t effect;
    uint8_t speed;
    uint8_t brightness;
    bool enable_5v;
} KumaLedApp;

static const uint16_t led_counts[] = {1, 5, 8, 10, 15, 20, 30, 40, 50, 60, 75, 100, 125, 150};
static const char* const led_count_names[] =
    {"1", "5", "8", "10", "15", "20", "30", "40", "50", "60", "75", "100", "125", "150"};
static const char* const effect_names[] = {
    "Red", "Green", "Blue", "White", "Rainbow", "Breathing", "Color Wipe", "Theater Chase",
    "Alternating", "Scanner", "Sparkle", "Warm Pulse", "Gradient", "Running Lights", "Meteor",
    "Police"};
static const char* const speed_names[] = {"Stopped", "Slow", "Medium", "Fast"};
static const uint8_t brightness_values[] = {1, 2, 3, 5, 10, 20, 25, 50, 75, 100};
static const char* const brightness_names[] =
    {"1%", "2%", "3%", "5%", "10%", "20%", "25%", "50%", "75%", "100%"};
static const char* const power_names[] = {"No", "Yes"};

static uint8_t kuma_led_count_index(uint16_t count) {
    for(uint8_t i = 0; i < COUNT_OF(led_counts); i++) {
        if(led_counts[i] == count) return i;
    }
    return 2;
}

static uint8_t kuma_led_brightness_index(uint8_t brightness) {
    for(uint8_t i = 0; i < COUNT_OF(brightness_values); i++) {
        if(brightness_values[i] == brightness) return i;
    }
    return 3;
}

static void kuma_led_apply_config(KumaLedApp* app) {
    kuma_led_service_set_config(
        app->service,
        app->led_count,
        app->effect,
        app->speed,
        app->brightness,
        app->enable_5v);
}

static uint32_t kuma_led_menu_back(void* context) {
    UNUSED(context);
    return VIEW_NONE;
}

static uint32_t kuma_led_settings_back(void* context) {
    UNUSED(context);
    return KumaLedViewMenu;
}

static void kuma_led_menu_callback(void* context, uint32_t index) {
    KumaLedApp* app = context;
    switch(index) {
    case KumaLedMenuStart:
        kuma_led_apply_config(app);
        kuma_led_service_start(app->service);
        break;
    case KumaLedMenuStop:
        kuma_led_service_stop(app->service);
        break;
    case KumaLedMenuSettings:
        view_dispatcher_switch_to_view(app->dispatcher, KumaLedViewSettings);
        break;
    default:
        break;
    }
}

static void kuma_led_count_changed(VariableItem* item) {
    KumaLedApp* app = variable_item_get_context(item);
    uint8_t index = variable_item_get_current_value_index(item);
    app->led_count = led_counts[index];
    variable_item_set_current_value_text(item, led_count_names[index]);
    kuma_led_apply_config(app);
}

static void kuma_led_effect_changed(VariableItem* item) {
    KumaLedApp* app = variable_item_get_context(item);
    app->effect = variable_item_get_current_value_index(item);
    variable_item_set_current_value_text(item, effect_names[app->effect]);
    kuma_led_apply_config(app);
}

static void kuma_led_speed_changed(VariableItem* item) {
    KumaLedApp* app = variable_item_get_context(item);
    app->speed = variable_item_get_current_value_index(item);
    variable_item_set_current_value_text(item, speed_names[app->speed]);
    kuma_led_apply_config(app);
}

static void kuma_led_brightness_changed(VariableItem* item) {
    KumaLedApp* app = variable_item_get_context(item);
    uint8_t index = variable_item_get_current_value_index(item);
    app->brightness = brightness_values[index];
    variable_item_set_current_value_text(item, brightness_names[index]);
    kuma_led_apply_config(app);
}

static void kuma_led_power_changed(VariableItem* item) {
    KumaLedApp* app = variable_item_get_context(item);
    app->enable_5v = variable_item_get_current_value_index(item) == 1;
    variable_item_set_current_value_text(item, power_names[app->enable_5v ? 1 : 0]);
    kuma_led_apply_config(app);
}

static KumaLedApp* kuma_led_app_alloc(void) {
    KumaLedApp* app = calloc(1, sizeof(KumaLedApp));
    furi_check(app);

    app->service = furi_record_open(RECORD_KUMA_LED);
    kuma_led_service_get_config(
        app->service,
        &app->led_count,
        &app->effect,
        &app->speed,
        &app->brightness,
        &app->enable_5v);
    kuma_led_service_controller_enter(app->service);

    Gui* gui = furi_record_open(RECORD_GUI);
    app->dispatcher = view_dispatcher_alloc();
    view_dispatcher_attach_to_gui(app->dispatcher, gui, ViewDispatcherTypeFullscreen);

    app->menu = submenu_alloc();
    submenu_add_item(app->menu, "Start LEDs", KumaLedMenuStart, kuma_led_menu_callback, app);
    submenu_add_item(app->menu, "Stop LEDs", KumaLedMenuStop, kuma_led_menu_callback, app);
    submenu_add_item(app->menu, "LED settings", KumaLedMenuSettings, kuma_led_menu_callback, app);
    view_set_previous_callback(submenu_get_view(app->menu), kuma_led_menu_back);
    view_dispatcher_add_view(app->dispatcher, KumaLedViewMenu, submenu_get_view(app->menu));

    app->settings = variable_item_list_alloc();
    VariableItem* item = variable_item_list_add(
        app->settings, "LED count", COUNT_OF(led_count_names), kuma_led_count_changed, app);
    uint8_t count_index = kuma_led_count_index(app->led_count);
    variable_item_set_current_value_index(item, count_index);
    variable_item_set_current_value_text(item, led_count_names[count_index]);

    item = variable_item_list_add(
        app->settings, "Effect", COUNT_OF(effect_names), kuma_led_effect_changed, app);
    variable_item_set_current_value_index(item, app->effect);
    variable_item_set_current_value_text(item, effect_names[app->effect]);

    item = variable_item_list_add(
        app->settings, "Speed", COUNT_OF(speed_names), kuma_led_speed_changed, app);
    variable_item_set_current_value_index(item, app->speed);
    variable_item_set_current_value_text(item, speed_names[app->speed]);

    item = variable_item_list_add(
        app->settings, "Brightness", COUNT_OF(brightness_names), kuma_led_brightness_changed, app);
    uint8_t brightness_index = kuma_led_brightness_index(app->brightness);
    variable_item_set_current_value_index(item, brightness_index);
    variable_item_set_current_value_text(item, brightness_names[brightness_index]);

    item = variable_item_list_add(
        app->settings, "+5V output", COUNT_OF(power_names), kuma_led_power_changed, app);
    variable_item_set_current_value_index(item, app->enable_5v ? 1 : 0);
    variable_item_set_current_value_text(item, power_names[app->enable_5v ? 1 : 0]);

    view_set_previous_callback(
        variable_item_list_get_view(app->settings), kuma_led_settings_back);
    view_dispatcher_add_view(
        app->dispatcher, KumaLedViewSettings, variable_item_list_get_view(app->settings));

    view_dispatcher_switch_to_view(app->dispatcher, KumaLedViewMenu);
    return app;
}

static void kuma_led_app_free(KumaLedApp* app) {
    view_dispatcher_remove_view(app->dispatcher, KumaLedViewSettings);
    view_dispatcher_remove_view(app->dispatcher, KumaLedViewMenu);
    variable_item_list_free(app->settings);
    submenu_free(app->menu);
    view_dispatcher_free(app->dispatcher);
    furi_record_close(RECORD_GUI);
    furi_record_close(RECORD_KUMA_LED);
    free(app);
}

int32_t kuma_led_app(void* context) {
    UNUSED(context);
    KumaLedApp* app = kuma_led_app_alloc();
    view_dispatcher_run(app->dispatcher);
    // Deliberately do not stop the service here: LEDs keep running after the menu closes.
    kuma_led_app_free(app);
    return 0;
}
