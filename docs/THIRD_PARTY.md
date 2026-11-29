# Mitgelieferte Fremdbibliotheken

Alle Quellen liegen vollständig in `third_party/` (vendored), damit das Projekt ohne Internet baubar ist.

| Bibliothek | Upstream | Commit | Lizenz | Zweck |
|---|---|---|---|---|
| libusb | https://github.com/libusb/libusb.git | a46f434 | LGPL-2.1 | USB-Zugriff |
| rtl-sdr | https://gitea.osmocom.org/sdr/rtl-sdr.git | 797f814 | GPL-2.0 | RTL2832U-Treiber |
| welle.io | https://github.com/AlbrechtL/welle.io.git | 512558d | GPL-2.0 | DAB/DAB+ (inkl. faad2, mpg123, kiss_fft) |
| rtl_433 | https://github.com/merbanan/rtl_433.git | 3962dd9 | GPL-2.0 | 433/868-MHz-Sensoren, Signalanalyse |
| dump1090 | https://github.com/flightaware/dump1090.git | 465e063 | GPL-2.0+ | ADS-B (dump1090-fa) |
| multimon-ng | https://github.com/EliasOenal/multimon-ng.git | 10c0aeb | GPL-2.0 | POCSAG/FLEX |
| meteor_demod | https://github.com/dbdexter-dev/meteor_demod.git | bf8f6eb | MIT | Meteor-LRPT QPSK-Demodulator |
| meteor_decode | https://github.com/dbdexter-dev/meteor_decode.git | e7ca456 | MIT | Meteor-LRPT-Decoder (Bild als BMP) |
| Robot36 | https://github.com/xdsopl/robot36.git | 2af2390 | 0BSD | SSTV-Decoder (Java, Klassen in `app/src/main/java/xdsopl/robot36/`) |
| mbelib | https://github.com/lwvmobile/mbelib.git | 34adf9f | ISC | AMBE+2-Sprachsynthese für DMR/dPMR (in `libpocketspectra` gelinkt). Hinweis: Das AMBE-Verfahren ist patentrechtlich belastet; für den privaten Gebrauch, vor einer öffentlichen Verteilung prüfen bzw. entfernen |
| osmdroid | Maven `org.osmdroid:osmdroid-android:6.1.20` | – | Apache-2.0 | OpenStreetMap-Karte |
| osmdroid-mapsforge + mapsforge | Maven `org.osmdroid:osmdroid-mapsforge:6.1.20`, mapsforge 0.21.0 | – | Apache-2.0 / LGPL-3.0 | Offline-Straßenkarten |
| Coil | Maven `io.coil-kt:coil-compose:2.7.0` | – | Apache-2.0 | Flugzeugfotos laden |

## Lokale Änderungen

- **rtl-sdr** `src/librtlsdr.c`, `include/rtl-sdr.h`: neue Funktion `rtlsdr_open_fd(dev, fd)`. Sie übernimmt den Dateideskriptor des Android-`UsbDeviceConnection` per `libusb_wrap_sys_device()`. Der gemeinsame Teil von `rtlsdr_open()` steckt jetzt in `rtlsdr_open_common()`. Der Test-Schreibzugriff beim Öffnen wird bis zu fünfmal wiederholt, bevor der Stick per USB-Reset zurückgesetzt wird (ein Reset kann unter Android den Dateideskriptor ungültig machen). Neue Funktion `rtlsdr_mark_lost(dev)`: markiert einen hängenden Stick, damit `rtlsdr_close()` keine Register mehr schreibt, die nur in Zeitüberschreitungen laufen würden.
- **rtl_433** `src/output_rtltcp.c`: `pthread_cancel` gibt es in Bionic nicht, daher unter `__ANDROID__` ausgeklammert (der rtl_tcp-Server wird nicht benutzt).
- **dump1090**: unverändert. Für Android gebaut mit leerem curses-Stub (`scripts/android_stubs/curses.h`) und ohne `-Werror`. ARMv7 nutzt die generische DSP-Variante.
- **libusb**: unverändert, `version_describe.h` liegt statisch unter `app/src/main/cpp/gen/`.

- **meteor_demod / meteor_decode** `CMakeLists.txt`: `-march=native` nur noch außerhalb von Android, bei meteor_demod `pthread` unter Android nicht extra gelinkt (steckt in der bionic libc).
- **Robot36**: nur die Decoder-Klassen (ohne Activity/Audioquellen) übernommen, unverändert. Neu ist `SstvBridge.java` als öffentliche Schnittstelle, weil die Decoder-Klassen paketintern sind.

## Online-Dienste

