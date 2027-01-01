# Mod di SWOS e funzioni non ancora presenti in SWOS Expanded

**Ricerca online + audit statico del progetto — 29/12/2026**

## 1. Risposta breve

SWOS Expanded non parte da zero. Rispetto alle mod esaminate ha già:

- un mondo 2026/27 molto ampio gestito dal Competition Engine, oltre al 1996/97;
- rosa fino a 30 giocatori, squadra B selezionabile e panchina estesa;
- condizione individuale persistente di forma, morale e stanchezza, con recupero e progressione;
- allenamento personalizzato, otto strutture di club, stipendi dello staff, sponsor, diritti TV, trasporti e gestione delle spese;
- infrastruttura netplay e replay già nel codice.

Il divario più importante è concentrato nel **mercato vivo e nella carriera lunga**. Le altre mod hanno in genere almeno una di queste cose che in Expanded non ho trovato:

1. un vero mercato tra club CPU, con acquisti, vendite e sostituzione dei punti deboli della rosa;
2. prestiti negoziati in entrambe le direzioni;
3. finestre di mercato legate al paese e regole che allentano i limiti originali di acquisti/vendite;
4. svincolati, shortlist, ricerca più ampia e una lista trasferibili più grande;
5. invecchiamento dei giocatori, ritiri, nuove generazioni e un settore giovanile che produce ragazzi utilizzabili;
6. profili con storico della carriera e un profilo manager più ricco.

Questi sono **gap rispetto alle altre mod**, non automaticamente funzioni da implementare subito: mercato CPU, prestiti e ciclo di vita dei giocatori toccano rosa, denaro, identità, savegame e risultati. Vanno progettati insieme. Le priorità dettagliate sono nella sezione 8.

---

## 2. Metodo, scopo e confidenza

Ho distinto quattro livelli di evidenza:

- **Codice Expanded**: lettura statica di `sorgenti/src`, `sorgenti/include` e note di progetto, senza test funzionali nuovi in questa ricerca.
- **Fonte primaria della mod**: README, guida mod o changelog del repository ufficiale.
- **Fonte indiretta**: articolo di stampa o presentazione di un sito; usata solo come conferma o per dettagli non presenti nel README.
- **Inferenza**: indicazione di probabile mancanza basata sull'assenza di codice o su una descrizione incompleta.

Legenda dello stato in Expanded:

- **Sì**: funzione presente e riconosciuta nel codice o nelle note di progetto; non implica che ogni caso limite sia stato provato in partita.
- **Parziale**: esiste una base o una parte della funzione, ma non l'equivalente completo della mod.
- **No / non trovato**: non ho trovato codice o documentazione equivalente. “Non trovato” non è una prova matematica di assenza: può esistere sotto un altro nome o solo in codice originale condiviso.
- **Fuori scope**: funzione presente altrove ma esclusa da una decisione già presa sul progetto.

Ambito: principali **mod e riedizioni pubbliche ancora attive o storicamente importanti**, più i principali **editor e strumenti**. Non ho esaminato ogni singolo aggiornamento di rose, traduzione, patch di licenza, fork abbandonato, build privata o distribuzione di dati. Quindi “tutte le mod” va letto come censimento ampio delle famiglie rilevanti, non catalogo esaustivo di ogni file pubblicato.

Le fonti online sono datate 29/12/2026, ma i repository possono cambiare dopo. I link sono nella sezione 10. Nessun requisito è stato considerato approvato per l'implementazione.

---

## 3. Ecosistema esaminato

