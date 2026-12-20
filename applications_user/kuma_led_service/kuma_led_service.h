#pragma once

#include <furi.h>
#include <stdbool.h>
#include <stdint.h>

#define RECORD_KUMA_LED "kuma_led"

typedef FuriMessageQueue KumaLedService;

typedef enum {
    KumaLedCommandSetConfig,
    KumaLedCommandStart,
    KumaLedCommandStop,
    KumaLedCommandControllerEnter,
    KumaLedCommandGetConfig,
} KumaLedCommandType;

typedef struct {
    uint16_t led_count;
    uint8_t effect;
    uint8_t speed;
    uint8_t brightness;
    bool enable_5v;
} KumaLedConfig;

typedef struct {
    KumaLedCommandType type;
    KumaLedConfig config;
    FuriMessageQueue* reply_queue;
} KumaLedCommand;

static inline bool kuma_led_service_send(KumaLedService* service, const KumaLedCommand* command) {
    return service && furi_message_queue_put(service, command, 100) == FuriStatusOk;
}

static inline void kuma_led_service_set_config(
    KumaLedService* service,
    uint16_t led_count,
    uint8_t effect,
    uint8_t speed,
    uint8_t brightness,
    bool enable_5v) {
    KumaLedCommand command = {
        .type = KumaLedCommandSetConfig,
        .config = {
            .led_count = led_count,
            .effect = effect,
            .speed = speed,
            .brightness = brightness,
            .enable_5v = enable_5v,
        },
    };
    kuma_led_service_send(service, &command);
}

static inline void kuma_led_service_start(KumaLedService* service) {
    const KumaLedCommand command = {.type = KumaLedCommandStart};
    kuma_led_service_send(service, &command);
}

static inline void kuma_led_service_stop(KumaLedService* service) {
    const KumaLedCommand command = {.type = KumaLedCommandStop};
    kuma_led_service_send(service, &command);
}

static inline void kuma_led_service_controller_enter(KumaLedService* service) {
    const KumaLedCommand command = {.type = KumaLedCommandControllerEnter};
    kuma_led_service_send(service, &command);
}

static inline void kuma_led_service_get_config(
    KumaLedService* service,
    uint16_t* led_count,
    uint8_t* effect,
    uint8_t* speed,
    uint8_t* brightness,
    bool* enable_5v) {
    if(!service) return;
    FuriMessageQueue* reply = furi_message_queue_alloc(1, sizeof(KumaLedConfig));
    if(!reply) return;
    const KumaLedCommand command = {
        .type = KumaLedCommandGetConfig,
        .reply_queue = reply,
    };
    KumaLedConfig config = {0};
    if(kuma_led_service_send(service, &command) &&
       furi_message_queue_get(reply, &config, 500) == FuriStatusOk) {
        if(led_count) *led_count = config.led_count;
        if(effect) *effect = config.effect;
        if(speed) *speed = config.speed;
        if(brightness) *brightness = config.brightness;
        if(enable_5v) *enable_5v = config.enable_5v;
    }
    furi_message_queue_free(reply);
}
