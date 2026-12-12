// SPDX-License-Identifier: GPL-2.0-or-later
package app.pocketspectra.desktop

/** JNI functions of the Linux build (desktop/native/linux_jni.cpp), in libpocketspectra.so. */
object LinuxUsb {
    external fun openNode(path: String): Int
    external fun closeNode(fd: Int)
}
