# SWOS 96/97 Mod v4.1.2 — World 2026/27, inventario nominale

## 30/11/2026 — verifica differenziale Mod v4.2 (ricognizione, non import)

HEAD dev/0.10 31be9da2b3539a01fbf08ad19cd0e3ce0558799e, v00.13.381. V tag 951d82e41f900b724b1a4dba58f92e431c91da30 (23/11), release asset HTML 12006953 byte. Il documento `release/world-2026-27-competitions.md` ha lo STESSO blob c1c5e442bc7ca23dbe2f1772a39b4b66f2ac776a nei tag 4.1.2 e 4.2; 91 sezioni paese per lingua, 430 righe nominali/regole nella sezione inglese, nessun delta testuale rilevato. Non reimportare il TSV 264+10 né contare le due lingue due volte. Il documento è rimasto indietro sulle novità 4.2 (es. Serie D 156 vs 162, Serie A retrocessioni), e distingue spesso formato reale da formato ridotto della Mod (Coppa Italia 44 vs 16, DFB-Pokal 64 vs 31, Copa del Rey 122 vs 41); la presenza di turni già raggiunti dopo 1 luglio non autorizza lo snapshot futuro. V note release 4.2 e `notes/release-data-42.md` ff748ddf2a3aa77148f159a1a26b93cf82b72fd4: 9x18 Serie D, redraw geografico C/D (algoritmo Mod non regola federale pubblicata), Supercoppa Serie C, spareggi A/B/C e Taiwan, CAF limite detentore, correzioni KO continentali; dati CSV e pack moderni interni fuori Git. Fonti candidate strutturate: tools/supercups2627.json, tools/confed2627.py, tools/bench2627.json, tools/split.py, tools/cupd.py, tools/s7pack.py, tools/conti.py/.c, tools/cafcups.py, tools/sacups.py, tools/supercup.py, tools/worldpool.py; non ancora ispezionati semanticamente in questo blocco. V LICENSE 72a5d678dedb420bb015fd2dc8a12ae143f03dbe: MIT solo codice (attribuzione obbligatoria); dati esclusi, chiedere al maintainer prima del riuso, termini terzi. Nessuna autorizzazione di ridistribuzione verificata qui; non copiare il database o asset in massa. Roster 4.2 già estratta e differenziale 68 EXTRA/36 mercato già importato come documentato nella guida ROSE_REALI; non ripetere. V CE runtime JSON ea39483d43212fe0821a08349a6581f71ba3464a contiene 11 record type1/type2 incluse edizioni ripetute (2 con campo missing), non certificazione di gameplay. Type0 separati. Precheck RG-CLUB-ROSTER-SOURCES/POOL-IDENTITY, RG-CE-SHARED-POOL-IMPORT, RG-ROSTER-EXTRA-IMPORT, RG-MATRIX-COMPETITION-SHARDS e RG-T04/05/10/14/16/19/20; prossimo blocco mappare differenze 4.2 e dati indipendentemente verificati ai campi mancanti del catalogo/matrice esistente, una conversione batch attraverso lo schema CE reale, nessun nuovo writer/simulatore, rispettare ID/ABI/CAR e cutoff. Matrice: denominazione/identità/partecipanti/formato/calendario/regolamento/promozioni/qualificazioni/stato iniziale/evoluzione: nessun campo o riga chiusi in questo blocco (solo P, campi specifici da confrontare; denominatore closure non calcolato). ST lettura tag/blob/diff/conteggio SI; parsing payload non ripetuto; mapping, validator, runtime, Windows, GP e CAR NP. Nessuna modifica runtime/UI/dati attivi e nessun commit.

