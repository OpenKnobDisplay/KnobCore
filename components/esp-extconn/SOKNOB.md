# esp-extconn – Kopie für SoKnob

Grundlage: `espressif/esp-extconn` 0.4.0 aus der ESP-Komponenten-Registry (Apache-2.0, siehe `LICENSE.txt`),
Commit `bb907db96c389b31c4a1c28ac5dedc2a7154af84`. Eingebunden über `override_path` in
`main/idf_component.yml`.

Warum eine Kopie: Das Original kann den WLAN-Coprozessor nicht abschalten und wieder starten. SoKnob hält ihn
im Standby (Akkubetrieb, keine Musik im Raum) über seinen Enable-Pin stromlos und startet ihn beim Wecken
neu, ohne das Gerät neu zu starten.

Änderungen gegenüber 0.4.0 (alle mit „SoKnob“ kommentiert):

- `esp_extconn_power_off()` / `esp_extconn_restart()` (`include/esp_extconn.h`, `src/ext_boot.c`): Chip in
  den Reset halten bzw. wie beim Booten neu starten (Reset, SDIO neu erkennen, Firmware laden, starten).
  Während der Chip aus ist, hält der aufrufende Task die Bussperre, damit der Empfangs-Task nicht ständig
  Lesefehler meldet. Bis der Startbefehl gesendet ist, pausiert der Empfangs-Task (`esp_extconn_recv_hold`,
  `src/trans_recv.c`); sonst scheiterte der Startbefehl oft am ersten Versuch.
- `esp_extconn_restart()` gibt vor dem erneuten Erkennen den DMA-Puffer der Karte frei; sonst gingen je Neustart 512 Bytes
  interner RAM verloren.
- `esp_extconn_sdio_relink()` (`src/ext_sdio_adapter.c`): SDIO-Verbindung neu aufbauen und die Zähler für
  gesendete und empfangene Puffer zurücksetzen (die Gegenstelle zählt nach dem Reset wieder ab 0).
- `esp_sip_reset()` (`src/esp_sip.c`): Folgenummern und Zustand für den erneuten Start zurücksetzen.
- `esp_sip_bootup()`: Semaphore und Zustand vor dem Senden des Startbefehls anlegen. Im Original danach;
  antwortete der Chip schneller, ging die Antwort verloren („bootup failed“ nach 10 s).
- `esp_sip_write_mem()`: ohne `vTaskDelay(1)` je 256-Byte-Block. Das Laden der Chip-Firmware dauert damit
  ~0,2 statt ~2,2 s.
- Empfangs- und Sende-Task (`src/trans_recv.c`, `src/trans_wifi.c`) laufen nach einem Busfehler weiter. Im Original verließen
  sie dabei ihre Task-Funktion (`ESP_RETURN_ON_FALSE`); ein FreeRTOS-Task darf das nicht, das Gerät stürzte ab (Sprung auf
  Adresse 0). Scheitert das Lesen 10 s lang durchgehend, startet das Gerät neu.

## Sende-Task beim Abschalten und Neustart anhalten

`esp_extconn_tx_hold()` (in `trans_recv.c`): `esp_extconn_power_off()` und `esp_extconn_restart()` halten
den WLAN-Sende-Task (`trans_wifi.c`) an; erst ein erfolgreicher Neustart gibt ihn frei. Pakete aus dieser
Zeit werden verworfen (als erledigt gemeldet), auch eines, das schon vor dem Abschalten an der Bussperre
wartete (Zähler `esp_extconn_tx_gen()`). Vorher ging so ein Paket nach dem Firmware-Download auf den Bus
und ließ den Startbefehl scheitern; danach meldete sich der Chip nicht mehr, bis das Gerät neu startete.