| Progetto | Cosa è e cosa porta di distintivo | Fonti |
|---|---|---|
| **SWOS United** | Continuazione attuale di SWOS 2020, riscritta in C. Gioco completo, World 26/27 con circa 2.400 club, oltre 41.000 giocatori e 211 nazionali; online con partite ranked, campionati online e classifiche; replay e LIVE CAST; speedrun, challenge, Galore e pratica; più piattaforme. La stampa riporta anche finestre di mercato per paese e FFP sui salari. | [README](https://github.com/SWOS-United/SWOS-United), [articolo GenerationAmiga](https://www.generationamiga.com/2026/12/13/swos-united-gets-a-new-release-with-over-41000-players-and-cross-platform-multiplayer/) |
| **OpenSWOS** | Port open source in C, multipiattaforma, base di molte mod di carriera. Da solo è soprattutto un motore moderno; le funzioni gestionali avanzate arrivano dalle mod derivate. | [GitHub](https://github.com/benbaker76/OpenSWOS) |
| **OpenSWOS Career+ V6** | Carriera lunga: invecchiamento, ritiri, nuove generazioni, club CPU che comprano e vendono, nazionali che cambiano; profili giocatore con storico, profilo manager, età e reputazione del manager; più trasferibili e più offerte; numeri di maglia e nomi generati migliorati; save compressi. Mondi 1996/97 e 2026/27. | [README](https://github.com/benefactorr/OpenSWOS) |
| **SuperSWOS** | Mod di carriera di OpenSWOS: vita dei giocatori, settore giovanile in ogni club, prestiti in entrambi i sensi, mercato CPU mondiale, shortlist, finanze con avvisi, reputazione manager, notizie, mod grafiche e atmosfera (meteo, notti, derby, pubblico, invasioni, kit, ecc.). | [README](https://github.com/StuMagoo-82/SuperSWOS), [guida mod](https://raw.githubusercontent.com/StuMagoo-82/SuperSWOS/main/packaging/superswos/MODS%20GUIDE.txt) |
| **SWOS 96/97 Mod di Aminta** | Grande mod per il gioco DOS: dati e competizioni storiche, Serie C, coppe sudamericane, mondi storici; dal 4.3 mercato World 26/27 con finestre, limiti alzati, offerte tutto l'anno, svincolati, lista trasferibili dinamica; editor database, provini e settore giovanile; call-up dalle squadre B; stili CPU; pratica sui piazzati. I prestiti sono annunciati per la 5.0, non nella 4.3 letta. | [README](https://github.com/aminta/swos-9697-mod) |
| **SWOS 2020 / 2021 e patch del motore** | La versione che ha preceduto United e il relativo ecosistema di database e patch. Launcher con multiplayer online, stili Amiga/DOS, speedrun, Galore, pratica, database browser con ricerca, DLC. Diverse patch separabili: carriere oltre 20 stagioni, rimozione del limite del presidente sugli acquisti, più posti europei e altro. | [launcher](https://www.sensiblesoccer.de/swos-2020), [patch](https://swos2020.com/patches), [swos-patches](https://github.com/ivanharmat/swos-patches) |
| **SWOS++** | Storico add-on per SWOS PC. Online, salvataggio/riproduzione partite, calibrazione controlli, editor di competizioni, maglie fino a 255, autosalvataggio. È dichiarato superato da `swos-port`; molte idee sono confluite altrove. | [README](https://github.com/zlatkok/swospp) |
| **swos-port** | Porting C++/SDL in sviluppo con harness di confronto frame-by-frame. È un progetto di motore/test, non una mod di carriera parallela. | [fork DenizOrsel](https://github.com/DenizOrsel/swos-port) |
| **SWOS United Indoor** | Fork sperimentale con calcio indoor 6 contro 6, sponde di vetro e tre superfici; offline, online e ranked. Build di prova pensate per il merge in United. | [README](https://github.com/bomb2777/SWOS-United-Indoor) |

Nota: **SWOS++ e swos-port non sono due mod di carriera concorrenti** con Career+ e SuperSWOS. Vanno confrontati come linea di sviluppo del motore e come funzioni di contorno.

---

## 4. Cosa ha già Expanded: non conteggiare come mancanze

| Funzione presente in altre mod | Stato in Expanded | Evidenza / precisazione |
|---|---|---|
| Rosa da 30 giocatori | **Sì** | Supporto già previsto e gestito; non va contato come gap. |
| Squadra B selezionabile | **Sì** | Squadra B selezionabile in rosa/prepartita per le squadre dell'utente. |
| Panchina ampia e più sostituzioni | **Sì, base presente** | Sostituzioni e panchina sono già state estese/corrette nel progetto. Non ho fatto in questa ricerca un confronto numerico del massimo con ogni mod. |
| Forma, morale e stanchezza per singolo giocatore | **Sì** | Condizione persistente; inizializzazione e aggiornamento dopo partita/recupero giornaliero. |
| Allenamento e crescita delle abilità | **Sì** | Allenamento personalizzato e progressione; non è solo un moltiplicatore globale. |
| Economia di club estesa | **Sì** | Otto strutture: stadio, campo di allenamento, trasporti, uffici, centro fitness, scouting, centro medico, settore giovanile. Stipendi staff, sponsor, TV, viaggi, recupero e servizi. |
| Finanze e controllo delle spese | **Sì, base** | Stipendi dello staff e flussi settimanali/annuali sono gestiti. Questo non equivale a un regolamento FFP sulle trattative: vedi sotto. |
| Ricerca di mercato con filtri originali | **Sì, base** | Esistono i filtri del mercato originale per ruolo, valutazione, fascia di età e paese/nazionalità. Non equivale a una shortlist persistente o a un browser globale moderno. |
| Offerte e trattative con club | **Sì, base originale** | Il mercato originale, le offerte al manager e la sostituzione del giocatore venduto sono presenti. Meno di un mercato CPU autonomo completo. |
| Scouting che limita i paesi visibili | **Sì, ma è un'altra cosa** | Il livello scouting restringe la visibilità del mercato (una chiamata in `transfer_market.c`). Non ci sono incarichi di osservatori, relazioni e scouting di singoli giocatori come funzione compiuta. |
| Mondi/competizioni ampi | **Sì** | Il progetto ha un proprio catalogo e motore competizioni; i numeri di SWOS United non vanno usati come prova che Expanded sia indietro nei dati. |
| Modifica squadre personalizzate | **Sì, base originale** | C'è l'editor storico delle squadre personalizzate. Non equivale necessariamente a modificare qualunque squadra/giocatore del mondo con esportazione e fusione database. |
| Netplay/online | **Parziale da verificare** | File netplay, lobby, account, menu online e GGPO esistono. Non ho verificato in questa sede il servizio ranked/LIVE CAST né la parità con SWOS United. |
| Replay | **Parziale da verificare** | Il motore e il codice di replay esistono; non ho trovato un equivalente certo di “salvataggio replay completo” o LIVE CAST. |
| Età, fama e stipendio del manager | **Sì, dati presenti** | Campi e calcoli per età iniziale, fama, stipendio, longevità e offerte. Non garantiscono l'esistenza di una schermata profilo completa come Career+. |
| Forma guidata dall'età e dall'originale | **Base originale** | Esiste una tabella originale età→forma, ma non un ciclo di invecchiamento, declino, ritiro e nuove generazioni come nelle mod di carriera. |

---

## 5. Trasferimenti: confronto dettagliato

| Funzione | Chi la offre | Expanded | Priorità | Giudizio |
|---|---|---|---|---|
| **Mercato attivo tra club CPU** | Career+: club che comprano e vendono; SuperSWOS: acquisti/vendite mondiali e rinforzo dei reparti più deboli; Aminta 4.2/4.3: i club computer commerciano tra loro. | **No / non trovato** un mercato autonomo completo tra CPU. Restano meccaniche originali, offerte e sostituzioni. | **P0** | È il gap strutturale più grande. Un'offerta al manager non è un mercato CPU. |
| **Rinnovo delle rose CPU nel tempo** | Career+ e SuperSWOS: le società cambiano rosa, alcune mod mirano ai reparti deboli; Aminta ha gestione della lista e dei rimpiazzi. | **No / non trovato** un sistema equivalente e duraturo. | **P0** | Va progettato insieme al mercato CPU: senza comprare/vendere, le rose invecchiano o restano ferme. |
| **Prestiti bidirezionali** | SuperSWOS: prestare e ricevere in prestito. Aminta: prestiti semplici, con obbligo e bonus annunciati per la 5.0, non disponibili nella 4.3. | **Parziale** | **P0/P1** | Il flag `PF_LOAN` e i controlli originali collegati (per esempio sullo stato di prestito del giocatore) esistono nel codice, ma non una vera negoziazione con durata, ingaggio, opzione/obbligo, rientro e finestra. |
| **Finestre di mercato per paese** | Aminta 4.3: si compra solo con la finestra del paese acquirente aperta; le offerte arrivano da club con finestra aperta; esiste l'opzione per tornare alle regole originali. Stampa su SWOS United: finestre secondo i regolamenti dei paesi. | **No / non trovato** | **P0/P1** | Distinguere finestra del club che compra, finestra del venditore, mercato svincolati e data di riapertura. |
| **Fine dei limiti 6 acquisti / 6 vendite** | Aminta 4.3: il presidente non rifiuta più per numero di operazioni; restano le regole originali con modalità originale. Patch `unlimited-transfers`; tool esterni per rimuovere limiti. | **Probabilmente no** | **P0/P1** | Non ho trovato una rimozione esplicita; sembrano restare i contatori dell'originale. Va confermato con una prova in game. |
| **Più trattative tra due partite e offerte tutto l'anno** | Aminta 4.3: operazioni senza il vecchio limite di due prima della giornata; offerte e giocatori proposti continuano tutta la stagione. | **No / non trovato** | **P1** | Cambia il flusso del mercato, non solo un numero mostrato. |
| **Svincolati e mercato dei free agent** | Aminta 4.3: i giocatori venduti prima dell'aggiornamento possono comparire come svincolati all'avvio del mercato; il README documenta questo caso. I tool esterni permettono anche trasferimenti tra squadre. | **No / non trovato** | **P1** | Nel confronto va chiarito se serva la categoria piena o solo il recupero dei giocatori già senza squadra. Serve comunque uno stato persistente distinto da “in rosa” e “in lista trasferibili”. |
| **Shortlist** | SuperSWOS: filtro, ricerca e lista dei giocatori seguiti. | **No / non trovato** | **P1** | Utile per rendere utilizzabili mercati grandi; è anche un ponte verso un futuro scouting. |
| **Lista trasferibili oltre i 5 giocatori** | Aminta 4.3: dimensione pari alla rosa meno 16, minimo 5 e massimo 32; prima si vedevano solo 5. | **Da verificare** | **P2** | Non ho trovato un'estensione equivalente alla lista. La rosa da 30 invece esiste già; non confondere le due cose. |
| **Ricerca globale di giocatori e squadre** | SWOS 2020/United: database browser con motore di ricerca. SuperSWOS: ricerca più filtri e shortlist. | **Parziale** | **P1/P2** | Base di ricerca di mercato presente; browser globale completo non verificato. Distinguere la ricerca dentro il mercato dal consultare chiunque nel mondo. |
| **FFP / sostenibilità degli ingaggi nelle trattative** | Stampa su SWOS United: FFP che blocca spese salariali eccessive; SuperSWOS: finanze e stipendi sensati con avvisi. | **No / non trovato un controllo FFP dedicato** | **P1/P2** | Expanded gestisce stipendi e cassa, ma non ho trovato un controllo di fair play finanziario sul mercato. La fonte SWOS United è indiretta. |
| **Profili giocatore consultabili anche dal mercato** | Career+ V6: clic sul volto, dati, proprietà, età, storico per stagione e club, presenze/gol persistenti anche dopo trasferimento e cambio stagione. | **Parziale** | **P2** | Expanded ha il popup abilità/condizione; non ho trovato uno storico-carriera completo equivalente. |
| **Più giocatori in lista e più offerte** | Career+ V6 lo elenca tra i cambiamenti, con generazione di nomi, numeri realistici e gestione CPU migliorata. | **Da verificare** | **P2** | Non è una singola feature: dipende dal mercato e dalla popolazione di giocatori. |
| **Provini configurabili** | Aminta: probabilità periodica di provini, scelta per ruolo o qualsiasi, qualità controllabile, opzione NONE in 4.3. | **Parziale** | **P2** | Expanded conserva provini/riserve originali; non ho trovato gli stessi controlli e la generazione settimanale descritta da Aminta. |
| **Valore e stipendio legati alle regole del paese/campionato** | Aminta ha valori e scelta di alcune opzioni; SuperSWOS parla di denaro e salari sensati; SWOS United cita FFP. | **Da verificare** | **P2** | Non ho quantificato differenze di formule; non inserirlo tra le mancanze certe. |
| **Scouting con incarichi e report** | Non emerso come feature compiuta nelle mod esaminate. | **Parziale/facility** | **Non classificato** | Expanded è già avanti qui. Non è un gap rispetto alle mod, anche se è un'evoluzione naturale del suo scouting. |

**Nota sui prestiti:** Aminta dichiara esplicitamente che i prestiti non sono nella 4.3 e arrivano con la 5.0 insieme al mercato proprio dei club CPU. Non vanno contati due volte come “feature già disponibile”; oggi il riferimento certo per i prestiti bidirezionali è SuperSWOS.

---

## 6. Rosa, giovani, carriera ed editor

| Funzione | Chi la offre | Expanded | Priorità | Giudizio |
|---|---|---|---|---|
| **Invecchiamento, picco, declino, ritiro** | Career+: età, ritiri, nuove generazioni; SuperSWOS: i giovani crescono solo giocando, poi calano e si ritirano. | **No / non trovato** un ciclo completo di carriera del giocatore. | **P1** | La tabella originale età→forma non basta: mancano età evolutiva, fine carriera e ricambio. |
| **Nuove generazioni di giocatori** | Career+: nuove generazioni e nazionali che cambiano; SuperSWOS: giovani dei club. | **No / non trovato** | **P1** | Senza rigenerazione il mondo si svuota dopo molte stagioni. Dipende da identità, rosa e save. |
| **Settore giovanile alla Career+/SuperSWOS** | SuperSWOS: squadra giovanile in ogni club, promozione, prestito o rilascio; Aminta: sei ragazzi di 17–19 anni, uno al mese, qualità legata alla struttura, nessun ragazzo con rosa piena. | **Parziale** | **P1** | “YOUTH ACADEMY” e “YOUTH QUALITY” sono presenti come struttura/testo, ma non ho trovato la generazione effettiva di una rosa giovanile. Nel codice la funzione del bonus compare solo nel testo della struttura. |
| **Call-up da B/U23 con regole di finestra** | Aminta 4.1: convocazione in prima squadra dalle squadre B/U23, senza fee, con regole di finestra e vincoli su vendita/lista. | **Parziale** | **P2** | La squadra B in Expanded c'è; non ho trovato un sistema completo di call-up analogo. |
| **Storico giocatore persistente** | Career+ V6: profilo con età, nazionalità, ruolo, club, valore, attributi; presenze, gol, trascorsi per club e stagione; conservati attraverso trasferimenti, salvataggi e annate. | **Parziale** | **P2** | Popup e condizione ci sono; lo storico anagrafico-sportivo completo non risulta equivalente. |
| **Profilo manager con record** | Career+ V6: età manager, reputazione a stelle, crescita, record, trasferimenti da record, onori. | **Parziale** | **P2** | Età, fama, stipendio e offerte esistono in Expanded; non ho trovato la stessa scheda completa di record e onori. |
| **Evoluzione automatica delle nazionali** | Career+: le nazionali cambiano con i giocatori; Aminta: rose reali, convocazioni e offerte da CT annunciate per la 5.0. | **Parziale / da verificare** | **P2** | Il progetto ha CT e convocazioni; non ho certificato l'evoluzione lunga delle rose né la parità con il piano 5.0. |
| **Editor database completo in gioco** | Aminta 4.3: modifica nome, valore, abilità, ruolo, volto e maglia di squadre reali e del mondo; esporta/importa/fondi database. SuperSWOS: Edit World di nomi, kit, volti, capelli, ecc. | **Parziale** | **P2** | C'è l'editor originale delle squadre personalizzate e c'è l'importatore di sviluppo; non ho trovato un editor universale in partita con esporta/importa/fondi. |
| **Editor e backup esterni** | SWOS Forge, editor web di LubosKolouch, SWOS Magic Trick: modifica skill, forma, infortuni, cartellini, numeri, trasferimenti, cassa, contatori; backup e undo. | **Strumento diverso** | **P3** | Non sono funzioni di una mod runtime. Utili come pietra di paragone per un eventuale editor, non come priorità di carriera. |
| **Stili CPU per club** | Aminta 4.3: uno stile originale per club o stili forzati (lungo, pressing alto, contropiede, fisico). | **Da verificare** | **P2** | Esistono stili e tattiche, ma non ho trovato l'equivalente esplicito per-club della mod. |
| **Pratica sui piazzati** | Aminta 4.2. | **Da verificare / non trovato** | **P3** | L'allenamento Expanded è un'altra funzione; non ho visto uno scenario di sola pratica sui calci piazzati. |
| **Più campionati e mondi storici** | Aminta, SuperSWOS 1984-85, pacchetti stagione e DLC. | **Fuori scope** | — | Decisione di progetto: solo 1996/97 e 2026/27. Da non proporre come gap. |
| **Abilità portieri visibili e usate al 100%** | Alcune mod offrono la scelta tra valore originale e abilità. | **Scelta originale deliberata** | — | In Expanded i portieri restano a skill zero e l'overall usa un fallback. È documentato come comportamento originale, non un bug da “riempire”. |

---

## 7. Resto: online, replay, presentazione e modalità

| Funzione | Chi la offre | Expanded | Priorità | Giudizio |
|---|---|---|---|---|
| **Online ranked, campionati online, classifiche, account cross-platform** | SWOS United; SWOS 2020 aveva già online multiplayer. | **Parziale / da verificare** | **Da decidere dopo verifica** | Il motore netplay e i menu ci sono. Non posso dichiarare mancante l'intero online né garantire il servizio di United senza test. |
| **Replay salvabili e LIVE CAST** | SWOS United: replay e trasmissione delle partite; SWOS++: salva e riproduci partite complete. | **Parziale / da verificare** | **P2/P3** | Codice replay presente; non ho trovato un comando certo di salvataggio replay o un LIVE CAST equivalente. Va testato prima di chiamarlo gap. |
| **Speedrun, challenge, SWOS Galore, modalità pratica** | SWOS 2020 e SWOS United. | **No / non trovato** | **P3** | Non ho trovato codice o comandi equivalenti; sono modalità di contorno, non gestionali. La pratica va distinta dalla pratica sui piazzati di Aminta. |
| **Meteo, partite notturne, stadi con atmosfera** | SuperSWOS: neve, pioggia, nebbia, temporali, notti, living crowd, campi e colori. | **No / non trovato** | **P3** | Nessuna occorrenza esplicita equivalente per meteo/notti. Impatto visivo e atmosferico, non di mercato. |
| **Derby Days, fumogeni, bandiere, invasione, tifosi arrabbiati** | SuperSWOS, con oltre 300 rivalità reali. | **No / non trovato** | **P3** | Il codice contiene “derby” in contesti vari; non ho trovato le regole e gli asset specifici di questi mod. |
| **TV menus/grafiche, Screen FX, Big Matches, Back Button, reti gonfie, kit extra, prezzi d'epoca, giocatori star** | SuperSWOS e relativi mod separati. | **Da verificare / in gran parte non trovato** | **P3** | Alcune sono puramente grafiche, altre di atmosfera. Da tenere fuori dal nucleo gestionale. |
| **DLC su campi, suoni, telecronaca e coppe** | SWOS 2020/United. | **Da verificare** | **P3** | Pacchetti di contenuti; non sono una mancanza del motore di carriera. |
| **Multiplayer locale/online con più manager nello stesso mondo** | Desiderio di progetto; non è una funzione compiuta delle mod confrontate. | **Progettazione futura** | **Fuori dal confronto attuale** | Non attribuirlo a Career+ o United come funzione già disponibile. |
| **Calcio indoor** | SWOS United Indoor, fork sperimentale. | **No / non trovato** | **P3, opzionale** | Modalità a sé, non parte del gioco a 11. Da non confondere con una mancanza della carriera. |
| **Piattaforme aggiuntive (Amiga, Android, iOS, handheld), widescreen e controller** | SWOS United e altri port. | **Non misurato** | **Fuori dal confronto di funzioni** | Dipende dall'obiettivo di distribuzione. Non è oggetto di questa ricerca sulle funzioni di carriera. |

**Cosa non va conteggiato come mancanza:** maglie, numeri, sostituzioni e campionati già coperti da Expanded; l'online/replay è presente nel codice e va verificato prima di essere classificato come assente. Le funzioni puramente grafiche non richiedono necessariamente di toccare il mercato e possono essere valutate a parte.

---

## 8. Priorità consigliate

### P0 — Mercato: prima le fondamenta

1. **Mercato tra club CPU.** È il gap principale e il più costoso: richiede decidere come una CPU trova giocatori, valuta prezzo/ingaggio, riempie la rosa, sostituisce i partenti e sceglie i reparti deboli. Richiede stato persistente e non può essere ridotto a offerte casuali al manager.
2. **Prestiti bidirezionali.** Soprattutto per SuperSWOS: prestare e ricevere, durata, chi paga l'ingaggio, rientro, opzione o obbligo, limiti di finestra. Il flag originale `PF_LOAN` non è un mercato dei prestiti.
3. **Regole del mercato.** Finestre per paese, chi compra e chi vende, limite di operazioni, offerte durante la stagione, comportamento con modalità originale. Senza regole, un mercato CPU può produrre spostamenti non realistici.
4. **Svincolati.** Una categoria persistente distinta da rosa e lista trasferibili, necessaria anche al ricambio tra una stagione e l'altra.

### P1 — Usabilità e sostenibilità

- shortlist e ricerca più ampia;
- lista trasferibili dinamica (solo dopo aver verificato il limite attuale);
- FFP/tutele sugli ingaggi, se si vuole replicare il controllo di United e gli avvisi di SuperSWOS;
- invecchiamento, ritiri e nuove generazioni;
- settore giovanile che produca giocatori reali e utilizzabili;
- profili giocatore con storico e profilo manager completo.

Invecchiamento e mercato CPU sono collegati: senza ricambio, in molte stagioni il mercato non avrà materiale nuovo; senza mercato, il ricambio dei club CPU resta rigido.

### P2 — Rifiniture che migliorano la carriera

- call-up B/U23 con finestre e vincoli;
- stili CPU per club;
- profilo manager e statistiche storiche;
- editor universale del database con esporta/importa/fondi;
- eventuale parità online/replay dopo un test dedicato.

### P3 — Contenuti e atmosfera

Speedrun/challenge/Galore/pratica, meteo, notti, derby, living crowd, invasione, TV grafica, kit e pacchetti audio. Sono indipendenti dal nucleo mercato e possono essere affrontati separatamente, senza creare dipendenze nel salvataggio della carriera.

### Lavoro rapido vs lavoro strutturale

- **Relativamente isolato:** portata della lista, shortlist, regole di conteggio, messaggi e piccole schermate di ricerca. Anche qui vanno comunque rispettati i limiti sui salvataggi e la UI originale.
- **Medio:** prestiti, svincolati, finestre e rinnovi giovanili. Richiedono nuovi stati della rosa e casi di ritorno/riacquisto.
- **Strutturale:** mercato CPU, invecchiamento/ritiri/rigenerazione, FFP integrato. Toccano identità, economia, risultati, rose e CAR. Conviene affrontarli come un unico disegno con autorizzazione esplicita, non come patch isolate.

---

## 9. Limiti della ricerca e controlli ancora aperti

- **SWOS United**: le finestre di mercato e il FFP sono riportati da un articolo di stampa che cita la collaborazione con Aminta. Il README primario è stato letto, ma non contiene necessariamente ogni dettaglio di carriera. Le due affermazioni vanno trattate come corroborate ma non certificate quanto una specifica di gioco.
- **Career+**: il README conferma Aminta come fonte del mondo 26/27 e descrive ampiamente età, mercato CPU, profili e manager. Non ho verificato il comportamento dei prestiti in Career+ e quindi non gliel'ho attribuito.
- **Aminta**: nella documentazione letta il mercato è presente nella 4.3; i prestiti sono un annuncio della 5.0. Se in futuro la 5.0 verrà pubblicata, il confronto andrà aggiornato.
- **Expanded**: l'audit è statico. Non ho eseguito nuove prove in partita dei limiti 6/6, delle due trattative, della dimensione della lista o di un eventuale servizio online. In particolare “no” significa “non trovato nel codice e nei documenti”, non “dimostrato impossibile”.
- **Online e replay**: sono i due punti in cui l'assenza non è abbastanza dimostrata. Ci sono sorgenti e infrastruttura; prima di considerarle mancanze serve una prova funzionale.
- **Editor e dati**: non ho stabilito se l'editor Expanded copra già alcuni campi dell'editor Aminta. Ho confrontato ciò che risulta riconoscibile come funzione distinta.
- **Alternative grafiche e di piattaforma**: sono stati elencati solo i titoli principali dei README; non ho testato artisticamente o funzionalmente ogni singola grafica, kit o pacchetto audio.

Controlli utili prima di qualsiasi sviluppo, senza modifica al codice:

1. confermare il numero massimo di acquisti, vendite e operazioni tra partite nel mercato Expanded;
2. misurare la lista trasferibili e verificare se la ricerca è solo di mercato o anche browser globale;
3. provare i gruppi di rimpiazzo già presenti nel mercato originale;
4. verificare online, replay e LIVE CAST rispetto alla rete disponibile.

---

## 10. Fonti consultate

### Mod e riedizioni

- SWOS United — repository e README: <https://github.com/SWOS-United/SWOS-United>
- OpenSWOS: <https://github.com/benbaker76/OpenSWOS>
- OpenSWOS Career+ V6: <https://github.com/benefactorr/OpenSWOS>
- SuperSWOS: <https://github.com/StuMagoo-82/SuperSWOS>
  - guida completa ai mod: <https://raw.githubusercontent.com/StuMagoo-82/SuperSWOS/main/packaging/superswos/MODS%20GUIDE.txt>
- SWOS 96/97 Mod di Aminta: <https://github.com/aminta/swos-9697-mod>
- SWOS 2020 / launcher: <https://www.sensiblesoccer.de/swos-2020>
- SWOS 2020/2021, pagine delle patch del motore: <https://swos2020.com/patches>
- Patch del motore `ivanharmat/swos-patches`: <https://github.com/ivanharmat/swos-patches>
- SWOS++ (storico): <https://github.com/zlatkok/swospp>
- swos-port, fork esaminato: <https://github.com/DenizOrsel/swos-port>
- SWOS United Indoor: <https://github.com/bomb2777/SWOS-United-Indoor>
- SWOS United: articolo GenerationAmiga del 13/12/2026, fonte indiretta: <https://www.generationamiga.com/2026/12/13/swos-united-gets-a-new-release-with-over-41000-players-and-cross-platform-multiplayer/>

### Editor e strumenti

- SWOS Forge: <https://github.com/Ghizza/swos-forge>
- SWOS 96/97 Editor web, LubosKolouch: <https://github.com/LubosKolouch/swos-editor>
- SWOS Magic Trick: <https://github.com/PierHub/Swos-Magic-Trick>
- Sensible World of Editor Soccer, guida storica: <http://files.swos.eu/tutorial/SWOES.pdf>
- SWOS career team explorer, descrizione tramite indice GitHub; il README diretto non era accessibile al controllo: <https://github.com/EMPI-PL/SWOS_career_team_explorer>

### Evidenza locale Expanded

- `sorgenti/src/expanded_economy.c`: strutture, stipendi, sponsor, facoltà di scouting, età/fama manager, gestione risorse.
- `sorgenti/src/transfer_market.c` e `sorgenti/src/career_status.c`: mercato originale, filtri, offerte, stipendi e rimpiazzi.
- `sorgenti/src/expanded_career.c`: età, fama, salario, longevità e offerte del manager.
- `sorgenti/src/expanded_universal_native_match.c`: condizione individuale.
- `sorgenti/src/netplay*.c`, `sorgenti/src/online_menus.c`, `sorgenti/src/online_account.c`: infrastruttura online.
- `docs/AGENTS.md`: priorità e decisioni di progetto, comprese le esclusioni di nuovi mondi storici.
- `docs/WORLD_2627_MOD_4_1_2_INVENTORY.md`: inventario del mondo 26/27 della mod di Aminta.

---

## 11. Decisioni utente e perimetro attuale — 01/01/2027

Questa sezione restringe le proposte della sezione 8: solo i due gruppi qui sotto entrano nella lista di lavoro scelta dall'utente. Le altre funzioni citate nella ricerca restano confronti o spunti, non richieste di implementazione.

### 1. Mercato, finanze e gestione manageriale

- Completare il mercato tra club CPU e i prestiti bidirezionali. L'utente riferisce che trasferimenti CPU e prestiti sono in corso; la ricerca non certifica che siano finiti o funzionanti.
- Aggiungere alla lista da valutare la gestione finanziaria di giocatori e CPU, insieme alla gestione del profilo allenatore/manager.
- Regole, dati e flussi di mercato vanno progettati con i sistemi esistenti di rosa, contratti, finanze e salvataggio; questa nota non approva formule o valori nuovi.

### 2. Ciclo di vita e nazionali

- Includere il ritiro dei calciatori e degli allenatori e il ricambio necessario a una carriera lunga.
- Le convocazioni delle nazionali devono essere dinamiche: la CPU seleziona i giocatori eleggibili più forti in quel momento, invece di usare rose fisse.
- Lo stato attuale del codice e i casi di convocazione/ritiro restano da verificare prima di trattare ciascun punto come implementato.

### Vincoli di presentazione e idee rinviate

- Nessuna modifica alla grafica durante la partita. Le modifiche visive previste dall'utente riguardano menu e schermate attorno alla partita.
- Nessun editor o strumento destinato agli utenti rientra in questa lista.
- Il pubblico che varia dinamicamente in base alle presenze è soltanto uno spunto da valutare, non approvato. Non è un'eccezione al vincolo sulla grafica in partita.
- Il multiplayer con più allenatori umani, ognuno con la propria squadra, è desiderato per un aggiornamento futuro e resta fuori dall'ambito attuale. Come idea di calendario, l'utente ha citato una finestra d'attesa esemplificativa di due giorni; se un allenatore non si presenta, l'altro potrebbe affrontare un ghost della sua squadra. Durata, comportamento del ghost e regole di risultato sono da decidere; non sono requisiti approvati.

Nessuna di queste voci documentali modifica runtime, controlli, layout o comportamento OG.

---

**Esito:** ricerca documentale e audit statico completati il 29/12/2026. Nessuna modifica a codice, build, salvataggi CAR o dati operativi; nessun commit.
