# Pocket Spectra für Linux (Debian, Ubuntu, Raspberry Pi OS)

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

Voraussetzung ist Debian 12, Raspberry Pi OS (Bookworm), Ubuntu 24.04 oder neuer. Java muss nicht installiert sein, das Paket bringt seine eigene Laufzeit mit.

## Stick

Das Paket richtet den Zugriff auf den RTL-SDR-Stick ein:

- Eine udev-Regel (`/usr/lib/udev/rules.d/60-pocketspectra.rules`) gibt dem angemeldeten Benutzer den Stick frei. Ohne Desktop-Sitzung, etwa per SSH auf dem Pi, gilt die Freigabe für die Gruppe `plugdev`.
- Die Kernel-Treiber für DVB-T (`dvb_usb_rtl28xxu`, `rtl2832_sdr`, `rtl2832`, `r820t`) werden für das ganze System gesperrt (`/etc/modprobe.d/pocketspectra-blacklist.conf`), sonst belegt der Fernsehtreiber den Stick; `dvb_usb_rtl28xxu` wird bei der Installation gleich entladen. Danach geht Fernsehen (DVB-T) an diesem Rechner mit keinem Stick mehr, der diese Treiber braucht, auch nicht mit anderen DVB-T-Sticks mit diesen Chips. Die Datei bleibt nach `apt remove` liegen und verschwindet erst mit `apt purge`. Ist der Treiber noch geladen, löst die App ihn beim Öffnen vom Stick.

Ein Stick, der vor der Installation angesteckt war, kann einmal ab- und wieder angesteckt werden müssen. Ein rtl_tcp-Server im Netz geht ebenso wie auf Android (Einstellungen → Stick-Anschluss).

## Unterschiede zu Android

- Kein Hintergrunddienst: Der Empfang läuft, solange das Fenster offen ist.
- Kein Update in der App. Neue Versionen gibt es als neues Paket unter Releases.
- Ton über PulseAudio oder PipeWire.
- Kein Standortdienst: Den eigenen Standort (Entfernungen, Überflüge, Knopf „Zum eigenen Standort“ auf den Karten) von Hand eintragen.
- Offline-Straßenkarten werden unter Linux noch nicht gezeichnet; ohne Internet zeigt die Karte nur die eingebaute Grundkarte.
- „Teilen“ öffnet den Ordner der Datei im Dateimanager; Text landet in der Zwischenablage.
- Daten liegen unter `~/.local/share/pocketspectra` (Einstellungen, Aufnahmen, Karten), der Cache unter `~/.cache/pocketspectra`.

## Selbst bauen

Auf dem Rechner, für den das Paket sein soll (amd64 oder arm64):

```sh
sudo apt install build-essential cmake pkg-config libpulse-dev dpkg-dev openjdk-21-jdk   # Debian 13, Ubuntu 24.04; unter Debian 12 / Bookworm JDK 21 von Adoptium (Paket temurin-21-jdk) installieren
scripts/build-linux.sh        # -> build/linux/pocketspectra_<version>_<arch>.deb
```

Das Skript baut die Engine (`app/src/main/cpp`, über `desktop/native`) und die Decoder rtl_433, dump1090, multimon-ng und meteor aus `third_party/`. Danach baut es die Anwendung (`desktop/`) mit eigener Java-Laufzeit und packt alles in ein .deb.

Zum Entwickeln ohne Paket: `desktop/native` mit CMake nach `build/linux-native` bauen, die Decoder nach `build/linux-tools` legen, dann `cd desktop && ../gradlew -p . runLocal`.

Der Workflow `.github/workflows/linux.yml` baut beide Pakete bei jedem Versions-Tag `v*` in Debian 12 und hängt sie an das GitHub-Release.

## Aufbau

- `desktop/build.gradle.kts` übersetzt den Kotlin-Code der App (`app/src/main/java`) für den Desktop. Ausgenommen sind die wenigen Android-Dateien, die `desktop/src/main/kotlin` mit gleichem Namen und gleicher Schnittstelle ersetzt: Hauptfenster, USB-Suche über sysfs, Netzwerksuche über Avahi, Karte, Standort (ohne Standortdienst), Hintergrunddienst.
- `desktop/src/shim/kotlin` enthält schlanke Gegenstücke der benutzten Android-Klassen (Context, SharedPreferences, Bitmap, Canvas, Uri, …).
- `desktop/native` baut die unveränderte Engine. Anstelle von AAudio steht eine kleine Schicht auf PulseAudio, anstelle von logcat die Standardfehlerausgabe.
