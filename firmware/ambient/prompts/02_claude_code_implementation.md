# Prompt per Claude Code — integrare i LED ambientali nel cockpit

> Prima di incollarlo: compila i punti **[DA COMPILARE]** con i risultati delle
> prove in auto, e metti il file del design di Claude Design in
> `firmware/ambient/design/` (es. `AmbientLeds.dc.html`).

---

Integra il controllo dei LED ambientali nel firmware del cockpit
(`firmware/`, ESP32-S3, LVGL 8.3). Lavora sul branch
`claude/sleepy-davinci-qa75kf`. La parte di comunicazione è già scritta e
**provata su hardware reale**: va collegata al cockpit, non riscritta.

## Cosa esiste già (provato)

- `firmware/lib/ambient/` — libreria condivisa, senza LVGL:
  - `ambient_link.*`: ESP-NOW verso un WLED 16.0.1 di serie, fingendosi un
    telecomando WiZmote (pacchetto da 13 byte, primo byte `0x81`). Trova WLED
    cercando il suo AP (SSID `YARIS`): la scansione dà canale e MAC. Invio
    unicast, ritenta con lo stesso numero di sequenza fino alla conferma
    (WLED scarta un seq ripetuto), sonda da 1 byte all'avvio e ogni 10 s a
    riposo, ricerca di nuovo se WLED smette di rispondere. Per ogni tipo
    (scena / luminosità / grezzo) tiene solo l'ultimo comando. Task FreeRTOS
    proprio, chiamabile da qualunque task.
  - `ambient_control.*`: scena corrente (parte da quella predefinita, dove
    finisce anche la playlist di avvio di WLED), anteprima dopo 300 ms di
    quiete, giorno/notte dai fari con isteresi di 2,5 s, livello di luminosità
    mandato sempre una volta dopo 6 s dall'avvio (WLED si avvia al 50%),
    `farewell()` e `welcome()`.
  - `ambient_scenes.h`: **generato** da `firmware/ambient/scenes.json` con
    `python3 firmware/scripts/gen_ambient.py`, che genera anche
    `firmware/ambient/wled/remote.json`. Non modificarlo a mano.
- `firmware/bench/ambient-c3/`: ESP32-C3 Super Mini che usa la stessa
  libreria (tasto BOOT + comandi seriali). È l'esempio di integrazione.
- `firmware/ambient/README.md`: codici, configurazione di WLED.

Provato dal C3 verso il WLED vero, verificando ogni volta `/json/state` di
WLED: tutte le scene (preset 2–7), OFF e riaccensione, notte (bri 89) e
giorno (bri 217) dopo 2,5 s, benvenuto (playlist 20: Launch Sequence 5 s poi
Riviera) e saluto (playlist 21: Farewell Scan poi Fade Out). La luminosità
mandata a 6 s **non** interrompe la playlist di benvenuto. Un codice non
mappato non fa nulla. Ogni comando confermato al primo tentativo, 1–5 ms.
A casa WLED era sul canale 1 (quello del router), in auto sarà sul 6: la
ricerca per SSID copre entrambi i casi.

WLED è già configurato: ESP-NOW attivo, `remote.json` caricato, preset senza
luminosità. Manca solo **il MAC del cockpit nei Linked MACs** di WLED: il
cockpit lo stampa all'avvio (`[ambient] this board: ...`); va aggiunto
lasciando quelli esistenti (`f22b63891db4`, `188b0e923644`).

## Cosa fare

### 1. Tasti al volante: eventi breve/lungo, On Hook e Off Hook separati
`firmware/src/steering_buttons.*` oggi distingue solo `Mode` e `Other`.

- Soglie misurate in auto (mV sul GPIO4, partitore 10k + 1k come da
  `steering_buttons.h`):
  - riposo: **~2906 mV**
  - MODE: **~90–117 mV**
  - tasto sopra (aggancia, "su"): **~223–257 mV**
  - tasto sotto (riaggancia, "giù"): **~468–474 mV**
  (misurati il 2026-12-04, più pressioni per tasto; soglie a metà provate in
  auto: MODE < 160, sopra < 350, sotto < 1700, riposo sopra.)
  Metti le soglie a metà strada tra livelli vicini.
- Eventi: `ModeShort`, `ModeLong`, `HookUpShort`, `HookDownShort` (lunghi dei
  tasti telefono non servono per ora). Il lungo (~700 ms) scatta mentre il
  tasto è ancora premuto; il breve al rilascio. Così il cambio schermata con
  MODE breve arriva ~100–150 ms dopo il rilascio invece che alla pressione:
  è voluto, è l'unico modo per non cambiare schermata prima di aprire i LED.
- Resta tutto nel task di campionamento esistente (vedi `app_config.h`, il
  motivo per cui non è nel loop della UI).

### 2. Collegare la libreria al cockpit
- `AmbientLink::begin("YARIS")` e `AmbientControl::begin()` all'avvio
  (`main.cpp`); `AmbientControl::tick()` da `AppUi::update()`.
