// SPDX-License-Identifier: GPL-2.0-or-later
// Pocket Spectra for Linux: a build of its own (other Kotlin and Compose versions than the
// Android app), compiling the app's sources from ../app together with the Linux parts here.
pluginManagement {
    repositories {
        gradlePluginPortal()
        mavenCentral()
        google()
    }
}
dependencyResolutionManagement {
    repositories {
        mavenCentral()
        google()
    }
}
rootProject.name = "pocketspectra-desktop"
