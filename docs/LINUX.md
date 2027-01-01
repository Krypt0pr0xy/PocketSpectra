# Pocket Spectra für Linux (Debian, Ubuntu, Raspberry Pi OS, Arch, CachyOS)

Die Linux-Ausgabe ist dieselbe App wie auf Android. Bedienung, Empfangsfunktionen, Decoder und Engine sind dieselben (was anders ist, steht unter „Unterschiede zu Android“), nur die Fensteroberfläche läuft mit Compose Desktop statt auf Android.

## Installieren

Ab dem ersten Versions-Tag mit Linux-Build hängt das passende Paket an den [Releases](https://github.com/Krypt0pr0xy/PocketSpectra/releases); bis dahin selbst bauen (siehe unten):

| Rechner | Paket |
|---|---|
| PC/Laptop (64 Bit, Intel/AMD) | `pocketspectra_<version>_amd64.deb` |
| Raspberry Pi 4/5 (Raspberry Pi OS 64 Bit) | `pocketspectra_<version>_arm64.deb` |

```sh
sudo apt install ./pocketspectra_<version>_amd64.deb
```

Danach findet sich Pocket Spectra im Startmenü (je nach Oberfläche unter *Multimedia* oder *Amateurfunk*). Im Terminal startet es mit `pocketspectra`.

Die Prüfsummen der Pakete stehen im selben Release in `SHA256SUMS-linux`. Liegen Paket und Datei im selben Ordner, prüft `sha256sum -c --ignore-missing SHA256SUMS-linux` das heruntergeladene Paket.

Voraussetzung ist Debian 12, Raspberry Pi OS (Bookworm), Ubuntu 24.04 oder neuer. Java muss nicht installiert sein, das Paket bringt seine eigene Laufzeit mit.

**Arch Linux, CachyOS, EndeavourOS, Manjaro:** Paket `pocketspectra-<version>-1-x86_64.pkg.tar.zst` (Raspberry Pi mit Arch: `aarch64`) aus den Releases:

```
sudo pacman -U ./pocketspectra-<version>-1-x86_64.pkg.tar.zst
```

Den Stick bekommt der angemeldete Benutzer (uaccess), eine Gruppe braucht es nicht. Den DVB-T-Treiber hält das Paket vom Stick fern; ist der Stick beim Installieren schon eingesteckt, einmal ab- und wieder anstecken. Entfernen mit `sudo pacman -R pocketspectra`.

**Bildschirm-Skalierung:** Das Fenster übernimmt die Skalierung des Desktops, z. B. 150 % auf einem Laptop. Es liest sie aus KDE Plasma (auch unter Wayland), aus `Xft.dpi`, aus `GDK_SCALE` und aus `QT_SCALE_FACTOR`/`QT_SCREEN_SCALE_FACTORS`. Passt die Grösse nicht, legst du sie selbst fest: `POCKETSPECTRA_SCALE=1.5 pocketspectra` (oder `150%`; `1` schaltet die Skalierung aus). Im Fenster selbst vergrössert **Strg +** und verkleinert **Strg −**, **Strg 0** setzt zurück; das gilt auf jedem Bildschirm und bleibt für den nächsten Start gespeichert. Die Ansicht passt sich der Fenstergrösse laufend an.

## Updates

Am einfachsten über die Paketquelle: einmal einrichten, danach kommt jede neue Version mit dem normalen System-Update. Die Quelle liegt bei den Releases auf GitHub (`repo-x86_64`, `repo-aarch64`, `repo-apt`); die CI legt sie bei jeder Version neu an. Sie ist nicht signiert: Man vertraut wie beim Herunterladen von Hand GitHub und der HTTPS-Verbindung.

**Arch Linux, CachyOS, EndeavourOS, Manjaro:** ans Ende von `/etc/pacman.conf`:

```
[pocketspectra]
SigLevel = Optional TrustAll
Server = https://github.com/Krypt0pr0xy/PocketSpectra/releases/download/repo-$arch
```

Danach `sudo pacman -Syu` (installiert die App beim ersten Mal mit `sudo pacman -S pocketspectra`). Jedes weitere `sudo pacman -Syu` bringt die neue Version mit.

**Debian, Ubuntu, Raspberry Pi OS:**

```sh
echo "deb [trusted=yes] https://github.com/Krypt0pr0xy/PocketSpectra/releases/download/repo-apt ./" | sudo tee /etc/apt/sources.list.d/pocketspectra.list
sudo apt update && sudo apt install pocketspectra
```

Danach kommt jede neue Version mit `sudo apt update && sudo apt upgrade`.

**Ohne Paketquelle, nur die neueste Version auf einmal** (Arch):

```sh
sudo pacman -U $(curl -s https://api.github.com/repos/Krypt0pr0xy/PocketSpectra/releases/latest | grep -o 'https://[^"]*x86_64\.pkg\.tar\.zst')
```

## Stick

Das Paket richtet den Zugriff auf den RTL-SDR-Stick ein:

- Eine udev-Regel (`/usr/lib/udev/rules.d/60-pocketspectra.rules`) gibt dem angemeldeten Benutzer den Stick frei. Ohne Desktop-Sitzung, etwa per SSH auf dem Pi, gilt die Freigabe für die Gruppe `plugdev`.
- Die Kernel-Treiber für DVB-T (`dvb_usb_rtl28xxu`, `rtl2832_sdr`, `rtl2832`, `r820t`) werden für das ganze System gesperrt (`/etc/modprobe.d/pocketspectra-blacklist.conf`), sonst belegt der Fernsehtreiber den Stick; `dvb_usb_rtl28xxu` wird bei der Installation gleich entladen. Danach geht Fernsehen (DVB-T) an diesem Rechner mit keinem Stick mehr, der diese Treiber braucht, auch nicht mit anderen DVB-T-Sticks mit diesen Chips. Die Datei bleibt nach `apt remove` liegen und verschwindet erst mit `apt purge`. Ist der Treiber noch geladen, löst die App ihn beim Öffnen vom Stick.

Ein Stick, der vor der Installation angesteckt war, kann einmal ab- und wieder angesteckt werden müssen. Ein rtl_tcp-Server im Netz geht ebenso wie auf Android (Einstellungen → Stick-Anschluss).

## Unterschiede zu Android

- Kein Hintergrunddienst: Der Empfang läuft, solange das Fenster offen ist.
- Kein Update in der App. Neue Versionen kommen über die Paketquelle mit dem System-Update (siehe „Updates“) oder als neues Paket unter Releases.
- Ton über PulseAudio oder PipeWire.
- Kein Standortdienst: Den eigenen Standort (Entfernungen, Überflüge, Knopf „Zum eigenen Standort“ auf den Karten) von Hand eintragen.
- Offline-Straßenkarten werden unter Linux noch nicht gezeichnet; ohne Internet zeigt die Karte nur die eingebaute Grundkarte.
- „Teilen“ öffnet den Ordner der Datei im Dateimanager; Text landet in der Zwischenablage.
- Daten liegen unter `~/.local/share/pocketspectra` (Einstellungen, Aufnahmen, Karten), der Cache unter `~/.cache/pocketspectra`. Beim ersten Start legt die App beide Ordner nur für das eigene Konto lesbar an (`chmod 700`). Einen Ordner, den es schon gibt, lässt sie, wie er ist: Wer ihn absichtlich geöffnet hat, behält das. Einen Ordner einer früheren Version schliesst `chmod 700 ~/.local/share/pocketspectra ~/.cache/pocketspectra`.

## Kommandozeile und Headless-Betrieb

Mit Argumenten startet `pocketspectra` ohne Fenster: dieselbe Empfangstechnik, dieselben Decoder, nur die Ergebnisse kommen als Zeilen ins Terminal. Das geht auch per SSH auf einem Pi ohne Bildschirm.

```sh
pocketspectra functions                                   # die Funktionen, die run kennt
pocketspectra run pager --freq 147.325M --secs 60         # 60 s Funkrufe
pocketspectra run adsb --json                             # Flugzeuge als JSON-Zeilen, bis Strg+C
pocketspectra run radio --freq 103.5M --demod WFM         # UKW mit Ton, RDS als Zeilen
pocketspectra run ism --server 192.168.1.20               # Sensoren über einen rtl_tcp-Server
pocketspectra run ism --file aufnahme.cu8 --center 433.92M --rate 250000   # Rohaufnahme statt Stick
pocketspectra autorec adsb:10,pager@466.075M:10,radio@100.6M:5   # Auto-Recorder, am Ende HTML-Bericht
pocketspectra help                                        # alle Optionen
```

- **Auto-Recorder:** `autorec` nimmt die Schritte `funktion[@frequenz]:minuten` nacheinander auf (auch mit `--server`, `--name`) und gibt am Ende den Pfad des HTML-Berichts aus (im Profil `cli`, Ordner `files/autorec`). Programme mit Startzeit oder Satelliten-Überflug plant das Fenster (Extras → Auto-Recorder); dort läuft der Start, solange das Fenster offen ist und der Rechner wach bleibt. Im Ruhezustand (z. B. Laptop zugeklappt) läuft nichts; nach dem Aufwachen holt die App einen Start nach, der höchstens 10 Minuten zurückliegt (einen Überflug bis zu seinem Ende), ältere lässt sie aus und plant ein wiederholtes Programm neu. Damit auch zugeklappt aufgenommen wird: Extras → Auto-Recorder → **„Wach bleiben, solange ein Programm geplant ist“** (ab Werk aus). Die App hält dann über `systemd-inhibit` den Ruhezustand und den Deckelschalter an, solange ein Programm geplant ist oder läuft, und gibt sie danach (oder beim Beenden) wieder frei. Das braucht in dieser Zeit Akku.

- **Ausgabe:** Jedes neue oder geänderte Ergebnis (Sensor, Funkruf, Flugzeug, Schiff, APRS-Paket, RDS, DAB+-Zustand …) ist eine Zeile auf der Standardausgabe; mit `--json` ein JSON-Objekt je Zeile (`t`, `type`, `data`). Ein Flugzeug erscheint einmal, wenn es zum ersten Mal gehört wird.
- **Status:** Alle 10 s (`--status <n>`, 0 = aus) eine Zeile auf der Fehlerausgabe: Funktion, Stick, Mitte, Abtastrate, Pegel, Übersteuerung, Gain, SNR, Überläufe. Die Fehlerausgabe enthält auch das Protokoll.
- **Dauer:** `--secs <n>` beendet nach n Sekunden; ohne läuft es bis Strg+C oder SIGTERM (Headless-Betrieb, z. B. als systemd-Dienst). Eine Rohaufnahme (`--file`) wird einmal abgespielt.
- **Rückgabewert:** 0 nach einem Lauf mit Empfang, 2 bei einer falschen Option. 1, wenn die Verbindung zum Stick oder zum rtl_tcp-Server aufgegeben wurde, und auch, wenn die Zeit von `--secs` um ist, ohne dass der Empfang je lief (kein Stick, Server nicht erreichbar); der Grund steht auf der Fehlerausgabe.
- **Frequenzen:** `147.325M`, `145800k`, `1.09G` oder Hz; eine Zahl unter 100 000 gilt als MHz.
- **Einstellungen:** Die Kommandozeile hat ein eigenes Profil (`~/.local/share/pocketspectra/cli`), beim ersten Start eine Kopie der Fenster-Einstellungen (Frequenzkorrektur, Gain, Stick). So ändert ein Testlauf nichts am Fenster. `--shared-settings` nimmt die Einstellungen des Fensters.
- **Gain:** `--gain auto` oder ein fester Wert in dB, `--gain-control app|stick` wählt bei „Automatisch“, wer regelt; beides gilt nur für diesen Lauf. Beim Radio zeigt die Statuszeile auch die RDS-Blöcke (alle / fehlerfrei).
- **Ton:** Radio, DAB+ und Sprechfunk spielen Ton über PulseAudio/PipeWire; `--mute` schaltet ihn ab. Ohne Tonausgabe (Server) läuft der Empfang trotzdem.
- Noch nicht in der Kommandozeile: Wettersatelliten (APT, LRPT), DCF77.

Headless als Dienst, Beispiel `/etc/systemd/system/pocketspectra-adsb.service`:

```ini
[Unit]
Description=Pocket Spectra ADS-B
After=network-online.target

[Service]
ExecStart=/usr/bin/pocketspectra run adsb --json --status 60
StandardOutput=append:/var/log/pocketspectra-adsb.jsonl
User=pi
Restart=always

[Install]
WantedBy=multi-user.target
```

## Selbst bauen

Auf dem Rechner, für den das Paket sein soll (amd64 oder arm64):

```sh
sudo apt install build-essential cmake pkg-config libpulse-dev dpkg-dev openjdk-21-jdk   # Debian 13, Ubuntu 24.04; unter Debian 12 / Bookworm JDK 21 von Adoptium (Paket temurin-21-jdk) installieren
scripts/build-linux.sh        # -> build/linux/pocketspectra_<version>_<arch>.deb, mit bsdtar und zstd (Pakete libarchive-tools, zstd) auch das Arch-Paket
```

Das Skript baut die Engine (`app/src/main/cpp`, über `desktop/native`) und die Decoder rtl_433, dump1090, multimon-ng und meteor aus `third_party/`. Danach baut es die Anwendung (`desktop/`) mit eigener Java-Laufzeit und packt alles in ein .deb.

Zum Entwickeln ohne Paket: `desktop/native` mit CMake nach `build/linux-native` bauen, die Decoder nach `build/linux-tools` legen, dann `cd desktop && ../gradlew -p . runLocal` (Kommandozeile: `runLocal --args='run adsb --secs 30'`). Tests der Linux-Ausgabe: `cd desktop && ../gradlew -p . test`.

Der Workflow `.github/workflows/linux.yml` baut beide Pakete bei jedem Versions-Tag `v*` in Debian 12 und hängt sie an das GitHub-Release.

## Aufbau

- `desktop/build.gradle.kts` übersetzt den Kotlin-Code der App (`app/src/main/java`) für den Desktop. Ausgenommen sind die wenigen Android-Dateien, die `desktop/src/main/kotlin` mit gleichem Namen und gleicher Schnittstelle ersetzt: Hauptfenster, USB-Suche über sysfs, Netzwerksuche über Avahi, Karte, Standort (ohne Standortdienst), Hintergrunddienst.
- `desktop/src/shim/kotlin` enthält schlanke Gegenstücke der benutzten Android-Klassen (Context, SharedPreferences, Bitmap, Canvas, Uri, …).
- `desktop/native` baut die unveränderte Engine. Anstelle von AAudio steht eine kleine Schicht auf PulseAudio, anstelle von logcat die Standardfehlerausgabe.
