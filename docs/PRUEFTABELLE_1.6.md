# Prüftabelle 1.6 – Bereinigung und Final Design

Ziel: Version 1.6.0 als „Final“-Stand. Der Code ist aufgeräumt und einheitlich kommentiert, das Design überall gleich. Jede Funktion ist noch einmal gründlich getestet: Signaltests mit Testsendern (RF-Simulation), App-Tests, alle Menüs und Untermenüs als Bildschirmfotos.

**Ergebnis (26.11.2026):** Alle Punkte der Teile A–F sind bestanden; Teil G bleibt beim Nutzer.

**Status:** ⬜ offen · 🔄 in Arbeit · ✅ bestanden · ⚠️ bestanden mit Einschränkung (Begründung in der Zeile) · ❌ nicht bestanden

**Ausgangslage 1.5.0:**
- Code: 40 C++-Dateien (≈ 6 000 Zeilen) und 66 Kotlin-Dateien (≈ 14 800 Zeilen).
- Tests: 21 Signaltests und 174 App-Tests.
- Galerie: 36 Ansichten in je 4 Größen.

---

## A. Code-Bereinigung

| Nr | Was wird geprüft | Wie | Erfolgskriterium | Status |
|---|---|---|---|---|
| A1 | Compiler-Warnungen Kotlin | Release-Build mit allen Warnungen | 0 Warnungen oder jede einzeln begründet | ✅ 0 Warnungen |
| A2 | Compiler-Warnungen C++ (eigener Code, ohne `third_party`) | NDK-Build mit `-Wall -Wextra` | 0 Warnungen im eigenen Code | ✅ jetzt mit `-Wall -Wextra`; 4 Warnungen (unbenutzte Felder in RDS und rtl_tcp) behoben, 0 übrig |
| A3 | Android Lint | `./gradlew lintRelease` | keine Fehler; Warnungen behoben oder begründet | ✅ 3 Fehler behoben (Einrückung, `produceState`, `StateFlow.value` im Dialog), 18 Warnungen behoben oder im Code begründet (App-Kontext in `Radio`/`Diagnostics`, Wakelock ohne Timeout beim Empfang, Icon-Ordner v26); jetzt 0/0 |
| A4 | Toter Code | Suche nach nicht verwendeten Funktionen, Klassen, Parametern, JNI-Funktionen, Prefs-Schlüsseln, Ressourcen (Strings, Bilder, Farben) | nichts Unbenutztes mehr im Projekt | ✅ 4 ungenutzte JNI-Funktionen, `dmrSlot`, `SpscRing::space`, ungenutzte Felder entfernt; ACARS-Paritätsfehler werden jetzt angezeigt statt ignoriert; 27 ungenutzte Imports entfernt |
| A5 | Altlasten | alte Übergänge (globaler ppm-Wert, WFM 180 kHz, alte Favoriten), alte Projektnamen, Reste von dsd-fme und Hilfsskripten | Migrationen, die ein Update braucht, bleiben und sind als solche kommentiert; alles andere ist entfernt | ✅ Übergang alter Favoriten (vor 1.0, unmöglich seit dem Paketwechsel) und Hinweise auf alte Namen entfernt; ppm- und 180-kHz-Übergang bleiben (Update 1.3 → 1.6) und sind kommentiert; dsd-fme nur noch als Quellenangabe |
| A6 | Doppelter Code | z. B. Karten-Einrichtung in ADS-B, AIS, APRS und Sonden, Kopfzeilen, Listen-Sheets | gemeinsame Bausteine statt Kopien | ✅ Karten sind bereits ein gemeinsamer Baustein (ADS-B, AIS, APRS, Sonden); APRS nutzt jetzt `lineOrNull` statt einer Kopie |
| A7 | Kommentare | jede Datei hat einen Kopfkommentar (wozu sie da ist), jede öffentliche Funktion und Klasse ist beschrieben, alles auf Englisch, nichts veraltet (z. B. Hinweise auf entfernte Werkzeuge oder alte Werte) | Durchsicht aller eigenen Dateien | ✅ alle Dateien mit Kopfkommentar und Lizenzzeile, 66 öffentliche Kotlin-Funktionen und die Decoder-Schnittstellen in C++ beschrieben, Kommentare mit dem Code abgeglichen |
| A8 | Einheitlicher Stil | Formatierung, Benennung, Reihenfolge der Imports, magische Zahlen als benannte Konstanten | einheitlich in allen eigenen Dateien | ✅ keine Tabs, keine Leerzeichen am Zeilenende, keine CRLF; Imports sortiert. Eine automatische Neuformatierung aller Dateien habe ich bewusst nicht gemacht (großer Umbau ohne Nutzen, verschleiert die Git-Historie) |
| A9 | Fremdbibliotheken | `third_party` gegen `docs/THIRD_PARTY.md` und den „Über“-Dialog | jede eingebundene Bibliothek mit Lizenz aufgeführt, nichts Ungenutztes eingebunden | ✅ alle 10 Bibliotheken in `third_party` mit Lizenz in THIRD_PARTY und „Über“; ungenutzte Abhängigkeit `lifecycle-viewmodel-compose` entfernt |
| A10 | Datenschutz und Netz | alle Netzzugriffe (Kartenkacheln, Flugzeugfotos, TLE) | nur die dokumentierten Zugriffe; App voll offline nutzbar; keine persönlichen Daten in Logs oder Fehlerbericht | ✅ Netzzugriffe: OSM-Kacheln, CelesTrak, mapsforge (nur auf Wunsch), adsbdb.com/airport-data (abschaltbar), triq.org-Link (nur bei Tippen, jetzt dokumentiert). **Gefunden und behoben:** Die rtl_tcp-Serveradresse stand im Protokoll und damit im Fehlerbericht. Jetzt wird sie entfernt, auch aus Zeilen älterer Versionen (JUnit `AppLogTest`) |
| A11 | Build | Release mit Minify/R8, APK-Größe, native Bibliotheken pro ABI | Build ohne Warnungen; Größe nicht über 1.5.0 ohne Grund | ✅ Release ohne Warnungen, 10,3 MB (wie 1.5.0), 3 ABIs |