### 30/11 — verifica calendario e affidabilità Mod 4.2
V upstream `notes/engine/calendar.md` d513580c7e121f4cdde8f0523012795871c5af9b: career week 8/mese, 96/anno, obj2 e slot0..4, season_start(pk) prima league unit, non data universale 1 agosto; season_end per paese (57 league, 27 native, 7 reserved). `tools/split.py` bdc4da1421a76cf186f00e2e368697d8936ad2e2 week_of: 96*y+8*(m-1)+(d-1)*8//MONTH_DAYS[m-1], quindi date civili sorgente collassano in fasi (non invertibili). V note mondo 334e7ce6c5775df10f7cb021829031b81cab8991: alcune date reali dichiarate (MLS 2026, pausa mondiale, alcuni tornei), altre specchiate (Clausura 2027), ricostruite o provvisorie (Argentina giornate da 22/01 e 18/07 senza dettaglio ufficiale). Rose fine mercato, non 01/07; 28 guest generate +5 completate, anche altre divisioni con rose generate; qualificazioni guest ripetute e ranking congelati, bye CAF fissi, Liechtenstein mini-league fittizia. Doc nominale c1c5e442... dichiara reale vs Mod: Coppa Italia 44/16, DFB 64/31, Copa del Rey 122/41, Emperor 88/16, Korea 63/6, Chatham 101/12. Sono dichiarazioni fonte, non certificazione federale. CE deve usare date esatte da input originario prima di quantizzazione, verificare formato e partecipanti e stato 01/07 senza futuro, no inversione fasi/no calendario parallelo, no qualifica guest permanente, no algoritmi simulazione Mod (note dichiarano score table propria). Nessun campo matrice promosso a V da queste sole affermazioni; chiusure 0, denominatore non calcolato. ST lettura funzione/note SI, dati completi/validazione/build/GP/CAR NP. Nessuna modifica runtime o commit.

## Nota integrativa 16/11/2026 — non imporre limiti della Mod in Expanded

Il conteggio 264+10 della Mod e' storico e utile per trovare dati, **non** e' un requisito di esclusione: in Expanded ogni competizione reale applicabile va in carriera, anche se solo PRESET altrove. Le coppe **per nazionali** non fanno parte delle 15 continentali **per club** e vanno censite a parte: EUROPEAN CHAMPIONSHIPS=Euro nazionali; NORTH AMERICAN CUP=Gold Cup nazionali; EUROPEAN CHAMPIONS CUP=Champions club; CONCACAF Champions Cup=club. Nel 1996/97 le competizioni sono storiche e alcune altre non sono ancora nate; nel 2026/27 vanno inclusi nuovi tornei come Central American Cup, Caribbean Cup e Leagues Cup e il FIFA Club World Cup quadriennale distinto dall'Intercontinentale.

`docs/reference/mod2627_4_1_2_supercups.tsv` elenca **10 supercoppe della Mod** ma non tutte quelle reali del mondo: audit paese-per-paese, in particolare CAF/AFC e supercoppe nazionali di Africa e Asia, senza generazioni fittizie. Lo stesso per le competizioni regionali. Specifica completa: [COMPETITIONS_TWO_WORLDS_SPEC.md](COMPETITIONS_TWO_WORLDS_SPEC.md).

Aggiornato 16 novembre 2026. Fonte ufficiale: https://github.com/aminta/swos-9697-mod/blob/v4.1.2/release/world-2026-27-competitions.md

**Riferimento congelato**: 91 nazioni, 134 campionati/gironi, 87 coppe nazionali, 14 coppe di lega, 13 statali brasiliani, 1 Coppa Italia Serie D, 3 UEFA e 12 altre continentali = **264 voci tecniche**. Le **10 Supercoppe** sono elencate separatamente, per 274 controlli complessivi. Il sito promuove 260 competizioni: divergenza di conteggio aperta, non eliminare le quattro voci per far quadrare il numero. Le 65 regole speciali non sono nuove competizioni.
**Non confondere presenza nel database con funzionamento OG.** La Mod v4.1.2 non ha ancora la carriera nazionale 2026/27, prevista dalla roadmap v5.

## Competizioni domestiche, per paese

### England — Europe
- Campionati (4): PREMIER LEAGUE; EFL CHAMPIONSHIP; EFL LEAGUE ONE; EFL LEAGUE TWO
- Coppe nazionali (1): FA CUP
- Coppe di lega (1): EFL CUP
- Regole/formule ulteriori (3): CHAMPIONSHIP P-OFFS (promotion play-off); LEAGUE ONE PLAY-OFFS (promotion play-off); LEAGUE TWO PLAY-OFFS (promotion play-off)

