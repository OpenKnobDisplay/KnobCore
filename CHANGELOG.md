# Changelog

All notable changes to KnobCore are listed here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and versions follow
[Semantic Versioning](https://semver.org/).

## [Unreleased]

### Added
- Repository set up (README, license, changelog).
- Core taken over from SoKnob with its history: UI shell, widgets, glass design, settings store,
  value lists, standby, module interface (`knobcore/`), Wi-Fi setup and update logic, languages with
  their own catalog, time and address helpers.
- Board component for the Waveshare ESP32-P4 Knob (`boards/waveshare_esp32p4_knob`) with
  `knob_start()`, and the patched esp-extconn copy (`components/esp-extconn`).
- App switcher (`ui_apps`) for firmware with several apps, with splash screen and Settings app.
- The board fixes the PPA freeze with a rotated screen (ESP32-P4 erratum DIG-734) itself, without
  replacing the ESP-IDF driver (`PPA-DIG734.md`).
- Translations: under ESP-IDF the core picks up the `lang/` folder of every component; on the PC,
  `knob_add_lang()` registers an app's catalog.

### Fixed
- Side-button menu: no third entry beyond the list, app icon instead of initials, hint line not cut off.
- Turning the ring now always brightens a dimmed display, whichever app is in front (before, only apps
  that did it themselves, e.g. not the app picker).
