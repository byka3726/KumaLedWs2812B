#include <furi.h>
#include <furi_hal.h>
#include <gui/gui.h>
#include <gui/view.h>
#include <gui/view_dispatcher.h>
#include <gui/modules/submenu.h>
#include <gui/modules/widget.h>
#include <gui/modules/variable_item_list.h>

#include "led_driver.h"

#define TAG "Kuma-LED"

// Our application menu has 2 items.
typedef enum {
    LedTesterSubmenuIndexStart,
    LedTesterSubmenuIndexStop,
    LedTesterSubmenuIndexLeds,
    LedTesterSubmenuIndexAbout,
} LedTesterSubmenuIndex;

// Custom events that describe why the view dispatcher is calling our custom event callback.
typedef enum {
    LedTesterEventInitialized,
    LedTesterEventDeinit,
    LedTesterEventTimer,
    LedTesterEventConfigChange,
    LedTesterEventClicked,
} LedTesterEventId;

// Each view is a screen we show the user.
typedef enum {
    LedTesterViewSubmenu, // The menu when the app starts
    LedTesterViewLeds, // The LED screen
    LedTesterViewAbout, // The about screen with directions, link to social channel, etc.
} LedTesterView;

// Our model is the data we use to control the LEDs.
typedef struct {
    uint8_t led_pin_index; // The index of the pin we are using to control the LEDs
    uint32_t led_count; // The number of LEDs
    uint8_t led_pattern_index; // The pattern index
    int8_t led_divisor; // The speed divisor (1-4, -1 = stopped)
    uint8_t led_max_brightness; // The maximum brightness (0-100)
    uint8_t timer_counter; // The current timer counter (used for auto-scrolling)
    bool enable_5v; // Enable 5V output
    bool led_running; // LED animation is active
} LedTesterModel;

// The application object.
typedef struct {
    ViewDispatcher* view_dispatcher; // Switches between our views
    Submenu* submenu; // The application menu
    VariableItemList* variable_item_list; // The WS2812B settings
    Widget* widget_about; // The about screen
    FuriTimer* timer; // Timer for automatic updating the LEDs
    LedTesterModel* model; // The model
    LedDriver* led_driver; // The LED driver
} LedTesterApp;

// Hack so that we can access the application object from a variable_item_list on_enter/exit callback.
static LedTesterApp* global_app = NULL;
static const GpioPin* setting_led_pin_values[];
static void led_tester_5v_power_on(void);
static void led_tester_5v_power_off(void);
static void led_tester_timer_callback(void* context);
static bool led_tester_custom_event_callback(void* context, uint32_t event);
static void led_tester_stop_leds(LedTesterApp* app);

/**
 * @brief      Callback for exiting the application.
 * @details    This function is called when user press back button.  We return VIEW_NONE to
 *            indicate that we want to exit the application.
 * @param      _context  The context - unused
 * @return     next view id
*/
static uint32_t led_tester_navigation_exit_callback(void* _context) {
    UNUSED(_context);
    LedTesterApp* app = global_app;
    if(app && app->model && app->model->led_running) {
        led_tester_stop_leds(app);
    }
    return VIEW_NONE;
}

/**
 * @brief      Callback for the application's menu.
 * @details    This function is called when user press back button.  We return LedTesterViewSubmenu to
 *            indicate that we want to return to the application menu.
 * @param      _context  The context - unused
 * @return     next view id
*/
static uint32_t led_tester_navigation_submenu_callback(void* _context) {
    UNUSED(_context);
    return LedTesterViewSubmenu;
}

/**
 * @brief      Handle submenu item selection.
 * @details    This function is called when user selects an item from the submenu.
 * @param      context  The context - LedTesterApp object.
 * @param      index    The LedTesterSubmenuIndex item that was clicked.
*/
static void led_tester_stop_leds(LedTesterApp* app) {
    if(!app->model->led_running) return;
    app->model->led_running = false;
    if(app->timer) {
        furi_timer_stop(app->timer);
        furi_timer_free(app->timer);
        app->timer = NULL;
    }
    if(app->led_driver) {
        led_tester_custom_event_callback(app, LedTesterEventDeinit);
    }
    led_tester_5v_power_off();
}

