# Meteo visibile e testo WEATHER/PITCH — 29/12/2026

Ambito: **carriera offline 2026/27**. Nessuna modifica a stadi, clima per paese, modificatori di gioco, quick sim, salvataggi o replay.

## Implementazione finale

- Pioggia e neve visibili in partita, dal primo frame del campo.
- Testo in prepartita, sopra il titolo della competizione:
  `WEATHER: ...   PITCH: ...`.
- La condizione del terreno viene scelta prima della presentazione prepartita, così la riga descrive il terreno che verrà usato al fischio d'inizio. La scelta viene consumata da `StartMatchSequence`; non viene ripetuta.
- Nessuna sospensione del meteo durante la panoramica iniziale o in altre fasi.

## Metodo di disegno (riferimento: pitch-weather di C4ppy77)

La versione finale segue il metodo della mod di riferimento:

- il meteo viene disegnato con **una sola chiamata `SDL_RenderGeometry`** nel render target SDL corrente;
- viene disegnato dopo il frame/HUD del gioco e prima della presentazione;
- nessun compositing per pixel in CPU, nessun buffer ombra, nessuna copia RGBA aggiuntiva;
- nessun velo a schermo intero: era la parte più pesante durante i movimenti di camera;
- clock di animazione basato su `SDL_GetTicks64()`, come nella mod;
- il seme è visivo e non usa il generatore casuale del gioco.

Il tentativo precedente usava un overlay CPU pixel-per-pixel con maschera dei menu. La documentazione della mod avverte che un livello separato a schermo intero è molto più pesante e può costare una parte consistente dei fotogrammi: quel percorso è stato rimosso. Anche il velo trasparente a schermo intero è stato eliminato.

## Mappatura delle sette condizioni

| Tipo SWOS | WEATHER | PITCH | Precipitazione |
|---|---|---|---|
| 0 frozen | SNOW | FROST | Neve |
| 1 muddy | HEAVY RAIN | MUDDY | Pioggia forte |
| 2 wet | RAIN | WET | Pioggia |
| 3 soft | LIGHT RAIN | SOFT | Pioggia leggera |
| 4 normal | CLEAR | PERFECT | Nessuna |
| 5 dry | CLEAR | DRY | Nessuna |
| 6 hard | CLEAR | HARD | Nessuna |

La densità della pioggia è fissa per tutta la partita. La pioggia leggera usa meno gocce e più corte della pioggia normale, ma con opacità e spessore maggiori per restare visibile sul verde scuro. La neve conserva i tre strati; sono stati ridotti i raggi dei fiocchi, soprattutto quelli vicini, senza rimuovere i fiocchi grandi.

## Panoramica iniziale della camera

Il movimento dal bordo campo al centro all'inizio della partita è il comportamento originale:

- `StartingMatch()` imposta `ST_STARTING_GAME`, ferma i giocatori e lascia il cronometro a zero;
- `MoveCamera()` usa il ramo originale `ST_STARTING_GAME`;
- il gioco resta in quello stato finché non viene premuto il tasto fire (CTRL o INVIO), poi passa al calcio d'inizio.

Il meteo non scrive stato partita, camera o input e non usa il generatore casuale. La pausa/attesa del fischio d'inizio è quindi indipendente dal meteo. Il display a 60 Hz con gioco a 50 Hz introduce inoltre il judder dichiarato dal renderer; non è un rallentamento del meteo.

## File principali

- `sorgenti/include/match_weather.h`
- `sorgenti/src/match_weather.c` — etichette, mappatura, disegno GPU.
- `sorgenti/src/platform_sdl.c` — chiamata del meteo dopo il frame/HUD, prima della presentazione.
- `sorgenti/src/game_init.c`, `sorgenti/src/highlight.c`, `sorgenti/src/game_loop.c` — scelta della condizione prima della presentazione e consumo al fischio d'inizio.
- `sorgenti/src/menu_system.c` — riga `WEATHER/PITCH` nella presentazione prepartita.
- `sorgenti/tests/test_match_weather.c` — test statico di etichette e ambito.
- `sorgenti/third_party/pitch-weather/LICENSE.txt` — licenza MIT dell'effetto di riferimento C4ppy77.

## Verifiche

- Build ufficiale tramite `AVVIA_SWOS.bat` in modalità solo compilazione: OK.
- Binario finale in root e `sorgenti/bin/SWOS.exe`: 18.445.127 byte, 29/12/2026 04:41:39, SHA-256 `461EEF5B8A425EFAD4AD534B65614167FCFF4E73B83A6D3C6DC651BE59398326`.
- Test statico `test_match_weather`: PASS per tutte le sette etichette, per i tipi di precipitazione e per l'ambito carriera 2026/27.
- Prove Windows reali in carriera Lazio–Mantova con condizione forzata: neve, pioggia forte, pioggia e pioggia leggera visibili; condizioni normal/dry/hard usate solo per verificare le etichette CLEAR e l'assenza di precipitazioni.
- Prova in finestra della build 04:41: pioggia leggera visibile e partita avviata con input `fire`; nessuna chiusura automatica quando il processo di prova resta in attesa.
- Gli screenshot del vecchio overlay CPU e quelli con velo non rappresentano più l'aspetto finale. L'evidenza finale è la build e le prove in finestra.

## Limiti

- Il clima per paese e mese non è stato introdotto.
- I modificatori tecnico/fisico e il quick-sim non sono stati toccati.
- Stadio, scala livelli, ombre e asset non sono stati modificati.
- Le condizioni CLEAR non hanno precipitazioni per definizione.
- Le copie temporanee di gioco usate per i test sono state rimosse.
