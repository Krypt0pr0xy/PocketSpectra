# Eine Version veröffentlichen

Stand 12.12.2026 (Version 1.16.2). Dieser Ablauf ist das, was F-Droid und Google Play von einer
Version erwarten. Er ersetzt den bisherigen Weg, bei dem die einzige veröffentlichte APK auf dem
Branch `apk` lag.

## Grundsätze

1. **Ein Tag pro Version.** Jede veröffentlichte Version bekommt genau einen Tag `vX.Y.Z` auf dem
   Commit, in dem `versionName = "X.Y.Z"` steht (`app/build.gradle.kts`). Tags werden nie
   verschoben oder gelöscht.
   F-Droid: „Each official release commit in the application’s upstream Git repository should have
   a tag.“ und „if its AndroidManifest contains `versionName: '1.0'`, the commit needs a `v1.0`
   tag.“ (https://f-droid.org/docs/Inclusion_How-To/, gelesen 07.12.2026). Mit
   `UpdateCheckMode: Tags` sucht F-Droid neue Versionen nur über die Tags; ohne Tag sieht es eine
   Version nicht.
2. **Ein GitHub-Release pro Tag**, mit der APK, die aus genau diesem Tag gebaut ist
   (`PocketSpectra-X.Y.Z.apk`, Ausgabe ohne Updater) und ihrer SHA-256. Das ist die Datei, die
   Nutzer und F-Droid (beim reproduzierbaren Weg) als Original nehmen. Dazu kommen die beiden
   Linux-Pakete, die der Workflow `linux.yml` aus demselben Tag baut (`docs/LINUX.md`).
3. **Der Branch `apk` ist nur ein Testkanal.** Die Testversion mit eingebautem Update
   (`scripts/publish-apk.sh`) darf es weiter geben, aber nie als einzige Datei einer Version und
   nie als Ersatz für Tag und Release. Jeder Force-Push dort lässt die alte APK (etwa 12 MB) auf
   GitHub unerreichbar, aber abrufbar zurück.
4. **Erst grün, dann Tag.** Der Tag kommt auf einen Commit, dessen CI-Lauf grün ist und für den
   die Regeln in `docs/FUNKTIONSLISTE.md` erfüllt sind (Gerätetest, wo nötig).

## Ablauf

1. Version erhöhen: `versionName` und `versionCode` in `app/build.gradle.kts`
   (versionCode = Haupt × 10000 + Neben × 100 + Patch, `VersionCodeTest` prüft das), Änderungstext
   `fastlane/metadata/android/<Sprache>/changelogs/<versionCode>.txt` in **jeder** Sprache unter
   `fastlane/metadata/android/` (höchstens 500 Zeichen), Commit, Push, CI abwarten.
2. Tag setzen, **nur lokal**:

   ```sh
   git tag -a v1.17.0 -m "Pocket Spectra 1.17.0" <commit>
   ```

3. APK aus dem Tag bauen, noch bevor der Tag hochgeladen ist (das Skript klont das lokale
   Repository, ein nur lokal gesetzter Tag genügt). Es baut ohne Build-Cache mit frischem
   Gradle-Daemon und prüft, dass Tag und `versionName` zusammenpassen:

   ```sh
   KEYSTORE=$PWD/keystore.properties scripts/build-release.sh v1.17.0
   # -> releases/1.17.0/PocketSpectra-1.17.0.apk, PocketSpectra-1.17.0-direct.apk und SHA256SUMS
   ```

   `storeFile` in `keystore.properties` muss dafür ein absoluter Pfad sein. Ohne `KEYSTORE`
   entstehen unsignierte APKs, wie F-Droid sie baut. Sie heißen `PocketSpectra-1.17.0-unsigned.apk`
   und `PocketSpectra-1.17.0-direct-unsigned.apk`, ihre Prüfsummen stehen in `SHA256SUMS-unsigned`:
   Ein unsignierter Lauf überschreibt so nie die signierten Dateien derselben Version.

   `SHA256SUMS` nennt beide APKs (`PocketSpectra-*.apk`). Ins Release kommt nur die Ausgabe ohne
   Updater; die `-direct.apk` (mit Updater) gehört nicht hinein (Grundsatz 2). Damit `sha256sum -c SHA256SUMS`
   beim Herunterladenden nicht an der fehlenden Datei scheitert, die Zeile der `-direct.apk` vor
   dem Hochladen entfernen:

   ```sh
   (cd releases/1.17.0 && grep -v -- '-direct\.apk$' SHA256SUMS > SHA256SUMS.tmp && mv SHA256SUMS.tmp SHA256SUMS)
   ```

4. Tag hochladen und **gleich danach** das Release anlegen:

   ```sh
   git push origin v1.17.0            # origin = github.com/Krypt0pr0xy/PocketSpectra
   gh release create v1.17.0 releases/1.17.0/PocketSpectra-1.17.0.apk releases/1.17.0/SHA256SUMS \
     --verify-tag --latest \
     --title "Pocket Spectra 1.17.0" --notes-file fastlane/metadata/android/en-US/changelogs/11700.txt
   ```

   `--verify-tag` bricht ab, wenn der Tag auf GitHub fehlt (etwa weil der Push gescheitert ist);
   ohne legt `gh release create` einen fehlenden Tag selbst an, und zwar auf dem neuesten Commit
   des Standard-Branchs statt auf dem Commit der Version. `--latest` macht dieses Release zum
   neuesten.

   Der Tag startet `.github/workflows/linux.yml`: Er baut die beiden Linux-Pakete
   (`pocketspectra_1.17.0_amd64.deb`, `…_arm64.deb`) und hängt sie an das Release des Tags
   (`gh release view`, dann `gh release upload`). Der Bau braucht mehrere Minuten; das Release
   aus diesem Schritt ist dann längst da. Gibt es zu dem Zeitpunkt noch kein Release, legt der
   Workflow es selbst an und veröffentlicht es sofort (Titel `v1.17.0`, als Text nur „Pocket
   Spectra v1.17.0“, nur die beiden `.deb`, keine APK); GitHub zeigt es dann als neuestes
   Release. War der Workflow so schneller, scheitert `gh release create`; dann stattdessen
   hochladen und Titel und Text setzen:

   ```sh
   gh release upload v1.17.0 releases/1.17.0/PocketSpectra-1.17.0.apk releases/1.17.0/SHA256SUMS
   gh release edit v1.17.0 --title "Pocket Spectra 1.17.0" \
     --notes-file fastlane/metadata/android/en-US/changelogs/11700.txt
   ```

   Danach bringt derselbe Workflow die Paketquellen für pacman und apt auf die neue Version
   (`scripts/make-repos.py`, Vorab-Releases `repo-x86_64`, `repo-aarch64`, `repo-apt`; sie dürfen nie
   „latest“ sein). Scheitert nur dieser Schritt, hängen die Pakete trotzdem am Release, aber
   `pacman -Syu` und `apt upgrade` sehen die neue Version nicht: Lauf prüfen.

   Ein kleiner Wettlauf bleibt: Mit Dateien legt `gh release create` das Release zuerst als
   Entwurf an, lädt hoch und veröffentlicht erst dann; einen Entwurf findet die Abfrage nach dem
   Tag nicht (die API liefert dort nur veröffentlichte Releases). Fällt der Linux-Workflow genau in
   diese Sekunden, entstehen zwei Releases zu `v1.17.0`. Dann in der Release-Liste auf GitHub das
   vom Workflow angelegte (nur `.deb`) löschen (der Tag bleibt) und im Lauf des Workflows den Job
   `release` neu starten (Actions → Linux → Lauf des Tags → Job `release` → „Re-run this job“):
   Er findet dann das richtige Release und hängt die Pakete daran.

   `SHA256SUMS` nennt danach nur die APK im Release, nicht die Linux-Pakete; deren Prüfsummen
   stehen nirgends.

5. Danach, wenn gewünscht: Testkanal mit `scripts/publish-apk.sh` (Ausgabe mit Updater).
6. Google Play: dieselbe Version als App Bundle der Store-Ausgabe (`./gradlew bundleStoreRelease`).
   Nie die Ausgabe mit Updater hochladen.
   Geprüft am 23.12.2026 mit 1.18.31: Der Befehl baut ohne Keystore ein unsigniertes Bundle
   (`app/build/outputs/bundle/storeRelease/app-store-release.aab`, etwa 17 MB) mit den drei ABIs
   und allen Decoder-Programmen (`librtl_433.so`, `libdump1090.so`, `libmultimon.so`,
   `libmeteor_demod.so`, `libmeteor_decode.so`); das Manifest im Bundle trägt
   `extractNativeLibs="true"`. **Nicht geprüft:** eine Installation aus dem Bundle
   (`bundletool build-apks`, dann `install-apks`) und ob die Programme danach starten.
   Die Texte unter `fastlane/metadata/android/` prüft `ListingLimitsTest` gegen die Grenzen der
   Stores.

## Warum frisch aus dem Tag bauen

Die veröffentlichte APK 1.14.3 und ein sauberer Build ihres Commits unterschieden sich in
`classes.dex` um etwa 300 Byte. Zwei saubere Builds desselben Commits in zwei verschiedenen Ordnern
auf einem Rechner ergeben dagegen dieselbe `classes.dex`: Pfade und Uhrzeit gehen nicht in den
Kotlin-Code ein. Die abweichenden Methoden sind Compose-Funktionen, deren `$changed`-Bitmasken
anders sind; der Compose-Compiler hat die Stabilität einiger Argumente anders eingeschätzt.
Wahrscheinliche Ursache (nicht bewiesen): ein inkrementeller Build im Arbeitsverzeichnis. Ein
frischer Klon des Tags schließt das aus.

## Reproduzierbarkeit (für F-Droids zweiten Weg)

F-Droid kann die APK des Entwicklers übernehmen, wenn sein eigener Build aus dem Tag bis auf die
Signatur gleich ist („Publishing only takes place if there is a proper match.“,
https://f-droid.org/docs/Reproducible_Builds/, gelesen 07.12.2026). Sonst signiert F-Droid mit
eigenem Schlüssel, und die F-Droid-APK lässt sich nicht über eine GitHub- oder Play-APK installieren
und umgekehrt. Was dafür bekannt ist:

- **Kotlin/Dex:** gleich zwischen Ordnern (siehe oben), wenn frisch gebaut. Auch zwischen Rechnern:
  Die unsignierte Release-APK aus CI (Linux, Temurin 17) und ein sauberer Build desselben Stands
  unter macOS (JDK 17) waren am 07.12.2026 in allen Dateien gleich außer `libpocketspectra.so`
  (`classes.dex`, Baseline-Profil, Ressourcen, Decoder-Programme gleich). Für 1.16.2 ist dieser
  Vergleich nicht wiederholt.
- **Decoder-Programme** (`jniLibs`): bitgleich, CI baut sie bei jedem Lauf nach und vergleicht.
- **`libpocketspectra.so`:** Die Release-Bibliothek wird mit Debug-Informationen gebaut und danach
  gestrippt; die Build-ID bleibt und wird aus dem Ergebnis *mit* Debug-Informationen berechnet.
  Bis 1.16.1 enthielten diese die absoluten Pfade der NDK-Header, die Build-ID hing also davon ab,
  wo das Android-SDK liegt. `CMakeLists.txt` bildet ab 1.16.2 neben dem Repository auch das NDK ab
  (`-ffile-prefix-map=${ANDROID_NDK}=/ndk`); die ungestrippte Bibliothek enthält keinen absoluten
  Pfad des Build-Rechners mehr. Liegt das Repository hinter einem symbolischen Link (unter macOS
  z. B. `/tmp`), aus dem echten Pfad bauen (`cd "$(pwd -P)"`; `build-release.sh` tut das).
  Außerdem trägt die Bibliothek im Abschnitt `.comment` die Kennung des Compilers; die des
  macOS-NDK und die des Linux-NDK unterscheiden sich. Ein Original für F-Droid muss deshalb unter
  Linux gebaut werden.
- **Vergleich mit CI:** Jeder CI-Lauf lädt seine unsignierte Release-APK als Artefakt
  `apk-unsigned` hoch (7 Tage). Vergleich: beide entpacken, `diff -r`, bei `classes.dex`
  `dexdump -d` je Methode, bei Bibliotheken `llvm-readelf -n` (Build-ID).
- **Baseline-Profil** (`assets/dexopt/baseline.prof`): folgt der Dex-Datei; F-Droid nennt es eine
  bekannte Quelle für Abweichungen.

## Nachholen: Tags und Releases 1.11.1 bis 1.16.2

Für 1.11.1 bis 1.16.2 gibt es keinen Tag und kein Release; 1.11.0 hat einen Tag, aber kein
Release (das neueste Release ist 1.10.0). Die Commits mit der jeweiligen
`versionName` (geprüft):

| Version | Commit |
|---|---|
| 1.11.1 | `f00e9e6b9b84b5d25d9d8235f4b265fed5547ee3` |
| 1.12.0 | `ab9172f044cda625146e566daf15d73264a451a5` |
| 1.13.0 | `04478207eafda37730524c1373d24e4f97fa9e85` |
| 1.14.0 | `db0005dae7b772dc85e167abaf2e543d0ab067eb` |
| 1.14.1 | `743f403f56990310ef9d77a7c70bf529c02fbb49` |
| 1.14.2 | `146c12fa29aecbf3c3dda9bbde87f53b2e23d905` |
| 1.14.3 | `30c8ec5530c9b2a2c266346d68c589e243577fd6` |
| 1.15.0 | `9e9db718c991dd920b2b22642a4c808a47ab959b` |
| 1.15.1 | `140a92602b46ed0f642c556831198ade36b5bc43` |
| 1.15.2 | `b188a6af7b78c8ddd26ced2b9755e8860e911646` |
| 1.16.0 | `980eee866dc71e4bb25c9fb833bb74b0a9f1ed47` |
| 1.16.1 | `1e39a57e217be3bdfaf690b3fc3133b6bececb64` |
| 1.16.2 | `612bb4572b16e28a5a029cbcde9c4b7a36ab5cc9` |

Alle Tags, mindestens `v1.16.2`. Bis 1.16.1 enthält keiner dieser Commits
`.github/workflows/linux.yml`; diese Tags starten keinen Linux-Build. `v1.16.2` enthält ihn und
startet ihn zum ersten Mal überhaupt: `linux.yml` ist noch nie gelaufen. Darum `v1.16.2` getrennt
und erst hochladen, wenn

1. der Workflow einmal von Hand grün durchgelaufen ist (Actions → Linux → Run workflow auf `main`;
   so behält er die Pakete nur als Artefakte des Laufs und legt kein Release an), und
2. die APK 1.16.2 gebaut ist (unten).

Sonst steht ein öffentliches Release `v1.16.2` mit zwei `.deb` und ohne APK da, bis Schritt 4 des
Ablaufs (`gh release upload` und `gh release edit`) es ergänzt.

Die älteren Tags gemeinsam hochladen ist hier unschädlich: Werden mehr als drei Tags auf einmal
hochgeladen, legt GitHub für sie kein Push-Ereignis an („Events will not be created for tags when
more than three tags are pushed at once.“, https://docs.github.com/en/webhooks/webhook-events-and-payloads,
Abschnitt „push“, gelesen 12.12.2026). Für diese Tags läuft dann weder `ci.yml` noch ein anderer
Workflow; sie brauchen keinen. `v1.16.2` muss deshalb auch aus diesem Grund allein hochgeladen
werden, sonst startet auch sein Linux-Build nicht.

```sh
git tag -a v1.11.1 -m "Pocket Spectra 1.11.1" f00e9e6b9b84b5d25d9d8235f4b265fed5547ee3
git tag -a v1.12.0 -m "Pocket Spectra 1.12.0" ab9172f044cda625146e566daf15d73264a451a5
git tag -a v1.13.0 -m "Pocket Spectra 1.13.0" 04478207eafda37730524c1373d24e4f97fa9e85
git tag -a v1.14.0 -m "Pocket Spectra 1.14.0" db0005dae7b772dc85e167abaf2e543d0ab067eb
git tag -a v1.14.1 -m "Pocket Spectra 1.14.1" 743f403f56990310ef9d77a7c70bf529c02fbb49
git tag -a v1.14.2 -m "Pocket Spectra 1.14.2" 146c12fa29aecbf3c3dda9bbde87f53b2e23d905
git tag -a v1.14.3 -m "Pocket Spectra 1.14.3" 30c8ec5530c9b2a2c266346d68c589e243577fd6
git tag -a v1.15.0 -m "Pocket Spectra 1.15.0" 9e9db718c991dd920b2b22642a4c808a47ab959b
git tag -a v1.15.1 -m "Pocket Spectra 1.15.1" 140a92602b46ed0f642c556831198ade36b5bc43
git tag -a v1.15.2 -m "Pocket Spectra 1.15.2" b188a6af7b78c8ddd26ced2b9755e8860e911646
git tag -a v1.16.0 -m "Pocket Spectra 1.16.0" 980eee866dc71e4bb25c9fb833bb74b0a9f1ed47
git tag -a v1.16.1 -m "Pocket Spectra 1.16.1" 1e39a57e217be3bdfaf690b3fc3133b6bececb64
git tag -a v1.16.2 -m "Pocket Spectra 1.16.2" 612bb4572b16e28a5a029cbcde9c4b7a36ab5cc9
git push origin v1.11.1 v1.12.0 v1.13.0 v1.14.0 v1.14.1 v1.14.2 v1.14.3 v1.15.0 v1.15.1 \
  v1.15.2 v1.16.0 v1.16.1
```

Release für 1.16.2: APK aus dem lokalen Tag bauen, die Zeile der `-direct.apk` aus `SHA256SUMS`
nehmen (Schritt 3 des Ablaufs), dann den Tag allein hochladen und gleich danach das Release
anlegen:

```sh
KEYSTORE=$PWD/keystore.properties scripts/build-release.sh v1.16.2
(cd releases/1.16.2 && grep -v -- '-direct\.apk$' SHA256SUMS > SHA256SUMS.tmp && mv SHA256SUMS.tmp SHA256SUMS)
git push origin v1.16.2
gh release create v1.16.2 releases/1.16.2/PocketSpectra-1.16.2.apk releases/1.16.2/SHA256SUMS \
  --verify-tag --latest \
  --title "Pocket Spectra 1.16.2" --notes-file fastlane/metadata/android/en-US/changelogs/11602.txt
```

Scheitert `gh release create`, weil der Linux-Workflow schneller war, oder entstehen zwei
Releases, wie in Schritt 4 des Ablaufs weitermachen. Am Ende hat das Release die APK,
`SHA256SUMS` und die beiden `.deb`.

Releases für ältere Versionen nach Belieben genauso, aber **mit `--latest=false`**: Für ein neu
veröffentlichtes Release setzt GitHub sonst „Latest“ („Defaults to `true` for newly published
releases.“, https://docs.github.com/en/rest/releases/releases, Parameter `make_latest`, gelesen
12.12.2026), und ein nachträglich angelegtes 1.14.3 würde 1.16.2 als neuestes Release ablösen:

```sh
gh release create v1.14.3 releases/1.14.3/PocketSpectra-1.14.3.apk releases/1.14.3/SHA256SUMS \
  --verify-tag --latest=false \
  --title "Pocket Spectra 1.14.3" --notes-file fastlane/metadata/android/en-US/changelogs/11403.txt
```

`build-release.sh` liegt erst ab 1.15.0 im Repository; für einen älteren Tag das Skript aus dem
aktuellen Stand aufrufen (es klont den angegebenen Tag). Vor 1.15.0 gibt es keine Aufteilung in
Ausgaben: Die APK aus einem solchen Tag enthält den Updater-Code, aber nicht die
Installationsberechtigung, das Update ist darin also abgeschaltet. Ab 1.15.0 gibt es die Ausgaben
„store“ und „direct“.

Prüfen: `git tag --contains 612bb45` nennt `v1.16.2`, `gh release list` zeigt 1.16.2 mit APK und
den beiden `.deb`.

## F-Droid

Ein Entwurf des Build-Rezepts liegt in `docs/fdroid/app.pocketspectra.yml` (gehört später nach
`metadata/app.pocketspectra.yml` im Repository fdroiddata). **Nicht ausgeführt:** `fdroid lint`,
`fdroid build`, `fdroid scanner`, `fdroid checkupdates`; das Rezept ist nur gegen die
Beschreibung der Felder geschrieben (https://f-droid.org/docs/Build_Metadata_Reference/, gelesen
01.01.2027). Was es tut:

- `UpdateCheckMode: Tags ^v[0-9.]+$` und `AutoUpdateMode: Version`: neue Versionen kommen über die
  Tags (Grundsatz 1).
- `scandelete: app/src/main/jniLibs` und `build: … scripts/build_tools.sh`: die fünf mitgelieferten
  Decoder-Programme werden gelöscht und aus `third_party/` neu gebaut (Binärdateien müssen „either
  from source compilation or Debian repository downloads“ stammen,
  https://f-droid.org/docs/Inclusion_Policy/, gelesen 07.12.2026).
- `rm` für `third_party/libusb/tests` und `third_party/rtl_433/docs`, `scanignore` für
  `assets/basemap.bin`: Dateien, die der Scanner sonst meldet, die aber nicht gebaut werden bzw.
  Daten sind. Einfacher wäre, die beiden Ordner im Repository zu löschen und die Grundkarte anders
  zu benennen; das berührt `third_party/` und den Code, der die Karte lädt.
- Ausgabe ohne Updater (`gradle: [store]`), Version im Rezept 1.31.1 (versionCode 13101), auf den
  vollen Hash ihres Commits festgelegt, weil es `v1.31.1` noch nicht gibt (die Tags enden bei
  `v1.24.0`); die Ausgabe „store“ enthält keinen Updater-Code und fragt nie bei GitHub nach.
  `FdroidRecipeTest` prüft, dass NDK, CMake, Ausgabe und Pfade des neuesten Builds zum Baum passen.
- F-Droid baut nur die Android-App. `desktop/` (die Linux-Ausgabe) ist ein eigener Gradle-Build mit
  eigener `settings.gradle.kts` und wird vom Rezept nicht gebaut; der Scanner liest den Ordner aber
  mit. Was er nach einer Durchsicht des Baums (nicht nach einem Lauf) finden dürfte und was offen
  ist, steht im Kopf des Rezepts.
- Anti-Features: nach den Definitionen keine; die Kandidaten und die offene Frage zu mbelib stehen
  im Kopf des Rezepts.

**Was vor einer Einreichung noch fehlt:**

1. **Öffentliche Entwicklungszeit.** F-Droid: „The application should have been actively
   developed for at least 3 months in public, unless: The application has been proven to have
   some users. / The author has been maintaining other apps on F-Droid. / The application is
   developed only for an event.“ (https://f-droid.org/docs/Inclusion_Policy/, gelesen
   07.12.2026). Das Repository ist seit 29.11.2026 öffentlich; ohne Ausnahme also frühestens
   Anfang März 2027.
2. **Tags** (Abschnitt „Nachholen“).
3. **Application ID** `app.pocketspectra`: F-Droid rät zu einer ID, die zu einer Domain des
   Entwicklers passt („Please use a unique id for you app, corresponding to your domain name.“,
   https://f-droid.org/docs/Inclusion_How-To/, gelesen 07.12.2026). Gehört `pocketspectra.app`
   nicht dem Entwickler, jetzt entscheiden: Nach der ersten Veröffentlichung in einem Store lässt
   sich die ID nicht mehr ändern.
4. **Signatur-Weg** vor der ersten Aufnahme entscheiden: F-Droid signiert selbst (einfach, aber
   F-Droid- und GitHub-/Play-APKs lassen sich nicht übereinander installieren), oder
   reproduzierbar mit `Binaries:` (versionierte Release-Datei, z. B.
   `https://github.com/Krypt0pr0xy/PocketSpectra/releases/download/v%v/PocketSpectra-%v.apk`) und
   `AllowedAPKSigningKeys:` (SHA-256 des Zertifikats, klein geschrieben). Der zweite Weg braucht
   die Punkte unter „Reproduzierbarkeit“.
