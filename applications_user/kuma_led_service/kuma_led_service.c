#include "kuma_led_service.h"

#include <furi.h>
#include <furi_hal.h>
#include <furi_hal_power.h>
#include "../../applications/services/loader/loader.h"

#include "led_driver.h"

#define TAG "KumaLedSrv"
#define KUMA_LED_MAX_COUNT 150U
#define KUMA_LED_FRAME_MS 250U
#define KUMA_LED_EFFECT_COUNT 16U

typedef struct {
    FuriMutex* mutex;
    FuriMessageQueue* queue;
    bool running;
    uint16_t led_count;
    uint8_t effect;
    uint8_t speed;
    uint8_t brightness;
    bool enable_5v;
    bool suspended;
    bool otg_owned;
    LedDriver* driver;
    bool config_dirty;
} KumaLedServiceState;

static void kuma_led_update_power(KumaLedServiceState* service, bool requested) {
    if(requested && !furi_hal_power_is_otg_enabled()) {
        for(uint8_t attempt = 0; attempt < 4; attempt++) {
            if(furi_hal_power_enable_otg()) {
                service->otg_owned = true;
                break;
            }
        }
    } else if(!requested && service->otg_owned) {
        furi_hal_power_disable_otg();
        service->otg_owned = false;
    }
}

static void kuma_led_release_driver(KumaLedServiceState* service) {
    if(service->driver) {
        // Clear the strip before releasing the timer and DMA channels.
        for(uint32_t i = 0; i < KUMA_LED_MAX_COUNT; i++) {
            led_driver_set_led(service->driver, i, 0);
        }
        led_driver_transmit(service->driver, true);
        // Hold the data line low long enough for the final clear frame to latch.
        furi_hal_gpio_write(&gpio_ext_pc3, false);
        furi_delay_us(80U);
        // Return C3 to a neutral state before another app can claim the GPIO.
        furi_hal_gpio_init(&gpio_ext_pc3, GpioModeAnalog, GpioPullNo, GpioSpeedLow);
        led_driver_free(service->driver);
        service->driver = NULL;
    }
    kuma_led_update_power(service, false);
}

static void kuma_led_loader_callback(const void* message, void* context) {
    furi_assert(context);
    KumaLedServiceState* service = context;
    const LoaderEvent* event = message;

    if(event->type == LoaderEventTypeApplicationBeforeLoad) {
        // Release TIM2 and DMA before another application can use RFID/digital signal features.
        furi_mutex_acquire(service->mutex, FuriWaitForever);
        service->suspended = true;
        kuma_led_release_driver(service);
        furi_mutex_release(service->mutex);
    } else if(event->type == LoaderEventTypeNoMoreAppsInQueue) {
        furi_mutex_acquire(service->mutex, FuriWaitForever);
        service->suspended = false;
        furi_mutex_release(service->mutex);
    }
}

static uint32_t kuma_led_color(uint8_t effect, uint32_t i, uint32_t count, uint32_t phase) {
    uint32_t c = 0;
    switch(effect) {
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
        c = ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
        break;
    }
    case 5: {
        uint32_t v = 32 + ((phase * 4) % 224);
        if(v > 128) v = 256 - v;
        c = (v << 16) | (v << 8) | v;
        break;
    }
    case 6: c = (i <= (phase % count)) ? 0x00A0FF : 0; break;
    case 7: c = ((i + phase) % 3 == 0) ? 0xFFFFFF : 0; break;
    case 8: c = ((i + phase) & 1) ? 0x00A0FF : 0xFF3000; break;
    case 9: {
        uint32_t pos = phase % (count > 1 ? (count - 1) * 2 : 1);
        if(pos >= count) pos = (count - 1) * 2 - pos;
        c = (i == pos) ? 0xFF0000 : 0;
        break;
    }
    case 10: c = (((i * 37 + phase * 19) % 23) == 0) ? 0xFFFFFF : 0x001040; break;
    case 11: {
        uint32_t v = 40 + ((phase * 7) % 180);
        if(v > 110) v = 220 - v;
        c = (v << 16) | ((v / 3) << 8);
        break;
    }
    case 12: {
        uint8_t v = (uint8_t)((i * 255 / count + phase * 2) & 255);
        c = ((uint32_t)v << 16) | ((uint32_t)(255 - v) << 8) | 0x40;
        break;
    }
    case 13: {
        uint32_t v = ((i + phase) % 6) * 42;
        if(v > 126) v = 252 - v;
        c = (v << 16) | (v << 8) | v;
        break;
    }
    case 14: {
        uint32_t head = phase % count;
        uint32_t distance = (head + count - i) % count;
        uint32_t v = distance < 4 ? 255 - distance * 60 : 0;
        c = (v << 16) | (v << 8) | v;
        break;
    }
    case 15: c = ((i + phase) % 8 < 4) ? 0xFF0000 : 0x0000FF; break;
    default: c = 0; break;
    }
    return c;
}