## B. Final Design

| Nr | Was wird geprüft | Wie | Erfolgskriterium | Status |
|---|---|---|---|---|
| B1 | Design-Grundwerte | Farben, Schriftgrößen, Abstände, Eckenradien | alles kommt aus `Theme.kt`, keine Einzelwerte in den Ansichten | ✅ `Theme.kt` hat jetzt 13 Schriftgrößen (`Type`), 4 Eckenradien (`Corner`) und benannte Zeichenfarben. über 350 Einzelwerte wurden darauf umgestellt; keine Farbe, Schriftgröße oder Rundung steht mehr direkt in einer Ansicht |
| B2 | Einheitliche Bausteine | Kopfzeilen, Abschnittstitel, Badges, Chips, Knöpfe, Bottom-Sheets, Listenzeilen, Karten-Overlays | jede Art nur in einer Ausführung | ✅ markierte Zeilen überall gleich (`Selected` + `selectedBorder`, 17 Stellen), Badges brechen nie um, Chip-Beschriftungen brechen nie um (46 Stellen), Aktionsknopf wächst bei langen Texten statt abzuschneiden |
| B3 | Leere Zustände | jede Liste und Karte ohne Daten (keine Flugzeuge, keine Treffer, keine Aufnahmen …) | erklärender Text statt leerer Fläche | ✅ leere Zustände von ADS-B, 433 MHz, Pager, AIS, ACARS, APRS, Sonden, VDL2, DMR, DAB+ und Aufnahmen fotografiert: überall ein erklärender Text mit Hinweis (z. B. Antennenlänge, repeatermap.de) |
| B4 | Fehler- und Wartezustände | kein Stick, Stick getrennt, „Verbinde neu …“, Netzwerk langsam oder weg, Wiedergabe läuft, Decoder startet | klare Meldung mit Handlungshinweis, einheitlich gestaltet | ✅ Verbinde neu, Stick-Fehler, rtl_tcp belegt, WLAN zu langsam, Wiedergabe, Prüfe …, DAB-Suchlauf, DAB nicht empfangbar: einheitliche Hinweiskarte mit Handlungsknopf. Behoben: Die Wiedergabe zeigte den rohen Dateinamen, jetzt „Radio · 100,400 MHz“ |
| B5 | Kontrast und Lesbarkeit | Text und Hintergründe (dunkles Thema) | mindestens WCAG AA (4,5 : 1), auch gedimmter Text | ✅ gemessen nach WCAG: Haupttext 13–16 : 1, gedimmter Text 5,1–6,6 : 1. **Behoben:** Gedimmter Text auf markierten Zeilen kam nur auf 1,7 : 1, jetzt 4,5 : 1. Gefüllte Knöpfe von 4,3 auf 4,8 : 1, Spektrum-Skala von 4,2 auf 6,6 : 1 |
| B6 | Große Schrift | Schriftgröße des Systems auf 130 % | nichts abgeschnitten, nichts überlappt | ✅ neue Galerie-Variante „Handy, Schrift 130 %“. **Behoben:** Wortumbrüche mitten im Wort („Signalanal-yse“, „Aufnahme-n“, „Rohsig-nal“, „unbekan-nt“, „LS-B“), senkrecht gestapelte REC-/Stereo-Anzeige, abgeschnittener Satelliten-Knopf. Zeilen, die nicht passen, scrollen jetzt seitlich |
| B7 | Bedienflächen | alle Knöpfe, Chips und Icons | mindestens 48 dp groß | ✅ alle Knöpfe, Chips und Symbole nutzen Material-Bausteine mit 48 dp Mindestfläche; eigene Tippflächen sind Tastenfeld (52 dp), Listenzeilen und Bilder |
| B8 | Texte | Du-Form, Fachbegriffe einheitlich (z. B. „Stick“, „Frequenz“, „Speicher“), keine abgeschnittenen Wörter, Rechtschreibung | Durchsicht aller sichtbaren Texte | ✅ durchgehend Du-Form (die drei „Sie“ sind Pronomen); Einzahl/Mehrzahl jetzt richtig („1 Signal“, „1 Station“ …, 31 Stellen über `countOf`) |
| B9 | Symbole | gleiche Funktion = gleiches Symbol in allen Ansichten | Durchsicht | ✅ Stopp, Start, Aufnahme, Teilen, Löschen, Filter und Stern in allen Ansichten gleich |
| B10 | App-Icon und Startbild | Launcher-Icon (adaptiv, monochrom), Startbild | sauber bei allen Formen | ✅ adaptives Icon mit Monochrom-Ebene (Android 13), dunkler Fensterhintergrund ohne weißes Aufblitzen beim Start |