static void led_tester_start_leds(LedTesterApp* app) {
    if(app->model->led_running) {
        return;
    }
    app->led_driver =
        led_driver_alloc(MAX_LED_COUNT, setting_led_pin_values[app->model->led_pin_index]);
    if(!app->led_driver) {
        FURI_LOG_E(TAG, "Failed to allocate LED driver");
        return;
    }
    if(app->model->enable_5v) led_tester_5v_power_on();
    app->model->led_running = true;
    app->timer = furi_timer_alloc(led_tester_timer_callback, FuriTimerTypePeriodic, app);
    if(app->model->led_divisor > 0) furi_timer_start(app->timer, 250 * app->model->led_divisor);
    view_dispatcher_send_custom_event(app->view_dispatcher, LedTesterEventConfigChange);
}

static void led_tester_submenu_callback(void* context, uint32_t index) {
    LedTesterApp* app = (LedTesterApp*)context;
    switch(index) {
    case LedTesterSubmenuIndexStart:
        led_tester_start_leds(app);
        break;
    case LedTesterSubmenuIndexStop:
        led_tester_stop_leds(app);
        break;
    case LedTesterSubmenuIndexLeds:
        view_dispatcher_switch_to_view(app->view_dispatcher, LedTesterViewLeds);
        break;
    case LedTesterSubmenuIndexAbout:
        view_dispatcher_switch_to_view(app->view_dispatcher, LedTesterViewAbout);
        break;
    default:
        break;
    }
}

/**
 * @brief      Callback for timer elapsed.
 * @details    This function is called when the timer is elapsed.
 * @param      context  The context - LedTesterApp object.
*/
static void led_tester_timer_callback(void* context) {
    LedTesterApp* app = (LedTesterApp*)context;
    view_dispatcher_send_custom_event(app->view_dispatcher, LedTesterEventTimer);
}

/**
 * @brief      Callback for when the LED configuration settings are updated.
 * @details    This function is called when the LED configuration settings are changed by the user.
 * @param      context  The context - LedTesterApp object.
*/
static void led_tester_settings_updated(LedTesterApp* app) {
    if(app->model->led_running && app->timer) {
        furi_timer_stop(app->timer);
        if(app->model->led_divisor > 0) {
            furi_timer_start(app->timer, 250 * app->model->led_divisor);
        }
    }
    view_dispatcher_send_custom_event(app->view_dispatcher, LedTesterEventConfigChange);
}

/**
 * @brief      Callback for when the LED configuration settings are clicked.
 * @details    This function is called when the user presses OK button while in the LED configuration settings.
 * @param      context  The context - LedTesterApp object.
*/
static void led_tester_item_clicked(void* context, uint32_t index) {
    UNUSED(index);
    LedTesterApp* app = (LedTesterApp*)context;
    view_dispatcher_send_custom_event(app->view_dispatcher, LedTesterEventClicked);
}

/**
 * @brief      Enable 5V power.
 * @details    This function enables the 5V power output on pin 1.
*/
static void led_tester_5v_power_on() {
    uint8_t attempts = 5;
    while(--attempts > 0) {
        if(furi_hal_power_enable_otg()) break;
    }
}

/**
 * @brief      Disable 5V power.
 * @details    This function disables the 5V power output on pin 1.
*/
static void led_tester_5v_power_off() {
    if(furi_hal_power_is_otg_enabled()) {
        furi_hal_power_disable_otg();
    }
}

// Settings for configuring which GPIO pin to use for controlling the WS2812B LEDs.
static const char* setting_led_pin_config_label = "LED Pin";
static const GpioPin* setting_led_pin_values[] =
    {&gpio_ext_pa7, &gpio_ext_pa6, &gpio_ext_pa4, &gpio_ext_pb3, &gpio_ext_pb2, &gpio_ext_pc3};
static char* setting_led_pin_names[] = {"A7", "A6", "A4", "B3", "B2", "C3"};
static void led_tester_setting_led_pin_change(VariableItem* item) {
    LedTesterApp* app = variable_item_get_context(item);
    LedTesterModel* model = app->model;
    uint8_t index = variable_item_get_current_value_index(item);
    variable_item_set_current_value_text(item, setting_led_pin_names[index]);
    model->led_pin_index = index;
    led_tester_settings_updated(app);
}