- Core e priorità: CAN RX è sul core 1 a priorità 20 e non va mai disturbato,
  LVGL è sul core 0. Il task `ambient` oggi è creato senza core fisso
  (`xTaskCreate`, priorità 3): sull'S3 fissalo con una costante in
  `app_config.h`, come gli altri task, e motiva la scelta. Il task WiFi di
  Arduino gira sul core 0 insieme a LVGL: misura che le transizioni tra
  schermate restino fluide con il WiFi attivo.
- Controlla la RAM interna libera (`heap_caps_get_free_size(MALLOC_CAP_INTERNAL)`)
  con il WiFi avviato e i buffer DMA del display allocati, e stampala al boot.
- La CAN resta in sola ascolto: ESP-NOW è un canale radio separato.
- ADC: il GPIO4 è su ADC1, compatibile col WiFi (ADC2 no).
- Il `WiFi.setTxPower(8.5 dBm)` del C3 serve solo per l'antenna dei C3 Super
  Mini: sull'S3 lascia il default.

### 3. Fari → luminosità (LED e display)
- `0x622 LIGHT_STALK` (vedi `dbc/toyota_yaris_xp130_reversed.dbc`): risultati
  del dump in auto (2026-12-04): posizione = bit 28, anabbaglianti = bit 29,
  abbaglianti = bit 30 (il lampeggio li accende uguale); il bit 15 cambia a
  ogni frame e va ignorato. Dettagli in `re/docs/signal_findings.md`.
  Considera "buio" = **anabbaglianti (bit 29)**: è acceso anche con gli
  abbaglianti; un lampeggio breve, qualunque bit tocchi, è filtrato
  dall'isteresi di 2,5 s. Le sole luci di posizione non contano.
- Aggiungi il campo a `VehicleState`, decodificalo in `can_decoder.cpp`,
  aggiorna DBC e `re/docs/decoded_signals_summary.md` (da "present" a
  "confirmed", con l'evidenza).
- Passa il segnale ad `AmbientControl::setHeadlights()`.
- Retroilluminazione del display: oggi è fissa al massimo
  (`digitalWrite(PIN_LCD_BACKLIGHT, HIGH)` in `display_driver.cpp`). Passa a
  PWM (c'è già `src/lcd_bl_bsp/`) e abbassala di notte seguendo
  `AmbientControl::night()`, con una dissolvenza.
- Il guidatore non accende i fari di giorno e la levetta non ha AUTO: fari
  accesi = buio è un'assunzione valida per questa auto.

### 4. Saluto allo spegnimento
In `app_ui.cpp` lo spegnimento dell'auto è già rilevato (`kCarOffMs`, trip
summary). Manda `AmbientControl::farewell()` una sola volta per ogni
spegnimento. I LED sono alimentati dalla USB della radio: se la presa si
spegne subito il saluto non si vedrà, ed è accettabile.

### 5. La schermata LED
Implementa il design in `firmware/ambient/design/` **[DA COMPILARE: nome
file]** come overlay, sul modello di `ui/summary_ui.*` (non entra nel ciclo
delle schermate).
- Si apre con `ModeLong`, da qualunque schermata. Mentre è aperta:
  aggancia = `AmbientControl::prev()`, riaggancia = `next()`, `ModeShort` la
  chiude, 5 s senza tasti la chiudono. Alla chiusura torna alla schermata di
  prima.
- Mentre è aperta, nessun tasto deve cambiare schermata.
- Priorità con gli altri overlay: lo splash di avvio vince (un tasto lo
  salta); il riepilogo di viaggio vince sull'apertura dei LED.
- Touch: un tap mentre è aperta = scena successiva; fuori resta com'è.
- Sfondo: gradiente a 2 colori da `AmbientScenes::kScenes[i].color1/2`.
  Abilita `LV_DITHER_GRADIENT` in `lv_conf.h` (a 16 bit un gradiente largo
  640 px fa bande) e verifica il costo.
- Stato del collegamento da `AmbientLink::status()`, notte da
  `AmbientControl::night()`.
- I font nuovi si generano con `firmware/scripts/gen_fonts.sh`.

### 6. Simulatore e documentazione
- `firmware/sim/`: aggiungi uno stub di `AmbientLink` (stampa i comandi) e
  i tasti per aprire/scorrere la schermata in `steering_buttons_sim.cpp`.
- Aggiungi gli screenshot della nuova schermata al tool in
  `firmware/sim/screenshot/` e al README principale (sezione Screens e
  Hardware).

## Verifica
- `pio run`, `pio run -e demo`, la build del simulatore, e la build del C3
  (`firmware/bench/ambient-c3`) che usa la stessa libreria.
- Flash sul cockpit; se sei sulla rete di casa, WLED risponde su
  `http://10.0.0.53/json/state`: usalo per verificare che ogni comando abbia
  effetto, come fatto col C3.
- Commit piccoli e descrittivi; niente push finché non te lo chiedo.