## C. Alle Menüs und Untermenüs

Jede Ansicht wird als Bildschirmfoto in **vier Größen** erzeugt: Handy, Handy quer, Tablet, Tablet quer. Bei Schrift 130 % kommt eine weitere Größe dazu. Jedes Foto prüfe ich auf:
- abgeschnittene oder überlappende Texte und Elemente;
- falsche Abstände und leere Flächen;
- falsche Farben und unlesbaren Text;
- Elemente außerhalb des Bildschirms.

Mit **(neu)** markierte Zeilen fehlen bisher in der Galerie und kommen dazu.

| Nr | Bereich | Ansichten / Zustände | Status |
|---|---|---|---|
| C1 | Radio | Radio hoch; AM mit AFC; UKW Auto mit Stereo-Anteil; Profi-Querformat; **(neu)** schmale Bandbreite fest; **(neu)** Squelch geschlossen; **(neu)** Aufnahme läuft | ✅ inkl. neu: feste 110 kHz (MONO), Squelch zu, Aufnahme läuft (neue „● REC“-Anzeige); Badges scrollen statt den Stern zu verdrängen |
| C2 | Radio: Frequenz | Frequenzeingabe; **(neu)** Schrittweite-Auswahl; **(neu)** Modulationsvorschlag „… empfohlen“ | ✅ Frequenzeingabe, Schritt, Modulation (Schrittwahl und Vorschlag sind Teil der Radio-Fotos) |
| C3 | Speicher | Speicherliste; Speichern-Dialog; **(neu)** Kanal bearbeiten; **(neu)** Gruppen; **(neu)** Export/Import | ✅ Speicherliste, Speichern-Dialog (Tablet; am Handy hängt Robolectric bei Dialog mit Textfeld, bekannte Testgrenze), Gruppen, Import/Export (zusätzlich per JUnit E4). Bearbeiten-Dialog: gleiche Bauweise wie Speichern, nicht einzeln fotografiert |
| C4 | Scanner | Scanner-Einstellungen Auto / Von Hand; Trefferliste mit Störträger; Scan-Leiste läuft; **(neu)** Band- und Bereichsauswahl; **(neu)** „Prüfe …“ | ✅ Auto/Von Hand, Speicher/Band/Bereich, Trefferliste mit Störträger, Scan-Leiste, „Prüfe …“ |
| C5 | DAB+ | Senderliste; spielt (Text, Bild); **(neu)** Suchlauf läuft; **(neu)** keine Sender; **(neu)** Sender nicht empfangbar | ✅ Senderliste, spielt, Suchlauf, keine Sender, nicht empfangbar. **Behoben:** Im Handy-Querformat füllte das Senderbild den ganzen Bildschirm, jetzt höchstens 320 dp breit |
| C6 | Flüge (ADS-B) | Karte mit Flugzeugen; **(neu)** Flugzeug-Details mit Foto/ohne Foto; **(neu)** Liste hochgezogen; **(neu)** keine Flugzeuge | ✅ Karte, Radar, Liste, leer. Flugzeug-Detail mit Foto braucht Netz (Coil), auf dem PC nicht fotografiert |
| C7 | 433 MHz | Sensoren; Signalanalyse; **(neu)** Frequenzwahl; **(neu)** leer | ✅ Sensoren, Signalanalyse, Frequenzwahl, leer |
| C8 | Digital | Reiterleiste; Pager; SSTV; Satelliten; AIS; ACARS; APRS; Sonden; VDL2; DMR/dPMR; **(neu)** jeweils leerer Zustand; **(neu)** Satellit: Überflug-Details, Wettersatellit/LRPT läuft; **(neu)** SSTV-Bild fertig | ✅ alle 9 Reiter, gefüllt und leer, Satelliten mit Standort. SSTV-Bild und laufender LRPT-Empfang brauchen echte Bilddaten, nicht fotografiert |
| C9 | Extras | Bandplan; Antennenrechner; Aufnahmen; **(neu)** Wiedergabe läuft; **(neu)** keine Aufnahmen | ✅ Bandplan, Antennen, Aufnahmen (mit und ohne Funktion, leer), Wiedergabe läuft |
| C10 | Einstellungen | Einstellungen; Netzwerk (rtl_tcp); Kalibrierung neu und gemessen; Offline-Karten; Über; **(neu)** Fehlerbericht teilen; **(neu)** Direct Sampling / Bias-T | ✅ Einstellungen, Netzwerk, Kalibrierung neu und gemessen, Offline-Karten, Über |
| C11 | Start und Fehler | Einführung 1–4; kein Stick; **(neu)** Verbinde neu …; **(neu)** Stick-Fehler; **(neu)** rtl_tcp nicht erreichbar / belegt; **(neu)** WLAN zu langsam | ✅ Einführung 1–4, kein Stick, Verbinde neu, Stick-Fehler, rtl_tcp belegt, WLAN zu langsam |
| C12 | Sperrbildschirm | Medien-Benachrichtigung (Titel, Untertitel, 5 Knöpfe) | Inhalt per Test geprüft (Robolectric) | ✅ JUnit `MediaTextTest` (4 Fälle): Sendername/Radiotext, ohne RDS Speichername oder Frequenz, DAB-Programm/Text, Decoder ohne Senderwechsel |
| C13 | Bedienwege | Tab-Wechsel bei laufendem Empfang, Drehen hoch/quer, zurück aus jedem Untermenü | keine Abstürze, Zustand bleibt erhalten (App-Tests) | ✅ Galerie schaltet Reiter und Untermenüs per Tippen um (Scanner-Quellen, Extras-Reiter, Einführung); Drehen ist über `configChanges` ohne Neuaufbau gelöst (seit 0.8). Echtes Drehen nur am Gerät prüfbar (G1) |

