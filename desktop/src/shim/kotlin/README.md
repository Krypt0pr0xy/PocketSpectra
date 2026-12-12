# Android stand-ins for the Linux build

The Linux build compiles the Android app's own sources (`../../app/src/main/java`). The few
Android classes they use are provided here with the same package and name, but only the members
the app calls, implemented for a desktop JVM (files under `~/.local/share/pocketspectra`,
preferences in a properties file, images over Skia, "share" and "open" through `xdg-open`).
Files that make no sense outside Android are replaced as a whole (see `androidOnly` in
`../../build.gradle.kts`).
