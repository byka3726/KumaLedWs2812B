#pragma once

#include <stdbool.h>
#include <stdint.h>

#define RECORD_KUMA_LED "kuma_led"

typedef struct KumaLedService KumaLedService;

void kuma_led_service_set_config(
    KumaLedService* service,
    uint16_t led_count,
    uint8_t effect,
    uint8_t speed,
    uint8_t brightness,
    bool enable_5v);

void kuma_led_service_start(KumaLedService* service);
void kuma_led_service_stop(KumaLedService* service);

void kuma_led_service_controller_enter(KumaLedService* service);

void kuma_led_service_get_config(
    KumaLedService* service,
    uint16_t* led_count,
    uint8_t* effect,
    uint8_t* speed,
    uint8_t* brightness,
    bool* enable_5v);