// Settings for configuring how many LEDs to enable.
static const char* setting_led_count_config_label = "LED Count";
static uint16_t setting_led_count_values[] = {1, 5, 8, 10, 15, 20, 30, 40, 50, 60, 75, 100, 125, 150};
static char* setting_led_count_names[] =
    {"1", "5", "8", "10", "15", "20", "30", "40", "50", "60", "75", "100", "125", "150"};
static uint8_t setting_led_count_default_index = 2; // 8 LEDs
static void led_tester_setting_led_count_change(VariableItem* item) {
    LedTesterApp* app = variable_item_get_context(item);
    LedTesterModel* model = app->model;
    uint8_t index = variable_item_get_current_value_index(item);
    variable_item_set_current_value_text(item, setting_led_count_names[index]);
    model->led_count = setting_led_count_values[index];
    led_tester_settings_updated(app);
}

// Settings for configuring which LED pattern to use.
static const char* setting_led_pattern_config_label = "LED Pattern";
static char* setting_led_pattern_names[] = {
    "Red", "Green", "Blue", "White", "Rainbow", "Breathing", "Color Wipe", "Theater Chase",
    "Alternating", "Scanner", "Sparkle", "Warm Pulse", "Gradient", "Running Lights", "Meteor", "Police",
    "Twinkle", "Confetti", "Fire", "Embers", "Ocean", "Aurora", "Comet", "Ripple",
    "Pulse", "Strobe", "Sunset", "Candy Cane", "Sine Wave", "Pastel Flow", "Juggle",
    "Heartbeat", "Palette Shift", "Rainbow Sparkle", "Meteor Rain", "Dual Scanner"
};
static void led_tester_setting_led_pattern_change(VariableItem* item) {
    LedTesterApp* app = variable_item_get_context(item);
    LedTesterModel* model = app->model;
    uint8_t index = variable_item_get_current_value_index(item);
    variable_item_set_current_value_text(item, setting_led_pattern_names[index]);
    model->led_pattern_index = index;
    led_tester_settings_updated(app);
}

// Settings for configuring which LED speed to use.
static const char* setting_led_speed_config_label = "LED Speed";
static int16_t setting_led_speed_values[] = {-1, 3, 2, 1};
static char* setting_led_speed_names[] = {"Stopped", "Slow", "Medium", "Fast"};
static void led_tester_setting_led_speed_change(VariableItem* item) {
    LedTesterApp* app = variable_item_get_context(item);
    LedTesterModel* model = app->model;
    uint8_t index = variable_item_get_current_value_index(item);
    variable_item_set_current_value_text(item, setting_led_speed_names[index]);
    model->led_divisor = setting_led_speed_values[index];
    led_tester_settings_updated(app);
}

// Settings for configuring the LED brightness.
static const char* setting_led_brightness_config_label = "LED Brightness";
static uint16_t setting_led_brightness_values[] = {1, 2, 3, 5, 10, 20, 25, 50, 75, 100};
static char* setting_led_brightness_names[] =
    {"1%", "2%", "3%", "5%", "10%", "20%", "25%", "50%", "75%", "100%"};
static void led_tester_setting_led_brightness_change(VariableItem* item) {
    LedTesterApp* app = variable_item_get_context(item);
    LedTesterModel* model = app->model;
    uint8_t index = variable_item_get_current_value_index(item);
    variable_item_set_current_value_text(item, setting_led_brightness_names[index]);
    model->led_max_brightness = setting_led_brightness_values[index];
    led_tester_settings_updated(app);
}

// Settings for configuring the 5V output.
static const char* setting_5v_config_label = "Enable +5V pin";
static bool setting_5v_values[] = {true, false};
static char* setting_5v_names[] = {"Yes", "No"};
static void led_tester_setting_5v_change(VariableItem* item) {
    LedTesterApp* app = variable_item_get_context(item);
    LedTesterModel* model = app->model;
    uint8_t index = variable_item_get_current_value_index(item);
    variable_item_set_current_value_text(item, setting_5v_names[index]);
    model->enable_5v = setting_5v_values[index];
    if(app->model->enable_5v) {
        led_tester_5v_power_on();
    } else {
        led_tester_5v_power_off();
    }
}