### Italy — Europe
- Campionati (14): SERIE A; SERIE B; SERIE C GIRONE A; SERIE C GIRONE B; SERIE C GIRONE C; SERIE D GIRONE A; SERIE D GIRONE B; SERIE D GIRONE C; SERIE D GIRONE D; SERIE D GIRONE E; SERIE D GIRONE F; SERIE D GIRONE G; SERIE D GIRONE H; SERIE D GIRONE I
- Coppe nazionali (1): COPPA ITALIA
- Coppe di lega (1): COPPA ITALIA SERIE C
- Regole/formule ulteriori (23): SERIE C GROUP A P-OUTS (play-out); SERIE C GROUP B P-OUTS (play-out); SERIE C GROUP C P-OUTS (play-out); SERIE D GROUP A P-OFFS (placement play-off); SERIE D GROUP A P-OUTS (play-out); SERIE D CHAMP. POULE (title play-off); SERIE D GROUP B P-OFFS (placement play-off); SERIE D GROUP B P-OUTS (play-out); SERIE D GROUP C P-OFFS (placement play-off); SERIE D GROUP C P-OUTS (play-out); SERIE D GROUP D P-OFFS (placement play-off); SERIE D GROUP D P-OUTS (play-out); SERIE D GROUP E P-OFFS (placement play-off); SERIE D GROUP E P-OUTS (play-out); SERIE D GROUP F P-OFFS (placement play-off); SERIE D GROUP F P-OUTS (play-out); SERIE D GROUP G P-OFFS (placement play-off); SERIE D GROUP G P-OUTS (play-out); SERIE D GROUP H P-OFFS (placement play-off); SERIE D GROUP H P-OUTS (play-out); SERIE D GROUP I PLAY-OFFS (placement play-off); SERIE D GROUP I PLAY-OUTS (play-out); Serie B play-offs (3rd-8th

### Spain — Europe
- Campionati (2): LALIGA; SEGUNDA DIVISION
- Coppe nazionali (1): COPA DEL REY
- Coppe di lega (0): nessuna
- Regole/formule ulteriori (1): PROMOTION PLAY-OFF (promotion play-off)

### Germany — Europe
- Campionati (3): BUNDESLIGA; 2. BUNDESLIGA; 3. LIGA
- Coppe nazionali (1): DFB-POKAL
- Coppe di lega (0): nessuna
- Regole/formule ulteriori (2): BUNDESLIGA PLAY-OFF (promotion play-off); 2. BUNDESLIGA P-OFF (promotion play-off)

### France — Europe
- Campionati (2): LIGUE 1; LIGUE 2
- Coppe nazionali (1): COUPE DE FRANCE
- Coppe di lega (0): nessuna
- Regole/formule ulteriori (1): LIGUE 1 PLAY-OFF (promotion play-off)

### Portugal — Europe
- Campionati (2): LIGA PORTUGAL; LIGA PORTUGAL 2
- Coppe nazionali (1): TACA DE PORTUGAL
- Coppe di lega (1): TACA DA LIGA
- Regole/formule ulteriori (1): PROMOTION PLAY-OFF (promotion play-off)

### Holland — Europe
- Campionati (2): EREDIVISIE; EERSTE DIVISIE
- Coppe nazionali (1): KNVB BEKER
- Coppe di lega (0): nessuna
- Regole/formule ulteriori (2): PROMO/REL PO (promotion play-off); EUROPEAN PLAY-OFF (European play-off)

### Belgium — Europe
- Campionati (1): BELGIAN PRO LEAGUE
- Coppe nazionali (1): BEKER VAN BELGIE
- Coppe di lega (0): nessuna

### Turkey — Europe
- Campionati (2): SUPER LIG; TFF 1. LIG
- Coppe nazionali (1): TURKIYE KUPASI
- Coppe di lega (0): nessuna
- Regole/formule ulteriori (1): TFF 1. LIG PLAY-OFF (promotion play-off)

### Czech Rep. — Europe
- Campionati (1): 1. LIGA
- Coppe nazionali (1): POHAR FACR
- Coppe di lega (0): nessuna
- Regole/formule ulteriori (1): PLACINGS GROUP 7-10 (placement play-off)

### Greece — Europe
- Campionati (1): SUPER LEAGUE GREECE
- Coppe nazionali (1): GREEK CUP
- Coppe di lega (0): nessuna

### Poland — Europe
- Campionati (1): EKSTRAKLASA
- Coppe nazionali (1): PUCHAR POLSKI
- Coppe di lega (0): nessuna

### Denmark — Europe
- Campionati (1): SUPERLIGAEN
- Coppe nazionali (1): DBU POKALEN
- Coppe di lega (0): nessuna
- Regole/formule ulteriori (1): EUROPEAN PLAY-OFF (European play-off)

### Norway — Europe
- Campionati (1): ELITESERIEN
- Coppe nazionali (1): NORGESMESTERSKAPET
- Coppe di lega (0): nessuna

### Cyprus — Europe
- Campionati (1): CYPRIOT FIRST DIVISION
- Coppe nazionali (1): CYPRIOT CUP
- Coppe di lega (0): nessuna

### Switzerland — Europe
- Campionati (1): SUPER LEAGUE
- Coppe nazionali (1): SCHWEIZER CUP
- Coppe di lega (0): nessuna

### Austria — Europe
- Campionati (1): BUNDESLIGA
- Coppe nazionali (1): OFB-CUP
- Coppe di lega (0): nessuna
- Regole/formule ulteriori (1): EUROPEAN PLAY-OFF (European play-off)

### Scotland — Europe
- Campionati (4): SCOTTISH PREMIERSHIP; SCOTTISH CHAMP.; SCOTTISH LEAGUE ONE; SCOTTISH LEAGUE TWO
- Coppe nazionali (1): SCOTTISH CUP
- Coppe di lega (1): SCOTTISH LEAGUE CUP
- Regole/formule ulteriori (3): PREMIERSHIP PLAY-OFF (promotion play-off); CHAMPIONSHIP P-OFF (promotion play-off); LEAGUE ONE PLAY-OFF (promotion play-off)

### Sweden — Europe
- Campionati (1): ALLSVENSKAN
- Coppe nazionali (1): SVENSKA CUPEN
- Coppe di lega (0): nessuna

### Croatia — Europe
- Campionati (1): HRVATSKA NOG. LIGA
- Coppe nazionali (1): HRVATSKI NOG. KUP
- Coppe di lega (0): nessuna

### Israel — Europe
- Campionati (1): ISRAELI PREMIER LEAGUE
- Coppe nazionali (1): ISRAEL STATE CUP
- Coppe di lega (0): nessuna

### Hungary — Europe
- Campionati (1): NEMZETI BAJNOKSAG I
- Coppe nazionali (1): MAGYAR KUPA
- Coppe di lega (0): nessuna

### Ukraine — Europe
- Campionati (1): PREMIER LEAGUE
- Coppe nazionali (1): UKRAINIAN CUP
- Coppe di lega (0): nessuna

### Serbia — Europe
- Campionati (1): SUPERLIGA SRBIJE
- Coppe nazionali (1): KUP SRBIJE
- Coppe di lega (0): nessuna

### Romania — Europe
- Campionati (1): SUPERLIGA
- Coppe nazionali (1): CUPA ROMANIEI
- Coppe di lega (0): nessuna
- Regole/formule ulteriori (1): EUROPEAN PLAY-OFF (European play-off)

### Slovenia — Europe
- Campionati (1): PRVA LIGA
- Coppe nazionali (1): POKAL NZS
- Coppe di lega (0): nessuna

### Azerbaijan — Europe
- Campionati (1): PREMYER LIQA
- Coppe nazionali (1): AZERBAIJAN CUP
- Coppe di lega (0): nessuna

### Slovakia — Europe
- Campionati (1): 1. LIGA
- Coppe nazionali (1): SLOVENSKY POHAR
- Coppe di lega (0): nessuna

### Bulgaria — Europe
- Campionati (1): PARVA LIGA
- Coppe nazionali (1): BULGARIAN CUP
- Coppe di lega (0): nessuna
- Regole/formule ulteriori (1): EUROPEAN PLAY-OFF (European play-off)

### Eire — Europe
- Campionati (1): LOI PREMIER DIVISION
- Coppe nazionali (1): FAI CUP
- Coppe di lega (0): nessuna

### Iceland — Europe
- Campionati (1): BESTA DEILD KARLA
- Coppe nazionali (1): BIKARKEPPNI KSI
- Coppe di lega (1): DEILDABIKARINN

### Armenia — Europe
- Campionati (1): PREMIER LEAGUE
- Coppe nazionali (1): INDEPENDENCE CUP
- Coppe di lega (0): nessuna

### Moldova — Europe
- Campionati (1): SUPER LIGA
- Coppe nazionali (1): CUPA MOLDOVEI
- Coppe di lega (0): nessuna

### Finland — Europe
- Campionati (1): VEIKKAUSLIIGA
- Coppe nazionali (1): SUOMEN CUP
- Coppe di lega (1): LIIGACUP

### Kosovo — Europe
- Campionati (1): SUPERLIGA E KOSOVES
- Coppe nazionali (1): KUPA E KOSOVES
- Coppe di lega (0): nessuna

### Kazakhstan — Europe
- Campionati (1): PREMIER LIGA
- Coppe nazionali (1): KAZAKHSTAN CUP
- Coppe di lega (0): nessuna

### Bosnia-Herz. — Europe
- Campionati (1): PREMIJER LIGA BIH
- Coppe nazionali (1): KUP BIH
- Coppe di lega (0): nessuna

### Latvia — Europe
- Campionati (1): VIRSLIGA
- Coppe nazionali (1): LATVIJAS KAUSS
- Coppe di lega (0): nessuna

### Faroe Is. — Europe
- Campionati (1): MEISTARADEILDIN
- Coppe nazionali (1): LOGMANSSTEYPID
- Coppe di lega (0): nessuna

### Malta — Europe
- Campionati (1): MALTESE PREMIER LEAGUE
- Coppe nazionali (1): MALTESE FA TROPHY
- Coppe di lega (0): nessuna
- Regole/formule ulteriori (1): PREMIER LGE FINAL FOUR (title play-off)

### Liechtenstein — Europe
- Campionati (1): LIE LEAGUE
- Coppe nazionali (1): LIE CUP
- Coppe di lega (0): nessuna

### Estonia — Europe
- Campionati (1): MEISTRILIIGA
- Coppe nazionali (1): EESTI KARIKAS
- Coppe di lega (0): nessuna

### Albania — Europe
- Campionati (1): KATEGORIA SUPERIORE
- Coppe nazionali (1): KUPA E SHQIPERISE
- Coppe di lega (0): nessuna

### N. Macedonia — Europe
- Campionati (1): PRVA LIGA
- Coppe nazionali (1): MACEDONIAN CUP
- Coppe di lega (0): nessuna

### Lithuania — Europe
- Campionati (1): TOPLYGA
- Coppe nazionali (1): LFF TAURE
- Coppe di lega (0): nessuna

### N. Ireland — Europe
- Campionati (1): NIFL PREMIERSHIP
- Coppe nazionali (1): IRISH CUP
- Coppe di lega (1): IRISH LEAGUE CUP
- Regole/formule ulteriori (1): EUROPEAN PLAY-OFF (European play-off)

### Gibraltar — Europe
- Campionati (1): NATIONAL LEAGUE
- Coppe nazionali (1): ROCK CUP
- Coppe di lega (0): nessuna

### Andorra — Europe
- Campionati (1): PRIMERA DIVISIO
- Coppe nazionali (1): COPA CONSTITUCIO
- Coppe di lega (0): nessuna

### Belarus — Europe
- Campionati (1): PREMIER LEAGUE
- Coppe nazionali (1): BELARUSIAN CUP
- Coppe di lega (0): nessuna

### Luxembourg — Europe
- Campionati (1): DIVISION NATIONALE
- Coppe nazionali (1): COUPE DE LUX.
- Coppe di lega (0): nessuna

### Montenegro — Europe
- Campionati (1): PRVA LIGA
- Coppe nazionali (1): KUP CRNE GORE
- Coppe di lega (0): nessuna

### Georgia — Europe
- Campionati (1): EROVNULI LIGA
- Coppe nazionali (1): DAVID KIPIANI CUP
- Coppe di lega (0): nessuna

### Wales — Europe
- Campionati (1): CYMRU PREMIER
- Coppe nazionali (1): WELSH CUP
- Coppe di lega (1): WELSH LEAGUE CUP
- Regole/formule ulteriori (1): EUROPEAN PLAY-OFF (European play-off)

### San Marino — Europe
- Campionati (1): CAMPIONATO SMR
- Coppe nazionali (1): COPPA TITANO
- Coppe di lega (0): nessuna
- Regole/formule ulteriori (1): EUROPEAN PLAY-OFF (European play-off)

### Russia — Europe
- Campionati (1): RUSSIAN PREMIER LEAGUE
- Coppe nazionali (1): RUSSIAN CUP
- Coppe di lega (0): nessuna

### Usa — North and Central America
- Campionati (1): MAJOR LEAGUE SOCCER
- Coppe nazionali (1): U.S. OPEN CUP
- Coppe di lega (0): nessuna
- Regole/formule ulteriori (1): MLS CUP PLAYOFFS (title play-off)

### Mexico — North and Central America
- Campionati (2): LIGA MX; LIGA DE EXPANSION MX
- Coppe nazionali (0): nessuna
- Coppe di lega (0): nessuna

### Canada — North and Central America
- Campionati (1): PREMIER LEAGUE
- Coppe nazionali (1): CANADIAN CHAMPIONSHIP
- Coppe di lega (0): nessuna
- Regole/formule ulteriori (1): CPL PLAYOFFS (title play-off)

### Costa Rica — North and Central America
- Campionati (1): PRIMERA DIVISION
- Coppe nazionali (1): COPA DE COSTA RICA
- Coppe di lega (0): nessuna
- Regole/formule ulteriori (2): APERTURA (the tournament's final phase); CLAUSURA (the tournament's final phase)

### Guatemala — North and Central America
- Campionati (1): LIGA NACIONAL
- Coppe nazionali (0): nessuna
- Coppe di lega (0): nessuna

### Honduras — North and Central America
- Campionati (1): LIGA NACIONAL
- Coppe nazionali (0): nessuna
- Coppe di lega (0): nessuna
- Regole/formule ulteriori (2): APERTURA (the tournament's final phase); CLAUSURA (the tournament's final phase)

### Panama — North and Central America
- Campionati (1): LPF
- Coppe nazionali (0): nessuna
- Coppe di lega (0): nessuna
- Regole/formule ulteriori (2): APERTURA (the tournament's final phase); CLAUSURA (the tournament's final phase)

### EL Salvador — North and Central America
- Campionati (5): PRIMERA DIVISION; SEGUNDA OCC.; SEGUNDA ORIENTE; TERCERA OCC.; TERCERA ORIENTE
- Coppe nazionali (1): COPA EL SALVADOR
- Coppe di lega (0): nessuna
- Regole/formule ulteriori (1): SEGUNDA DIV. FINAL (promotion play-off)

### Surinam — North and Central America
- Campionati (1): SURINAME MAJOR LEAGUE
- Coppe nazionali (1): SVB CUP
- Coppe di lega (0): nessuna

### Brazil — South America
- Campionati (2): BRASILEIRAO SERIE A; BRASILEIRAO SERIE B
- Coppe nazionali (1): COPA DO BRASIL
- Coppe di lega (0): nessuna
- Regole/formule ulteriori (2): SERIE B PROMOTION GR. A (promotion play-off); SERIE B PROMOTION GR. B (promotion play-off)

### Argentina — South America
- Campionati (3): LIGA PROFESIONAL; PRIMERA NAC. ZONA A; PRIMERA NAC. ZONA B
- Coppe nazionali (1): COPA ARGENTINA
- Coppe di lega (0): nessuna
- Regole/formule ulteriori (6): DESCENSO; TORNEO APERTURA (the tournament's final phase); TORNEO CLAUSURA (the tournament's final phase); TROFEO CAMP. (the tournament's final phase); PRIMERA NAC. FINAL (promotion play-off); REDUCIDO (promotion play-off)

### Colombia — South America
- Campionati (1): CATEGORIA PRIMERA A
- Coppe nazionali (1): COPA COLOMBIA
- Coppe di lega (0): nessuna

### Uruguay — South America
- Campionati (2): CAMPEONATO URUGUAYO; SEGUNDA DIVISION
- Coppe nazionali (1): COPA AUF URUGUAY
- Coppe di lega (0): nessuna

### Ecuador — South America
- Campionati (1): LIGAPRO SERIE A
- Coppe nazionali (1): COPA ECUADOR
- Coppe di lega (0): nessuna

### Chile — South America
- Campionati (1): LIGA DE PRIMERA
- Coppe nazionali (1): COPA CHILE
- Coppe di lega (1): COPA DE LA LIGA

### Paraguay — South America
- Campionati (1): DIVISION PROFESIONAL
- Coppe nazionali (1): COPA PARAGUAY
- Coppe di lega (0): nessuna

### Peru — South America
- Campionati (1): LIGA 1
- Coppe nazionali (1): COPA DE LA LIGA
- Coppe di lega (0): nessuna

### Bolivia — South America
- Campionati (1): DIVISION PROFESIONAL
- Coppe nazionali (1): COPA BOLIVIA
- Coppe di lega (0): nessuna

### Venezuela — South America
- Campionati (1): LIGA FUTVE
- Coppe nazionali (1): COPA VENEZUELA
- Coppe di lega (0): nessuna

### Saudi Arabia — Asia
- Campionati (1): SAUDI PRO LEAGUE
- Coppe nazionali (1): KING'S CUP
- Coppe di lega (0): nessuna

### Japan — Asia
- Campionati (2): J1 LEAGUE; J2 LEAGUE
- Coppe nazionali (1): EMPEROR'S CUP
- Coppe di lega (1): J.LEAGUE CUP
- Regole/formule ulteriori (1): J1 PROMOTION PLAY-OFFS (promotion play-off)

### South Korea — Asia
- Campionati (1): K LEAGUE 1
- Coppe nazionali (1): KOREA CUP
- Coppe di lega (0): nessuna

### China — Asia
- Campionati (1): CHINESE SUPER LEAGUE
- Coppe nazionali (1): CHINESE FA CUP
- Coppe di lega (0): nessuna

### Qatar — Asia
- Campionati (1): QATAR STARS LEAGUE
- Coppe nazionali (1): AMIR CUP
- Coppe di lega (1): QSL CUP

### U.a.e. — Asia
- Campionati (1): UAE PRO LEAGUE
- Coppe nazionali (1): UAE PRESIDENT'S CUP
- Coppe di lega (1): UAE LEAGUE CUP

### Iran — Asia
- Campionati (1): PERSIAN GULF PRO LEAGUE
- Coppe nazionali (1): HAZFI CUP
- Coppe di lega (0): nessuna

### Australia — Asia
- Campionati (4): A-LEAGUE MEN; NPL NEW SOUTH WALES; NPL VICTORIA; NPL QUEENSLAND
- Coppe nazionali (1): AUSTRALIA CUP
- Coppe di lega (0): nessuna
- Regole/formule ulteriori (1): FINALS SERIES (title play-off)

### Taiwan — Asia
- Campionati (2): PREMIER LEAGUE; 2ND DIVISION
- Coppe nazionali (1): TAIWAN PRESIDENT FA CUP
- Coppe di lega (0): nessuna

### India — Asia
- Campionati (2): INDIAN SUPER LEAGUE; INDIAN FOOTBALL LEAGUE
- Coppe nazionali (1): SUPER CUP
- Coppe di lega (0): nessuna

### New Zealand — Oceania
- Campionati (3): NORTHERN LEAGUE; CENTRAL LEAGUE; SOUTHERN LEAGUE
- Coppe nazionali (1): CHATHAM CUP
- Coppe di lega (0): nessuna

### Egypt — Africa
- Campionati (1): EGYPTIAN PREMIER LEAGUE
- Coppe nazionali (1): EGYPT CUP
- Coppe di lega (1): EGYPTIAN LEAGUE CUP

### Morocco — Africa
- Campionati (1): BOTOLA PRO
- Coppe nazionali (1): COUPE DU TRONE
- Coppe di lega (0): nessuna

### Tunisia — Africa
- Campionati (1): LIGUE PROFESSIONNELLE 1
- Coppe nazionali (1): COUPE DE TUNISIE
- Coppe di lega (0): nessuna

### Algeria — Africa
- Campionati (1): LIGUE PROF. 1
- Coppe nazionali (1): COUPE D'ALGERIE
- Coppe di lega (0): nessuna

### South Africa — Africa
- Campionati (1): PSL PREMIERSHIP
- Coppe nazionali (1): NEDBANK CUP
- Coppe di lega (1): CARLING KNOCKOUT

### Ghana — Africa
- Campionati (1): GHANA PREMIER LEAGUE
- Coppe nazionali (1): GHANA FA CUP
- Coppe di lega (0): nessuna

## Competizioni particolari
**13 stati brasiliani**: Paulista; Carioca; Mineiro; Gaucho; Paranaense; Catarinense; Goiano; Paraense; Baiano; Cearense; Pernambucano; Alagoano; Mato-Grossense.

**Coppa Italia Serie D**: 1.

**15 coppe internazionali per club**: UEFA: CHAMPIONS LEAGUE; UEFA: EUROPA LEAGUE; UEFA: CONFERENCE LEAGUE; extra UEFA: COPA LIBERTADORES; extra UEFA: COPA SUDAMERICANA; extra UEFA: RECOPA SUDAMERICANA; extra UEFA: CONCACAF CHAMPIONS CUP; extra UEFA: AFC CHAMPIONS LEAGUE ELITE; extra UEFA: AFC CHAMPIONS LEAGUE TWO; extra UEFA: AFC CHALLENGE LEAGUE; extra UEFA: CAF CHAMPIONS LEAGUE; extra UEFA: CAF CONFEDERATION CUP; extra UEFA: CAF SUPER CUP; extra UEFA: OFC CHAMPIONS LEAGUE; extra UEFA: INTERCONTINENTAL CUP.

**10 Supercoppe**, fuori dalle 264 voci tecniche: ITALIAN SUPER CUP (ita); SPANISH SUPER CUP (esp); TURKISH SUPER CUP (tur); FA COMMUNITY SHIELD (eng); GERMAN SUPER CUP (ger); TROPHEE DES CHAMPIONS (fra); SAUDI SUPER CUP (ksa); CAMPEON DE CAMPEONES (mex); BRAZILIAN SUPER CUP (bra); UEFA SUPER CUP (uefa).

## Regole e versioni
- La carriera con nazionali 2026/27 NON è contenuto corrente della Mod v4.1.2; v5.0 è futura e va verificata quando pubblicata.
- L'originale SWOS 1996/97 contiene carriera da CT, convocazioni, offerte, qualificazioni e tornei.
- Le regole speciali e i tornei multipli devono usare il motore OG e mantenere uno stato unico anche per il manager disoccupato.
- Riferimento machine-readable: `docs/reference/mod2627_4_1_2_competitions.tsv`, `docs/reference/mod2627_4_1_2_countries.tsv` e `docs/reference/mod2627_4_1_2_supercups.tsv`.
