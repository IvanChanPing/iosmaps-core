import org.jetbrains.kotlin.gradle.dsl.JvmTarget
import org.jetbrains.kotlin.gradle.tasks.KotlinCompile

// iOS Maps Core (com.iosmaps.core): Compose shell + one native library (app/src/main/cpp, libiosmapscore.so) that does the
// networking, decoding and Vulkan drawing. Installs next to the old test app (different applicationId).
plugins {
    alias(libs.plugins.android.application)
    alias(libs.plugins.kotlin.compose)
}

// Log upload: the CI secret NATIVE_TEST_DIAGNOSTIC_URL is the old app's collector address (.../iosmaps-renderer-perf); this app
// posts to the same collector under its own path (.../iosmaps-core). Empty = logcat only.
// -PnoLogs = the public release (owner 2026-12-24 "The main should have no logs"): no collector address in the APK, all logging off.
val noLogs = providers.gradleProperty("noLogs").isPresent
val diagBase = if (noLogs) "" else providers.environmentVariable("NATIVE_TEST_DIAGNOSTIC_URL").orElse("").get()
require(diagBase.isEmpty() || diagBase.matches(Regex("https://[A-Za-z0-9._:/-]+")))
val diagUrl = if (diagBase.isEmpty()) "" else diagBase.substringBeforeLast('/') + "/iosmaps-core"
val buildId = providers.environmentVariable("GITHUB_SHA").orElse("local").get().take(12)
// Release build number (the N in the release tag build-N-sha), set only by build.yml; emulator and local builds stay 0.
val buildNumber = providers.environmentVariable("IOSMAPS_BUILD_NUMBER").orElse("0").get().toInt()
// REA screens port: the REA log/crash/trace uploads need the collector host; taken from the same CI secret, never written
// into this public repo (empty -> those uploads are off).
val boxBase = Regex("^https://[^/]+").find(diagBase)?.value ?: ""
// Nav voice relay token (CI secret NAV_TTS_TOKEN, nav/NavVoice.kt); empty = the phone's Google voice only. The Gemini key
// itself stays on the box relay.
val navTtsToken = providers.environmentVariable("NAV_TTS_TOKEN").orElse("").get()
require(navTtsToken.matches(Regex("[A-Za-z0-9._~+/=-]*")))
// -PnativeAbis=arm64-v8a,x86_64 limits the C++ build to the phone + the CI emulator (each ABI builds BoringSSL and curl).
val nativeAbis = providers.gradleProperty("nativeAbis").orElse("").get().split(',').map { it.trim() }.filter { it.isNotEmpty() }
require(nativeAbis.all { it in setOf("arm64-v8a", "armeabi-v7a", "x86", "x86_64") })

