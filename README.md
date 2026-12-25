# KnobCore

Gemeinsamer Kern für Firmware auf dem **Waveshare ESP32-P4-Knob-Touch-AMOLED-1.75** (rundes 466×466-AMOLED,
Drehring, Touch, Akku): Board, Display, Touch, Drehring, Gehäusetaste, Akku, WLAN mit Einrichtung übers Handy,
Updates über WLAN (OTA) und der Rahmen der Oberfläche (Standby mit Uhr, Helligkeit, Hinweise, Einstellungen,
UI-Bausteine für den runden Bildschirm mit Glas-Design, LVGL 9).

> **Status: 0.x.** Die Schnittstellen können sich noch ändern; Apps binden deshalb eine feste Version ein
> (siehe [Versionen](#versionen)).

## Wer nutzt KnobCore?

| Projekt | Was |
|---|---|
| [SoKnob](https://github.com/OpenKnobDisplay/SoKnob) | Fernbedienung für Sonos-Lautsprecher (eine App) |
| [HomeKnob](https://github.com/OpenKnobDisplay/HomeKnob) | Smarthome-Steuerung über ioBroker |
| [KnobOS](https://github.com/OpenKnobDisplay/KnobOS) | Firmware mit mehreren Apps, umgeschaltet mit der Gehäusetaste |

Ein Fix in KnobCore gilt damit für alle Projekte.

## Aufbau

| Ordner | Was |
|---|---|
| `knobcore/` | Der Kern als ESP-IDF-Komponente, plattformunabhängig (auch im PC-Simulator): `ui/` Rahmen, Bausteine, Glas, Wertelisten, Einstellungsspeicher, Standby, Modul-Schnittstelle; `setup/` WLAN-Einrichtung und Update-Logik; `i18n/` Sprachen mit eigenem Katalog `lang/`; `base/` Zeit und Adressen; `fonts/` Inter; `tools/i18n.py` |
| `boards/waveshare_esp32p4_knob/` | Das Gerät (nur ESP-IDF): Display und Touch, Drehring, Taste, Lagesensor, Akku (AXP2101), Takt und Energiesparen, WLAN über den Funk-Coprozessor, Update über WLAN, NVS, Uhrzeit, `knob_start()`; menuconfig-Menü „KnobCore“ |
| `components/esp-extconn/` | angepasste Kopie von Espressifs esp-extconn (Funk-Coprozessor ganz aus im Standby) |

Weitere Geräte bekommen je einen Ordner unter `boards/`.

## Eine App einbinden

Eine App ist ein Modul (`knobcore/ui/include/ui_module.h`): eine Tabelle von Funktionen für Aufbau, Takt,
Drehring, Schlafen und Wecken. Der Rahmen treibt sie an; die Gehäusetaste gehört dem Rahmen.

**Gerät (ESP-IDF):** In `main/idf_component.yml` der App nur das Board eintragen; Kern und esp-extconn kommen
mit:

```yaml
dependencies:
  timo-g/waveshare_esp32p4_knob:
    git: https://github.com/OpenKnobDisplay/KnobCore.git
    path: boards/waveshare_esp32p4_knob
    version: v0.3.0      # fester Stand, siehe „Versionen“
```

`idf.py` lädt das beim Bauen nach `managed_components/` und hält den genauen Stand in `dependencies.lock`
fest. Neuen Stand holen: Version hochsetzen, dann `idf.py update-dependencies`. `app_main()` ruft dann nur `knob_start()` auf
(`knob_main.h`) mit dem Modul, dem Namen und dem eigenen Start der App.

**PC (Simulator, Tests):** mit CMake `FetchContent` (`SOURCE_SUBDIR knobcore`); das liefert die
Bibliotheken `knob_base`, `knob_i18n`, `knob_setup` und mit LVGL `knob_ui`. Übersetzungen einer App meldet
`knob_add_lang(<ordner>)` an (oder vorab `KNOB_APP_LANG_DIR`); unter ESP-IDF findet der Kern den Ordner
`lang/` jeder Komponente von selbst.

**Lokal am Kern entwickeln:** Die Umgebungsvariable `KNOBCORE_PATH` auf diese Arbeitskopie setzen. Die App
nimmt dann (bei SoKnob eingebaut) die lokalen Komponenten statt der von GitHub.

## Versionen

Jeder Stand für die Apps bekommt einen Tag (`v0.3.0`), die Änderungen stehen im [CHANGELOG](CHANGELOG.md).
Auf `main` wird weiterentwickelt; Apps wechseln erst, wenn sie ihre Version hochsetzen.

- Mittlere Zahl (0.1 → 0.2): Eine Schnittstelle hat sich geändert, Apps müssen angepasst werden.
- Letzte Zahl (0.1.0 → 0.1.1): Fehlerbehebungen und Ergänzungen, Apps bauen unverändert weiter.

Neue Version: In `boards/waveshare_esp32p4_knob/idf_component.yml` beide Angaben `version: v…` auf den neuen
Tag setzen (Kern und esp-extconn kommen so aus demselben Stand), CHANGELOG-Überschrift setzen, committen,
`git tag -a vX.Y.Z`. In jeder App dann `main/idf_component.yml` und `KNOBCORE_GIT_TAG` (CMake) gleich setzen.
KnobOS und die Apps darin brauchen dieselbe Version.

## Sprachen

Quelltext ist Deutsch (`TR("…")`, in Tabellen `N_("…")`). Die Texte des Kerns stehen in `knobcore/lang/`,
die der App in ihrem eigenen Katalog; beim Bauen werden beide zusammengeführt. Pflegen:

```bash
python3 knobcore/tools/i18n.py core update
```

## Lizenz

Apache License 2.0, siehe [LICENSE](LICENSE). Schrift Inter: SIL Open Font License 1.1
(`knobcore/fonts/OFL.txt`). esp-extconn: Apache-2.0, Espressif (geändert, siehe
`components/esp-extconn/SOKNOB.md`); eine Funktion des PPA-Treibers von ESP-IDF: Apache-2.0, Espressif
(geändert, siehe `boards/waveshare_esp32p4_knob/PPA-DIG734.md`). Unabhängiges Hobbyprojekt, nicht von Waveshare oder Espressif.
