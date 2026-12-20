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
