# Projektplan Pocket Spectra

Stand: 30.12.2026 · aktuelle Version 1.23.0 (29.12.2026)

Was seit 1.19 dazukam, steht je Version in den [Releases](https://github.com/Krypt0pr0xy/PocketSpectra/releases): Amateurfunk-Satelliten mit Doppler-Nachführung und Ebenen im Spektrum (1.20), DX-Cluster (1.21), Anleitung in der App und Hinweis vor geplanten Starts (1.22), DECT-Belegung mit HackRF One oder rad1o (1.23).

Grundsätze für jede Etappe:
1. **Offline zuerst.** Jede Funktion muss ohne Internet laufen. Online-Daten (Kartenkacheln, Bahndaten, Fotos) sind ein Zusatz, werden gespeichert und bei Verbindung aufgefrischt.
2. **Erst testen, dann ausliefern.** Jede Etappe bekommt einen Test auf dem PC (`tests/run_all.sh`), ein APK in `releases/` und einen Git-Commit.
3. **Eine Etappe zur Zeit.** Die nächste beginnt erst, wenn die laufende abgehakt ist. Neue Wünsche kommen in diesen Plan und nicht dazwischen.
4. **Polishing kommt in Phase 3.** Bis dahin geht Funktion vor Aussehen.
5. **Nichts geht verloren.** Jede Funktion steht mit Nummer und Prüfung in [FUNKTIONSLISTE.md](FUNKTIONSLISTE.md). Vor jeder Version laufen alle Prüfungen, nicht nur die der neuen Funktion; eine neue Funktion bekommt eine Zeile und einen Test (Regeln in der Liste, ab 1.8.2).

---

## Phase 1 – Grundlagen ✅ abgeschlossen (0.1.0 – 0.2.3)

- [x] Eigener USB-Treiber (libusb + librtlsdr), kein Zusatz-App nötig
- [x] Radio: WFM-Stereo, NFM, AM, USB, LSB, CW, Spektrum/Wasserfall
- [x] DAB+ (welle.io)
- [x] 433 MHz: Sensoren (rtl_433) und Signalanalyse
- [x] Flugzeuge: ADS-B (dump1090), Radar und Liste
- [x] Pager: POCSAG/FLEX (multimon-ng)
- [x] Stabilität: Wiederverbinden, Watchdog, Fehlerbericht, eigenes Protokoll

## Phase 2 – Funktionsausbau ✅ abgeschlossen (0.3.0 – 0.8.0)

| Etappe | Inhalt | Status |
|---|---|---|
| 2.1 | Radio: AM-Sync/DSB, alle Bänder (LW/MW/KW), Bandplan, Speicherkanäle, Scanner | ✅ 0.3.0 |
| 2.2 | Flugzeuge: OSM-Karte, Foto, Airline, Route | ✅ 0.4.0 (Überarbeitung in 2.6) |
| 2.3 | SSTV-Decoder, Tab „Digital“ | ✅ 0.5.0 |
| 2.4 | Offline-Betrieb: eingebaute Grundkarte, Airline-Tabelle | ✅ 0.5.1 |
| **2.5** | **Wettersatelliten** (Details unten) | ✅ 0.6.0 – 0.6.2 |
| 2.6 | Karte überarbeiten (Details unten) | ✅ 0.7.0 |
| **2.7** | **Zusatz-Decoder:** RDS (UKW), AIS (Schiffe auf der Karte), ACARS (Flugzeug-Textnachrichten), LoRa/Meshtastic | ✅ 0.7.1–0.7.7 (LoRa/Meshtastic zurückgestellt, seit 1.26.0 da: 13.14) |
| 2.8 | Neuer App-Name **Pocket Spectra** (Logo bleibt; vorgezogen) | ✅ 0.7.4 |
| 2.9 | **Querformat-Profimodus** im Radio: großes Spektrum/Wasserfall über die ganze Breite, daneben Frequenz, Modulation, Bandbreite, Schritt, Squelch; Abstimmen per Tippen/Ziehen im Spektrum | ✅ 0.8.0 (Wunsch vom 20.11.2026) |

### 2.5 Wettersatelliten

Schritte: **2.5a** Bahnvorhersage ✅ 0.6.0 · **2.5b** NOAA-APT-Decoder ✅ 0.6.1 · **2.5c** Meteor-LRPT ✅ 0.6.2 (ohne PC-Test, siehe unten)

- Bahnvorhersage (SGP4) mit Überflugliste: Zeit, maximale Höhe, Richtung
- Bahndaten (TLE) eingebaut. Mit Internet werden sie automatisch von CelesTrak aktualisiert, ohne Internet werden die gespeicherten genutzt und es erscheint ein Hinweis auf das Alter der Daten.
- **NOAA-APT-Decoder** (137,1 / 137,62 / 137,9125 MHz): live vom Stick und aus WAV-Aufnahmen. Bild mit Kanal A/B, Telemetrie, Rauschfilter.
  *Hinweis: Alle NOAA-POES-Satelliten wurden 2025 abgeschaltet (NOAA-15 als letzter am 19.08.2025). Live gibt es derzeit kein APT-Signal, der Decoder ist für Aufnahmen und für den Fall gedacht, dass wieder ein APT-Sender aktiv wird.*
- **Meteor-M LRPT** (137,1 / 137,9 MHz, digital): die aktuell empfangbaren Wettersatelliten
- Automatische Aufnahme beim Überflug (optional), Bildergalerie
- **Hinweis zu 2.5c:** Auf Wunsch des Nutzers ohne PC-Test ausgeliefert (20.11.2026); getestet wird bei einem echten Überflug. Der vorbereitete Test `bash tests/run_all.sh lrpt` (eigener LRPT-Testsender → meteor_demod → meteor_decode) kann jederzeit nachgeholt werden.

### 2.6 Karte
- Normale Straßenkarte (OSM Standard, hell, Straßen und Gebäude) statt der invertierten Darstellung
- Offline-Straßenkarten: Kartendatei pro Land/Region herunterladen (Mapsforge-Format) und offline nutzen
- Bessere Bedienung: Flugzeugliste als ausziehbares Feld über der Karte, Tippen in der Liste zentriert das Flugzeug, Wechsel Karte ↔ Detail ohne Umweg

### 2.7 Zusatz-Decoder

Schritte: **2.7a** RDS ✅ 0.7.1 · **2.7b** AIS ✅ 0.7.2 · **2.7c** ACARS ✅ 0.7.7 · **2.7d** LoRa/Meshtastic ⏸ zurückgestellt (Entscheidung des Nutzers, 20.11.2026), umgesetzt in 1.26.0 (13.14)

- **RDS** (UKW): eigener Decoder im WFM-Empfänger (57-kHz-Hilfsträger, Costas-Schleife, Biphase, Blocksynchronisation mit Fehlerkorrektur). Anzeige von Sendername (PS), Radiotext, Programmart, Verkehrsfunk (TP/TA), Senderzeit, Alternativfrequenzen. Sendername wird beim Speichern als Name vorgeschlagen. Test: eigener RDS-Sender im kompletten Stereo-Multiplex (`tests/run_all.sh rds`).
- **AIS** (161,975 / 162,025 MHz): eigener Decoder, beide Kanäle gleichzeitig (Stick auf 161,95 MHz, 288 kS/s), GMSK 9600 Bd, NRZI, HDLC, CRC; Frequenzfehler des Sticks wird automatisch gelernt. Schiffe, Landstationen und Seezeichen mit Name, Typ, Flagge, Kurs, Fahrt, Ziel auf der Karte (Digital → AIS) und in einer Liste. Funktioniert offline. Tests: eigener AIS-Sender mit echten AIVDM-Nutzdaten (`tests/run_all.sh ais`), Parser gegen die gpsd-Beispielmeldungen (JUnit).
- **ACARS** (131,525 / 131,725 / 131,825 / 131,850 MHz): eigener Decoder, alle vier europäischen Kanäle gleichzeitig (Stick auf 131,675 MHz, 960 kS/s), AM → MSK 2400 Bit/s → ARINC-618-Rahmen mit Parität und CRC. Rahmen- und CRC-Konventionen mit dem Quellcode von acarsdec abgeglichen (nur gelesen); die Ton/Bit-Zuordnung wird in beiden Varianten parallel dekodiert, die CRC entscheidet. Anzeige: Kennzeichen, Flugnummer, Richtung, Label mit Erklärung, Text, Suche, Leermeldungen ausblendbar (Digital → ACARS). Tests: eigener ACARS-Sender (`tests/run_all.sh acars`), Parser (JUnit). Verknüpfung mit der Flugzeugkarte ist nicht möglich, solange ein Stick nur eine Funktion gleichzeitig kann.
- **LoRa/Meshtastic** – *zunächst zurückgestellt, seit 1.26.0 umgesetzt (13.14):* mit dem Stick nur Mithören, deutlich unempfindlicher als ein LoRa-Chip, großer Aufwand (eigener LoRa-Decoder mit Fehlerkorrektur, Entschlüsselung, Protobuf), Nutzen nur bei Meshtastic-Knoten in der Nähe. Ursprünglicher Plan: (869,525 MHz, EU): LoRa-Empfang (Long Fast), Meshtastic-Pakete des öffentlichen Standardkanals entschlüsseln: Textnachrichten, Knoten und Positionen auf der Karte.

**Rückmeldungen nach Gerätetest (0.7.3):** RDS zeigte am echten Sender keinen Text → UKW-Empfangsfilter war zu eng (beschnitt den 57-kHz-Bereich), jetzt breiter, Stereo-Trennung neu abgeglichen (~50 dB), Radiotext nimmt halbe Blöcke an, Test mit Musik + Mehrweg ergänzt. DAB+: Suchlauf ergänzt die Liste statt sie zu ersetzen und speichert nach jedem Kanal, Favoriten, Suchfeld, Löschen in den Einstellungen. Flugzeuge/Schiffe: Kopfzeile zweizeilig, ausgewähltes Flugzeug eingeklappt nur als Kurzinfo, Pfeil zum Auf-/Zuklappen, Liste unten nicht mehr abgeschnitten. Satelliten: sichtbarer Empfangsknopf (Karte „Empfang starten“ und am Überflug).

**Umbenennung (0.7.4):** sichtbarer Name überall „Pocket Spectra“ (App, Titel, Benachrichtigung, Fehlerbericht, Exporte, Protokoll, Kennung bei Online-Diensten, APK-Dateien). Die interne Android-Kennung wurde in Phase 4 (1.0.0) auf `app.pocketspectra` umgestellt.

**RDS-Diagnose (0.7.5):** Nutzer sieht am echten Sender weiterhin keinen Radiotext. RDS-Statuszeile (Blöcke gut/gesamt) immer sichtbar, Radiotext erscheint schon teilweise, Knopf „Aufnahme für Diagnose“ (8 s UKW-Multiplex als WAV zum Teilen), PC-Werkzeug `tests/rds/replay.cpp` spielt solche Aufnahmen in den Decoder. Nutzer bestätigt: RDS funktioniert jetzt.

**Scanner (0.7.6):** Band- und Bereichs-Scan blieb im gerade dargestellten Bereich hängen: nach jedem Treffer wurde dasselbe Fenster erneut geprüft, bei zwei oder mehr aktiven Kanälen endlos. Jetzt wird jeder Kanal pro Fensterbesuch höchstens einmal gehört (max. 4 je Besuch), danach geht es weiter durch das ganze Band.

### 2.9 Querformat-Profimodus
- Handy quer: Titel- und Navigationsleiste verschwinden, die Tabs liegen als schmale Leiste links (gilt für alle Tabs).
- Radio quer: Spektrum und Wasserfall füllen den Bildschirm, Zoom 1×–16× mit Plus/Minus, oben links Modulation, Bandbreite, Stereo/Squelch, Sendername und Radiotext.
- Rechte Bedienleiste: Frequenz (Ziffern wischen, Tippen öffnet die Tastatur), ◀ Start/Stopp ▶, Speichern, Schritt, Signalstärke, Modulation, Bandbreite, Squelch, Lautstärke, RDS.
- Drehen unterbricht nichts: die Ansicht wird ohne Neustart der Activity umgebaut.

## Phase 3 – Polishing ✅ 0.9.1 (Gerätetest durch den Nutzer offen)

| Schritt | Inhalt | Status |
|---|---|---|
| 3.0 | Bildschirmfotos am PC (Robolectric + Roborazzi, `ScreenshotTest`), damit Gestaltung prüfbar ist | ✅ |
| 3.1 | Theme: helle Textfarbe überall (behebt dunklen Text auf dunklem Grund, u. a. im Querformat), einheitliche Schriftgrößen, Frequenzanzeige passt sich der Breite an („MHz“ brach um) | ✅ 0.9.0 |
| 3.2 | Einheitliche Bedienung: gleiche Kopfkarte (Symbol, Titel, Beschreibung, Einstellungen, Startknopf, Status, Mithören) in Pager, SSTV, 433 MHz, ACARS; Kartenansichten mit zweizeiliger Kopfzeile | ✅ 0.9.0 |
| 3.3 | Einstiegshilfe beim ersten Start (Funktionen, Stick/OTG, Antennenlängen, Offline/Datenschutz), erneut aufrufbar in den Einstellungen | ✅ 0.9.0 |
| 3.4 | Ausführlicher Test auf echten Geräten: Checkliste `docs/GERAETETEST.md` | ⏳ Nutzer |
| 3.5 | Rückmeldung Gerätetest 1: Knöpfe im Radio einzeilig (Speicher/Scanner mit Symbol); Scanner-Bedienleiste (Stopp, Weiter, Halten, Sperren) direkt unter dem Spektrum, Ansicht springt beim Start nach oben; Lautstärkeregler entfernt (Lautstärke über die Handytasten) | ✅ 0.9.1 |
| 3.6 | Neues Menü „Extras“ (funktioniert ohne Stick): Bandplan (aus dem Radio hierher verschoben, Tippen stimmt im Radio ab) und Antennenrechner (Dipol, Monopol/Groundplane, 5/8 λ, V-Dipol, J-Pole, Koax-λ/4; Verkürzungsfaktor wählbar) | ✅ 0.9.1 |

Bildschirmfotos erzeugen: `./gradlew :app:testDebugUnitTest --tests '*ScreenshotTest*' -Proborazzi.test.record=true` → `app/build/screens/`

## Phase 4 – Finalisierung ✅ 1.0.0 (Gerätetest durch den Nutzer offen)

Ziel (Nutzer, 22.11.2026): fertige Version für eine Präsentation im kleinen Kreis – Code, Inhalt und Gestaltung komplett, Dokumentation, Altlasten bereinigt. Noch kein Push auf GitHub.

| Schritt | Inhalt | Status |
|---|---|---|
| 4.1 | Polishing aller Ansichten und Untermenüs (Navigationsleiste, Bottom-Sheets, Dialoge, Listen mit Beispieldaten), geprüft mit Bildschirmfotos. Eigene untere Leiste (Symbole nicht mehr gequetscht, Beschriftung mittig), Texte schrumpfen statt umzubrechen, Frequenzanzeige unabhängig von der Systemschrift, Kopfkarten mit Beschreibung über volle Breite, RDS-Diagnosezeile entfernt | ✅ 1.0.0 |
| 4.1b | Dynamisches Layout für jede Bildschirmgröße (Nutzerwunsch 22.11.2026): kleines Handy mit großer Schrift, großes Handy, Handy quer, Tablet hoch und quer. Schmal: untere Leiste; ab 600 dp Breite: seitliche Leiste mit Beschriftung, Inhalte mit begrenzter Breite bzw. zweispaltig. Geprüft mit Bildschirmfotos in allen Größen (`GalleryTest`, 4 Größen). Handy quer: schmale Leiste; Tablet: Leiste mit Beschriftung und Titelzeile; Radio quer/Tablet quer mit großem Spektrum inkl. Speicher und Scanner; Textansichten max. 760 dp breit | ✅ 1.0.0 |
| 4.2 | Altlasten: interne Kennung und Paket auf `app.pocketspectra` (Kotlin + JNI), alte Namen, ungenutzter Code, Compiler-Warnungen, alte APKs aus dem Repository. Außerdem entfernt: RDS-Aufnahme für Diagnose (Kotlin, JNI, C++), Lautstärke-Einstellung, ungenutzte Funktionen, alter Bildschirmfoto-Test | ✅ 1.0.0 |
| 4.3 | Eigener Signaturschlüssel (Nutzerentscheidung: alte Version einmal deinstallieren). `keystore/` + `keystore.properties`, nicht in Git – sichern! | ✅ 1.0.0 |
| 4.4 | Dokumentation: README, Bedienungsanleitung, „Über & Lizenzen“ in der App (`docs/BEDIENUNGSANLEITUNG.md`, Einstellungen → „Über Pocket Spectra“) | ✅ 1.0.0 |
| 4.5 | Version 1.0.0: alle Tests, Bildschirmfotos, APK | ✅ 1.0.0 |
| 4.5a | Git-Verlauf bereinigt (Nutzerwunsch 22.11.2026): alte APKs aus allen Commits entfernt (239 MB → ca. 64 MB; der Rest sind Testaufnahmen und Fremdbibliotheken), Sicherung des alten Stands als Bundle außerhalb des Repos. Quellcode kommentiert: Kopfkommentar je Datei, KDoc/Kommentare für Klassen und Funktionen in Engine, Empfängern, Steuerung, Daten und Oberfläche, Signalwege der Decoder erklärt (Kommentare auf Englisch wie der übrige Code) | ✅ 1.0.0 |
| 4.5b | Gerätetest 1.0 durch den Nutzer (`docs/GERAETETEST.md`) | ⏳ Nutzer |
| 4.6 | Später: Verteilung (GitHub-Releases, evtl. F-Droid) | offen |

**LRPT (gelöst in 1.6.0):** Der PC-Test `tests/run_all.sh lrpt` schlug seit 0.6.2 fehl. Ursache war der eigene Testsender, nicht die App: Er sendete die beiden Code-Bits eines QPSK-Symbols in der falschen Reihenfolge. meteor_decode erwartet zuerst G2, dann G1, sichtbar an seinem Korrelator, der beim Sync-Wort die Bitpaare tauscht. Außerdem enthielt er nur Füllrahmen ohne Datenpakete, die der Decoder melden könnte. Jetzt: 159 von 159 Rahmen mit Reed-Solomon-Erfolg bei Es/N0 15 und 8 dB, mit Doppler. Der Bildinhalt (JPEG) und der 80k-Modus sind auf dem PC nicht geprüft.

## Phase 5 – Netzwerk-Stick und Feinschliff (1.1.0)

Nutzerwunsch 23.11.2026: Stick wahlweise am USB oder an einem rtl_tcp-Server (z. B. BeagleBone oder Raspberry Pi) im LAN/WLAN; Glitch im Spektrum beim Ziehen der Frequenz.

| Schritt | Inhalt | Status |
|---|---|---|
| 5.1 | Engine mit austauschbarer Quelle (`sdr_device.h`): `UsbSdr` (librtlsdr) und `TcpSdr` (rtl_tcp-Protokoll: Kopf „RTL0“, 5-Byte-Befehle für Frequenz, Rate, Gain, AGC, ppm, Direct Sampling, Bias-Tee). Lesethread leert den Socket die ganze Zeit (sonst stauen sich alte Daten beim Server), I/Q-Paare bleiben beim Verwerfen ausgerichtet, nach Ratenwechsel 200 ms verworfen. Fehler: nicht erreichbar / kein rtl_tcp / belegt | ✅ 1.1.0 |
| 5.2 | App: Einstellungen → Stick-Anschluss (USB / Netzwerk mit IP und Port), Verbindungsaufbau im Hintergrund, automatisches Wiederverbinden nach Netzausfall mit Fortsetzen der Funktion, Verbindung im Leerlauf nach 30 s getrennt (rtl_tcp sendet sonst dauernd ≥ 4 Mbit/s) | ✅ 1.1.0 |
| 5.3 | Fehler behoben: Ein Abbruch des Datenstroms direkt nach dessen Start ging verloren, der Lesethread lief weiter und der nächste Moduswechsel hing (USB und Netzwerk). Abbruch wird jetzt wiederholt, bis der Thread endet | ✅ 1.1.0 |
| 5.4 | Spektrum-Glitch behoben: Spektren tragen die Frequenz, bei der sie aufgenommen wurden (alte Bilder sprangen nach dem Umstimmen kurz an die neue Mitte); Wasserfall wird beim Umstimmen mitverschoben; beim Ziehen bleibt die Ansicht stehen (die Markierung folgt dem Finger, auch wenn der Stick darunter umstimmt) und gleitet nach dem Loslassen zurück | ✅ 1.1.0 |
| 5.5 | PC-Test `tests/run_all.sh engine` mit simuliertem rtl_tcp-Server: Verbindung, Fehlerfälle, Datenstrom ohne Lücken, Befehle, Ausrichtung nach Moduswechsel, Serverausfall. Anleitung `docs/RTL_TCP_SERVER.md` (BeagleBone, Treiber V4, systemd-Dienst, Sicherheit) | ✅ 1.1.0 |
| 5.5a | WLAN-Feinschliff (1.1.1): WLAN-Sperre während des Empfangs (sonst drosselt Android das WLAN bei ausgeschaltetem Bildschirm), Tonpuffer im Netzbetrieb 500 statt 150 ms, nach dem Umstimmen werden genau die Daten verworfen, die noch in Ring und Socket warten (statt pauschal 300 ms), Scanner wartet im Netz länger auf ein frisches Spektrum, Datenrate in den Einstellungen („30,8 von 30,7 Mbit/s“) und Warnung „WLAN zu langsam“, Anschlussart im Fehlerbericht | ✅ 1.1.1 |
| 5.6 | Gerätetest mit BeagleBone durch den Nutzer (`docs/GERAETETEST.md`, Abschnitt Version 1.1) | ⏳ Nutzer |

## Phase 6 – Neue Funktionen (1.2.0)

Nutzerwunsch 23.11.2026 nach dem Vergleich mit anderen SDR-Apps: Aufnahme/Wiedergabe, APRS, Radiosonden, VDL2, Spektrum-Zoom, Rauschunterdrückung, Sender wechseln und Lautstärke am Sperrbildschirm, DMR und dPMR. NOAA-APT bleibt drin.

| Schritt | Inhalt | Status |
|---|---|---|
| 6.1 | Sperrbildschirm: Medien-Benachrichtigung mit MediaSession (Leiser, Sender zurück, Stopp, Sender weiter, Lauter), Sendername/RDS-/DAB-Text; Kopfhörer- und Lenkradtasten. Radio springt durch die Speicherkanäle, DAB+ durch die Favoriten | ✅ 1.2.0 |
| 6.2 | Spektrum: Zwei-Finger-Zoom bis 16×, Lupe springt zur nächsten Zweierpotenz | ✅ 1.2.0 |
| 6.3 | Rauschunterdrückung NFM/AM/SSB/CW: spektrale Subtraktion (256er-Rahmen, Minimum-Verfolgung, Begrenzung auf die Nachbarschaft gegen das Unterdrücken von Dauertönen, Glättung gegen „Musical Noise“), 3 Stufen; PC-Test `nr` (+4/+7/+10 dB, Dauerton unverändert) | ✅ 1.2.0 |
| 6.4 | Aufnahme: Ton als WAV (Rate aus dem ersten Block, DAB+ 32/48 kHz), Rohsignal als cu8 mit Metadaten im Dateinamen; Schreib-Thread mit Ringpuffer. Wiedergabe von Rohsignalen als Signalquelle (`FileSdr`, Echtzeit, Endlosschleife, feste Mittenfrequenz). Extras → Aufnahmen; PC-Test im `engine`-Test | ✅ 1.2.0 |
| 6.5 | APRS: multimon-ng im APRS-Modus am NFM-Abgriff, eigener Parser (unkomprimiert, komprimiert, Mic-E, Objekte/Items, Höhe, Kurs/Geschwindigkeit), Karte mit Spuren und Liste; JUnit-Tests und PC-Test `aprs` mit eigenem AFSK-Testsender | ✅ 1.2.0 |
| 6.6 | DMR und dPMR: statt dsd-fme (Testlauf von frisch geladenem Fremdcode blockiert) eigene Decoder (`dmr.cpp`, `dpmr.cpp`): 4FSK-Sync mit Energie-Timing und Parabel-Feinabgleich, Pegel aus dem Sync; DMR mit CACH-Zeitschlitz, Superframes A–F, BPTC(196,96) für Voice-LC-Header/Terminator (TG, ID, Farbcode); dPMR mit CCH (Scrambler, 6×12, Hamming(12,8), CRC7, IDs). AMBE+2-Rahmen gehen an mbelib (`dmr_voice.cpp`, nur in der App). PC-Tests `dmr`/`dpmr` mit eigenen Sendern (alle Rahmen bitgenau, IDs, Zeitschlitze); die Klangsynthese selbst ist auf dem PC nicht getestet | ✅ 1.3.0 |
| 6.7 | Radiosonden: eigener RS41-Decoder (GFSK 4800 Bd, Kopf, XOR-Maske, Blöcke mit CRC, GPS ECEF → WGS84), Karte mit Bahn und grober Landeschätzung; PC-Test `sonde` | ✅ 1.3.0 |
| 6.8 | VDL2: eigener Decoder (D8PSK, Präambel-Sync mit Frequenzschätzung, Kopf-FEC, Scrambler, RS-Verschachtelung, AVLC/HDLC/CRC, ACARS über AVLC; ohne RS-Korrektur), 4 Kanäle; PC-Test `vdl2` | ✅ 1.3.0 |
| 6.9 | Auto-Feinabstimmung (AFC) für AM, AM-Sync, NFM, CW mit Kohärenz-Schwelle und Begrenzung auf die halbe Filterbreite, Einrasten beim Antippen im Spektrum, ppm-Vorschlag aus mehreren Sendern; PC-Test `afc` | ✅ 1.3.0 |
| 6.10 | Polishing-Durchgang: alle Ansichten (auch neue) in 4 Größen als Bildschirmfotos geprüft; Karte startet bei der ersten Station (APRS, Sonden), Kopfzeile Sonden zweizeilig, Listenhöhe unter Karten passt sich der Bildschirmhöhe an (Handy quer), ppm-Vorschlag auch im Querformat, Texte in „Über“, Einführung, Bedienungsanleitung, README, Fremdbibliotheken aktualisiert | ✅ 1.3.0 |
| 6.11 | Gerätetest 1.1–1.3 durch den Nutzer (`docs/GERAETETEST.md`) | ⏳ Nutzer |

## Phase 7 – UKW-Empfang und Kalibrierung (1.4.0)

Nutzerwunsch 26.11.2026: statt AFC bei UKW eine automatische Bandbreite; der Stick soll sich an bekannten Sendern selbst kalibrieren (ohne Internet).

| Schritt | Inhalt | Status |
|---|---|---|
| 7.1 | UKW-Kanalmonitor (`wfm_monitor.h`): alle 50 ms eine 1024er-FFT des Eingangs, Medianwerte für eigenen Kanal, Nachbarn 100 kHz (Mitte) und 200 kHz (Rand) über dem Rauschboden, Träger-Rausch-Abstand | ✅ 1.4.0 |
| 7.2 | Automatische Bandbreite 200/110/80 kHz mit Hysterese (schmal nach 0,5 s, breit erst nach 3 s), nur bei einem etwa gleich starken Sender 100 kHz daneben oder an der FM-Schwelle; feste Breiten 200/150/110/80 kHz wählbar. Erste Filterstufe steiler (192 Abgriffe): ein Sender 200 kHz daneben faltet nicht mehr in den Kanal | ✅ 1.4.0 |
| 7.3 | Weiche Stereo-Mono-Überblendung nach Rauschabstand und Nachbarn (Messung: Störungen landen vor allem im L−R-Signal, Mono bringt dort 20–25 dB); Anzeige „STEREO 40 %“ / „MONO“ | ✅ 1.4.0 |
| 7.4 | Automatische Kalibrierung: UKW-Trägerablage (Mittelwert des Diskriminators über 2 s, nur mit sauberem RDS) gegen das 50-kHz-Raster, DAB+-Frequenzkorrektur von welle.io gegen die Kanalfrequenz; Regeln in `PpmCalibrator` (ein DAB-Ensemble, zwei übereinstimmende UKW-Sender oder ein UKW-Sender 16 s lang), Korrektur ab 0,8 ppm; Wert pro Stick gespeichert. Schalter in den Einstellungen | ✅ 1.4.0 |
| 7.5 | Tests: PC-Test `wfm` (eigener Stereo-Sender mit Nachbarn und Rauschen, 10 Prüfungen), `dab` prüft die Frequenzkorrektur an der um 2,5 kHz verschobenen Aufnahme, JUnit `CalibrationTest` (9 Fälle); Galerie mit den neuen Anzeigen | ✅ 1.4.0 |
| 7.6 | Gerätetest 1.4 durch den Nutzer | ⏳ Nutzer |

## Phase 8 – Automatische Rauschsperre im Scanner (1.5.0)

Nutzerwunsch 26.11.2026.

| Schritt | Inhalt | Status |
|---|---|---|
| 8.1 | Signaldetektor (`signal_detector.h`) im Empfänger: NFM über das Verstummen des Rauschens über 8 kHz (wie die Rauschsperre eines Funkgeräts), AM/AM-Sync über die Kohärenz des Trägers nach 5 ms; Modulation: Sprachband gegen HF-Rauschen (NFM, Vergleichswert pro Kanalbreite gemessen) bzw. Hüllkurve über dem Rauschanteil (AM) | ✅ 1.5.0 |
| 8.2 | Scanner „Auto“: Schwelle aus Pegel und Schwankung kanalbreiter Rauschgruppen, +1 dB je Fehlalarm (höchstens +6, baut sich ab); jeder Fund wird ~0,3–0,6 s geprüft, Rauschen verworfen; „aktiv“ nach dem Detektor statt nach dem Pegel; Störträger (4 s stark und unmoduliert) übersprungen, beim zweiten Mal gesperrt, „Freigeben“ in der Trefferliste. „Von Hand“ wie bisher | ✅ 1.5.0 |
| 8.3 | Tests: PC-Test `scan` (Rauschen, schwache Sprache, Träger bei NFM 6,25/12,5/25 kHz, AM, AM-Sync; 36 Prüfungen), JUnit `AutoSquelchTest` (7 Fälle), Galerie | ✅ 1.5.0 |
| 8.4 | Gerätetest 1.5 durch den Nutzer | ⏳ Nutzer |

## Phase 9 – Bereinigung und Final Design (1.6.0)

Nutzerwunsch 26.11.2026: Code aufräumen, Altlasten entfernen, Kommentare, einheitliches Design, alles gründlich neu testen. Prüfplan und Ergebnisse: `docs/PRUEFTABELLE_1.6.md`.

| Schritt | Inhalt | Status |
|---|---|---|
| 9.1 | Bereinigung: Warnungen C++ (`-Wall -Wextra`) und Lint auf 0, toter Code und Altlasten entfernt, Kommentare in allen Dateien, Imports, ungenutzte Abhängigkeit; Server-Adresse aus Protokoll und Fehlerbericht entfernt | ✅ 1.6.0 |
| 9.2 | Final Design: Schriftgrößen, Radien und Farben zentral im Theme, Kontraste nach WCAG, einheitliche Markierung, Flughöhen-Farben vereinheitlicht, Einzahl/Mehrzahl, große Schrift ohne Wortumbrüche, DAB+ im Querformat | ✅ 1.6.0 |
| 9.3 | Tests: Galerie mit 58 Ansichten in 5 Varianten (neu: Schrift 130 %, leere und Fehlerzustände), PC-Test `perf` (Rechenlast, 10-Minuten-Dauerlauf), JUnit `UpdateTest`, `MediaTextTest`, `AppLogTest`; LRPT-Test repariert (Fehler im Testsender) | ✅ 1.6.0 |
| 9.4 | Gerätetest 1.6 durch den Nutzer | ⏳ Nutzer |

## Phase 10 – Voice: DMR, Squelch-Typ, Scanner im Spektrum (1.7.0)

Nutzermeldung 27.11.2026: DMR dekodiert, die Sprache ist aber stark verzerrt; Wunsch nach Kanalsuche, Spektrum und kleinerer Bandbreite bei festem Kanal.

Befund: Der Funkteil war nicht schuld (Testsender mit RRC-Formung, Rauschen, 1,5 kHz Ablage, 50 ppm Taktfehler: AMBE-Rahmen fast fehlerfrei), auch nicht die Rechenleistung (DMR braucht ~3 % eines PC-Kerns). Ursache war die Ausgabe hinter mbelib: Verstärkung sprang alle 20 ms, lineare Interpolation 8 → 48 kHz (Spiegelfrequenzen −34 dB), kein Puffer (Lücken).

| Schritt | Inhalt | Status |
|---|---|---|
| 10.1 | Sprachausgabe `voice_out.h`: Pegel wie DSD (Spitze der letzten 0,5 s, Rampe je Sample), Polyphasen-Filter 3,6 kHz, 120-ms-Puffer. Test `dmr`: Knick 0,176 → 0,009, Spiegelfrequenzen −34 → −98 dB, keine Lücken | ✅ 1.7.0 |
| 10.2 | Fester Kanal mit 240 kS/s statt 1,92 MS/s (AnalogRx `kNarrowRate`, Engine `setAnalogNarrow`): 1/8 der USB-Daten, Rechenlast 3,2 → 1,1 % (Test `perf`); DMR- und SNR-Test auch bei 240 kS/s | ✅ 1.7.0 |
| 10.3 | Kanalsuche (Scanner mit Prüfung auf DMR/dPMR-Sync), Spektrum, Liste gefundener Kanäle, Frequenz im Gesprächsprotokoll; Filterbreite wählbar (Auto = 12,5/8 kHz, gemessen am besten) | ✅ 1.7.0 |
| 10.4 | Nutzerwunsch: Reiter „Voice“ (statt „Radio“) mit Unterreitern Analog und DMR / dPMR, „Flüge“ heißt „ADS-B“ | ✅ 1.7.0 |
| 10.5 | Squelch-Typ für NFM: CTCSS (50 Töne) und DCS (104 Codes, normal/invertiert), Anzeige und Übernahme des gehörten Tons, Ton aus dem Lautsprecher gefiltert (`tone_squelch.h`, Test `tone`) | ✅ 1.7.0 |
| 10.6 | Scanner-Quelle „Spektrum“: der sichtbare Bereich um die eingestellte Frequenz | ✅ 1.7.0 |
| 10.7 | Pager: Liste bekannter Kanäle (DAPNET, e*Message 1–3, P2000) statt nur DAPNET; Pager-Spektrum zeigt die richtige Frequenzachse | ✅ 1.7.1 |
| 10.8 | Gerätetest durch den Nutzer | ⏳ Nutzer |

## Phase 11 – Sprachen (1.8.0)

Nutzerwunsch 28.11.2026: Sprachmenü in den Einstellungen, beim ersten Start Englisch mit Auswahl, die App in den bekanntesten Sprachen.

| Schritt | Inhalt | Status |
|---|---|---|
| 11.1 | Übersetzungsschicht `i18n/I18n.kt`: der deutsche Text im Code ist der Schlüssel (`tr("…{0}…", x)`, `N()` für gespeicherte Listen/Enums), Übersetzungen in `assets/i18n.txt`, Sprache als Compose-Zustand (sofortige Umstellung ohne Neustart), Zahlenformat je Sprache | ✅ 1.8.0 |
| 11.2 | Werkzeuge `tools/i18n`: Texte im Code finden und markieren (`rewrite.py`), feste Nummern (`number.py`), Übersetzungen `tr/*.txt` prüfen und zusammenführen (`merge.py`: alle Sprachen, Platzhalter); JUnit `I18nTest` prüft, dass jeder Text im Code übersetzt ist | ✅ 1.8.0 |
| 11.3 | 969 Texte in Englisch, Spanisch, Französisch, Portugiesisch (Brasilien) und Chinesisch (vereinfacht); Deutsch bleibt | ✅ 1.8.0 |
| 11.4 | Sprachwahl auf der ersten Seite der Einführung (Standard Englisch) und unter Einstellungen → Sprache; Galerie mit Ansichten in allen Sprachen | ✅ 1.8.0 |
| 11.5 | Gerätetest durch den Nutzer; Übersetzungen von Muttersprachlern prüfen lassen | ⏳ Nutzer |

### Funktionsliste und Regressionsschutz

Nutzerwunsch 28.11.2026: eine Liste aller Funktionen in den Unterlagen, damit bei Änderungen die bestehenden Funktionen erhalten bleiben und bei neuen Funktionen die alten mitgetestet werden.

| Schritt | Inhalt | Status |
|---|---|---|
| 11.10 | `docs/FUNKTIONSLISTE.md`: 76 Funktionen mit fester Nummer (A, V, D, B, F, I, G, E, X, T), je mit automatischer Prüfung und Verweis auf den Gerätetest; Regeln für neue, geänderte und entfernte Funktionen | ✅ |
| 11.11 | JUnit `FeatureListTest`: Liste und Tests passen in beide Richtungen (jede Prüfung existiert, jeder Test gehört zu einer Funktion, Gerätetest-Punkte zu Nummern); Probe mit absichtlichen Fehlern erkannt | ✅ |
| 11.12 | Oberflächentest `ControlsPresentTest` für alle Bereiche (Voice, DMR, DAB+, ADS-B, 433 MHz, Digital, Extras, Einstellungen) mit Funktionsnummern; Gerätetest-Abschnitt „Alle Funktionen“; Notfall-Codes ADS-B jetzt mit JUnit geprüft (`AdsbTest`) | ✅ |

### 1.8.2 – Squelch bei UKW, ADS-B-SNR ohne Flugzeuge

Nutzermeldung 28.11.2026 mit Bildschirmfoto: Analog auf WFM hat keinen Squelch, ADS-B zeigt kein SNR.

| Schritt | Inhalt | Status |
|---|---|---|
| 11.8 | Rauschsperre auch für WFM (nativ mit 3 dB Hysterese und 10 ms Überblendung, eigener gespeicherter Wert, Regler bis 0 dB, Pegelanzeige bis 0 dB); Host-Test `wfm` prüft offen = unverändert, zu = stumm | ✅ 1.8.2 |
| 11.9 | ADS-B-SNR auch ohne dekodierte Nachrichten (0 dB, sonst blieb die Anzeige leer), Protokolleintrag nach 10 s zur Diagnose; Oberflächentest `ControlsPresentTest` (Squelch Analog NFM/WFM und DMR, Scanner-Auto, SNR in der Titelleiste) | ✅ 1.8.2 |

### 1.8.1 – Squelch bei DMR/dPMR, SNR bei ADS-B

Nutzermeldung 28.11.2026: Bei Voice fehlt der Squelch, bei ADS-B das SNR.

| Schritt | Inhalt | Status |
|---|---|---|
| 11.6 | DMR/dPMR: Rauschsperre mit Pegelanzeige (eigene Schwelle, gespeichert); stummt nur den Ton, der Decoder und die Gesprächsliste laufen weiter; Kanalsuche unverändert. Host-Test `dmr` prüft: Sperre zu = stumm, alle Sprachrahmen dekodiert | ✅ 1.8.1 |
| 11.7 | ADS-B: SNR in der Titelleiste aus dump1090 `stats.json` (mittlerer Nachrichtenpegel minus Rauschboden, jede Sekunde), je Flugzeug Pegel minus Rauschboden; JUnit `AdsbTest` | ✅ 1.8.1 |

## Phase 12 – Review 1.8.2 (Version 1.8.3)

Externes Review vom 29.11.2026 (Code, Lizenzen, F-Droid, Recht). Die elf Pull Requests aus dem Review sind übernommen. Danach folgen die übrigen Punkte, jeder mit Test, wo es einen geben kann.

| Schritt | Inhalt | Status |
|---|---|---|
| 12.1 | Pull Requests #1–#11 (Radio-Bedienung, Oberfläche, Übersetzungen, Build-Pfade, Native, DMR-Neubau, Store-Texte, unsigniertes Release, keine Netzanfragen ohne Nachfrage, Lizenzen und GPL-3.0-or-later) | ✅ |
| 12.2 | Decoder-Programme für 16-KB-Speicherseiten, ohne Build-Pfade; `NativeLibsTest` (A3, P2) | ✅ |
| 12.3 | UKW-Stereo: Hilfsträgerphase nach ITU-R BS.450, Testsender korrigiert (B1) | ✅, Gerätetest offen |
| 12.4 | Native: Wettläufe, Endlosschleifen, Speicher, Eingaben aus der Luft (B2, B5–B8) | ✅ |
| 12.5 | Kotlin: Hintergrundschleifen, Programmende, Wiederverbinden, USB-Meldung, APRS-Bereiche, Speichergrenzen, Aufnahme, Datenschutz, Kleinigkeiten (C1-Teile, C2–C9, C11) | ✅ |
| 12.6 | Oberfläche: Tastenfeld, Karten-Download, Sprache, Spektrum, 8,33-kHz-Raster (D3–D6-Teile) | ✅ |
| 12.7 | Build und Tests: Prüfsummen und reproduzierbares rtl_433, portable Skripte, CI, prüfende Signaltests, Gradle-Prüfsumme, Doku, `third_party` gekürzt (E1–E7-Teile) | ✅ |
| 12.8 | Offen: `Radio.kt` aufteilen und ein serieller Dispatcher (C1/C10), faad2/mpg123 aktualisieren (B9), Barrierefreiheit und Leistung (D6), Dienst-Typ `connectedDevice`, Abhängigkeiten aktualisieren (E5), rechtlicher Hinweis (A4), Tablets und Autoradios (F) | ⏳ |

## Phase 13 – Neue Decoder aus Pull Requests (1.9.0)

Pull Requests #12–#23 vom 30.11. und 01.12.2026, jeder mit eigenem Decoder und Host-Test; vor der Übernahme alle Tests, neue C++-Decoder zusätzlich unter ASan/UBSan, fremder Code (ft8_lib, Codec 2) dateigleich mit dem Original geprüft.

| Schritt | Inhalt | Status |
|---|---|---|
| 13.1 | Radiosonden: Reed-Solomon-Korrektur RS41, Frequenzsuche 400–406 MHz, Graw DFM, Meteomodem M10 und M20 (#12–#14; G-11, G-14, G-15) | ✅ 1.9.0, Gerätetest offen |
| 13.2 | CI grün: festes NDK, pfadunabhängige Decoder-Programme, Prüfung der Testdaten (#15) | ✅ |
| 13.3 | FT8 und FT4 mit gehörten Stationen (#16; G-16–G-18) | ✅ 1.9.0, Gerätetest offen |
| 13.4 | Morse-Decoder bei CW (#17; V-19) | ✅ 1.9.0, Gerätetest offen |
| 13.5 | Packet-Radio 9600 Bd und Paket-Monitor (#18; G-19, G-20) | ✅ 1.9.0, Gerätetest offen |
| 13.6 | D-STAR und System Fusion ohne Sprache (#19; D-07, D-08) | ✅ 1.9.0, Gerätetest offen |
| 13.7 | Wetterfax und RTTY (#20, #21; G-21–G-23) | ✅ 1.9.0, Gerätetest offen |
| 13.8 | M17 mit Codec-2-Sprache (#22; D-09) | ✅ 1.9.0, Gerätetest offen |
| 13.9 | DCF77-Zeitzeichen (#23; G-24) | ✅ 1.9.0, Gerätetest offen |
| 13.10 | TETRA-Netzanzeige: eigener Decoder nach EN 300 392-2 (SYNC, SYSINFO), Trägersuche, Zellliste; bewusst ohne Gespräche, Teilnehmer und Kurznachrichten (G-25) | ✅ 1.10.0, Gerätetest offen |
| 13.11 | Störlinienfilter: automatische Erkennung von Störkämmen (Netzteile, Ladegeräte) und Quarz-Oberwellen im Spektrum, Entfernen im Empfangskanal per Nachbildung aus einer Bezugslinie oder phasengeregelter Kerbe, Schutz der Sender (E-09) | ✅ 1.11.0, Gerätetest offen |
| 13.12 | Tunerfilter statt Störlinienfilter: Störungen nur noch in der Hardware unterdrücken. Kerben im Analogkanal und auf dem Rohband, Linienerkennung, Markieren von Hand, Marken im Spektrum, „FILTER n“ und das Glätten der DC-Spitze entfernt (E-09, E-10); das ZF-Filter des R820T/R828D so eng, wie die Funktion braucht (E-12) | ✅, Gerätetest offen |
| 13.13 | PSK31/63/125 und NAVTEX (SITOR-B): eigene Decoder, gemeinsamer Eingang mit RTTY (G-40, G-41) | ✅ 1.25.0, Gerätetest offen |
| 13.14 | LoRa: eigener Empfänger für mehrere Einstellungen zugleich, Meshtastic, MeshCore und LoRa-APRS mit selbsttätiger Erkennung des Netzes, eigene Kanäle per Schlüssel oder Link (G-42) | ✅ 1.26.0, auf dem Gerät bestätigt mit 1.26.3 |

### 1.6.1 – RDS schneller, globale SNR-Anzeige

Nutzermeldung 27.11.2026: DAB+ synchronisiert schnell, UKW-RDS nicht. Ursache (im Testsender nachgestellt): Direkt nach dem Abstimmen rastete der Decoder oft auf eine zufällige Bitfolge ein und brauchte 50 Blöcke (1,1 s), um das zu merken; nach einer Lücke im Datenstrom (Neuabstimmung, USB) fehlten 1–1,5 s.

| Schritt | Inhalt | Status |
|---|---|---|
| 9.5 | RDS: Fehlsynchronisation nach 8 Blöcken erkannt, Bitschlupf über die parallel laufende Suche sofort korrigiert, Suche merkt sich mehrere Treffer, schnellere Taktregelung. PI nach 0,3 s statt 1,3 s, nach einer Lücke keine Gruppe verloren; Test `rds` prüft beides | ✅ 1.6.1 |
| 9.6 | SNR-Anzeige oben neben dem App-Namen für alle analogen Funktionen (Messung im genutzten Kanal, auf 1 dB genau, Test `snr`) und DAB+ | ✅ 1.6.1 |
