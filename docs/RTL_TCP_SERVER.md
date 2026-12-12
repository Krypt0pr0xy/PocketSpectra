# Stick im Netzwerk: rtl_tcp-Server (z. B. BeagleBone)

Statt am Handy kann der RTL-SDR-Stick an einem kleinen Rechner im Heimnetz stecken, zum Beispiel an einem BeagleBone Black, einem Raspberry Pi oder einem alten Laptop. Auf diesem Rechner läuft `rtl_tcp`. Das Programm schickt die Rohdaten des Sticks unverändert ins Netz. Pocket Spectra verbindet sich per LAN oder WLAN damit und verarbeitet alles selbst, genau wie bei einem Stick am USB-Anschluss.

```
Stick ─USB─▶ BeagleBone (rtl_tcp) ──LAN-Kabel──▶ Router ··WLAN··▶ Handy (Pocket Spectra)
```

**Vorteil:** Der Stick kann mit der Antenne am Fenster, auf dem Dachboden oder am Mast sitzen, weit weg von den Störungen des Handys. Ins Haus führt nur das Netzwerkkabel.

## Datenrate

`rtl_tcp` schickt die Rohdaten ohne Kompression. Wie viel das ist, hängt von der Funktion ab:

| Funktion | Abtastrate | Netzlast |
|---|---|---|
| Flüge (ADS-B) | 2,4 MS/s | ca. 38 Mbit/s |
| DAB+ | 2,048 MS/s | ca. 33 Mbit/s |
| Radio, Pager, SSTV, NOAA-APT | 1,92 MS/s | ca. 31 Mbit/s |
| ACARS | 0,96 MS/s | ca. 15 Mbit/s |
| AIS | 0,288 MS/s | ca. 5 Mbit/s |
| 433 MHz, Meteor-LRPT | 0,25 MS/s | ca. 4 Mbit/s |
| Radio mit festem schmalem Kanal, DMR/dPMR, DCF77 | 0,24 MS/s | ca. 4 Mbit/s |

- **Rechner am LAN-Kabel:** 100 Mbit (BeagleBone) reichen für alles.
- **Handy im WLAN:** Gutes 5-GHz-WLAN reicht meist für alle Funktionen. In schwachem WLAN stottert der Ton bei Radio und DAB+, und bei Flügen fehlen Meldungen.
- **Datenrate prüfen:** Während eine Funktion läuft, zeigen die Einstellungen unter Stick-Anschluss die Datenrate, z. B. „30,8 von 30,7 Mbit/s“. Kommt deutlich zu wenig an, warnt die App oben mit „WLAN zu langsam“.
- **Verzögerung:** Im Netzbetrieb puffert die App den Ton etwas länger (0,5 s), damit kurze WLAN-Aussetzer nicht knacken. Während des Empfangs hält sie das WLAN des Handys auch bei ausgeschaltetem Bildschirm auf voller Geschwindigkeit.
- **Stillstand:** Läuft keine Funktion, trennt die App die Verbindung nach 30 Sekunden. Beim nächsten Start verbindet sie sich selbst wieder. Sonst würde `rtl_tcp` ununterbrochen weitersenden.

## Einrichtung auf dem BeagleBone Black (Debian)

Für den BeagleBone Black (alle Varianten) gilt:

- Es reicht das offizielle Debian-Image von beagleboard.org.
- Der Stick kommt an die USB-A-Buchse.
- Den BeagleBone über die **5-V-Hohlbuchse mit mindestens 2 A** versorgen, nicht über Mini-USB. Der Stick braucht etwa 300 mA, mit Bias-Tee für eine aktive Antenne mehr.
- Der BeagleBone hat kein WLAN. Er hängt per LAN-Kabel am Router.

### 1. Treiber installieren

**RTL-SDR Blog V4:** Unter Debian 12 (Bookworm) und älter den Treiber von RTL-SDR Blog nehmen: Das dortige Paket (0.6.0) kennt den V4 nicht richtig, Frequenzen stimmen nicht, und Kurzwelle geht nicht. Debian 13 bringt `rtl-sdr` 2.0.2 mit, das den V4 kennt; mit einem V4 ist das noch nicht ausprobiert.

```
sudo apt update
sudo apt install git cmake build-essential pkg-config libusb-1.0-0-dev
git clone https://github.com/rtlsdrblog/rtl-sdr-blog
cd rtl-sdr-blog && mkdir build && cd build
cmake .. -DINSTALL_UDEV_RULES=ON -DDETACH_KERNEL_DRIVER=ON
make && sudo make install && sudo ldconfig
```

**Andere Sticks (V3, Nooelec …):** Das Debian-Paket genügt:

```
sudo apt install rtl-sdr
```

**Für beide:** Den DVB-T-Treiber des Kernels sperren, sonst belegt er den Stick:

```
echo 'blacklist dvb_usb_rtl28xxu' | sudo tee /etc/modprobe.d/blacklist-rtl.conf
sudo reboot
```