static void kuma_led_render(LedDriver* driver, const KumaLedConfig* config, uint32_t phase) {
    const uint32_t count = config->led_count ? config->led_count : 1;
    uint32_t safe_brightness = config->brightness;
    // Conservative software cap: about 300 mA at 60 mA/pixel full-white assumptions.
    // Actual strip current varies; an external regulated 5V supply is preferred.
    if(config->enable_5v) {
        const uint32_t power_limited_brightness = 500U / count;
        if(safe_brightness > power_limited_brightness) {
            safe_brightness = power_limited_brightness;
        }
    }
    for(uint32_t i = 0; i < KUMA_LED_MAX_COUNT; i++) {
        uint32_t color = i < count ? kuma_led_color(config->effect, i, count, phase) : 0;
        uint32_t br = safe_brightness;
        color = (((color >> 16) & 0xFF) * br / 100) << 16 |
                (((color >> 8) & 0xFF) * br / 100) << 8 |
                ((color & 0xFF) * br / 100);
        led_driver_set_led(driver, i, color);
    }
    led_driver_transmit(driver, true);
}

static void kuma_led_process_command(KumaLedServiceState* service, const KumaLedCommand* command) {
    switch(command->type) {
    case KumaLedCommandSetConfig:
        if(command->config.led_count >= 1 && command->config.led_count <= KUMA_LED_MAX_COUNT &&
           command->config.effect < KUMA_LED_EFFECT_COUNT && command->config.speed <= 3 &&
           command->config.brightness <= 100) {
            furi_mutex_acquire(service->mutex, FuriWaitForever);
            service->led_count = command->config.led_count;
            service->effect = command->config.effect;
            service->speed = command->config.speed;
            service->brightness = command->config.brightness;
            service->enable_5v = command->config.enable_5v;
            service->config_dirty = true;
            furi_mutex_release(service->mutex);
        }
        break;
    case KumaLedCommandStart:
        furi_mutex_acquire(service->mutex, FuriWaitForever);
        service->running = true;
        furi_mutex_release(service->mutex);
        break;
    case KumaLedCommandStop:
        furi_mutex_acquire(service->mutex, FuriWaitForever);
        service->running = false;
        furi_mutex_release(service->mutex);
        break;
    case KumaLedCommandControllerEnter:
        furi_mutex_acquire(service->mutex, FuriWaitForever);
        service->suspended = false;
        furi_mutex_release(service->mutex);
        break;
    case KumaLedCommandGetConfig:
        if(command->reply_queue) {
            KumaLedConfig config;
            furi_mutex_acquire(service->mutex, FuriWaitForever);
            config.led_count = service->led_count;
            config.effect = service->effect;
            config.speed = service->speed;
            config.brightness = service->brightness;
            config.enable_5v = service->enable_5v;
            furi_mutex_release(service->mutex);
            furi_message_queue_put(command->reply_queue, &config, 100);
        }
        break;
    default:
        break;
    }
}

int32_t kuma_led_service(void* context) {
    UNUSED(context);

    static KumaLedServiceState service = {
        .running = false,
        .led_count = 8,
        .effect = 0,
        .speed = 1,
        .brightness = 5,
        .enable_5v = false,
        .suspended = false,
        .otg_owned = false,
        .driver = NULL,
        .config_dirty = true,
    };
    service.mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    furi_check(service.mutex);
    service.queue = furi_message_queue_alloc(8, sizeof(KumaLedCommand));
    furi_check(service.queue);
    furi_record_create(RECORD_KUMA_LED, service.queue);

    Loader* loader = furi_record_open(RECORD_LOADER);
    furi_pubsub_subscribe(loader_get_pubsub(loader), kuma_led_loader_callback, &service);

    uint32_t phase = 0;
    bool was_running = false;

    FURI_LOG_I(TAG, "WS2812B service ready on C3");

    for(;;) {
        KumaLedCommand command;
        while(furi_message_queue_get(service.queue, &command, 0) == FuriStatusOk) {
            kuma_led_process_command(&service, &command);
        }

        furi_mutex_acquire(service.mutex, FuriWaitForever);
        const bool active = service.running && !service.suspended;

        if(active) {
            if(!service.driver) {
                service.driver = led_driver_alloc(KUMA_LED_MAX_COUNT, &gpio_ext_pc3);
                if(!service.driver) {
                    FURI_LOG_E(TAG, "LED driver allocation failed");
                } else {
                    was_running = false;
                }
            }

            if(service.driver) {
                kuma_led_update_power(&service, service.enable_5v);
                KumaLedConfig config = {
                    .led_count = service.led_count,
                    .effect = service.effect,
                    .speed = service.speed,
                    .brightness = service.brightness,
                    .enable_5v = service.enable_5v,
                };
                if(config.speed > 0) phase += config.speed;
                if(!was_running || config.speed > 0 || service.config_dirty) {
                    kuma_led_render(service.driver, &config, phase);
                    service.config_dirty = false;
                }
                was_running = true;
            }
        } else {
            kuma_led_release_driver(&service);
            was_running = false;
        }
        furi_mutex_release(service.mutex);

        furi_delay_ms(KUMA_LED_FRAME_MS);
    }

    return 0;
}

