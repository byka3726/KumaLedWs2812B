# Kuma LED Control 1.0

Based on Jamison Derek's WS2812B LED Tester source in flipper-zero-tutorials.

Features in this customization:
- Default GPIO: C3 / PC3
- GPIO selection: A7, A6, A4, B3, B2, C3
- LED count presets: 1, 5, 10, 15, 20, 30, 40, 50, 60, 75, 100, 125, 150
- Effects: Red, Green, Blue, White, Rainbow, Breathing, Color Wipe, Theater Chase
- Brightness and speed settings
- Original low-level WS2812B DMA driver retained

Build:
1. Copy this folder into `applications_user/kuma_led_control`.
2. From the Momentum firmware source root, run:
   `./fbt fap_kuma_led_control`
3. Find the generated FAP under `dist/f7-firmware-D/.` (exact output path depends on SDK build configuration).

Target: Flipper Zero-compatible Momentum SDK 87.0. This source has not been compiled in this environment; build and test on hardware before use.

Power note: Do not power a long LED strip from the Flipper GPIO supply. Use a suitable external 5V supply with common ground. Connect DATA to selected GPIO; default is PC3.