android {
    namespace = "com.iosmaps.core"
    compileSdk { version = release(37) { minorApiLevel = 2 } }
    ndkVersion = "28.2.13676358"

    defaultConfig {
        applicationId = "com.iosmaps.core"
        minSdk = 31          // Android 12: public per-glyph shaping/drawing; the native engine requires Vulkan 1.1.
        targetSdk = 36
        versionCode = 1
        versionName = "0.1"
        buildConfigField("String", "DIAG_URL", "\"$diagUrl\"")
        buildConfigField("String", "BUILD_ID", "\"$buildId\"")
        buildConfigField("int", "BUILD_NUMBER", "$buildNumber")   // release number for Updater.kt; 0 = never checks
        buildConfigField("String", "BOX_BASE", "\"$boxBase\"")
        buildConfigField("String", "NAV_TTS_TOKEN", "\"$navTtsToken\"")
        buildConfigField("boolean", "DIAG", if (noLogs) "false" else (project.findProperty("iosmapsDiag")?.toString() ?: "true"))   // REA DiagLog switch
        // CI scenario 3 drives real pan / pinch gestures through UiAutomator (adb input has no multi-touch).
        testInstrumentationRunner = "androidx.test.runner.AndroidJUnitRunner"
        externalNativeBuild { cmake { arguments += "-DANDROID_STL=c++_static" } }
        if (nativeAbis.isNotEmpty()) ndk { abiFilters += nativeAbis }
    }
    // Native code is always optimised (CMakeLists.txt sets -O2 for Debug too; the old app measured -O0 decode at 7x slower).
    // Phone build = release (owner 2026-12-18 "Yes to non debug"): not debuggable, so Java/Kotlin runs compiled instead of
    // interpreted with CheckJNI (lag run 50348875053). Signed with the same fixed key as debug so it installs over earlier builds.
    buildTypes { release { isMinifyEnabled = false; signingConfig = signingConfigs.getByName("debug") } }
    buildFeatures { compose = true; buildConfig = true }
    // Purpose: let Android map packaged font data once instead of inflating separate asset buffers.
    // Invocation: APK resource packaging; Font.Builder(AssetManager, path) opens these assets on startup.
    // Contract: retain original font bytes, storing only font extensions uncompressed; no extraction/cache copy.
    // Verification: TextContractTest opens the packaged SF asset FD before boot and checks shared font sources.
    androidResources { noCompress += listOf("ttf", "otf", "ttc") }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    tasks.withType<KotlinCompile>().configureEach { compilerOptions.jvmTarget.set(JvmTarget.JVM_17) }
    externalNativeBuild { cmake { path = file("src/main/cpp/CMakeLists.txt"); version = "3.22.1" } }
}

dependencies {
    implementation(libs.androidx.activity.compose)
    implementation(platform(libs.androidx.compose.bom))
    implementation(libs.androidx.ui)
    implementation(libs.androidx.foundation)
    implementation(libs.okhttp)   // Flyover tile downloads (AppleFlyoverSource)
    implementation(libs.xz)       // Flyover height index LZMA (R3dCodec.heightCells)
    // REA screens port (2026-12-18): the libraries the iOS Maps REA app's screens use, at the REA app's versions
    // (compose versions come from this app's BOM). Google Maps/Navigation SDKs are NOT added (CoreMap replaces them).
    implementation("androidx.compose.material3:material3")
    implementation("androidx.compose.material:material-icons-extended")
    implementation("androidx.compose.runtime:runtime-tracing")
    implementation("dev.chrisbanes.haze:haze:2.2.0")
    implementation("dev.chrisbanes.haze:haze-blur:2.2.0")
    implementation("io.github.suqi8.coui.kmp:coui-blur-android:2.1.0")
    implementation("io.github.ezoushen:blur-cmp:0.10.3")
    implementation("com.github.skydoves:cloudy:1.0.0-alpha01")
    implementation("io.github.kyant0:backdrop:2.0.2")
    implementation("io.github.mrsluffy:blur-compose:1.0.1")
    implementation("ch.acra:acra-http:5.14.2")
    implementation("androidx.core:core-ktx:1.18.0")
    implementation("com.google.android.gms:play-services-location:21.4.0")   // only the system window that turns the phone's location on (ReaActivity.askForLocation)
    constraints {
        implementation("androidx.fragment:fragment:1.9.2") { because("play-services-location brings 1.1.0, which breaks the answers of permission and system windows (androidx.activity asks for 1.3.0 or later)") }
    }
    implementation("androidx.metrics:metrics-performance:1.0.0")
    implementation("androidx.profileinstaller:profileinstaller:1.4.1")
    implementation("androidx.work:work-runtime-ktx:2.9.1")
    implementation(platform("io.opentelemetry.android:opentelemetry-android-bom:1.9.0-alpha"))
    implementation("io.opentelemetry.android:android-agent")
    implementation("com.google.protobuf:protobuf-javalite:3.22.3")   // Look Around coverage tiles (streetlevel/*.java)
    androidTestImplementation(libs.androidx.test.runner)
    androidTestImplementation(libs.androidx.test.ext.junit)
    androidTestImplementation(libs.androidx.test.uiautomator)
}