- **OpenStreetMap**-Kacheln (tile.openstreetmap.org) für die Karten (Flugzeuge, Schiffe, APRS, Sonden), nur während eine Karte geöffnet ist und Internet da ist, mit Cache auf dem Gerät und Quellenangabe. Unter Einstellungen → Karten lässt sich stattdessen ein eigener Kachelserver eintragen.
- **CelesTrak** (celestrak.org) für aktuelle Satelliten-Bahndaten (TLE): beim Öffnen der Satellitenseite, wenn die gespeicherten älter als 12 Stunden sind, und über „Abgleichen“; nie beim App-Start. Gesendet werden die Katalognummern der sechs Satelliten. Eingebaute Bahndaten dienen als Offline-Rückfall.
- **download.mapsforge.org** für Offline-Straßenkarten, nur auf Wunsch des Nutzers.
- **triq.org**: Die Signalanalyse (433 MHz) zeigt einen Link auf den Pulse-Viewer von rtl_433. Er öffnet sich nur, wenn du darauf tippst.
- **adsbdb.com** für Flugzeugtyp, Kennzeichen, Route und Foto-URL (Fotos von airport-data.com). Ausgeschaltet, bis du es auf der Flugseite einschaltest (Hinweis beim ersten Öffnen oder Schalter in der Radar-Ansicht). Dann werden ICAO-Transpondercode und Rufzeichen jedes empfangenen Flugzeugs gesendet.

## Eingebaute Daten (offline)

- **Natural Earth** (gemeinfrei, https://www.naturalearthdata.com): Küsten, Grenzen, Regionen, Seen, Städte, Flughäfen als Offline-Grundkarte `app/src/main/assets/basemap.bin`, erzeugt mit `scripts/make_basemap.py` (Europa 1:10 Mio., Welt 1:50 Mio.). Den geschlossenen Flughafen TXL ersetzt das Skript durch BER.
- **OpenFlights Airlines** (ODbL, https://openflights.org/data): ICAO-Kürzel → Airline als `app/src/main/assets/airlines.tsv`, erzeugt mit `scripts/make_airlines.py`.
- **Mapsforge-Karten** (download.mapsforge.org, © OpenStreetMap-Mitwirkende, ODbL): werden auf Wunsch des Nutzers pro Region heruntergeladen und offline gerendert.

## Testaufnahmen (`tests/data`, nur für die Signaltests, nicht in der App)

| Datei | Quelle | Lizenz | Im Repository |
|---|---|---|---|
| `adsb_modes1_2400k.cu8` | dump1090 von antirez, `testfiles/modes1.bin` (https://github.com/antirez/dump1090), mit `tests/adsb_resample.py` von 2,0 auf 2,4 MS/s umgerechnet | BSD-3-Clause, © Salvatore Sanfilippo | ja |
| `nexus_433.92M_250k.cu8` | rtl_433_tests, `tests/nexus/03/g027_433.92M_250k.cu8` (https://github.com/merbanan/rtl_433_tests) | keine Angabe | nein, Download |
| `acurite3n1_433.92M_250k.cu8` | rtl_433_tests, `tests/acurite/Acurite_3-in-1/02/g001_433.92M_250k.cu8` | keine Angabe | nein, Download |
| `dab_melbourne_9A_2048k.cu8` | Signal Identification Wiki, `DABplus9A.zip` (https://www.sigidwiki.com/wiki/File:DABplus9A.zip), DAB+ Melbourne Kanal 9A, mit `tests/dab/convert_sdrsharp_wav.py` auf 2,048 MS/s umgerechnet | keine Angabe | nein, Download |

Aufnahmen ohne Lizenzangabe liegen nicht im Repository. `scripts/fetch_testdata.sh` lädt sie von der Quelle, rechnet sie um und prüft die SHA-256-Prüfsumme; `tests/run_all.sh` ruft das Skript vor den Tests `dab` und `ism` selbst auf.

## Eigene Komponenten (GPL-2.0-or-later)

Radio-DSP (WFM/NFM/AM/SSB, Stereo, Squelch), Rauschunterdrückung, Auto-Feinabstimmung (AFC), RDS-Decoder, AIS-Empfänger, ACARS-Empfänger, VDL2-Decoder, APRS-Auswertung, RS41-Radiosonden-Decoder, DMR- und dPMR-Decoder (ohne Sprachsynthese), rtl_tcp-Client, Aufnahme/Wiedergabe, NOAA-APT-Decoder, Spektrum, Scanner, Bahnberechnung (SGP4) und Antennenrechner sind für Pocket Spectra geschrieben. Die Prüfsignale dazu erzeugen eigene Testsender in `tests/`.

**Referenzen (nur gelesen, nicht enthalten):** dumpvdl2 (GPL-3.0, VDL2-Konstanten: Präambel, Scrambler, Kopf-FEC, Verschachtelung, AVLC) und dsd-fme (ISC/GPL-2.0, DMR/dPMR-Tabellen: Sync-Wörter, AMBE-Verschachtelung, Hamming-Matrizen, CACH, CCH). Die Decoder sind eigene Implementierungen.
