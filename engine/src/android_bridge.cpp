// Android JNI bridge exposing Rust's thps_pack_disc() to SetupActivity so users can pick their own
// .bin / .img / .iso / .cue disc image on Android and build a local .thpkg package directly on-device.
#if defined(__ANDROID__)
#include <jni.h>

#include <string>

#include "scene.h"
#include "thps_ffi.h"

extern "C" JNIEXPORT jstring JNICALL
Java_com_thpssandbox_SetupActivity_nativePackDisc(JNIEnv* env, jclass /*clazz*/, jstring j_disc, jstring j_out_dir) {
  if (!j_disc || !j_out_dir) return env->NewStringUTF("ERR:null path");
  const char* disc = env->GetStringUTFChars(j_disc, nullptr);
  const char* out_dir = env->GetStringUTFChars(j_out_dir, nullptr);
  char out_pkg[4096] = {};
  const int32_t rc = thps_pack_disc(disc, out_dir, out_pkg, sizeof out_pkg);
  env->ReleaseStringUTFChars(j_disc, disc);
  env->ReleaseStringUTFChars(j_out_dir, out_dir);
  if (rc == THPS_OK) {
    return env->NewStringUTF((std::string("OK:") + out_pkg).c_str());
  }
  return env->NewStringUTF((std::string("ERR:") + thps::last_ffi_error()).c_str());
}
#endif
