// SPDX-License-Identifier: GPL-2.0-or-later
// JNI functions only the Linux build has: opening the stick's USB device node, whose file
// descriptor then goes to the same NativeSdr.open(fd) as on Android.
#include <fcntl.h>
#include <jni.h>
#include <unistd.h>

extern "C" JNIEXPORT jint JNICALL Java_app_pocketspectra_desktop_LinuxUsb_openNode(JNIEnv* env, jobject, jstring path) {
    const char* p = env->GetStringUTFChars(path, nullptr);
    int fd = open(p, O_RDWR | O_CLOEXEC);
    env->ReleaseStringUTFChars(path, p);
    return fd;
}

extern "C" JNIEXPORT void JNICALL Java_app_pocketspectra_desktop_LinuxUsb_closeNode(JNIEnv*, jobject, jint fd) {
    if (fd >= 0) close(fd);
}
