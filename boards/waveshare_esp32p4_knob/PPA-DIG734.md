# PPA-Patch (DIG-734)

Ändert eine Funktion des PPA-Treibers von ESP-IDF v6.1.1 (`components/esp_driver_ppa/src/ppa_srm.c`,
Apache-2.0, Espressif): `ppa_srm_transaction_on_picked` schaltet die Makroblock-Reihenfolge der PPA
immer ab, statt nur, wenn die Rechnung von ESP-IDF einen zu kleinen Restblock vorhersagt.

Umsetzung: `CMakeLists.txt` dieses Boards liest beim Konfigurieren das Original aus dem installierten
ESP-IDF, prüft die Prüfsumme, ändert drei Stellen und übersetzt das Ergebnis als `sk_ppa_srm.c`. Die
geänderte Funktion heißt `__wrap_ppa_srm_transaction_on_picked`; der Linker (`--wrap`) leitet den Aufruf
des Treibers dorthin um. Der übrige Treiber bleibt unverändert.

## Warum

Mit gedrehtem Bild (Einstellung „Ausrichtung“ ≠ 0°) dreht `esp_lvgl_adapter` jede gezeichnete Fläche per
PPA, bevor sie in den Bildpuffer kommt (`rotate_copy_region`, Modus BLOCKING). Nach 1–2 Minuten Bedienung
blieb eine dieser Drehungen für immer stehen: Der 2D-DMA meldete nie „fertig“, der LVGL-Task wartete
ewig, das Bild fror ein.

Ursache ist ein Hardwarefehler des ESP32-P4 (bei Espressif „DIG-734“): Die PPA liefert ihr Ergebnis in
Makroblöcken (16×16 bzw. 32×32 Pixel). Ist der letzte Restblock kleiner als das FIFO des DMA
(12 × 128 Bit), zählt der DMA ihn nicht mit und wartet ewig auf die fehlenden Daten.

ESP-IDF umgeht das, indem es die Makroblock-Reihenfolge abschaltet („bypass mb order“) – aber nur, wenn
seine Rechnung einen solchen kleinen Restblock vorhersagt. Bei uns trat der Hänger trotzdem auf, die
Rechnung erwischt also nicht alle Fälle. Der Hersteller des Adapters liefert dafür einen Patch mit
(`managed_components/espressif__esp_lvgl_adapter/0001-bugfix-ppa-…patch`, für ein älteres ESP-IDF):
die Reihenfolge **immer** umgehen. Genau das macht KnobCore.

## Neue ESP-IDF-Version

Weicht die Prüfsumme des Originals ab, bricht der Bau ab. Dann:

1. Prüfen, ob ESP-IDF den Fehler inzwischen behebt. Wenn ja: den Block in `CMakeLists.txt` löschen.
2. Sonst prüfen, ob die drei ersetzten Stellen noch passen, und die Prüfsumme anpassen
   (`shasum -a 256 $IDF_PATH/components/esp_driver_ppa/src/ppa_srm.c`).
