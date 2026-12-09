// The Java side of the engine: com.framespik.c3.fpk.FpkNative.
#include <jni.h>

#include <functional>
#include <string>
#include <vector>

#include <android/log.h>

#include "cull_api.h"
#include "develop.h"
#include "diagnostics.h"
#include "edit_api.h"

namespace {

std::string fromJava(JNIEnv *env, jstring text) {
    const char *chars = env->GetStringUTFChars(text, nullptr);
    std::string out(chars ? chars : "");
    if (chars) env->ReleaseStringUTFChars(text, chars);
    return out;
}

}  // namespace

extern "C" JNIEXPORT jstring JNICALL Java_com_framespik_c3_fpk_FpkNative_version(JNIEnv *env, jclass) {
    return env->NewStringUTF("fpkengine 4.3 cull (desktop photoCulling v5.0.3)");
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
        // Messages name the step and file, never pixels, faces or user details.
        __android_log_print(ANDROID_LOG_WARN, "FpkEngine", "%s failed: %s", what, error.what());
        env->ThrowNew(env->FindClass("java/io/IOException"), error.what());
        return nullptr;
    }
}

}  // namespace

extern "C" JNIEXPORT jstring JNICALL Java_com_framespik_c3_fpk_FpkNative_cullAnalyze(JNIEnv *env, jclass, jstring photo,
                                                                                   jstring modelsDir, jstring record) {
    const std::string p = fromJava(env, photo), m = fromJava(env, modelsDir), r = fromJava(env, record);
    return call(env, "cull analyze", [&] { return fpk::cull::analyzePhoto(p, m, r); });
}

extern "C" JNIEXPORT jstring JNICALL Java_com_framespik_c3_fpk_FpkNative_cullSession(JNIEnv *env, jclass,
                                                                                   jobjectArray records, jstring options) {
    std::vector<std::string> paths;
    const jsize n = env->GetArrayLength(records);
    for (jsize i = 0; i < n; ++i) {
        auto item = static_cast<jstring>(env->GetObjectArrayElement(records, i));
        paths.push_back(fromJava(env, item));
        env->DeleteLocalRef(item);
    }
    const std::string o = fromJava(env, options);
    return call(env, "cull session", [&] { return fpk::cull::cullSession(paths, o); });
}

// The PC demo app's As Shot develop, kept until stage 4.5 brings the desktop's editing.
extern "C" JNIEXPORT jstring JNICALL Java_com_framespik_c3_fpk_FpkNative_developPhoto(JNIEnv *env, jclass, jstring path,
                                                                                    jstring outPath) {
    const std::string file = fromJava(env, path), dest = fromJava(env, outPath);
    return call(env, "develop", [&] { return fpk::edit::developPhoto(file, dest); });
}

extern "C" JNIEXPORT void JNICALL Java_com_framespik_c3_fpk_FpkNative_setEditData(JNIEnv *env, jclass, jstring path) {
    fpk::edit::setEditDataPath(fromJava(env, path));
}

extern "C" JNIEXPORT jstring JNICALL Java_com_framespik_c3_fpk_FpkNative_editAuto(JNIEnv *env, jclass, jobjectArray photos,
                                                                                jstring eventDir, jstring options) {
    std::vector<std::string> paths;
    const jsize n = env->GetArrayLength(photos);
    for (jsize i = 0; i < n; ++i) {
        auto item = static_cast<jstring>(env->GetObjectArrayElement(photos, i));
        paths.push_back(fromJava(env, item));
        env->DeleteLocalRef(item);
    }
    const std::string dir = fromJava(env, eventDir), opt = fromJava(env, options);
    return call(env, "edit auto", [&] { return fpk::edit::autoEvent(paths, dir, opt); });
}

extern "C" JNIEXPORT jstring JNICALL Java_com_framespik_c3_fpk_FpkNative_editPresets(JNIEnv *env, jclass) {
    return call(env, "edit presets", [] { return fpk::edit::listPresets(); });
}

extern "C" JNIEXPORT jstring JNICALL Java_com_framespik_c3_fpk_FpkNative_editImportPreset(JNIEnv *env, jclass, jstring path) {
    const std::string file = fromJava(env, path);
    return call(env, "edit import", [&] { return fpk::edit::importPreset(file); });
}

extern "C" JNIEXPORT jstring JNICALL Java_com_framespik_c3_fpk_FpkNative_editRender(JNIEnv *env, jclass, jstring photo,
                                                                                  jstring panel, jstring outPath, jint maxEdge) {
    const std::string file = fromJava(env, photo), values = fromJava(env, panel), dest = fromJava(env, outPath);
    return call(env, "edit render", [&] { return fpk::edit::renderEdit(file, values, dest, maxEdge); });
}

extern "C" JNIEXPORT jstring JNICALL Java_com_framespik_c3_fpk_FpkNative_editSidecar(JNIEnv *env, jclass, jstring photo,
                                                                                   jstring panel) {
    const std::string file = fromJava(env, photo), values = fromJava(env, panel);
    return call(env, "edit sidecar", [&] { return fpk::edit::sidecarText(file, values); });
}

// edit_api.h has no write_corrected. Calling a missing symbol would not link.
extern "C" JNIEXPORT jstring JNICALL Java_com_framespik_c3_fpk_FpkNative_editWriteCorrected(JNIEnv *env, jclass,
                                                                                           jstring photo, jstring panel,
                                                                                           jstring outPath) {
    fromJava(env, photo);
    fromJava(env, panel);
    fromJava(env, outPath);
    env->ThrowNew(env->FindClass("java/io/IOException"),
                  "NOT-PORTED: auto_color.write_corrected is not exported from edit_api");
    return nullptr;
}

// Release native builds define NDEBUG. The Edit screen does not call this.
extern "C" JNIEXPORT jstring JNICALL Java_com_framespik_c3_fpk_FpkNative_editSelfTest(JNIEnv *env, jclass, jstring inputDir,
                                                                                     jstring outDir) {
#ifdef NDEBUG
    env->ThrowNew(env->FindClass("java/lang/UnsupportedOperationException"), "editSelfTest is debug-only");
    return nullptr;
#else
    const std::string in = fromJava(env, inputDir), out = fromJava(env, outDir);
    return call(env, "edit self-test", [&] { return fpk::edit::editSelfTest(in, out); });
#endif
}
