# Pocket Spectra für Linux (Debian, Ubuntu, Raspberry Pi OS)

Die Linux-Ausgabe ist dieselbe App wie auf Android. Bedienung, Funktionen, Decoder und Engine sind dieselben, nur die Fensteroberfläche läuft mit Compose Desktop statt auf Android.

## Installieren

Unter [Releases](https://github.com/Krypt0pr0xy/PocketSpectra/releases) gibt es das passende Paket:

| Rechner | Paket |
|---|---|
| PC/Laptop (64 Bit, Intel/AMD) | `pocketspectra_<version>_amd64.deb` |
| Raspberry Pi 4/5 (Raspberry Pi OS 64 Bit) | `pocketspectra_<version>_arm64.deb` |

```sh
sudo apt install ./pocketspectra_<version>_amd64.deb
```

Danach findet sich Pocket Spectra im Startmenü unter *Amateurfunk*. Im Terminal startet es mit `pocketspectra`.

Voraussetzung ist Debian 12, Ubuntu 22.04, Raspberry Pi OS (Bookworm) oder neuer. Java muss nicht installiert sein, das Paket bringt seine eigene Laufzeit mit.

## Stick

Das Paket richtet den Zugriff auf den RTL-SDR-Stick ein:

- Eine udev-Regel (`/usr/lib/udev/rules.d/60-pocketspectra.rules`) gibt dem angemeldeten Benutzer den Stick frei. Ohne Desktop-Sitzung, etwa per SSH auf dem Pi, gilt die Freigabe für die Gruppe `plugdev`.
- Der DVB-T-Treiber `dvb_usb_rtl28xxu` wird gesperrt (`/etc/modprobe.d/pocketspectra-blacklist.conf`), sonst belegt der Fernsehtreiber den Stick. Ist er schon geladen, löst die App ihn beim Öffnen vom Stick.

Ein Stick, der vor der Installation angesteckt war, kann einmal ab- und wieder angesteckt werden müssen. Ein rtl_tcp-Server im Netz geht ebenso wie auf Android (Einstellungen → Stick-Verbindung).

## Unterschiede zu Android

- Kein Hintergrunddienst: Der Empfang läuft, solange das Fenster offen ist.
- Kein Update in der App. Neue Versionen gibt es als neues Paket unter Releases.
- Ton über PulseAudio oder PipeWire.
- Daten liegen unter `~/.local/share/pocketspectra` (Einstellungen, Aufnahmen, Karten), der Cache unter `~/.cache/pocketspectra`.

## Selbst bauen

Auf dem Rechner, für den das Paket sein soll (amd64 oder arm64):

```sh
sudo apt install build-essential cmake pkg-config libpulse-dev dpkg-dev openjdk-21-jdk
scripts/build-linux.sh        # -> build/linux/pocketspectra_<version>_<arch>.deb
```

Das Skript baut die Engine (`app/src/main/cpp`, über `desktop/native`) und die Decoder rtl_433, dump1090, multimon-ng und meteor aus `third_party/`. Danach baut es die Anwendung (`desktop/`) mit eigener Java-Laufzeit und packt alles in ein .deb.

Zum Entwickeln ohne Paket: `desktop/native` mit CMake nach `build/linux-native` bauen, die Decoder nach `build/linux-tools` legen, dann `cd desktop && ../gradlew -p . runLocal`.

Der Workflow `.github/workflows/linux.yml` baut beide Pakete bei jedem Versions-Tag `v*` in Debian 12 und hängt sie an das GitHub-Release.

## Aufbau

- `desktop/build.gradle.kts` übersetzt den Kotlin-Code der App (`app/src/main/java`) für den Desktop. Ausgenommen sind die wenigen Android-Dateien, die `desktop/src/main/kotlin` mit gleichem Namen und gleicher Schnittstelle ersetzt: Hauptfenster, USB-Suche über sysfs, Netzwerksuche über Avahi, Karte, Hintergrunddienst.
- `desktop/src/shim/kotlin` enthält schlanke Gegenstücke der benutzten Android-Klassen (Context, SharedPreferences, Bitmap, Canvas, Uri, …).
- `desktop/native` baut die unveränderte Engine. Anstelle von AAudio steht eine kleine Schicht auf PulseAudio, anstelle von logcat die Standardfehlerausgabe.
