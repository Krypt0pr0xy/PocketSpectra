# Pocket Spectra

Funkempfänger für Android mit RTL-SDR-Stick (am USB-Anschluss oder im Netzwerk über rtl_tcp): Radio, DAB+, Flugzeuge, Funksensoren, Pager, SSTV, RTTY, Wettersatelliten, Schiffe und ACARS in einer App. Einfach zu bedienen, Treiber eingebaut, funktioniert komplett ohne Internet.

Version 1.12.0 · Android 9+ · Handy und Tablet, hoch und quer · Oberfläche auf Englisch, Deutsch, Spanisch, Französisch, Portugiesisch und Chinesisch

Bedienung: [docs/BEDIENUNGSANLEITUNG.md](docs/BEDIENUNGSANLEITUNG.md) · Alle Funktionen und ihre Tests: [docs/FUNKTIONSLISTE.md](docs/FUNKTIONSLISTE.md) · Stick im Netzwerk (BeagleBone, Raspberry Pi): [docs/RTL_TCP_SERVER.md](docs/RTL_TCP_SERVER.md)

## Bilder

<table>
<tr><td align="center"><img src="docs/screens/readme/radio.png" width="200" alt="UKW mit RDS"><br>UKW mit RDS</td><td align="center"><img src="docs/screens/readme/scanner.png" width="200" alt="Scanner"><br>Scanner</td><td align="center"><img src="docs/screens/readme/dab.png" width="200" alt="DAB+"><br>DAB+</td><td align="center"><img src="docs/screens/readme/adsb.png" width="200" alt="Flugzeuge (ADS-B)"><br>Flugzeuge (ADS-B)</td></tr>
<tr><td align="center"><img src="docs/screens/readme/433.png" width="200" alt="Funksensoren 433 MHz"><br>Funksensoren 433 MHz</td><td align="center"><img src="docs/screens/readme/sonden.png" width="200" alt="Radiosonden"><br>Radiosonden</td><td align="center"><img src="docs/screens/readme/ft8.png" width="200" alt="FT8 / FT4"><br>FT8 / FT4</td><td align="center"><img src="docs/screens/readme/m17.png" width="200" alt="DMR / dPMR / M17"><br>DMR / dPMR / M17</td></tr>
<tr><td align="center"><img src="docs/screens/readme/rtty.png" width="200" alt="RTTY"><br>RTTY</td><td align="center"><img src="docs/screens/readme/wetterfax.png" width="200" alt="Wetterfax"><br>Wetterfax</td><td align="center"><img src="docs/screens/readme/dcf77.png" width="200" alt="DCF77-Zeitzeichen"><br>DCF77-Zeitzeichen</td><td align="center"><img src="docs/screens/readme/cw.png" width="200" alt="Morse-Decoder bei CW"><br>Morse-Decoder bei CW</td></tr>
</table>