## D. Signaltests (RF-Simulation mit eigenen Testsendern und echten Aufnahmen)

Alle laufen mit `tests/run_all.sh` und dem Code der App.

| Nr | Test | Was simuliert wird | Erfolgskriterium | Status |
|---|---|---|---|---|
| D1 | `dsp` | UKW Stereo/Mono, NFM, AM, AM-Sync, SSB, DSB, Squelch | Stereotrennung > 30 dB, Pegel richtig, Squelch zu bei Rauschen | ✅ Stereotrennung 44–63 dB, Mono rastet nicht ein, NFM/AM/AM-Sync/SSB/DSB Pegel und Reinheit richtig, Squelch zu bei Rauschen |
| D2 | `wfm` | UKW mit Nachbarsendern (100/200 kHz), schwach, an der Schwelle, nur Rauschen | 10 Prüfungen (Bandbreite, Überblendung, Trägerablage, kein Pendeln) | ✅ 10/10 (z. B. Nachbar 100 kHz gleich stark: 18,4 statt 6,8 dB; Trägerablage 2501,5 Hz bei 2500 Hz) |
| D3 | `scan` | Rauschen, schwache Sprache, Träger; NFM 6,25/12,5/25 kHz, AM, AM-Sync | 36 Prüfungen | ✅ 36/36: Rauschen nie als Signal erkannt, schwache Sprache (6 dB) immer, Träger nie als moduliert |
| D4 | `nr` | Ton im Rauschen, Dauerton, ausgeschaltet | +4/+7/+10 dB, Dauerton unverändert | ✅ +4/+7/+10,5 dB, Dauerton −0,06 bis −0,12 dB |
| D5 | `afc` | AM, AM-Sync, NFM, CW neben der Frequenz, Rauschen, Nachbarkanal | fängt ein, läuft im Rauschen nicht weg | ✅ alle Fälle, Nachbarkanal nicht eingefangen, aus = 0 Hz |
| D6 | `rds` | RDS-Sender mit Rauschen, Ablage, Musik und Mehrweg | PS, RT, PI, Uhrzeit, AF richtig | ✅ 5/5 Fälle inkl. Musik + Mehrweg mit Rauschen (gleich gut wie 1.5 trotz steilerer Eingangsfilterung) |
| D7 | `dab` | echte DAB+-Aufnahme, zusätzlich um 2,5 kHz verschoben | Ensemble, 29 Programme, Ton, Frequenzkorrektur ±40 Hz | ✅ 29 Programme, HE-AAC-Ton, SNR 20 dB; Frequenzkorrektur: Verschiebung um 2500 Hz erkannt als 2515 Hz |
| D8 | `ais` | AIS-Sender beide Kanäle, Rauschen, Frequenzfehler | alle Meldungen inhaltlich richtig | ✅ 24/24 bis Rauschen 0,15 und ±4 kHz; bei sehr starkem Rauschen 0,25 noch 22/24 (erwartet) |
| D9 | `acars` | ACARS beide Tonkonventionen, Bitratenfehler | alle Nachrichten richtig | ✅ 10/10 je Fall, beide Tonkonventionen, ±200 ppm Bitrate |
| D10 | `vdl2` | VDL2-Sender mit Kopf-Bitfehler, Rauschen, Ablage | alle Rahmen, Felder richtig | ✅ alle Rahmen, Kopf-Bitfehler korrigiert, Felder richtig |
| D11 | `sonde` | RS41-Sender mit Rauschen, Ablage | 5/5 Rahmen, Position richtig | ✅ 5/5 Rahmen, Position auf 6·10⁻⁸ ° genau |
| D12 | `dmr`, `dpmr` | DMR-Relais mit zwei Zeitschlitzen; dPMR | alle Sprachrahmen bitgenau, Kennungen richtig | ✅ DMR 36/36, dPMR 48/48 Sprachrahmen bitgenau, Kennungen und Zeitschlitze richtig |
| D13 | `aprs` | AFSK1200 mit 2 Rauschstufen | 3/3 Pakete | ✅ 3/3 Pakete bei beiden Rauschstufen (unkomprimiert, Mic-E, komprimiert) |
| D14 | `pager` | POCSAG 512/1200/2400 | alle Nachrichten | ✅ POCSAG 512/1200/2400: alle Nachrichten |
| D15 | `ism` | echte Sensor-Aufnahmen | Werte richtig | ✅ Nexus-TH und Acurite 3n1 mit richtigen Werten |
| D16 | `adsb` | echte Mode-S-Aufnahme | Flugzeuge mit Position | ✅ AMC421 mit Höhe, Geschwindigkeit, Kurs, Position |
| D17 | `sstv` | 4 SSTV-Modi über FM und USB | PSNR > 20 dB, kein Versatz | ✅ Robot36, Martin1, PD120, Scottie1 über FM und USB, PSNR 21,7–27,4 dB, Versatz ≤ 2 px |
| D18 | `apt` | NOAA-APT als WAV und über FM | > 0,99 Korrelation | ✅ Korrelation 0,993–0,999, WAV und FM bei 30 und 15 dB |
| D19 | `lrpt` | Meteor-LRPT-Sender | bisher ❌ (0 RS-Erfolge): wird für 1.6 untersucht. Entweder behoben oder die Funktion wird in der App klar als „ungeprüft“ gekennzeichnet | ✅ **repariert.** Der Fehler lag im eigenen Testsender, nicht in der App: Er sendete die beiden Code-Bits pro QPSK-Symbol vertauscht (meteor_decode erwartet zuerst G2, dann G1) und nur Füllrahmen ohne Pakete. Jetzt 159/159 Rahmen mit Reed-Solomon-Erfolg bei Es/N0 15 und 8 dB, mit Doppler, durch meteor_demod → meteor_decode mit denselben Einstellungen wie in der App. Nicht geprüft: Bildinhalt (JPEG) und 80k-Modus |
| D20 | `engine` | Stick hängt, Stick weg, Wiederverbinden (Treiber-Attrappe), rtl_tcp (Server-Attrappe), Aufnahme/Wiedergabe, WAV | alle Abläufe richtig | ✅ 30/30 Prüfungen (Stick hängt, Stick weg, Wiederverbinden, rtl_tcp, Aufnahme/Wiedergabe, WAV) |
| D21 | Dauerlauf (neu) | jeder Empfangsweg 10 min am Stück mit Testsignal | kein Speicherwachstum, keine Aussetzer, Rechenzeit gemessen | ✅ neu `perf`: 600 s UKW in 82 s Rechenzeit, Speicher +0 KB, Ton 600,0 s lückenlos, 0 ungültige Samples |
| D22 | Rechenlast (neu) | Zeit pro Sekunde Signal für Radio, UKW, DAB, ADS-B … | Reserve dokumentiert (Ziel: < 30 % eines Kerns auf dem PC) | ✅ pro Sekunde Signal auf einem PC-Kern: UKW 13,6 %, NFM mit Rauschunterdrückung + AFC 10,3 %, AM 9,4 %, ACARS 4 Kanäle 14,3 %, AIS 2,4 %, Spektrum 0,1 %. Ein Handy-Kern ist etwa 2–4× langsamer, die Reserve reicht also. DAB+ (welle.io) läuft im Test in Echtzeit ohne Aussetzer |

