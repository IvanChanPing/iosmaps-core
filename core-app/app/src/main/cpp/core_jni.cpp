// core_jni.cpp — JNI entry points of NativeCore.kt (iOS Maps Core). Thin: converts arguments and calls core.hpp.
#include "core.hpp"
#include "apple_directions.hpp"
#include "nav_session.hpp"
#include "nav_camera.hpp"
#include "flyover.hpp"
#include "mesh.hpp"
#include "diag.hpp"
#include "text_engine.hpp"
#include <android/asset_manager_jni.h>
#include <android/bitmap.h>
#include <android/native_window_jni.h>
#include <jni.h>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace {
std::string text(JNIEnv* env, jstring s) {
    if (!s) return {};
    const char* chars = env->GetStringUTFChars(s, nullptr);
    std::string out = chars ? chars : "";
    if (chars) env->ReleaseStringUTFChars(s, chars);
    return out;
}
jobject assetsRef = nullptr;   // keeps the Java AssetManager alive for AAssetManager use (process lifetime)
}  // namespace

extern "C" std::size_t ui_policy(std::uint32_t kind, const double* input, std::size_t length, double* output, std::size_t capacity);

// SmallIssues.kt -> Rust value policies. Copies counted numeric data only; never holds JNI references.
// Contract: current policies return at most four doubles; verification: Rust FFI capacity tests and JNI signature review.
extern "C" JNIEXPORT jdoubleArray JNICALL Java_com_iosmaps_core_NativeCore_uiPolicy(JNIEnv* env, jobject, jint kind, jdoubleArray values) {
    if (!values) return env->NewDoubleArray(0);
    std::vector<double> input(static_cast<std::size_t>(env->GetArrayLength(values)));
    if (!input.empty()) env->GetDoubleArrayRegion(values, 0, static_cast<jsize>(input.size()), input.data());
    if (env->ExceptionCheck()) return nullptr;
    double output[4]{};
    const auto count = ui_policy(static_cast<std::uint32_t>(kind), input.data(), input.size(), output, 4);
    if (count > 4) {
        env->ThrowNew(env->FindClass("java/lang/IllegalStateException"), "Rust UI policy result exceeds ABI capacity");
        return nullptr;
    }
    auto result = env->NewDoubleArray(static_cast<jsize>(count));
    if (result && count) env->SetDoubleArrayRegion(result, 0, static_cast<jsize>(count), output);
    return result;
}

extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_start(JNIEnv* env, jobject, jobject assets, jstring device,
                                                                          jstring diagUrl, jstring buildId, jstring tileCacheDir) {
    if (!assetsRef) assetsRef = env->NewGlobalRef(assets);
    // Purpose: retain platform text Class/AssetManager once, without an Activity or UI-thread shaping.
    // Invocation: start; workers perform every later platform call. Verification: Actions JNI startup/text counts.
    iosmaps::core::start(AAssetManager_fromJava(env, assetsRef), text(env, device), text(env, diagUrl), text(env, buildId),
                         text(env, tileCacheDir),[env]{iosmaps::core::initTextBridge(env,assetsRef);});
}

