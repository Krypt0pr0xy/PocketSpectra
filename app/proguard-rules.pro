# JNI entry points
-keep class app.pocketspectra.sdr.NativeSdr { *; }
# osmdroid
-dontwarn org.osmdroid.**
# mapsforge (offline street maps): render themes and map reader use reflection/resources
-keep class org.mapsforge.** { *; }
-dontwarn org.mapsforge.**
-dontwarn com.caverock.androidsvg.**