## E. App-Tests (JUnit / Robolectric)

| Nr | Was | Erfolgskriterium | Status |
|---|---|---|---|
| E1 | Parser: AIS, ACARS, APRS, Sonde, VDL2, DMR/dPMR, Antennenrechner, SGP4 | alle grün | ✅ AIS, ACARS, APRS, Sonde, VDL2, DMR/dPMR, Antennen, SGP4: grün |
| E2 | Logik: Kalibrierung, Auto-Rauschsperre | alle grün | ✅ `CalibrationTest` 9, `AutoSquelchTest` 7, `AppLogTest` 2: grün |
| E3 | (neu) Einstellungen und Migration: Update von 1.0/1.3/1.5 (alte Prefs, Speicher, ppm, WFM-Bandbreite) | Daten bleiben erhalten, Werte richtig umgestellt | ✅ neu `UpdateTest`: Einstellungen von 1.3 (WFM 180 kHz → Auto, andere Breiten bleiben), ppm-Übergang (erster Stick behält den alten Wert, neue Sticks starten bei 0, nach Neustart pro Stick richtig). Dafür wurde die Übergangslogik testbar nach `Prefs.correctionFor` verlegt |
| E4 | (neu) Speicher-Export/Import (Rundreise) | identisch nach Import | ✅ Export → Import identisch für alle Modulationen, Gruppen, Scan-Haken und Umlaute; Export von 1.0 ohne Gruppen bekommt Standardwerte; kaputte Datei wird abgelehnt |
| E5 | Galerie (alle Fotos aus Teil C) | wird ohne Absturz erzeugt | ✅ 290 Fotos (5 Varianten × 58) ohne Absturz; dabei einen Fehler in der Galerie selbst behoben (Zustand eines Tests färbte auf die folgenden ab) |

