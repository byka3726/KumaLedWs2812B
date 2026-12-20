#include "kuma_led_service.h"

#include <furi.h>
#include <furi_hal.h>
#include <furi_hal_power.h>

#include "led_driver.h"

#define TAG "KumaLedSrv"
#define KUMA_LED_MAX_COUNT 150U
#define KUMA_LED_FRAME_MS 250U
#define KUMA_LED_EFFECT_COUNT 16U

struct KumaLedService {
    FuriMutex* mutex;
    bool running;
    uint16_t led_count;
    uint8_t effect;
    uint8_t speed;
    uint8_t brightness;
    bool enable_5v;
};

typedef struct {
    bool running;
    uint16_t led_count;
    uint8_t effect;
    uint8_t speed;
    uint8_t brightness;
    bool enable_5v;
} KumaLedConfig;

static KumaLedConfig kuma_led_snapshot(KumaLedService* service) {
    KumaLedConfig config;
    furi_mutex_acquire(service->mutex, FuriWaitForever);
    config.running = service->running;
    config.led_count = service->led_count;
    config.effect = service->effect;
    config.speed = service->speed;
    config.brightness = service->brightness;
    config.enable_5v = service->enable_5v;
    furi_mutex_release(service->mutex);
    return config;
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
    for(uint32_t i = 0; i < KUMA_LED_MAX_COUNT; i++) {
        uint32_t color = i < count ? kuma_led_color(config->effect, i, count, phase) : 0;
        uint32_t br = config->brightness;
        color = (((color >> 16) & 0xFF) * br / 100) << 16 |
                (((color >> 8) & 0xFF) * br / 100) << 8 |
                ((color & 0xFF) * br / 100);
        led_driver_set_led(driver, i, color);
    }
    led_driver_transmit(driver, true);
}

static bool kuma_led_power_owned = false;

static void kuma_led_update_power(bool requested) {
    if(requested && !furi_hal_power_is_otg_enabled()) {
        for(uint8_t attempt = 0; attempt < 4; attempt++) {
            if(furi_hal_power_enable_otg()) {
                kuma_led_power_owned = true;
                break;
            }
        }
    } else if(!requested && kuma_led_power_owned) {
        furi_hal_power_disable_otg();
        kuma_led_power_owned = false;
    }
}

int32_t kuma_led_service(void* context) {
    UNUSED(context);

    static KumaLedService service = {
        .running = false,
        .led_count = 8,
        .effect = 0,
        .speed = 1,
        .brightness = 5,
        .enable_5v = false,
    };
    service.mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    furi_check(service.mutex);
    furi_record_create(RECORD_KUMA_LED, &service);

    const GpioPin* const data_pin = &gpio_ext_pc3;
    LedDriver* driver = NULL;
    uint32_t phase = 0;
    bool was_running = false;

    FURI_LOG_I(TAG, "WS2812B service ready on C3");

    for(;;) {
        KumaLedConfig config = kuma_led_snapshot(&service);

        if(config.running) {
            if(!driver) {
                driver = led_driver_alloc(KUMA_LED_MAX_COUNT, data_pin);
                if(!driver) {
                    FURI_LOG_E(TAG, "LED driver allocation failed");
                    furi_delay_ms(KUMA_LED_FRAME_MS);
                    continue;
                }
                was_running = false;
            }

            kuma_led_update_power(config.enable_5v);
            if(config.speed > 0) phase += config.speed;
            if(!was_running || config.speed > 0) {
                kuma_led_render(driver, &config, phase);
            }
            was_running = true;
        } else {
            kuma_led_update_power(false);
            if(driver) {
                KumaLedConfig off = config;
                off.led_count = KUMA_LED_MAX_COUNT;
                off.effect = 0;
                off.brightness = 0;
                kuma_led_render(driver, &off, phase);
                led_driver_free(driver);
                driver = NULL;
            }
            was_running = false;
        }

        furi_delay_ms(KUMA_LED_FRAME_MS);
    }

    return 0;
}

void kuma_led_service_set_config(
    KumaLedService* service,
    uint16_t led_count,
    uint8_t effect,
    uint8_t speed,
    uint8_t brightness,
    bool enable_5v) {
    furi_check(service);
    if(led_count < 1 || led_count > KUMA_LED_MAX_COUNT ||
       effect >= KUMA_LED_EFFECT_COUNT || speed > 3 || brightness > 100) {
        return;
    }
    furi_mutex_acquire(service->mutex, FuriWaitForever);
    service->led_count = led_count;
    service->effect = effect;
    service->speed = speed;
    service->brightness = brightness;
    service->enable_5v = enable_5v;
    furi_mutex_release(service->mutex);
}

void kuma_led_service_start(KumaLedService* service) {
    furi_check(service);
    furi_mutex_acquire(service->mutex, FuriWaitForever);
    service->running = true;
    furi_mutex_release(service->mutex);
}

void kuma_led_service_stop(KumaLedService* service) {
    furi_check(service);
    furi_mutex_acquire(service->mutex, FuriWaitForever);
    service->running = false;
    furi_mutex_release(service->mutex);
}