Test: `rtl_test -t` muss den Stick und seinen Tuner anzeigen.

### 2. rtl_tcp als Dienst starten

Damit `rtl_tcp` nach jedem Einschalten von selbst startet, die Datei `/etc/systemd/system/rtl_tcp.service` anlegen:

```
[Unit]
Description=rtl_tcp server for Pocket Spectra
After=network-online.target
Wants=network-online.target

[Service]
ExecStart=/usr/local/bin/rtl_tcp -a 0.0.0.0 -p 1234
Restart=always
RestartSec=3

[Install]
WantedBy=multi-user.target
```

Beim Debian-Paket heißt der Pfad `/usr/bin/rtl_tcp`. Dann den Dienst einschalten:

```
sudo systemctl daemon-reload
sudo systemctl enable --now rtl_tcp
systemctl status rtl_tcp
```

### 3. Feste Adresse

Im Router für den BeagleBone eine feste IP-Adresse vergeben („DHCP-Reservierung“, bei der Fritzbox: „Diesem Netzwerkgerät immer die gleiche IPv4-Adresse zuweisen“). Mit `ip -4 addr show eth0` siehst du die aktuelle Adresse.

### 4. Server im WLAN ankündigen (optional)

„Server im Netzwerk suchen“ findet einen Server auf zwei Wegen: Die App fragt die Adressen des eigenen Netzes (WLAN oder LAN) ab, und sie hört auf Server, die sich per DNS-SD (mDNS) als `_rtl_tcp._tcp` ankündigen. Ein angekündigter Server erscheint sofort und mit seinem Namen, auch wenn er auf einem anderen Port läuft. Er muss im selben privaten Netz wie das Handy liegen (dieselben Adressen, die auch abgefragt werden); eine öffentliche Adresse oder ein anderes Netz wird nicht angeboten. Dazu auf dem Server Avahi installieren (`sudo apt install avahi-daemon`) und die Datei `/etc/avahi/services/rtl_tcp.service` anlegen:

```xml
<?xml version="1.0" standalone='no'?>
<!DOCTYPE service-group SYSTEM "avahi-service.dtd">
<service-group>
  <name replace-wildcards="yes">rtl_tcp auf %h</name>
  <service>
    <type>_rtl_tcp._tcp</type>
    <port>1234</port>
  </service>
</service-group>
```

Avahi liest die Datei sofort. TXT-Einträge braucht die App nicht. Verbunden wird erst, wenn man den gefundenen Server antippt.

## In der App

1. Einstellungen → **Stick-Anschluss** → „Netzwerk (rtl_tcp)“ wählen.
2. IP-Adresse (z. B. `192.168.1.20`) und Port (`1234`) eintragen und auf **Verbinden** tippen.
3. Oben rechts erscheint „Stick bereit“. In den Einstellungen steht dann z. B. „rtl_tcp 192.168.1.20:1234, Tuner R828D“.

Über `rtl_tcp` lassen sich Verstärkung, Frequenzkorrektur, Bias-Tee und Direct Sampling genauso einstellen wie am USB-Stick. Bricht die Verbindung ab (WLAN weg, BeagleBone neu gestartet), verbindet die App selbst neu und setzt die laufende Funktion fort.

Zurück zum Stick am Handy: Einstellungen → Stick-Anschluss → „USB“.

## Sicherheit

`rtl_tcp` hat kein Passwort. Jeder im selben Netz kann sich verbinden und den Stick steuern. Darum gilt:

- Den Port 1234 **nicht** im Router ins Internet freigeben.
- Zugriff von unterwegs nur über ein VPN ins Heimnetz, zum Beispiel WireGuard (bei der Fritzbox eingebaut).
- Es kann sich immer nur ein Gerät gleichzeitig verbinden.

## Probleme

| Problem | Lösung |
|---|---|
| „Server … nicht erreichbar“ | Läuft der Dienst (`systemctl status rtl_tcp`)? Stimmt die IP-Adresse? Ist das Handy im selben WLAN und nicht im Gastnetz? |
| „antwortet kein rtl_tcp-Server“ | Falscher Port: auf diesem Port läuft ein anderes Programm |
| „… ist belegt“ | Ein anderes Programm (z. B. SDR++ am PC) ist noch mit `rtl_tcp` verbunden. Dort trennen oder `sudo systemctl restart rtl_tcp` |
| Verbindung klappt, aber nur Rauschen | Antenne prüfen; hängt `rtl_tcp`: `sudo systemctl restart rtl_tcp` |
| V4: Frequenzen falsch, Kurzwelle stumm | Treiber von RTL-SDR Blog installieren (siehe oben) |
| Ton stottert bei Radio/DAB+ | WLAN zu schwach: näher an den Router, 5-GHz-WLAN nutzen, oder Funktionen mit wenig Daten wählen (433 MHz, ACARS) |
| Meldung „usb_claim_interface error“ auf dem BeagleBone | DVB-T-Treiber nicht gesperrt: Schritt 1 wiederholen und neu starten |
