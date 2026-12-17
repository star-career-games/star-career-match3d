#include <android/asset_manager_jni.h>
#include <android/hardware_buffer_jni.h>
#include <android/native_window_jni.h>
#include <jni.h>

#include "vulkan_engine.h"

using pitchframe::VulkanEngine;

extern "C" {

JNIEXPORT jlong JNICALL
Java_com_pitchframe_efootball_nativebridge_NativeEngine_nativeCreate(
    JNIEnv* env, jobject /*thiz*/, jobject assetManager) {
    AAssetManager* mgr = AAssetManager_fromJava(env, assetManager);
    auto* engine = new VulkanEngine(mgr);
    return reinterpret_cast<jlong>(engine);
}

JNIEXPORT void JNICALL
Java_com_pitchframe_efootball_nativebridge_NativeEngine_nativeDestroy(
    JNIEnv* /*env*/, jobject /*thiz*/, jlong handle) {
    auto* engine = reinterpret_cast<VulkanEngine*>(handle);
    delete engine;
}

JNIEXPORT jboolean JNICALL
Java_com_pitchframe_efootball_nativebridge_NativeEngine_nativeSetOutputSurface(
    JNIEnv* env, jobject /*thiz*/, jlong handle, jobject surface, jint width, jint height) {
    auto* engine = reinterpret_cast<VulkanEngine*>(handle);
    if (!engine) return JNI_FALSE;
    ANativeWindow* win = surface ? ANativeWindow_fromSurface(env, surface) : nullptr;
    bool ok = engine->setOutputWindow(win, width, height);
    if (win) ANativeWindow_release(win);
    return ok ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_pitchframe_efootball_nativebridge_NativeEngine_nativeSubmitHardwareBuffer(
    JNIEnv* env, jobject /*thiz*/, jlong handle, jobject hardwareBuffer, jlong timestampNs) {
    auto* engine = reinterpret_cast<VulkanEngine*>(handle);
    if (!engine || !hardwareBuffer) return JNI_FALSE;
    AHardwareBuffer* ahb = AHardwareBuffer_fromHardwareBuffer(env, hardwareBuffer);
    if (!ahb) return JNI_FALSE;
    return engine->submitHardwareBuffer(ahb, static_cast<int64_t>(timestampNs)) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_pitchframe_efootball_nativebridge_NativeEngine_nativeSetHudRects(
    JNIEnv* env, jobject /*thiz*/, jlong handle, jfloatArray flatRects, jint count) {
    auto* engine = reinterpret_cast<VulkanEngine*>(handle);
    if (!engine || !flatRects) return;
    jfloat* elems = env->GetFloatArrayElements(flatRects, nullptr);
    if (elems) {
        engine->setHudRects(elems, count);
        env->ReleaseFloatArrayElements(flatRects, elems, JNI_ABORT);
    }
}

JNIEXPORT jboolean JNICALL
Java_com_pitchframe_efootball_nativebridge_NativeEngine_nativeRenderFrame(
    JNIEnv* /*env*/, jobject /*thiz*/, jlong handle, jfloat alpha, jint mode) {
    auto* engine = reinterpret_cast<VulkanEngine*>(handle);
    if (!engine) return JNI_FALSE;
    return engine->renderFrame(alpha, mode) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_pitchframe_efootball_nativebridge_NativeEngine_nativeClearFrames(
    JNIEnv* /*env*/, jobject /*thiz*/, jlong handle) {
    auto* engine = reinterpret_cast<VulkanEngine*>(handle);
    if (engine) engine->clearFrames();
}

JNIEXPORT jfloat JNICALL
Java_com_pitchframe_efootball_nativebridge_NativeEngine_nativeGetLastMotionMagnitude(
    JNIEnv* /*env*/, jobject /*thiz*/, jlong handle) {
    auto* engine = reinterpret_cast<VulkanEngine*>(handle);
    if (!engine) return 0.0f;
    return engine->getLastMotionMagnitude();
}

} // extern "C"
