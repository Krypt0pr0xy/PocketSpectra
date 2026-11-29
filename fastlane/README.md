# Store listing

`metadata/android/<locale>/` holds the texts and images of the app's store listing. Nothing in
here is part of the app build.

Who reads it:

- **F-Droid** copies it from the tagged release commit into its catalogue
  (<https://f-droid.org/docs/All_About_Descriptions_Graphics_and_Screenshots/>).
- **Google Play** tooling uploads the same tree: `fastlane supply` or the Gradle Play Publisher.

| File | Limit | Notes |
|---|---|---|
| `title.txt` | 50 characters | app name |
| `short_description.txt` | 80 characters | one line, no full stop at the end, no "open source", no "for Android" (F-Droid lint) |
| `full_description.txt` | 4000 characters | plain text, no Markdown |
| `changelogs/<versionCode>.txt` | 500 characters | the file name is the `versionCode` of `app/build.gradle.kts`, literally |
| `images/icon.png` | 512 × 512 | drawn from `app/src/main/res/drawable/ic_launcher_fg.xml` on the launcher background colour |
| `images/phoneScreenshots/`, `images/tenInchScreenshots/` | 2 to 8 per kind | shown in file-name order |

`en-US` is the fallback for every other locale and must stay complete. `de-DE` has all texts;
`es-ES`, `fr-FR`, `pt-BR` and `zh-CN` have the title and the two descriptions.

## Rules for the texts

- Say what the app does, what it needs (RTL-SDR stick with USB OTG, or an rtl_tcp server) and
  that it only receives. No superlatives.
- Do not present reception of pagers, business or public-safety radio or aircraft data link as a
  reason to install the app. Name these decoders neutrally and keep the sentence that receiving
  non-public transmissions is restricted in many countries.
- A new release needs a new `changelogs/<versionCode>.txt` in `en-US` and `de-DE`.

## Images

The screenshots are copies of the renders in `docs/screens/` (made by `GalleryTest`, German
interface), saved without the alpha channel because Google Play accepts only 24-bit PNG. Pixels
are unchanged. When a screen changes, render again and copy the file again.

Sizes: phone 1080 × 2340, tablet 1600 × 2560 and 2560 × 1600. F-Droid sets no size limit. Google
Play wants each side between 320 and 3840 px and the long side at most 2.3 times the short side,
which all of them meet. They are not 9:16 / 16:9, which Play asks for only to feature an app in
its large-format recommendations.

Still missing for Google Play: `images/featureGraphic.png` (1024 × 500).
