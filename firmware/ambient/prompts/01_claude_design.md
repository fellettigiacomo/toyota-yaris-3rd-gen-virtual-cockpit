# Prompt per Claude Design — schermata LED ambientali

> Allega anche: `firmware/sim/screenshot/screenshots/01_cockpit.png`,
> `03_efficiency.png` e `06_trip_summary.png` (lo stile attuale), e se lo hai
> il vecchio `Cockpit.dc.html`.

---

Progetta una nuova schermata per il cockpit digitale della mia Toyota Yaris
Hybrid: un display a striscia **640×172 px** montato sul cruscotto, UI scura,
font **Space Grotesk**. Ti allego gli screenshot delle schermate esistenti:
la nuova deve sembrare della stessa famiglia.

## A cosa serve

Controlla le strisce LED dell'abitacolo (40 LED, gestiti da WLED). Non fa
parte del ciclo normale delle schermate: si apre **tenendo premuto MODE** sul
volante, resta aperta pochi secondi e si chiude da sola. È un overlay a tutto
schermo: **niente velocità**, niente altre informazioni di guida.

## Interazione (tasti al volante, niente touch in guida)

- **Tasto aggancia (sopra)** → scena precedente
- **Tasto riaggancia (sotto)** → scena successiva
- **MODE breve** → chiude
- **Nessun tasto per 5 s** → chiude da sola
- La scena scelta si applica subito ai LED (anteprima dal vivo, ~300 ms dopo
  l'ultima pressione): non c'è un tasto di conferma.

L'elenco è circolare e ha un ordine fisso, quindi una metafora a **lista
verticale** (precedente sopra, corrente al centro, successiva sotto) si sposa
con i tasti su/giù.

## Le scene (nome a schermo, due colori dello sfondo)

| Nome | Colore 1 | Colore 2 | Cosa fanno i LED |
|---|---|---|---|
| RIVIERA (predefinita) | `#7BFBEC` | `#0081BE` | onde lente, palette spiaggia |
| VELVET DRIVE | `#5600FF` | `#FF0000` | onde lente, blu → viola → rosso |
| NORTHERN DRIVE | `#00C817` | `#01052D` | onde lente, aurora boreale |
| REDLINE | `#F20C08` | `#1A0000` | onde lente, rosso |
| SPECTRUM | `#FF0040` | `#4000FF` | arcobaleno che scorre |
| WARM GLOW | `#FF9329` | `#6B2E05` | bianco caldo fisso |
| OFF | `#1A1A1A` | `#000000` | LED spenti |

Il nome più lungo è "NORTHERN DRIVE" (14 caratteri). I nomi possono cambiare,
il layout deve reggere fino a ~16 caratteri maiuscoli.

## Cosa deve mostrare

1. **Il nome della scena corrente, grande e al centro.** È l'elemento
   principale: leggibile con un'occhiata.
2. **Lo sfondo rappresenta la scena**: un gradiente **statico** a due colori
   (quelli della tabella). Il testo bianco deve restare leggibile anche sui
   colori chiari (RIVIERA, WARM GLOW): prevedi una vignettatura scura o una
   fascia più scura dietro il nome.
3. **Scena precedente e successiva**, piccole e attenuate, per far capire che
   si scorre.
4. **Posizione nell'elenco** (es. puntini, o "3/7").
5. **Stato del collegamento coi LED**, discreto: collegato / ricerca / non
   risponde (un pallino o un'icona piccola, con tre stati).
6. **Luminosità notturna attiva** (scende quando accendo i fari): una piccola
   luna o simile, solo quando è attiva.
7. **Chiusura automatica**: un indicatore sottile che si consuma in 5 s e
   riparte a ogni pressione.
8. **OFF** deve avere un aspetto suo (sfondo quasi nero, nome attenuato).

## Vincoli tecnici (LVGL 8.3 su ESP32-S3, RGB565)

- **Niente animazioni dello sfondo** e niente immagini/bitmap: lo sfondo è un
  gradiente a **2 stop** (orizzontale, verticale o radiale semplice). Puoi
  sovrapporre al massimo un altro gradiente o rettangolo semitrasparente per
  la vignettatura.
- **Niente blur, niente ombre grandi**, niente trasparenze a più livelli
  sovrapposti: costano troppo al render.
- Transizioni tra scene **brevi e economiche**: spostamento e dissolvenza dei
  testi (≤ 200 ms), cambio di sfondo istantaneo o con dissolvenza breve.
- Font: Space Grotesk Medium / SemiBold / Bold, a dimensioni fisse (ogni
  dimensione è un font compilato a parte, quindi usane poche, 3–4 al massimo).
- Palette esistente da riusare per testi e indicatori: sfondo `#0A0B0D`, testo
  `#EAF1F5`, testo attenuato `#8F9CA3`, accento ciano `#00E5FF`, verde
  `#35D94B`, rosso `#E03A2F`, binario barre `#1A1B1D`.

## Cosa mi serve come consegna

Un file HTML con canvas 640×172 in px esatti, come il `Cockpit.dc.html` del
cockpit, con:

- le 7 scene (almeno RIVIERA, WARM GLOW, NORTHERN DRIVE e OFF in dettaglio);
- gli stati: collegamento ok / ricerca / non risponde; notte attiva;
- per ogni elemento: posizione e dimensioni in px, font e dimensione, colori
  esadecimali, opacità;
- la specifica delle transizioni (cosa si muove, di quanto, in quanti ms,
  con quale curva) e del timer di chiusura.