Weitere Ansichten (Tablet, quer, alle Sprachen) erzeugt die Galerie, siehe [Tests](#tests).

## Funktionen

| Bereich | Was es kann | Technik |
|---|---|---|
| **Voice: Analog** | WFM (UKW-Stereo mit automatischer Bandbreite und weicher Stereo-Mono-Überblendung), NFM, AM, AM-Sync, USB, LSB, CW, DSB; Lang-, Mittel- und Kurzwelle (RTL-SDR Blog V4 oder Direct Sampling); Spektrum und Wasserfall mit Bandplan-Streifen; großes Spektrum im Querformat; Spektrum mit Zwei-Finger-Zoom; Speicherkanäle mit Gruppen, Export/Import; Scanner für das sichtbare Spektrum, Speicher, Bänder und Bereiche mit automatischer Rauschsperre (prüft Funde wie ein Funkgerät, lernt Störträger); Squelch-Typ CTCSS (50 Töne) und DCS (104 Codes) mit Anzeige des empfangenen Tons; Rauschunterdrückung (NFM/AM/SSB/CW); Morse-Decoder bei CW (Text und Tempo); Auto-Feinabstimmung (AFC) mit Einrasten auf Signale und ppm-Vorschlag; automatische Stick-Kalibrierung an UKW (RDS) und DAB+, pro Stick gespeichert; Sender wechseln und Lautstärke am Sperrbildschirm, mit Kopfhörer- und Lenkradtasten | eigene DSP (C++) |
| **Voice: RDS** | Sendername, Radiotext, Programmart, Verkehrsfunk, Senderzeit, Alternativfrequenzen; Sendername meist nach unter 1 s | eigener Decoder (C++) |
| **SNR-Anzeige** | Signal-Rausch-Abstand der laufenden Funktion oben neben dem App-Namen (alle analogen Funktionen und DAB+), farbig nach Qualität | eigene Messung (C++) |
| **DAB+** | Sendersuchlauf 5A–13F (ergänzt die Liste), Favoriten, Suche, Radiotext, Slideshow | welle.io |
| **ADS-B** | Flugzeuge auf 1090 MHz: Karte mit Flugspuren, Foto, Airline, Route, Typ und Kennzeichen; Radar; Notfall-Codes; Offline-Grundkarte und Offline-Straßenkarten | dump1090-fa, osmdroid, mapsforge |
| **433 MHz: Geräte** | über 250 Sensortypen auf 433,92 / 868,3 / 315 / 915 MHz | rtl_433 |
| **433 MHz: Signalanalyse** | OOK/FSK, Pulsbreiten, SNR, Frequenzversatz, Decoder-Vorschlag, Rohsignal speichern und teilen | rtl_433 `-A` |
| **Digital: Pager** | POCSAG 512/1200/2400 und FLEX, deutscher Zeichensatz | multimon-ng |
| **Digital: SSTV** | Robot, Martin, Scottie, PD, Wraase mit Moduserkennung, Galerie | Robot36 |
| **Digital: Wetterfax** | Funkfax auf Kurzwelle (USB), 120 Zeilen/min, IOC 576/288; Sender DWD und Northwood; Start mit Startton und Phasenlinien oder von Hand, Stopp mit Stoppton; linker Rand und Schräglage am Bild einstellbar; Galerie | eigener Decoder (Java) |
| **Digital: RTTY** | Funkfernschreiben auf Kurzwelle: 45,45/50/75 Baud, Shift 85–850 Hz, ITA2, Polarität und Frequenzablage automatisch; Sender des DWD und Amateurfunk-Bereiche; Abstimmhilfe | eigener Decoder (Java) |
| **Digital: DCF77** | Zeitzeichen auf 77,5 kHz: Uhrzeit, Datum, MEZ/MESZ, Ankündigungen, erst nach Bestätigung durch die nächste Minute; Sekundenraster und Empfangsgüte (braucht V4 oder Direct Sampling und eine Langwellen-Antenne) | eigener Decoder (Java) |
| **Digital: TETRA** | Netzanzeige des Bündelfunks: Netz (MCC/MNC), Farbcode, Ortsbereich, Hauptträger, Dienste mit Verschlüsselung, Auslastung; Trägersuche im Band; ohne Gespräche, Teilnehmer und Kurznachrichten | eigener Decoder (C++) nach ETSI EN 300 392-2 |
| **Digital: Satelliten** | Überflugvorhersage (SGP4, Bahndaten offline mit Online-Abgleich), Meteor-LRPT, NOAA-APT (die NOAA-Satelliten senden seit 2025 nicht mehr; der Decoder liest noch WAV-Aufnahmen), automatischer Empfang am Überflug | eigener APT-Decoder, meteor_demod/meteor_decode |
| **Digital: AIS** | Schiffe auf beiden Kanälen mit Name, Typ, Flagge, Kurs und Ziel auf der Karte | eigener Decoder (C++) |
| **Digital: APRS** | Amateurfunk-Positionen auf 144,800 MHz mit Karte und Spuren (unkomprimiert, komprimiert, Mic-E, Objekte); Packet-Radio mit 1200 und 9600 Bd (G3RUH), Paket-Monitor für AX.25-Rahmen | multimon-ng (1200 Bd), eigener Decoder (9600 Bd, C++), eigener Parser |
| **Digital: Radiosonden** | Wetterballons (Vaisala RS41, Graw DFM, Meteomodem M10/M20, 400–406 MHz): Position, Höhe, Steigen/Sinken, Flugbahn, grobe Landeschätzung | eigener Decoder (C++) |
| **Digital: VDL2** | Datenfunk der Flugzeuge auf 136,725–136,975 MHz, ACARS über VDL2 | eigener Decoder (C++) |
| **Voice: DMR / dPMR / M17** | Digitaler Sprechfunk (Amateurfunk-Relais, digitales PMR446): Sprache, Sprechgruppe, Funk-ID, Zeitschlitz, Farbcode; M17 mit Rufzeichen, Text, Position und Sprache (Codec 2); Kanalsuche (70 cm, 2 m, PMR446, ±500 kHz), Spektrum; fester Kanal mit nur 240 kHz Bandbreite (1/8 der Daten) | eigene Decoder (C++), mbelib, Codec 2 |
| **Digital: FT8 / FT4** | Amateurfunk-Digitalfunk auf Kurzwelle, 6 m und 2 m: Meldungen je Zeitschlitz mit SNR und Tonfrequenz, Rufzeichen, Locator, Entfernung und Richtung, Liste der gehörten Stationen, Arbeitsfrequenzen der Bänder | ft8_lib |
| **Voice: D-STAR / YSF** | Die beiden anderen digitalen Systeme der Funkamateure, **ohne Sprache**: wer sendet. D-STAR: Rufzeichen mit Zusatz, Ziel, RPT1/RPT2, Text, Position (NMEA, D-PRS); System Fusion (YSF, C4FM): Quelle, Ziel, Downlink, Uplink, Art der Sendung, DG-ID; auch bei Späteinstieg; Kanalsuche (70 cm, 2 m, ±500 kHz) | eigene Decoder (C++), kein Sprachcodec |
| **Digital: ACARS** | Textnachrichten der Flugzeuge auf allen vier europäischen Kanälen gleichzeitig | eigener Decoder (C++) |
| **Extras** | Bandplan, Antennenrechner (Dipol, Monopol, 5/8 λ, V-Dipol, J-Pole, Koax-λ/4), Aufnahmen | |
| **Aufnahmen** | Ton als WAV (Radio, DAB+), Rohsignal als cu8 (jede Funktion); Rohsignale abspielen, als wäre der Stick angeschlossen | eigener Code (C++) |
| **Stick-Anschluss** | USB-Stick am Handy oder Stick an einem anderen Rechner im LAN/WLAN (rtl_tcp), mit automatischem Wiederverbinden | eigener rtl_tcp-Client (C++) |
| **Hilfe** | Einführung beim ersten Start, automatisches Wiederverbinden, Fehlerbericht zum Teilen | |

**Offline:** Alles funktioniert ohne Internet. Mit Internet kommen dazu: Kartenkacheln, solange eine Karte offen ist (tile.openstreetmap.org oder ein eigener Kachelserver), aktuelle Satelliten-Bahndaten beim Öffnen der Satellitenseite (celestrak.org) und – nur wenn eingeschaltet – Flugzeugtyp, -route und -foto (adsbdb.com, airport-data.com). Die vollständige Liste steht in der App unter Einstellungen → Über und in `docs/THIRD_PARTY.md`. Einmal geladene Daten bleiben auf dem Gerät.

## Projektordner

```
├── app/                      Android-App (Kennung app.pocketspectra)
│   └── src/
│       ├── main/cpp/         Engine: USB/rtl_tcp, DSP, RDS, AIS, ACARS, Audio, DAB (C++)
│       ├── main/java/app/pocketspectra/
│       │   ├── sdr/          Steuerung: Radio.kt, Runner für die Decoder
│       │   ├── ui/           Bildschirme (Jetpack Compose)
│       │   ├── data/         Bänder, Kanäle, Einstellungen, Antennenrechner, Karten
│       │   ├── sat/          Bahnberechnung (SGP4)
│       │   └── apt/          NOAA-APT-Decoder
│       ├── main/jniLibs/     vorgebaute Decoder (lib*.so je ABI)
│       └── test/             JUnit-Tests und Bildschirmfotos aller Ansichten
├── third_party/              alle Fremdbibliotheken als Quellcode (siehe docs/THIRD_PARTY.md)
├── scripts/                  Toolchain, Decoder-Build, Grundkarte, Airline-Tabelle
├── tests/run_all.sh          Tests aller Signalpfade auf dem PC
├── releases/                 fertige APKs, nur lokal (nicht in Git; veröffentlicht als GitHub-Release)
└── docs/                     Bedienungsanleitung, Funktionsliste, Projektplan, Gerätetest, Fremdbibliotheken, Bildschirmfotos
```

## Bauen

```
scripts/setup_toolchain.sh    # einmalig: JDK, Android SDK/NDK
scripts/build_tools.sh        # nur nach Änderungen an rtl_433 / dump1090 / multimon-ng / meteor
./gradlew assembleRelease     # -> app/build/outputs/apk/release/app-release.apk (ohne keystore.properties: app-release-unsigned.apk)
```

**Signatur:** Release-APKs werden mit dem eigenen Schlüssel `keystore/pocketspectra-release.jks` signiert. Passwörter stehen in `keystore.properties`. Beide liegen nicht in Git und müssen sicher aufbewahrt werden: Ohne sie lassen sich keine Updates mehr ausliefern, die über eine installierte Version passen. Fehlt `keystore.properties`, ist das Release-APK unsigniert (`app-release-unsigned.apk`) und lässt sich so nicht installieren; der Build sagt das in einer Zeile. Das ist Absicht: Ein versehentlich mit dem Debug-Schlüssel signiertes Release ließe sich später nicht aktualisieren, und F-Droid braucht einen unsignierten Build. Nur zum Ausprobieren am eigenen Gerät signiert `./gradlew assembleRelease -PallowDebugSigning` mit dem Debug-Schlüssel.

## Tests

```
tests/run_all.sh                                   # Signalpfade: dsp wfm snr tone scan perf nr afc sonde sonde_dfm sonde_m10 sonde_m20 sonde_types vdl2 dmr dpmr m17 rds ais acars engine dab ism adsb pager aprs sstv apt lrpt ft8 cw packet dstar ysf fax rtty dcf77 tetra
./gradlew :app:testDebugUnitTest                    # JUnit (Parser, Antennenrechner, …)
./gradlew :app:testDebugUnitTest --tests '*Gallery*' -Proborazzi.test.record=true
                                                   # Bildschirmfotos aller Ansichten in 4 Größen + Schrift 130 % -> app/build/gallery
```

Die Signaltests erzeugen eigene Testsignale (z. B. RDS-, AIS- und ACARS-Sender) oder nutzen echte Aufnahmen aus `tests/data` und prüfen, ob die App sie dekodiert. Drei dieser Aufnahmen haben an ihrer Quelle keine Lizenzangabe und liegen deshalb nicht im Repository; `tests/run_all.sh` lädt sie beim ersten Lauf mit `scripts/fetch_testdata.sh` (Quellen: [docs/THIRD_PARTY.md](docs/THIRD_PARTY.md)).

## Architektur

```
USB-Stick ──fd──▶ librtlsdr (rtlsdr_open_fd) ──┐
rtl_tcp-Server ──TCP──▶ TcpSdr (sdr_device.cpp) ┴─▶ Engine (C++)
                                                  ├─ Spektrum (FFT) ──────────────────▶ UI
                                                  ├─ AnalogRx 1,92 MS/s ─▶ 48 kHz ────▶ AAudio
                                                  │     ├─ RDS-Decoder
                                                  │     ├─ NFM-Abgriff ─FIFO─▶ multimon-ng (Pager), SSTV, APT
                                                  │     └─ Ton-Abgriff 48 kHz ─▶ 12 kHz, Zeitschlitze ─▶ ft8_lib (FT8/FT4)
                                                  ├─ DabRx 2,048 MS/s ─▶ welle.io ────▶ AAudio
                                                  ├─ AisRx 288 kS/s (2 Kanäle)
                                                  ├─ AcarsRx 960 kS/s (4 Kanäle)
                                                  └─ Roh-FIFO ─┬─ 250 kS/s ─▶ rtl_433  (JSON / Analyse)
                                                               ├─ 2,4 MS/s ─▶ dump1090 (aircraft.json)
                                                               └─ 250 kS/s ─▶ meteor_demod ─▶ meteor_decode
```

Die externen Decoder laufen als eigene Prozesse. Stürzt einer ab, läuft die App weiter.

## Lizenz

Die App als Ganzes steht unter **GPL-3.0-or-later**, Lizenztext in [LICENSE](LICENSE). Der Grund: In `libpocketspectra.so` sind Dateien aus welle.io gelinkt, die unter GPL-3.0-or-later stehen, und die Bibliotheken unter Apache-2.0 und LGPL-3.0 vertragen sich mit GPLv3, aber nicht mit GPLv2.

Der eigene Code von Pocket Spectra (alle Dateien mit `SPDX-License-Identifier: GPL-2.0-or-later`) bleibt unter GPL-2.0-or-later: Wer nur diese Dateien übernimmt, darf sie weiterhin nach GPL Version 2 oder später verwenden. Der Text der GPLv2 liegt in [LICENSES/GPL-2.0-or-later.txt](LICENSES/GPL-2.0-or-later.txt).

Die enthaltene Software hat eigene Lizenzen: librtlsdr, rtl_433 und dump1090 GPL-2.0-or-later; welle.io und multimon-ng GPL-2.0-or-later mit Teilen unter GPL-3.0-or-later (die DABlin-Dateien in welle.io, die FLEX-Decoder in multimon-ng); Mongoose in rtl_433 GPL-2.0-only; libusb, mpg123 und libfec LGPL-2.1; mapsforge LGPL-3.0; AndroidX, Compose, Kotlin, osmdroid, Coil Apache-2.0; dazu MIT (u. a. ft8_lib), ISC, BSD und 0BSD. Die Tabelle steht in [docs/THIRD_PARTY.md](docs/THIRD_PARTY.md), die vollständige Liste mit Urheberzeilen in [app/src/main/assets/licenses.json](app/src/main/assets/licenses.json), die Lizenztexte in [LICENSES/](LICENSES). In der App: Einstellungen → „Über Pocket Spectra“ → „Lizenzen und Quellcode“.