/**
 * @brief      Callback for custom events.
 * @details    This function is called when a custom event is sent to the view dispatcher.
 * @param      context  The context - LedTesterApp object.
 * @param      event    The event id - LedTesterEventId value.
*/
static bool led_tester_custom_event_callback(void* context, uint32_t event) {
    LedTesterApp* app = (LedTesterApp*)context;
    const GpioPin* pin = setting_led_pin_values[app->model->led_pin_index];

    if(!app->led_driver) {
        FURI_LOG_E(TAG, "led_driver is NULL.  Custom event %lu ignored.", event);
        return false;
    }

    if(event == LedTesterEventTimer) {
        app->model->timer_counter++;
    }

    uint32_t count = app->model->led_count;
    uint32_t phase = app->model->timer_counter;
    // 36 built-in effects. Values are generated per pixel before brightness scaling.
    for(uint32_t i = 0; i < count; i++) {
        uint32_t c = 0;
        uint32_t pos = count > 1 ? phase % ((count - 1) * 2) : 0;
        uint32_t tri = (phase % 64 < 32) ? (phase % 64) * 8 : (63 - phase % 64) * 8;
        switch(app->model->led_pattern_index) {
        case 0: c = 0xFF0000; break;
        case 1: c = 0x00FF00; break;
        case 2: c = 0x0000FF; break;
        case 3: c = 0xFFFFFF; break;
        case 4: {
            uint8_t p = (uint8_t)((i * 256 / count + phase * 3) & 255);
            uint8_t r, g, b;
            if(p < 85) { r = 255 - p * 3; g = 0; b = p * 3; }
            else if(p < 170) { p -= 85; r = 0; g = p * 3; b = 255 - p * 3; }
            else { p -= 170; r = p * 3; g = 255 - p * 3; b = 0; }
            c = ((uint32_t)r << 16) | ((uint32_t)g << 8) | b; break;
        }
        case 5: { uint32_t v = 24 + tri * 7 / 8; c = (v << 16) | (v << 8) | v; break; }
        case 6: c = (i <= phase % count) ? 0x00A0FF : 0; break;
        case 7: c = ((i + phase) % 3 == 0) ? 0xFFFFFF : 0; break;
        case 8: c = ((i + phase) & 1) ? 0x00A0FF : 0xFF3000; break;
        case 9: { uint32_t p = pos >= count ? (count - 1) * 2 - pos : pos; c = (i == p) ? 0xFF0000 : 0; break; }
        case 10: c = (((i * 37 + phase * 19) % 23) == 0) ? 0xFFFFFF : 0x001040; break;
        case 11: { uint32_t v = 35 + tri * 3 / 5; c = (v << 16) | ((v / 3) << 8); break; }
        case 12: { uint8_t v = (uint8_t)((i * 255 / count + phase * 2) & 255); c = ((uint32_t)v << 16) | ((uint32_t)(255-v) << 8) | 0x40; break; }
        case 13: { uint32_t v = ((i + phase) % 6) * 42; if(v > 126) v = 252 - v; c = (v << 16) | (v << 8) | v; break; }
        case 14: { uint32_t h = phase % count; uint32_t d = (h + count - i) % count; uint32_t v = d < 4 ? 255 - d * 60 : 0; c = (v << 16) | (v << 8) | v; break; }
        case 15: c = ((i + phase) % 8 < 4) ? 0xFF0000 : 0x0000FF; break;
        case 16: c = ((i * 29 + phase * 17) % 31 < 3) ? 0xFFFFFF : 0x001020; break;
        case 17: c = ((i * 13 + phase * 7) % 19 == 0) ? 0xFFB020 : 0x001040; break;
        case 18: { uint32_t v = (i * 41 + phase * 23) % 180; c = (v << 16) | ((v * 3 / 5) << 8) | (v / 12); break; }
        case 19: { uint32_t v = ((i * 17 + phase * 11) % 9 == 0) ? 255 : ((i + phase) % 4) * 12; c = (v << 16) | ((v / 3) << 8); break; }
        case 20: { uint8_t v = (uint8_t)(80 + ((i * 23 + phase * 5) % 150)); c = ((uint32_t)(v/3) << 16) | ((uint32_t)(v*2/3) << 8) | v; break; }
        case 21: { uint32_t v = (i * 31 + phase * 9) % 256; c = (v/3 << 16) | (v << 8) | (180 - v/3); break; }
        case 22: { uint32_t h = phase % count; uint32_t d = (h + count - i) % count; uint32_t v = d == 0 ? 255 : d == 1 ? 120 : d == 2 ? 35 : 0; c = (v << 16) | (v << 8) | v; break; }
        case 23: { uint32_t center = phase % count; uint32_t d = i > center ? i-center : center-i; uint32_t v = (d == 0) ? 255 : (d == 1 ? 90 : 0); c = (v << 8) | v; break; }
        case 24: { uint32_t v = tri * 255 / 248; c = (v << 16) | (v << 8) | v; break; }
        case 25: c = (phase % 6 < 2) ? 0xFFFFFF : 0; break;
        case 26: { uint32_t v = (phase % 48) * 5; if(v > 240) v = 480 - v; c = (v << 16) | ((v * 2 / 3) << 8) | (v / 4); break; }
        case 27: c = ((i + phase) & 1) ? 0xFFFFFF : 0xD00000; break;
        case 28: { uint32_t v = (i * 37 + phase * 13) % 256; c = (v << 16) | (v << 8) | v; break; }
        case 29: { uint32_t v = 100 + ((i * 19 + phase * 7) % 100); c = (v << 16) | ((v * 4 / 5) << 8) | 255; break; }
        case 30: { uint32_t a = phase % count; uint32_t b = (phase * 2 + count/2) % count; c = (i == a) ? 0xFF00FF : ((i == b) ? 0x00FFFF : 0x080010); break; }
        case 31: { uint32_t v = (phase % 32 < 5 || (phase % 32 >= 10 && phase % 32 < 15)) ? 255 : 25; c = (v << 16) | ((v / 4) << 8) | (v / 8); break; }
        case 32: { uint8_t p = (uint8_t)((i * 256 / count + phase * 4) & 255); c = (p < 128) ? ((uint32_t)(255-p) << 16) | ((uint32_t)p << 8) | 180 : ((uint32_t)(p-128) << 16) | ((uint32_t)(255-p) << 8) | 180; break; }
        case 33: c = (((i * 37 + phase * 19) % 17) == 0) ? 0xFFFFFF : 0x000030; break;
        case 34: { uint32_t h = phase % count; uint32_t d = (h + count - i) % count; uint32_t v = d < 3 ? 255 - d * 75 : 0; c = (v << 16) | ((v / 4) << 8); break; }
        case 35: { uint32_t p = pos >= count ? (count - 1) * 2 - pos : pos; c = (i == p) ? 0xFFFFFF : (i + p == count-1 ? 0x0000FF : 0); break; }
        default: c = 0; break;
        }
        if(event == LedTesterEventDeinit) c = 0;
        uint32_t br = app->model->led_max_brightness;
        c = (((c >> 16) & 0xFF) * br / 100) << 16 |
            (((c >> 8) & 0xFF) * br / 100) << 8 |
            ((c & 0xFF) * br / 100);
        led_driver_set_led(app->led_driver, i, c);
    }
    for(size_t i = count; i < MAX_LED_COUNT; i++) {
        led_driver_set_led(app->led_driver, i, 0);
    }


    led_driver_set_pin(app->led_driver, pin);
    led_driver_transmit(app->led_driver, true);

    if(event == LedTesterEventDeinit) {
        led_driver_free(app->led_driver);
        app->led_driver = NULL;
    }

    return true;
}

