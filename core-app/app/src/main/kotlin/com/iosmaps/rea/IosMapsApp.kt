package com.iosmaps.rea

import com.iosmaps.core.BuildConfig

import android.app.Application
import android.content.Context
import io.opentelemetry.android.agent.OpenTelemetryRumInitializer
import io.opentelemetry.api.common.AttributeKey.stringKey
import org.acra.config.httpSender
import org.acra.data.StringFormat
import org.acra.ktx.initAcra
import org.acra.sender.HttpSender

/**
 * IosMapsApp — only job: start ACRA (open-source crash reporter, ch.acra 5.14.2) as a second crash log next to
 * CrashTrace (user 2026-12-01: "use a second log crash thing built by people"). On an uncaught exception ACRA
 * collects the stack trace, logcat tail and device/app state as JSON and POSTs it to the box collector
 * (<box>/imelog/iosmaps-crash); unsent reports are retried on the next launch.
 * Setup per acra.ch/docs/Setup + Senders (attachBaseContext + initAcra { httpSender { } }).
 */
class IosMapsApp : Application() {
    override fun attachBaseContext(base: Context) {
        super.attachBaseContext(base)
        if (BuildConfig.BOX_BASE.isNotEmpty()) initAcra {
            reportFormat = StringFormat.JSON
            httpSender {
                uri = BuildConfig.BOX_BASE + "/imelog/iosmaps-crash"
                httpMethod = HttpSender.Method.POST
            }
        }
    }

    /** OpenTelemetry Android agent (official, v1.9.0): slow/frozen frames, ANR, crash, startup, lifecycle + DiagLog lines.
     *  Disk-buffered OTLP export to the box collector <box>/otlp: logs -> Loki
     *  {service_name="iosmaps-rea"}, traces -> /var/lib/docker/volumes/obs-stack_otel-queue/_data/traces.jsonl. */
    override fun onCreate() {
        super.onCreate()
        // Owner 2026-12-18 "doesn't slow down": the OpenTelemetry agent (frame/ANR/lifecycle instrumentation) is not
        // started in iOS Maps Core; Core has its own uploaded log. ACRA above stays (only works on a crash).
        if (false) DiagLog.rum = runCatching {
            OpenTelemetryRumInitializer.initialize(this) {
                httpExport { baseUrl = BuildConfig.BOX_BASE + "/otlp" }
                disableMetrics()
                resource { put(stringKey("service.name"), "iosmaps-rea"); put(stringKey("app.build"), BuildConfig.VERSION_NAME) }
            }
        }.onFailure { android.util.Log.e("IosMapsApp", "OTel init failed", it) }.getOrNull()
        // Once per app open, own thread: box-updatable Flyover format rules (see FlyoverRules). Never blocks startup.
        com.iosmaps.rea.flyover.FlyoverRules.refreshOnce(filesDir) { android.util.Log.i("FlyoverRules", it) }   // status also rides on every "manifest ok" tile-log line
    }
}