// Offline Maps (OfflineMaps.kt) -> navcam/src/offline.rs. Text travels as UTF-8 bytes; all of these read or write files: never on the UI thread.
extern "C" {
struct OfflineBytes { std::uint8_t* data; std::size_t size; };
void offline_free(OfflineBytes b);
OfflineBytes offline_request(double south, double west, double north, double east, const char* language, std::size_t size, const std::uint32_t* layers, std::size_t count);
OfflineBytes offline_plan(const std::uint8_t* answer, std::size_t size);
bool offline_adopt(const std::uint8_t* piece, std::size_t size);
bool offline_area_save(std::uint64_t number, const std::uint8_t* text, std::size_t size);
OfflineBytes offline_areas();
bool offline_area_remove(std::uint64_t number);
OfflineBytes offline_search(const std::uint8_t* words, std::size_t size, bool typing, double lat, double lon, std::size_t most);
OfflineBytes offline_place(std::uint64_t id);
}
namespace {
std::vector<std::uint8_t> bytesOf(JNIEnv* env, jbyteArray a) {
    std::vector<std::uint8_t> out(a ? static_cast<std::size_t>(env->GetArrayLength(a)) : 0);
    if (!out.empty()) env->GetByteArrayRegion(a, 0, static_cast<jsize>(out.size()), reinterpret_cast<jbyte*>(out.data()));
    return out;
}
jbyteArray take(JNIEnv* env, OfflineBytes b) {   // null = nothing
    if (!b.data) return nullptr;
    jbyteArray out = env->NewByteArray(static_cast<jsize>(b.size));
    if (out) env->SetByteArrayRegion(out, 0, static_cast<jsize>(b.size), reinterpret_cast<const jbyte*>(b.data));
    offline_free(b);
    return out;
}
}  // namespace
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_offlineFolder(JNIEnv* env, jobject, jstring dir) { iosmaps::core::setOfflineDir(text(env, dir)); }
extern "C" JNIEXPORT jbyteArray JNICALL Java_com_iosmaps_core_NativeCore_offlineRequest(JNIEnv* env, jobject, jdouble south, jdouble west, jdouble north, jdouble east) {
    const std::uint32_t layers[] = {9, 3};   // map tiles, search (offline.rs TILES, SEARCH)
    return take(env, offline_request(south, west, north, east, "en", 2, layers, 2));
}
extern "C" JNIEXPORT jbyteArray JNICALL Java_com_iosmaps_core_NativeCore_offlinePlan(JNIEnv* env, jobject, jbyteArray answer) {
    const auto b = bytesOf(env, answer);
    return take(env, offline_plan(b.data(), b.size()));
}
extern "C" JNIEXPORT jboolean JNICALL Java_com_iosmaps_core_NativeCore_offlineAdopt(JNIEnv* env, jobject, jbyteArray piece) {
    const auto b = bytesOf(env, piece);
    return offline_adopt(b.data(), b.size()) ? JNI_TRUE : JNI_FALSE;
}
extern "C" JNIEXPORT jboolean JNICALL Java_com_iosmaps_core_NativeCore_offlineAreaSave(JNIEnv* env, jobject, jlong number, jbyteArray area) {
    const auto b = bytesOf(env, area);
    return offline_area_save(static_cast<std::uint64_t>(number), b.data(), b.size()) ? JNI_TRUE : JNI_FALSE;
}
extern "C" JNIEXPORT jbyteArray JNICALL Java_com_iosmaps_core_NativeCore_offlineSearch(JNIEnv* env, jobject, jbyteArray words, jboolean typing, jdouble lat, jdouble lon, jint most) {
    const auto b = bytesOf(env, words);
    return take(env, offline_search(b.data(), b.size(), typing == JNI_TRUE, lat, lon, static_cast<std::size_t>(most > 0 ? most : 0)));
}
extern "C" JNIEXPORT jbyteArray JNICALL Java_com_iosmaps_core_NativeCore_offlinePlace(JNIEnv* env, jobject, jlong id) { return take(env, offline_place(static_cast<std::uint64_t>(id))); }
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_offlineFirst(JNIEnv*, jobject, jboolean on) { iosmaps::core::setOfflineFirst(on == JNI_TRUE); }
extern "C" JNIEXPORT jbyteArray JNICALL Java_com_iosmaps_core_NativeCore_offlineAreas(JNIEnv* env, jobject) { return take(env, offline_areas()); }
extern "C" JNIEXPORT jboolean JNICALL Java_com_iosmaps_core_NativeCore_offlineAreaRemove(JNIEnv*, jobject, jlong number) {
    return offline_area_remove(static_cast<std::uint64_t>(number)) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_surface(JNIEnv* env, jobject, jobject surface, jint width, jint height) {
    ANativeWindow* window = ANativeWindow_fromSurface(env, surface);
    if (window) iosmaps::core::surface(window, width, height);
}

extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_surfaceGone(JNIEnv*, jobject) { iosmaps::core::surfaceGone(); }

// Purpose: Callback2 scalar ticket bridge. Invocation: UI request then background wait; no JNI objects retained.
// Contract: retirement releases waits; Verification: Actions immediate toggle/recreation pixel gate.
extern "C" JNIEXPORT jlong JNICALL Java_com_iosmaps_core_NativeCore_requestSurfaceRedraw(JNIEnv*, jobject) {
    return static_cast<jlong>(iosmaps::core::requestSurfaceRedraw());
}
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_awaitSurfaceRedraw(JNIEnv*, jobject, jlong ticket) {
    iosmaps::core::awaitSurfaceRedraw(static_cast<std::uint64_t>(ticket));
}

extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_networkChanged(JNIEnv*, jobject) {
    iosmaps::core::networkChanged();
}

// Purpose: Android onTrimMemory level -> core (memory list item 2). Contract: records the level only; render thread frees.
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_trimMemory(JNIEnv*, jobject, jint level) {
    iosmaps::core::trimMemory(level);
}

extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_mapUpdate(JNIEnv* env, jobject, jlong street, jlong satellite,
                                                                                    jstring sheet, jboolean flyoverChanged) {
    const char* s = env->GetStringUTFChars(sheet, nullptr);
    if (!s) return;
    const std::string name(s);
    env->ReleaseStringUTFChars(sheet, s);
    iosmaps::core::mapUpdate(static_cast<std::uint64_t>(street), static_cast<std::uint64_t>(satellite), name, flyoverChanged == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_setResumed(JNIEnv*, jobject, jboolean resumed) {
    iosmaps::core::setResumed(resumed == JNI_TRUE);
}

// Purpose: pass the UI-owned preference without raster, cache or network work on this caller.
// Invocation: NativeCore.setMarkingsVisible. Contract: boolean only; Verification: Actions switch UI and native log.
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_setBuildings3d(JNIEnv*, jobject, jboolean on) {
    iosmaps::core::setBuildings3d(on == JNI_TRUE);
}
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_setNavLook(JNIEnv*, jobject, jboolean on) {
    iosmaps::core::setNavLook(on == JNI_TRUE);
}
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_setNavColours(JNIEnv*, jobject, jboolean on) {
    iosmaps::core::setNavColours(on == JNI_TRUE);
}
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_setPlaceIcons(JNIEnv*, jobject, jboolean on) {
    iosmaps::core::setPlaceIcons(on == JNI_TRUE);
}
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_setIndoor(JNIEnv*, jobject, jboolean on) {
    iosmaps::core::setIndoor(on == JNI_TRUE);
}
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_setHiking(JNIEnv*, jobject, jboolean on, jboolean feet) {
    iosmaps::core::setHiking(on == JNI_TRUE, feet == JNI_TRUE);
}
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_setHikingPlace(JNIEnv*, jobject, jdouble lat, jdouble lon) {
    iosmaps::core::setHikingPlace(lat, lon);
}
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_setFloor(JNIEnv*, jobject, jlong place, jint ordinal) {
    iosmaps::core::setFloor(static_cast<std::uint64_t>(place), ordinal);
}
// indoorFloors(): UTF-8 text (core.hpp), or null = no floor button.
extern "C" JNIEXPORT jbyteArray JNICALL Java_com_iosmaps_core_NativeCore_indoorFloors(JNIEnv* env, jobject) {
    const std::string s = iosmaps::core::indoorFloors();
    if (s.empty()) return nullptr;
    jbyteArray out = env->NewByteArray(static_cast<jsize>(s.size()));
    if (out) env->SetByteArrayRegion(out, 0, static_cast<jsize>(s.size()), reinterpret_cast<const jbyte*>(s.data()));
    return out;
}
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_setExactGlobe(JNIEnv*, jobject, jboolean on) {
    iosmaps::core::setExactGlobe(on == JNI_TRUE);
}
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_setBuildingLines(JNIEnv*, jobject, jboolean on) {
    iosmaps::core::setBuildingLines(on == JNI_TRUE);
}
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_setPinnedPlace(JNIEnv* env, jobject, jlong id, jstring name, jdouble lat, jdouble lon) {
    iosmaps::core::setPinnedPlace(std::uint64_t(id), text(env, name), lat, lon);
}
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_setMarkingsVisible(JNIEnv*, jobject, jboolean visible) {
    iosmaps::core::setMarkingsVisible(visible == JNI_TRUE);
}
// Same short UI boundary as the markings option; camera owns synchronization and pointer re-anchoring.
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_setOblique(JNIEnv*, jobject, jboolean enabled) {
    iosmaps::core::setOblique(enabled == JNI_TRUE);
}
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_userLocation(JNIEnv*, jobject, jdouble lat, jdouble lon, jfloat accuracyM) {
    iosmaps::core::setUserLocation(lat, lon, accuracyM);
}
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_userHeading(JNIEnv*, jobject, jfloat degrees, jfloat accuracyDeg) {
    iosmaps::core::setUserHeading(degrees, accuracyDeg);
}
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_setGlass(JNIEnv* env, jobject, jfloatArray pieces, jfloat saturation) {
    std::vector<float> p(std::size_t(env->GetArrayLength(pieces)));
    env->GetFloatArrayRegion(pieces, 0, jsize(p.size()), p.data());
    iosmaps::core::setGlass(p.data(), p.size() / 6, saturation);
}
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_hideUser(JNIEnv*, jobject) { iosmaps::core::hideUser(); }
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_userLocationLost(JNIEnv*, jobject) { iosmaps::core::userLocationLost(); }
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_setTransit(JNIEnv*, jobject, jboolean on) {
    iosmaps::core::setTransit(on == JNI_TRUE);
}
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_setMaxPictures(JNIEnv*, jobject, jint perSecond) {
    iosmaps::core::setMaxPictures(perSecond);
}
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_setTraffic(JNIEnv*, jobject, jboolean on) {
    iosmaps::core::setTraffic(on == JNI_TRUE);
}
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_setSatellite(JNIEnv*, jobject, jboolean enabled) {
    iosmaps::core::setSatellite(enabled == JNI_TRUE);
}

// Flyover loader (FlyoverLoader.kt, background threads). flyoverAwaitPlan(lastId) -> {planId, packed keys...}.
extern "C" JNIEXPORT jlongArray JNICALL Java_com_iosmaps_core_NativeCore_flyoverAwaitPlan(JNIEnv* env, jobject, jlong lastId) {
    const auto plan = iosmaps::core::flyoverAwaitPlan(static_cast<std::int64_t>(lastId));
    jlongArray out = env->NewLongArray(static_cast<jsize>(plan.size()));
    if (out) env->SetLongArrayRegion(out, 0, static_cast<jsize>(plan.size()), reinterpret_cast<const jlong*>(plan.data()));
    return out;
}
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_flyoverEmpty(JNIEnv*, jobject, jint z, jint x, jint y) {
    iosmaps::core::flyoverEmpty(z, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
}
// flyoverTile: one decoded AppleFlyoverSource.Tile. Per part i: verts[i] (count[i] * 5 floats), atlas wh[2i] x wh[2i+1] as
// either rgba[i] (direct RGBA8) or y[i] + uv[i] (direct planes, colour[6i..6i+5]). Returns 1 queued, 0 full, -1 not wanted,
// -2 malformed input (logged).
extern "C" JNIEXPORT jint JNICALL Java_com_iosmaps_core_NativeCore_flyoverTile(JNIEnv* env, jobject, jint z, jint x, jint y, jdouble lat,
        jdouble lon, jdouble ground, jobjectArray verts, jintArray counts, jobjectArray rgba, jobjectArray yPlanes, jobjectArray uvPlanes,
        jintArray wh, jfloatArray colour, jbyteArray splats, jint splatVerts, jfloatArray groups) {
    auto tile = std::make_shared<iosmaps::core::flyover::Tile>();
    tile->key = {z, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y)};
    tile->lat = lat; tile->lon = lon; tile->ground = ground;
    const auto bad = [&](const char* why) {
        iosmaps::core::diag::log("ERROR flyover tile %d/%d/%d rejected: %s", z, x, y, why);
        return static_cast<jint>(-2);
    };
    const jsize n = env->GetArrayLength(counts);
    if (env->GetArrayLength(verts) != n || env->GetArrayLength(rgba) != n || env->GetArrayLength(yPlanes) != n ||
        env->GetArrayLength(uvPlanes) != n || env->GetArrayLength(wh) != 2 * n || env->GetArrayLength(colour) != 6 * n) return bad("array sizes");
    std::vector<jint> cnt(static_cast<std::size_t>(n)), dims(static_cast<std::size_t>(2 * n));
    std::vector<jfloat> col(static_cast<std::size_t>(6 * n));
    if (n) { env->GetIntArrayRegion(counts, 0, n, cnt.data()); env->GetIntArrayRegion(wh, 0, 2 * n, dims.data()); env->GetFloatArrayRegion(colour, 0, 6 * n, col.data()); }
    for (jsize i = 0; i < n; ++i) {
        iosmaps::core::flyover::Part p;
        auto va = static_cast<jfloatArray>(env->GetObjectArrayElement(verts, i));
        const jsize vn = va ? env->GetArrayLength(va) : 0;
        if (cnt[i] <= 0 || static_cast<long long>(cnt[i]) * 5 > vn || dims[2 * i] <= 0 || dims[2 * i + 1] <= 0) { if (va) env->DeleteLocalRef(va); return bad("part size"); }
        p.count = static_cast<std::uint32_t>(cnt[i]);
        p.verts.resize(static_cast<std::size_t>(cnt[i]) * 5);
        env->GetFloatArrayRegion(va, 0, cnt[i] * 5, p.verts.data());
        env->DeleteLocalRef(va);
        p.width = dims[2 * i]; p.height = dims[2 * i + 1];
        const std::size_t w = static_cast<std::size_t>(p.width), h = static_cast<std::size_t>(p.height);
        jobject yb = env->GetObjectArrayElement(yPlanes, i), uvb = env->GetObjectArrayElement(uvPlanes, i), rb = env->GetObjectArrayElement(rgba, i);
        const auto direct = [&](jobject b, std::size_t need, std::vector<std::uint8_t>& to) {
            if (!b) return false;
            auto* src = static_cast<const std::uint8_t*>(env->GetDirectBufferAddress(b));
            if (!src || env->GetDirectBufferCapacity(b) < static_cast<jlong>(need)) return false;
            to.assign(src, src + need);
            return true;
        };
        bool ok;
        if (yb) {
            p.yuv = true;
            ok = direct(yb, w * h, p.y) && direct(uvb, ((w + 1) / 2) * ((h + 1) / 2) * 2, p.uv);
            for (int c = 0; c < 6; ++c) p.colour[c] = col[6 * i + c];
        } else ok = direct(rb, w * h * 4, p.rgba);
        if (yb) env->DeleteLocalRef(yb);
        if (uvb) env->DeleteLocalRef(uvb);
        if (rb) env->DeleteLocalRef(rb);
        if (!ok) return bad("atlas buffer");
        tile->parts.push_back(std::move(p));
    }
    const jsize sb = splats ? env->GetArrayLength(splats) : 0;
    if (splatVerts < 0 || static_cast<long long>(splatVerts) * iosmaps::core::flyover::kSplatStride != sb) return bad("splat size");
    tile->splatVerts = static_cast<std::uint32_t>(splatVerts);
    tile->splats.resize(static_cast<std::size_t>(sb));
    if (sb) env->GetByteArrayRegion(splats, 0, sb, reinterpret_cast<jbyte*>(tile->splats.data()));
    const jsize gn = groups ? env->GetArrayLength(groups) : 0;
    tile->groups.resize(static_cast<std::size_t>(gn));
    if (gn) env->GetFloatArrayRegion(groups, 0, gn, tile->groups.data());
    return iosmaps::core::flyoverOffer(std::move(tile));
}

// touch(action, ids, xs, ys): equal-length arrays (checked; at most 10 pointers used).
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_touch(JNIEnv* env, jobject, jint action, jintArray ids,
                                                                          jfloatArray xs, jfloatArray ys, jlong atNs) {
    const jsize n = env->GetArrayLength(ids);
    if (n != env->GetArrayLength(xs) || n != env->GetArrayLength(ys)) return;
    jint id[10]; jfloat x[10], y[10];
    const jsize count = n < 10 ? n : 10;
    env->GetIntArrayRegion(ids, 0, count, id);
    env->GetFloatArrayRegion(xs, 0, count, x);
    env->GetFloatArrayRegion(ys, 0, count, y);
    iosmaps::core::touch(action, count, id, x, y, atNs);
}

// fling(vx, vy): release speed in px/s of a one-finger pan (MainActivity VelocityTracker).
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_fling(JNIEnv*, jobject, jfloat vx, jfloat vy) {
    iosmaps::core::fling(vx, vy);
}

// ---- Map API (core.hpp) for the app UI: fly to a place, project pins/route points, unproject a tap, read the camera ----
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_flyTo(JNIEnv*, jobject, jdouble lat, jdouble lon, jdouble zoom,
                                                                          jdouble bearing, jdouble pitch, jdouble seconds) {
    iosmaps::core::flyTo(lat, lon, zoom, bearing, pitch, seconds);
}
// project(latLon pairs, out xy pairs): returns the presented frame id the points were projected with (0 = none yet).
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_followTo(JNIEnv*, jobject, jdouble lat, jdouble lon, jdouble zoom,
        jdouble bearing, jdouble tilt, jdouble row, jdouble seconds, jint glide) { iosmaps::core::followTo(lat, lon, zoom, bearing, tilt, row, seconds, glide); }
// Nav follow camera (nav_camera.hpp): route once, then one update per position. Main thread.
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_routeTiles(JNIEnv* env, jobject, jdoubleArray line) {
    std::vector<double> v(static_cast<std::size_t>(env->GetArrayLength(line)));
    env->GetDoubleArrayRegion(line, 0, static_cast<jsize>(v.size()), v.data());
    iosmaps::core::setRouteTiles(std::move(v));
}
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_navCameraRoute(JNIEnv* env, jobject, jdoubleArray line, jdoubleArray steps, jdoubleArray marks) {
    const auto read = [env](jdoubleArray a) {
        std::vector<jdouble> v(static_cast<std::size_t>(env->GetArrayLength(a)));
        env->GetDoubleArrayRegion(a, 0, static_cast<jsize>(v.size()), v.data());
        return v;
    };
    const auto l = read(line), s = read(steps), m = read(marks);
    iosmaps::core::nav::cameraRoute(l.data(), l.size() / 2, s.data(), s.size() / 5, m.data(), m.size() / 4);
}
extern "C" JNIEXPORT jdoubleArray JNICALL Java_com_iosmaps_core_NativeCore_navCameraUpdate(JNIEnv* env, jobject, jdoubleArray in) {
    std::vector<jdouble> v(static_cast<std::size_t>(env->GetArrayLength(in)));
    env->GetDoubleArrayRegion(in, 0, static_cast<jsize>(v.size()), v.data());
    const auto o = iosmaps::core::nav::cameraUpdate(v.data(), v.size());
    jdoubleArray out = env->NewDoubleArray(static_cast<jsize>(o.size()));
    if (out) env->SetDoubleArrayRegion(out, 0, static_cast<jsize>(o.size()), o.data());
    return out;
}
extern "C" JNIEXPORT jlong JNICALL Java_com_iosmaps_core_NativeCore_project(JNIEnv* env, jobject, jdoubleArray latLon, jfloatArray xy) {
    const jsize n = env->GetArrayLength(latLon) / 2;
    if (env->GetArrayLength(xy) < 2 * n) return 0;
    std::vector<jdouble> in(static_cast<std::size_t>(2 * n));
    std::vector<jfloat> out(static_cast<std::size_t>(2 * n));
    if (n) env->GetDoubleArrayRegion(latLon, 0, 2 * n, in.data());
    const auto id = iosmaps::core::project(in.data(), static_cast<std::size_t>(n), out.data());
    if (n) env->SetFloatArrayRegion(xy, 0, 2 * n, out.data());
    return static_cast<jlong>(id);
}
// NativeCore.projectLine returns a variable number of pixel pairs. Offscreen turns add separators (globe_check).
extern "C" JNIEXPORT jfloatArray JNICALL Java_com_iosmaps_core_NativeCore_projectLine(JNIEnv* env, jobject, jdoubleArray latLon, jfloat margin) {
    const jsize n = env->GetArrayLength(latLon);
    std::vector<jdouble> in(static_cast<std::size_t>(n));
    if (n) env->GetDoubleArrayRegion(latLon, 0, n, in.data());
    const auto xy = iosmaps::core::projectLine(in.data(), in.size() / 2, margin);
    const jsize size = static_cast<jsize>(xy.size());
    jfloatArray out = env->NewFloatArray(size);
    if (out && size) env->SetFloatArrayRegion(out, 0, size, xy.data());
    return out;
}
// placeAt(x, y): "id\nlat\nlon\nname" in UTF-8 for the place icon, station dot or name under a tap, or null.
extern "C" JNIEXPORT jbyteArray JNICALL Java_com_iosmaps_core_NativeCore_placeAt(JNIEnv* env, jobject, jfloat x, jfloat y) {
    iosmaps::core::TappedPlace p;
    if (!iosmaps::core::placeAt(x, y, p)) return nullptr;
    char head[96];
    std::snprintf(head, sizeof head, "%llu\n%.7f\n%.7f\n", static_cast<unsigned long long>(p.id), p.lat, p.lon);
    const std::string s = head + p.name;
    jbyteArray out = env->NewByteArray(static_cast<jsize>(s.size()));
    if (out) env->SetByteArrayRegion(out, 0, static_cast<jsize>(s.size()), reinterpret_cast<const jbyte*>(s.data()));
    return out;
}
// transitLinesAt(x, y): one line of text per train or bus line, "id\tcolour\tbadge\tname\tsystem" in UTF-8, or null.
static jbyteArray lineRows(JNIEnv* env, const std::vector<iosmaps::core::TransitLineInfo>& lines) {
    std::string s;
    for (const auto& l : lines) {
        s += std::to_string(l.muid) + '\t' + std::to_string(l.argb);
        for (const auto* t : {&l.badge, &l.name, &l.system}) { s += '\t'; for (const char c : *t) s += c == '\t' || c == '\n' ? ' ' : c; }
        s += '\n';
    }
    if (s.empty()) return nullptr;
    jbyteArray out = env->NewByteArray(static_cast<jsize>(s.size()));
    if (out) env->SetByteArrayRegion(out, 0, static_cast<jsize>(s.size()), reinterpret_cast<const jbyte*>(s.data()));
    return out;
}
extern "C" JNIEXPORT jbyteArray JNICALL Java_com_iosmaps_core_NativeCore_transitLinesAt(JNIEnv* env, jobject, jfloat x, jfloat y) { return lineRows(env, iosmaps::core::transitLinesAt(x, y)); }
extern "C" JNIEXPORT jbyteArray JNICALL Java_com_iosmaps_core_NativeCore_transitBadgeAt(JNIEnv* env, jobject, jfloat x, jfloat y) { return lineRows(env, iosmaps::core::transitBadgeAt(x, y)); }
extern "C" JNIEXPORT jboolean JNICALL Java_com_iosmaps_core_NativeCore_selectTransitLine(JNIEnv*, jobject, jlong muid) {
    return iosmaps::core::selectTransitLine(static_cast<std::uint64_t>(muid)) ? JNI_TRUE : JNI_FALSE;
}
// incidentAt(x, y): "kind\tlast change, ms\tstreet\tdetails" in UTF-8 for the traffic icon under a tap, or null.
extern "C" JNIEXPORT jbyteArray JNICALL Java_com_iosmaps_core_NativeCore_incidentAt(JNIEnv* env, jobject, jfloat x, jfloat y) {
    iosmaps::core::TrafficIncident i;
    if (!iosmaps::core::incidentAt(x, y, i)) return nullptr;
    std::string s = std::to_string(i.kind) + '\t' + std::to_string(i.changed);
    for (const auto* t : {&i.street, &i.info}) { s += '\t'; for (const char c : *t) s += c == '\t' ? ' ' : c; }
    jbyteArray out = env->NewByteArray(static_cast<jsize>(s.size()));
    if (out) env->SetByteArrayRegion(out, 0, static_cast<jsize>(s.size()), reinterpret_cast<const jbyte*>(s.data()));
    return out;
}
// unproject(x, y): {lat, lon}, or null when the point is not on the ground.
extern "C" JNIEXPORT jdoubleArray JNICALL Java_com_iosmaps_core_NativeCore_unproject(JNIEnv* env, jobject, jfloat x, jfloat y) {
    double ll[2];
    if (!iosmaps::core::unproject(x, y, ll[0], ll[1])) return nullptr;
    jdoubleArray out = env->NewDoubleArray(2);
    if (out) env->SetDoubleArrayRegion(out, 0, 2, ll);
    return out;
}
// App pins / route lines (core.hpp markImage/markPin/markLine/markRemove). markImage reads an ARGB_8888 (premultiplied) bitmap's
// pixels once; false = not RGBA_8888 or not readable (CoreMap copies other configs to ARGB_8888 first).
extern "C" JNIEXPORT jboolean JNICALL Java_com_iosmaps_core_NativeCore_markImage(JNIEnv* env, jobject, jint id, jobject bitmap) {
    AndroidBitmapInfo info{};
    if (!bitmap || AndroidBitmap_getInfo(env, bitmap, &info) != ANDROID_BITMAP_RESULT_SUCCESS || info.format != ANDROID_BITMAP_FORMAT_RGBA_8888 ||
        info.width == 0 || info.height == 0) return JNI_FALSE;
    void* pixels = nullptr;
    if (AndroidBitmap_lockPixels(env, bitmap, &pixels) != ANDROID_BITMAP_RESULT_SUCCESS || !pixels) return JNI_FALSE;
    const std::size_t row = std::size_t(info.width) * 4;
    std::vector<std::uint8_t> rgba(row * info.height);
    for (std::uint32_t y = 0; y < info.height; ++y)
        std::memcpy(rgba.data() + y * row, static_cast<const std::uint8_t*>(pixels) + std::size_t(y) * info.stride, row);
    AndroidBitmap_unlockPixels(env, bitmap);
    iosmaps::core::markImage(id, static_cast<int>(info.width), static_cast<int>(info.height), std::move(rgba));
    return JNI_TRUE;
}
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_markImageRelease(JNIEnv*, jobject, jint id) {
    iosmaps::core::markImageRelease(id);
}
// Pass the navigation style with each mark so browse pins never inherit its depth treatment.
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_markDepth(JNIEnv*, jobject, jfloat minZoom, jfloat liftPx) {
    iosmaps::core::markDepth(minZoom, liftPx);
}
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_nativeMarkPin(JNIEnv*, jobject, jlong id, jint image, jdouble lat, jdouble lon,
        jfloat u, jfloat v, jfloat alpha, jfloat rotation, jfloat z, jboolean ground, jint hiddenImage, jfloat hiddenAlpha,
        jfloat scale, jfloat shiftY) {
    iosmaps::core::markPin(id, image, lat, lon, u, v, alpha, rotation, z, ground, hiddenImage, hiddenAlpha, scale, shiftY);
}
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_nativeMarkLine(JNIEnv* env, jobject, jlong id, jdoubleArray latLon, jfloat width,
        jint argb, jfloat z, jint hidden, jintArray traffic, jdouble trafficStart) {
    const jsize n = latLon ? env->GetArrayLength(latLon) : 0;
    std::vector<double> points(static_cast<std::size_t>(n - n % 2));
    if (!points.empty()) env->GetDoubleArrayRegion(latLon, 0, static_cast<jsize>(points.size()), points.data());
    iosmaps::core::RouteTraffic slow; slow.startM = trafficStart;
    const jsize parts = traffic ? env->GetArrayLength(traffic) : 0;
    slow.parts.resize(static_cast<std::size_t>(parts - parts % 2));
    if (!slow.parts.empty()) env->GetIntArrayRegion(traffic, 0, static_cast<jsize>(slow.parts.size()), reinterpret_cast<jint*>(slow.parts.data()));
    iosmaps::core::markLine(id, std::move(points), width, static_cast<std::uint32_t>(argb), z, hidden, std::move(slow));
}
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_markArrows(JNIEnv* env, jobject, jlong line, jdoubleArray spans, jint current, jboolean all,
        jint picture, jfloat width, jfloat point, jintArray colours) {
    iosmaps::core::RouteArrows a;
    const jsize n = spans ? env->GetArrayLength(spans) : 0;
    a.spans.resize(static_cast<std::size_t>(n - n % 2));
    if (!a.spans.empty()) env->GetDoubleArrayRegion(spans, 0, static_cast<jsize>(a.spans.size()), a.spans.data());
    if (!colours || env->GetArrayLength(colours) != 4) return;
    env->GetIntArrayRegion(colours, 0, 4, reinterpret_cast<jint*>(a.colours));
    a.current = current; a.all = all; a.picture = picture; a.width = width; a.point = point;
    iosmaps::core::markArrows(line, std::move(a));
}
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_markRemove(JNIEnv*, jobject, jlong id) { iosmaps::core::markRemove(id); }
// directions(...): iOS Maps routes from Apple (apple_directions.hpp), blocking, worker thread only. Returns the compact route
// JSON, ASCII-escaped (NewStringUTF takes modified UTF-8 only), or {"error": "..."}.
extern "C" JNIEXPORT jstring JNICALL Java_com_iosmaps_core_NativeCore_directions(JNIEnv* env, jobject, jdouble fromLat, jdouble fromLng,
        jdouble toLat, jdouble toLng, jstring mode, jboolean avoidTolls, jboolean avoidHighways, jdouble course) {
    namespace dir = iosmaps::core::directions;
    dir::Request r;
    r.fromLat = fromLat; r.fromLng = fromLng; r.toLat = toLat; r.toLng = toLng; r.mode = text(env, mode);
    r.avoidTolls = avoidTolls; r.avoidHighways = avoidHighways; r.course = course;
    std::string out;
    try { out = dir::directions(r).dump(-1, ' ', true); }
    catch (const std::exception& e) {
        iosmaps::core::diag::log("directions failed mode=%s: %s", r.mode.c_str(), e.what());
        out = dir::Json{{"error", e.what()}}.dump(-1, ' ', true);
    }
    return env->NewStringUTF(out.c_str());
}
// routeDashes(points, on, off): the drawn pieces of a dashed line (navcam zilch.rs dashes); lat/lon pairs, NaN pairs between the pieces.
extern "C" std::size_t route_dashes(const double (*line)[2], std::size_t n, double on, double off, double (*out)[2], std::size_t room);
extern "C" JNIEXPORT jdoubleArray JNICALL Java_com_iosmaps_core_NativeCore_routeDashes(JNIEnv* env, jobject, jdoubleArray points, jdouble on, jdouble off) {
    std::vector<double> p(static_cast<std::size_t>(points ? env->GetArrayLength(points) : 0));
    if (!p.empty()) env->GetDoubleArrayRegion(points, 0, static_cast<jsize>(p.size()), p.data());
    const auto line = reinterpret_cast<const double (*)[2]>(p.data());
    std::vector<double> out(2 * route_dashes(line, p.size() / 2, on, off, nullptr, 0));
    if (!out.empty()) route_dashes(line, p.size() / 2, on, off, reinterpret_cast<double (*)[2]>(out.data()), out.size() / 2);
    jdoubleArray result = env->NewDoubleArray(static_cast<jsize>(out.size()));
    if (result && !out.empty()) env->SetDoubleArrayRegion(result, 0, static_cast<jsize>(out.size()), out.data());
    return result;
}
// plannedRoutes(...): the rows of the route planner (apple_directions.hpp plannedFromResponse); like directions, one request.
extern "C" JNIEXPORT jstring JNICALL Java_com_iosmaps_core_NativeCore_plannedRoutes(JNIEnv* env, jobject, jdoubleArray points, jstring mode,
        jboolean avoidTolls, jboolean avoidHighways, jintArray avoidedTransit, jdouble departAt, jdouble now) {
    namespace dir = iosmaps::core::directions;
    dir::Request r;
    std::string out;
    try {
        std::vector<double> p(static_cast<std::size_t>(points ? env->GetArrayLength(points) : 0));
        if (p.size() < 4 || p.size() % 2) throw std::invalid_argument("a route needs two points");
        env->GetDoubleArrayRegion(points, 0, static_cast<jsize>(p.size()), p.data());
        r.fromLat = p[0]; r.fromLng = p[1]; r.toLat = p[p.size() - 2]; r.toLng = p[p.size() - 1]; r.mode = text(env, mode);
        for (std::size_t i = 2; i + 2 < p.size(); i += 2) r.stops.push_back({p[i], p[i + 1]});
        std::vector<jint> kinds(static_cast<std::size_t>(avoidedTransit ? env->GetArrayLength(avoidedTransit) : 0));
        if (!kinds.empty()) env->GetIntArrayRegion(avoidedTransit, 0, static_cast<jsize>(kinds.size()), kinds.data());
        r.avoidedTransit.assign(kinds.begin(), kinds.end());
        r.avoidTolls = avoidTolls; r.avoidHighways = avoidHighways; r.departAt = departAt; r.now = now;
        out = dir::plan(r).dump(-1, ' ', true);
    } catch (const std::exception& e) {
        iosmaps::core::diag::log("directions plan failed mode=%s: %s", r.mode.c_str(), e.what());
        out = dir::Json{{"error", e.what()}}.dump(-1, ' ', true);
    }
    return env->NewStringUTF(out.c_str());
}
extern "C" JNIEXPORT jdoubleArray JNICALL Java_com_iosmaps_core_NativeCore_mapCamera(JNIEnv* env, jobject) {
    const auto c = iosmaps::core::mapCamera();
    jdoubleArray out = env->NewDoubleArray(static_cast<jsize>(c.size()));
    if (out) env->SetDoubleArrayRegion(out, 0, static_cast<jsize>(c.size()), c.data());
    return out;
}

// log(line): one line into the uploaded log (crash reports read by MainActivity on the next launch).
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_log(JNIEnv* env, jobject, jstring line) {
    iosmaps::core::diag::log("%s", text(env, line).c_str());
}

extern "C" JNIEXPORT jstring JNICALL Java_com_iosmaps_core_NativeCore_status(JNIEnv* env, jobject) {
    return env->NewStringUTF(iosmaps::core::status().c_str());
}

// Purpose: bridge native status notifications to the process-owned Kotlin observer, never the main thread.
// Invocation: NativeCore.observeStatus. Contract: convert previous text before waiting; no retained JNI local references
// cross threads and no Activity is captured. Verification: Actions Kotlin/native linkage plus foreground/resume scenarios.
extern "C" JNIEXPORT jstring JNICALL Java_com_iosmaps_core_NativeCore_awaitStatus(JNIEnv* env, jobject, jstring previous) {
    const auto value = iosmaps::core::awaitStatus(text(env, previous));
    return env->NewStringUTF(value.c_str());
}

// ---- live trip (nav_session.hpp, owner 2026-12-19: nav logic in C++). NavTrip.kt is the only caller; every call only
// posts to the session thread except navAwaitState (blocks <= 1 s, called on NavTrip's own "nav-state" thread). ----
namespace nav = iosmaps::core::nav;
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_navStart(JNIEnv* env, jobject, jdouble lat, jdouble lng, jstring name,
        jboolean stepsOnly, jint transport) {
    nav::start(lat, lng, text(env, name), stepsOnly, transport == 1 ? nav::Transport::Walk : transport == 2 ? nav::Transport::Cycle : nav::Transport::Car);
}
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_navSettings(JNIEnv*, jobject, jboolean avoidTolls, jboolean avoidHighways,
        jboolean metric, jint voiceLevel, jboolean trafficAlerts) {
    nav::Settings s; s.avoidTolls = avoidTolls; s.avoidHighways = avoidHighways; s.metric = metric; s.voiceLevel = voiceLevel; s.trafficAlerts = trafficAlerts;
    nav::setSettings(s);
}
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_navFix(JNIEnv*, jobject, jdouble lat, jdouble lng, jdouble accuracy,
        jdouble course, jdouble courseAccuracy, jdouble speed, jlong timeMs) {
    nav::Fix f; f.lat = lat; f.lng = lng; f.accuracy = accuracy; f.course = course; f.courseAccuracy = courseAccuracy; f.speed = speed; f.timeMs = timeMs;
    nav::onFix(f);
}
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_navPrecise(JNIEnv*, jobject, jboolean precise) { nav::setPrecise(precise); }
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_navServiceFailed(JNIEnv* env, jobject, jstring reason) { nav::serviceFailed(text(env, reason)); }
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_navAnswerAlert(JNIEnv*, jobject, jboolean accept) { nav::answerAlert(accept); }
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_navCameraIncident(JNIEnv* env, jobject, jdoubleArray places) {
    std::vector<double> p(std::size_t(env->GetArrayLength(places)));
    env->GetDoubleArrayRegion(places, 0, jsize(p.size()), p.data());
    nav::cameraIncident(p.data(), p.size() / 2);
}
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_navRetry(JNIEnv*, jobject) { nav::retry(); }
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_navSelectAlternate(JNIEnv*, jobject, jint index) { nav::selectAlternate(index); }
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_navAddStop(JNIEnv* env, jobject, jdouble lat, jdouble lng, jstring name) { nav::addStop(lat, lng, text(env, name)); }
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_navRemoveStop(JNIEnv*, jobject, jint index) { nav::removeStop(index); }
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_navNextStop(JNIEnv*, jobject) { nav::nextStop(); }
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_navSpokenResult(JNIEnv*, jobject, jlong seq, jboolean ok) { nav::spokenResult(seq, ok); }
extern "C" JNIEXPORT void JNICALL Java_com_iosmaps_core_NativeCore_navEnd(JNIEnv* env, jobject, jstring why) { nav::end(text(env, why)); }
extern "C" JNIEXPORT jstring JNICALL Java_com_iosmaps_core_NativeCore_navAwaitState(JNIEnv* env, jobject, jlong lastVersion) {
    return env->NewStringUTF(nav::awaitState(lastVersion).c_str());   // ASCII-escaped JSON (NewStringUTF wants modified UTF-8)
}
extern "C" JNIEXPORT jstring JNICALL Java_com_iosmaps_core_NativeCore_navRoutes(JNIEnv* env, jobject) { return env->NewStringUTF(nav::routesJson().c_str()); }
