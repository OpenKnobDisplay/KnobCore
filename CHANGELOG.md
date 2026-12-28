# Changelog

All notable changes to KnobCore are listed here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and versions follow
[Semantic Versioning](https://semver.org/).

## [Unreleased]

## [0.4.0] – 2026-12-28

### Added
- Laying the palm on the display sends the knob to standby at once, and a hand on the display no longer triggers taps or swipes
  (setting "Palm: standby", on by default).
- Setting "Tap to wake (battery)": when off, the touch chip sleeps while the display is off on battery. Lifting, turning and the
  button still wake the knob.
- Settings, “Battery”: a rough estimate of the remaining time (based on the current settings and the daily use counted on
  the device) and, on USB, of the time until the battery is full.
- App picker: apps can bring a finished picture as icon (`icon_full`, `ui_apps_icon_image`, made from an SVG with
  `knobcore/tools/icon.py`). The settings app has a new icon: a fine glass gear on a glowing background.
- Start screen: a soft glow behind the dial grows with the progress and moves slowly, in the color of the app and two
  neighboring hues.
- App picker: turning the ring fast spins the carousel like a wheel of fortune; it rolls out and always stops on
  the next app.
  Turning back or touching the display stops it. Slow turning still moves one app per step.

### Removed
- "Dark at night (battery)": no longer needed, the display goes off by itself.

### Changed
- The estimates for remaining battery time and charging time calibrate themselves to the installed battery.
- On battery the display now goes completely off soon after the clock appeared ("Hide clock (battery)", 30 seconds by default,
  about one minute after the last use). From the dark display a tap shows the clock for 10 seconds and a second tap opens the
  app used last; lifting the knob, turning the ring or pressing the button leads straight to the app.
- Faster start: several preparation steps run per frame instead of one, so less time goes into drawing the start screen.

### Fixed
- A read or write error on the bus to the radio chip, for example when it did not come up at once after sleep, crashed and
  restarted the knob. It now carries on.
- When the knob was only lifted, the radio went off before the apps could sign off from the network. It now waits a moment.
- Waking up on battery: if the display does not start, the knob tries again up to three times instead of restarting at once.
- App picker: opening an app for the first time no longer stutters (the glass background was recomputed for every step of the
  accent colour fade).

## [0.3.0] – 2026-12-25

### Added
- Wi-Fi setup opens by itself when the saved network cannot be found, after about 12 seconds instead of 90, and the
  display says why. Only while the knob is in use: in standby the display stays off, and a setup nobody uses closes again.
  "Cancel" keeps it closed until the network was back.
- Clock brightness is now set separately for USB and battery, like the clock itself. The present value applies to both.

### Changed
- App switcher: one short press of the side button leads from an app to the clock and from the clock back to the app used
  last; two short presses open the app picker, and lead from there back to the app.
- Automatic power-off on battery is off by default, and a time saved by earlier versions is not kept: asleep the knob draws
  little, and switched off it shows no clock. It can still be chosen in the settings.
- A press right after picking the knob up no longer sends it back to standby.
- Setup page: networks are searched in the background, channel by channel, and the list fills while the search runs.
  "Search again" can be tapped at any time.
- While the Wi-Fi setup is open the display stays on for 2 minutes, enough to fetch the phone and scan the code.
- Updates are looked for once a day while the knob is in use, no longer only after a restart: with the processor sleep it
  runs for weeks.
- `sk_net_driver_t.scan` now searches in parts; `sk_net_scan()` returns at once. New `sk_net_rescan()`, `sk_net_present()`.

### Fixed
- Setup page showed no networks for up to 30 seconds: a search that failed because the radio was busy counted as "none".
- Leaving messages of the Wi-Fi driver counted as failed attempts and made the pauses between attempts longer.
- "Cancel" could be followed by the setup opening again right away.
- Unplugging USB could turn the display off at once, because the shorter time for battery had already passed.
- The warning "Battery almost empty" was lost when the level was reached in standby; it now appears on waking.
- Only picked up, the knob goes back to standby after 10 seconds even while an app waits for its server.
- Going to standby could show the clock at full brightness for a moment before the picture faded out.
- On battery an open hotspot kept the radio on in standby.
- With a rotated display the standby clock appeared upside down (or sideways) for a moment when waking up.

## [0.2.0] – 2026-12-24

### Added
- `sk_netwait.h`: shared rule for the seconds after waking until the network is back. Apps keep showing the last state,
  collect input and send the latest value once connected; `ui_toast_unsent()` tells when that did not work out.
- Processor sleep in standby on battery: once the radio is off, the processor sleeps and the display shows the clock from
  its own memory. It wakes once a minute, and at once for the ring, touch, the button or lifting. Kconfig option
  `SOKNOB_SLEEP_STANDBY` (on by default).
- Setting "Dark at night (battery)": between the chosen hours (default 11 pm to 6 am) the display stays off in standby
  instead of showing the clock. `sk_night.h` holds the rule.
- `ui_arc_text_create()` / `ui_arc_text_set()`: text along the round edge with even letter spacing.

### Changed
- The time until sleep is now set separately for battery (new, default 30 seconds, dimmed after 15) and USB (5 minutes).
- On battery the radio turns off 5 seconds after going to standby instead of 30.
- Automatic power-off on battery: never, 1, 4, 12 or 24 hours, default 12 hours. Shorter times saved by earlier versions
  become 12 hours; asleep the knob draws little, so switching off early no longer pays.
- Both standby clocks have a power-saving look on battery: warm white with the same luminance but far less blue, an
  outlined hour hand, no minute dots, no leading zero. Size and brightness stay; on USB nothing changes.
- Faster reconnect after standby: the knob uses its last IP address at once while the router confirms it, and keeps the
  derived WPA2 key in RAM (never in flash, wiped when the Wi-Fi changes).
- On battery the radio now also turns off in standby while music is playing. The automatic power-off then counts too.
- Calmer waking from the standby clock: the clock dims, the app appears in the dark and then fades in, all through the
  panel brightness. Before, the clock became bright first and then jumped to the app.
- Picked up but not used: on battery the knob returns to standby after 10 seconds and turns the radio off right away.

### Fixed
- A new accent colour now reaches the arcs shown while editing a setting, the buttons of the classic design and the
  loading circle at once; they kept the old colour until the next restart.
- Every radio restart after standby lost 512 bytes of internal RAM.

## [0.1.0] – 2026-12-22

First tagged version, used by SoKnob, HomeKnob and KnobOS. The apps now use a fixed version instead of `main`.

### Added
- Repository set up (README, license, changelog).
- Core taken over from SoKnob with its history: UI shell, widgets, glass design, settings store,
  value lists, standby, module interface (`knobcore/`), Wi-Fi setup and update logic, languages with
  their own catalog, time and address helpers.
- Board component for the Waveshare ESP32-P4 Knob (`boards/waveshare_esp32p4_knob`) with
  `knob_start()`, and the patched esp-extconn copy (`components/esp-extconn`).
- App switcher (`ui_apps`) for firmware with several apps, with splash screen and Settings app.
- Header: offset `dy` for apps that need it lower; with more than 8 pages the dots show a window that follows
  the current page (smaller dots at the edge when more pages follow).
- Module hook `keep_on()`: no dimming or standby while an app waits for something (at most 10 minutes).
- `ui_glass_place_frost()`: glass over a fixed frost, so an app can keep one ready surface per colour.
- Waking from the standby clock fades the clock out over the app instead of cutting.
- `ui_img_to_rgb565_fine()`: RGB565 conversion with error diffusion for smoother dark gradients.
- `ui_img_upscale_rgb565_fine()`: enlarge a small gradient, dim it and convert it to RGB565 in one pass.
- Start screen with progress (`ui_start`): a module names its wordmark (`start`) and prepares its surfaces step by
  step (`warm`) while it is shown. The app switcher uses it too and prepares all apps.
- `ui_wake_turn()`: waking with the ring, for modules. The whole turn only wakes; the ring changes something again
  once it has rested. The app switcher uses it for the app picker and Settings, which did not wake before.

### Changed
- Glass surfaces render more than twice as fast on the device (tables instead of powers and exponentials per
  pixel), the picture stays the same.
- Glass cards, menus and buttons use the accent colour the screen is heading to, so they are rendered once
  instead of in every frame of a colour change; a glass source can declare its frosts as stable
  (`ui_glass_source_t.stable`), then cards rendered before stay valid when that background returns.
- The battery icon sits at the bottom centre, inside every ring, and shows only for a few seconds after
  start and after waking (always when low).
- Settings: "Wi-Fi" shows the device's IP address while connected.
- The standby clock wanders by at most 1 pixel per minute (burn-in protection) instead of jumping up to
  7 pixels.
- The board fixes the PPA freeze with a rotated screen (ESP32-P4 erratum DIG-734) itself, without
  replacing the ESP-IDF driver (`PPA-DIG734.md`).
- Translations: under ESP-IDF the core picks up the `lang/` folder of every component; on the PC,
  `knob_add_lang()` registers an app's catalog.
- Glass design without a cover: menus get a soft, dark backdrop in the accent color (two light spots
  instead of a plain gradient); glass cards refract it.
- App picker is a carousel: the selected app sits large in the middle with its name, its neighbours small on
  either side. Turning or swiping moves on, after the last app comes the first; tapping opens. Dots show the
  position. This replaces the circle of icons and the ball at the rim.
- Settings app: glass backdrop like the app menus; swipe right goes back (sub-page → overview → app
  picker), swiping up or down scrolls the list.

### Changed
- App icons: glass discs in the app's colour (`ui_module_t.color`) with a white symbol; `icon()` asks
  `ui_apps_icon_on_glass()`. In the classic design a dark disc with a light gradient and a fine bright rim.

### Fixed
- Wi-Fi starts reliably with several apps: until its driver is up, the user interface leaves more internal memory free.
- Side-button menu: no third entry beyond the list, app icon instead of initials, hint line not cut off.
- Turning the ring now always brightens a dimmed display, whichever app is in front (before, only apps
  that did it themselves, e.g. not the app picker).
