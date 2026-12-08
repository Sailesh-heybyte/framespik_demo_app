// The Java side of the engine: com.framespik.c3.fpk.FpkNative.
#include <jni.h>

#include <functional>
#include <string>

#include <android/log.h>

#include "cull.h"
#include "develop.h"
#include "diagnostics.h"

namespace {

std::string fromJava(JNIEnv *env, jstring text) {
    const char *chars = env->GetStringUTFChars(text, nullptr);
    std::string out(chars ? chars : "");
    if (chars) env->ReleaseStringUTFChars(text, chars);
    return out;
}

}  // namespace

extern "C" JNIEXPORT jstring JNICALL Java_com_framespik_c3_fpk_FpkNative_version(JNIEnv *env, jclass) {
    return env->NewStringUTF("fpkengine 4.6 cull+edit (desktop photoCulling v5.0.3)");
}

extern "C" JNIEXPORT jstring JNICALL Java_com_framespik_c3_fpk_FpkNative_imagingReport(JNIEnv *env, jclass,
                                                                                    jstring path) {
    try {
        return env->NewStringUTF(fpk::img::imagingReport(fromJava(env, path)).c_str());
    } catch (const std::exception &error) {
        // The message names the file and what failed, never pixel data or user details.
        __android_log_print(ANDROID_LOG_WARN, "FpkEngine", "imaging report failed: %s", error.what());
        env->ThrowNew(env->FindClass("java/io/IOException"), error.what());
        return nullptr;
    }
}

namespace {

jstring call(JNIEnv *env, const char *what, const std::function<std::string()> &fn) {
    try {
        return env->NewStringUTF(fn().c_str());
    } catch (const std::exception &error) {
        __android_log_print(ANDROID_LOG_WARN, "FpkEngine", "%s failed: %s", what, error.what());
        env->ThrowNew(env->FindClass("java/io/IOException"), error.what());
        return nullptr;
    }
}

}  // namespace

extern "C" JNIEXPORT jstring JNICALL Java_com_framespik_c3_fpk_FpkNative_analyzePhoto(JNIEnv *env, jclass, jstring path,
                                                                                    jstring facesJson) {
    const std::string file = fromJava(env, path);
    const std::string faces = fromJava(env, facesJson);
    return call(env, "analyze", [&] { return fpk::cull::analyzePhoto(file, faces); });
}

extern "C" JNIEXPORT jstring JNICALL Java_com_framespik_c3_fpk_FpkNative_judgeSession(JNIEnv *env, jclass, jstring photosJson) {
    const std::string photos = fromJava(env, photosJson);
    return call(env, "judge", [&] { return fpk::cull::judgeSession(photos); });
}

extern "C" JNIEXPORT jstring JNICALL Java_com_framespik_c3_fpk_FpkNative_developPhoto(JNIEnv *env, jclass, jstring path,
                                                                                    jstring outPath) {
    const std::string file = fromJava(env, path);
    const std::string dest = fromJava(env, outPath);
    return call(env, "develop", [&] { return fpk::edit::developPhoto(file, dest); });
}