/**
 * @brief      Callback for entering the LED configuration settings.
 * @details    This function is called when the user enters the LED configuration settings.  We 
 *              start the periodic timer to update the LEDs & we signal initialized so the LEDs
 *              turn on to their default state.
 * @param      _context  The context - unused
*/
void led_tester_enter_leds_callback(void* _context) {
    UNUSED(_context);
}

/**
 * @brief      Callback for exiting the LED configuration settings.
 * @details    This function is called when the user exits the LED configuration settings.  We 
 *              stop the periodic timer to update the LEDs.
 * @param      _context  The context - unused
*/
void led_tester_exit_leds_callback(void* _context) {
    UNUSED(_context);
}

/**
 * @brief      Allocate the led tester  application.
 * @details    This function allocates the led tester application resources.
 * @return     LedTesterApp object.
*/
static LedTesterApp* led_tester_app_alloc() {
    LedTesterApp* app = (LedTesterApp*)calloc(1, sizeof(LedTesterApp));
    furi_check(app);
    global_app = app;

    app->model = (LedTesterModel*)calloc(1, sizeof(LedTesterModel));
    furi_check(app->model);
    app->timer = NULL;
    app->led_driver = NULL;
    app->model->led_running = false;

    Gui* gui = furi_record_open(RECORD_GUI);

    app->view_dispatcher = view_dispatcher_alloc();
    view_dispatcher_enable_queue(app->view_dispatcher);
    view_dispatcher_attach_to_gui(app->view_dispatcher, gui, ViewDispatcherTypeFullscreen);
    view_dispatcher_set_event_callback_context(app->view_dispatcher, app);

    app->submenu = submenu_alloc();
    submenu_add_item(
        app->submenu, "Start LEDs", LedTesterSubmenuIndexStart, led_tester_submenu_callback, app);
    submenu_add_item(
        app->submenu, "Stop LEDs", LedTesterSubmenuIndexStop, led_tester_submenu_callback, app);
    submenu_add_item(
        app->submenu, "LED settings", LedTesterSubmenuIndexLeds, led_tester_submenu_callback, app);
    submenu_add_item(
        app->submenu, "About", LedTesterSubmenuIndexAbout, led_tester_submenu_callback, app);
    view_set_previous_callback(
        submenu_get_view(app->submenu), led_tester_navigation_exit_callback);
    view_dispatcher_add_view(
        app->view_dispatcher, LedTesterViewSubmenu, submenu_get_view(app->submenu));
    view_dispatcher_set_event_callback_context(app->view_dispatcher, app);
    view_dispatcher_set_custom_event_callback(
        app->view_dispatcher, led_tester_custom_event_callback);
    view_dispatcher_switch_to_view(app->view_dispatcher, LedTesterViewSubmenu);

    app->variable_item_list = variable_item_list_alloc();
    variable_item_list_set_enter_callback(app->variable_item_list, led_tester_item_clicked, app);
    view_set_enter_callback(
        variable_item_list_get_view(app->variable_item_list), led_tester_enter_leds_callback);
    view_set_exit_callback(
        variable_item_list_get_view(app->variable_item_list), led_tester_exit_leds_callback);
    variable_item_list_reset(app->variable_item_list);

    // Pin
    VariableItem* item = variable_item_list_add(
        app->variable_item_list,
        setting_led_pin_config_label,
        COUNT_OF(setting_led_pin_names),
        led_tester_setting_led_pin_change,
        app);
    uint8_t setting_led_pin_index = 5;
    variable_item_set_current_value_index(item, setting_led_pin_index);
    variable_item_set_current_value_text(item, setting_led_pin_names[setting_led_pin_index]);
    app->model->led_pin_index = setting_led_pin_index;

    // Count
    item = variable_item_list_add(
        app->variable_item_list,
        setting_led_count_config_label,
        COUNT_OF(setting_led_count_names),
        led_tester_setting_led_count_change,
        app);
    uint8_t setting_led_count_index = setting_led_count_default_index;
    variable_item_set_current_value_index(item, setting_led_count_index);
    variable_item_set_current_value_text(item, setting_led_count_names[setting_led_count_index]);
    app->model->led_count = setting_led_count_values[setting_led_count_index];

    // Pattern
    item = variable_item_list_add(
        app->variable_item_list,
        setting_led_pattern_config_label,
        COUNT_OF(setting_led_pattern_names),
        led_tester_setting_led_pattern_change,
        app);
    uint8_t setting_led_pattern_index = 0;
    variable_item_set_current_value_index(item, setting_led_pattern_index);
    variable_item_set_current_value_text(
        item, setting_led_pattern_names[setting_led_pattern_index]);
    app->model->led_pattern_index = setting_led_pattern_index;

    // Speed
    item = variable_item_list_add(
        app->variable_item_list,
        setting_led_speed_config_label,
        COUNT_OF(setting_led_speed_names),
        led_tester_setting_led_speed_change,
        app);
    uint8_t setting_led_speed_index = 0;
    variable_item_set_current_value_index(item, setting_led_speed_index);
    variable_item_set_current_value_text(item, setting_led_speed_names[setting_led_speed_index]);
    app->model->led_divisor = setting_led_speed_values[setting_led_speed_index];

    // Brightness
    item = variable_item_list_add(
        app->variable_item_list,
        setting_led_brightness_config_label,
        COUNT_OF(setting_led_brightness_names),
        led_tester_setting_led_brightness_change,
        app);
    uint8_t setting_led_brightness_index = 3;
    variable_item_set_current_value_index(item, setting_led_brightness_index);
    variable_item_set_current_value_text(
        item, setting_led_brightness_names[setting_led_brightness_index]);
    app->model->led_max_brightness = setting_led_brightness_values[setting_led_brightness_index];

    // 5-volt pin
    item = variable_item_list_add(
        app->variable_item_list,
        setting_5v_config_label,
        COUNT_OF(setting_5v_names),
        led_tester_setting_5v_change,
        app);
    uint8_t setting_5v_index = 0;
    variable_item_set_current_value_index(item, setting_5v_index);
    variable_item_set_current_value_text(item, setting_5v_names[setting_5v_index]);
    app->model->enable_5v = setting_5v_values[setting_5v_index];
    if(app->model->enable_5v) {
        led_tester_5v_power_on();
    }

    view_set_previous_callback(
        variable_item_list_get_view(app->variable_item_list),
        led_tester_navigation_submenu_callback);
    view_dispatcher_add_view(
        app->view_dispatcher,
        LedTesterViewLeds,
        variable_item_list_get_view(app->variable_item_list));

    app->widget_about = widget_alloc();
    widget_add_text_scroll_element(
        app->widget_about,
        0,
        0,
        128,
        64,
        "Kuma LED Control\nVersion 1.0\nConnect WS2812B LED data\nwire to GPIO pin on Flipper.\n\nThe 3V3 pin has a 1200mA\nmax current (~4 watts). The\n5V pin has a 1000mA max\ncurrent (5 watts).\n\nauthors: @codeallnight and\nZ3BRO!\n\nhttps://discord.com/invite/NsjCvqwPAd\nhttps://youtube.com/@MrDerekJamison\n\n");
    view_set_previous_callback(
        widget_get_view(app->widget_about), led_tester_navigation_submenu_callback);
    view_dispatcher_add_view(
        app->view_dispatcher, LedTesterViewAbout, widget_get_view(app->widget_about));

    return app;
}

/**
 * @brief      Free the led tester application.
 * @details    This function frees the led tester application resources.
 * @param      app  The led tester application object.
*/
static void led_tester_app_free(LedTesterApp* app) {
    led_tester_stop_leds(app);
    view_dispatcher_remove_view(app->view_dispatcher, LedTesterViewAbout);
    widget_free(app->widget_about);
    view_dispatcher_remove_view(app->view_dispatcher, LedTesterViewLeds);
    variable_item_list_free(app->variable_item_list);
    view_dispatcher_remove_view(app->view_dispatcher, LedTesterViewSubmenu);
    submenu_free(app->submenu);
    view_dispatcher_free(app->view_dispatcher);
    furi_record_close(RECORD_GUI);
    free(app);
}

/**
 * @brief      Main function for led tester application.
 * @details    This function is the entry point for the led tester application.  It should be defined in
 *           application.fam as the entry_point setting.
 * @param      _p  Input parameter - unused
 * @return     0 - Success
*/
int32_t ws2812b_led_tester_app(void* _p) {
    UNUSED(_p);
    LedTesterApp* app = led_tester_app_alloc();
    view_dispatcher_run(app->view_dispatcher);
    led_tester_app_free(app);
    return 0;
}