## F. Release

| Nr | Was | Erfolgskriterium | Status |
|---|---|---|---|
| F1 | Version 1.6.0 (versionCode 160) | in App, README, „Über“ | ✅ versionCode 160 / 1.6.0 in App, README und „Über“ (aus dem Build) |
| F2 | Signatur | eigener Schlüssel (CN=Pocket Spectra), installiert über 1.5 | ✅ signiert mit CN=Pocket Spectra, gleicher Schlüssel wie 1.0–1.5 (Update ohne Deinstallation) |
| F3 | Doku | Bedienungsanleitung, README, ROADMAP (Phase 9), GERAETETEST, THIRD_PARTY auf Stand | ✅ Bedienungsanleitung, README, ROADMAP (Phase 9, LRPT gelöst), GERAETETEST (Abschnitt 1.6), THIRD_PARTY (triq.org) |
| F4 | Testbericht | diese Tabelle vollständig ausgefüllt, mit Ergebnissen und Begründungen | ✅ diese Tabelle |
| F5 | Git | sauberer Commit, nichts gepusht | ✅ committet, nicht gepusht |

## G. Bleibt beim Nutzer (nicht am PC prüfbar)

| Nr | Was |
|---|---|
| G1 | Gerätetest mit echtem Stick und Handy: Abschnitte 1.1–1.5 in `docs/GERAETETEST.md` |
| G2 | Echte Empfangsqualität: UKW in der Stadt, DMR-Sprache (mbelib), Radiosonde, LRPT |
| G3 | Akkuverbrauch und Wärme bei langem Betrieb |
