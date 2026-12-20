# KnobCore

Gemeinsamer Kern für Firmware auf dem **Waveshare ESP32-P4-Knob-Touch-AMOLED-1.75** (rundes 466×466-AMOLED,
Drehring, Touch, Akku): Board, Display, Touch, Drehring, Gehäusetaste, Akku, WLAN mit Einrichtung übers Handy,
Updates über WLAN (OTA) und der Rahmen der Oberfläche (Standby mit Uhr, Helligkeit, Hinweise, Einstellungen,
UI-Bausteine für den runden Bildschirm, LVGL 9).

> **Status: in Vorbereitung.** Der Code entsteht gerade in [SoKnob](https://github.com/timo-g/SoKnob) und zieht
> nach dem Umbau hierher um.

## Wer nutzt KnobCore?

| Projekt | Was |
|---|---|
| [SoKnob](https://github.com/timo-g/SoKnob) | Fernbedienung für Sonos-Lautsprecher (eine App: Musik) |
| [HomeKnob](https://github.com/timo-g/HomeKnob) | Smarthome-Steuerung mit mehreren Apps, umgeschaltet mit der Gehäusetaste |

Beide binden KnobCore über den Komponenten-Manager von ESP-IDF ein (`idf_component.yml`, Quelle `git:`),
Releases mit fester Version, Entwicklung mit `main`. Ein Fix in KnobCore gilt damit für alle Projekte.

## Aufbau (geplant)

| Ordner | Was |
|---|---|
| `components/knob_board/` | Board-Unterstützung; je Gerät ein Ordner unter `boards/`, Auswahl per Kconfig |
| `components/knob_shell/` | Rahmen: Takt, Standby, Helligkeit, Akku, Hinweise, Einstellungsspeicher, Modul-Schnittstelle |
| `components/knob_kit/` | UI-Bausteine: Glas-Design, Listen, Wertelisten, Schriften, Symbole |
| `components/knob_setup/` | WLAN-Einrichtung übers Handy, Updates über WLAN |
| `sim/` | PC-Simulator (SDL) und Host-Tests |

Apps sind Module (`ui_module.h`): Der Rahmen treibt sie an (Takt, Drehring, Standby), die Gehäusetaste gehört
dem Rahmen.

## Lizenz

Apache License 2.0, siehe [LICENSE](LICENSE). Unabhängiges Hobbyprojekt, nicht von Waveshare.
