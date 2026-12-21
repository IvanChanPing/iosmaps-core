package com.iosmaps.rea

import android.animation.Animator
import android.animation.AnimatorListenerAdapter
import android.animation.ValueAnimator
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Path
import android.graphics.PorterDuff
import android.graphics.PorterDuffColorFilter
import android.graphics.RectF
import android.graphics.Typeface
import android.view.animation.LinearInterpolator
import com.iosmaps.rea.coremap.CoreMap as GoogleMap
import com.iosmaps.rea.coremap.BitmapDescriptor
import com.iosmaps.rea.coremap.BitmapDescriptorFactory
import com.iosmaps.rea.coremap.LatLng
import com.iosmaps.rea.coremap.Marker
import com.iosmaps.rea.coremap.MarkerOptions
import kotlin.math.roundToInt

/**
 * Purpose: stop app-owned result pins appearing/disappearing abruptly. Built-in Google POIs are untouched.
 * Invocation: MainActivity.wirePlaceSearch results/clear; close before MapView destruction.
 * Visual: selected place = "iOS category balloon" (selectedArt, 2026-12-08): the place's own badge (train/food/...)
 * enlarged with a white rim + short tail, a coloured dot on the place and the name under it; grow at the tip, sway,
 * then settle. Fallback with no PlaceResult tag: white-ringed red circle with white pushpin.
 * Contract: SDK state is main-thread only; one worker prepares bitmap pixels. Identity retains unchanged pins.
 * Generations guard animations/publication; close removes the pending frame callback and stops the pixel worker.
 * Removed pins lose their tag/title immediately, fade for 200 ms, then remove only if still unwanted.
 * Timed linear interpolation replays captured samples, never a physics animation. Artwork adapts the existing
 * applemaps-ui-extract MapSurface.PinBalloon; motion uses the FIRST trace in spec/pin_animation_captured.json
 * (mkjs 6.0.116, 2026-07-14). Interleaved second-marker samples are excluded. This is a web reference,
 * not proof of native iOS 26 motion. Shared quantized bitmap frames avoid per-pin/per-frame raster allocation.
 * Verification: source review and syntax checks; Android build, performance and real UI acceptance pending.
 */
internal class ResultPinMotion(private val map: GoogleMap, private val density: Float, private val res: android.content.res.Resources) {
    private class Entry(val marker: Marker) {
        var small = false // true = unselected small category marker, false = selected balloon
        var animation: ValueAnimator? = null
        var generation = 0
        var retiring = false
        var frame = -1
        var art: Art? = null // selected-place balloon frames (iOS category balloon); null = shared red frames
    }
    /** Per-place selected balloon: worker-drawn frame pixels, main-only descriptors, anchor at the tip dot. */
    private class Art(val key: String, val frames: Map<Int, Bitmap>, val anchorY: Float) {
        val icons = HashMap<Int, BitmapDescriptor>()
    }
    private var lastArt: Art? = null // worker-only: reuse when the same place is reselected
    private val entries = linkedMapOf<String, Entry>()
    private val icons = mutableMapOf<Int, BitmapDescriptor>()
    private val markedIcons = mutableMapOf<Int, BitmapDescriptor>()
    private val smallIcons = mutableMapOf<BadgeKey, BitmapDescriptor>()
    @Volatile private var closed = false
    private val main = android.os.Handler(android.os.Looper.getMainLooper())
    private val frames = android.view.Choreographer.getInstance()
    private var pendingFrame: android.view.Choreographer.FrameCallback? = null
    private val pixelsWorker = java.util.concurrent.Executors.newSingleThreadExecutor()
    private data class BadgeKey(val badge: Int, val dp: Float)
    private val badgePixels = java.util.concurrent.ConcurrentHashMap<BadgeKey, Bitmap>()
    private val pinPixels = java.util.concurrent.ConcurrentHashMap<Int, Bitmap>()
    private val markPixels = java.util.concurrent.ConcurrentHashMap<Int, Bitmap>()
    @Volatile private var framesReady = false
    private var publication = 0
    private var wantedIds = emptySet<String>()
    init {
        // Purpose/Invocation: prepare the same 25 shared animation frames on the existing pixel worker at startup.
        // Contract: show queues behind this preparation; only main creates SDK descriptors. Close invalidates replies.
        // Visual: identical captured frame pixels and durations. Verification: PSI/source; perf: worker span on phone.
        pixelsWorker.execute {
            val started = System.nanoTime()
            (0..MAX_FRAME).forEach { f -> if (!closed) pinPixels[f] = drawPin(f, false) }
            if (!closed) { markPixels[SETTLED_FRAME] = drawPin(SETTLED_FRAME, true); framesReady = true }
            DiagLog.post("perf: pin startup pixels frames=${pinPixels.size} worker=${(System.nanoTime() - started) / 1e6}ms")
        }
    }
    val markers: List<Marker> get() = entries.values.filterNot { it.retiring }.map { it.marker }

    /** Purpose/Contract: reconcile actual result IDs; a returning ID restores alpha, size and sway from
     * their interrupted values, including a clear that interrupted the very first entrance frame.
     * Invocation: results and clear on main. Visual: only new IDs grow; unchanged results never replay.
     * Verification: cancellation/identity branches reviewed; real rapid-search interaction pending. */
    fun show(places: List<PlaceResult>, onPublished: () -> Unit = {}) {
        if (closed) return
        val request = ++publication
        pendingFrame?.let { frames.removeFrameCallback(it) }; pendingFrame = null
        val snapshot = places.toList()
        wantedIds = snapshot.map { it.id }.toSet()
        val dp = LiveTune.resultMarkerDp
        val missing = snapshot.filterNot { isMarkedId(it.id) || it.id == PlaceSearch.selectedId }
            .map { BadgeKey(placeGlyph(it.type, it.poiType), dp) }.distinct().filterNot { badgePixels.containsKey(it) }
        // Purpose/Invocation: search/selection/clear prepare pixels off main, then reconcile native pins in frame batches.
        // Contract: only this worker decodes; descriptors/markers/animations stay main. A newer show/close invalidates all
        // queued publication and completion callbacks. Visual: existing pin artwork/animation duration is unchanged.
        // Verification: PSI/source and perf: preparation/batch spans; real phone frame impact remains unmeasured.
        if (missing.isEmpty() && framesReady) publish(snapshot, dp, request, onPublished)
        else pixelsWorker.execute {
            val started = System.nanoTime()
            missing.forEach { key -> if (!closed) badgePixels.getOrPut(key) { prepareBadge(key) } }
            DiagLog.post("perf: pin badge pixels n=${missing.size} worker=${(System.nanoTime() - started) / 1e6}ms")
            main.post { if (!closed && request == publication) publish(snapshot, dp, request, onPublished) }
        }
    }

    private fun publish(places: List<PlaceResult>, badgeDp: Float, request: Int, onPublished: () -> Unit) {
        val wanted = places.associateBy { it.id }
        val retiring = entries.toMap().filter { (id, entry) -> id !in wanted && !entry.retiring }.entries.iterator()
        val pending = wanted.entries.iterator()
        // Contract: removals share the same per-frame budget as additions/updates; a mark is removed before its replacement.
        fun batch() {
            if (closed || request != publication) return
            val started = System.nanoTime()
            var count = 0
            while (retiring.hasNext() && count < LiveTune.pinPublishPerFrame.coerceAtLeast(1)) {
                val (id, entry) = retiring.next()
                count++
            if (id !in wanted && !entry.retiring) {
                // Purpose/Contract: replacement/removal is immediate for a mark, so two marked pins never coexist.
                // Invocation: same reconciliation as results; Visual: one red mark. Verification: source/PSI.
                if (isMarkedId(id)) { stop(entry); entries.remove(id); entry.marker.remove(); continue }
                entry.retiring = true
                entry.marker.hideInfoWindow(); entry.marker.tag = null; entry.marker.title = null
                val alpha = entry.marker.alpha
                animate(entry, FADE_MS, { p -> entry.marker.alpha = alpha * (1f - p) }) {
                    if (entry.retiring && entries[id] === entry && id !in wantedIds) {
                        entries.remove(id); entry.marker.remove()
                    }
                }
            }
            }
            while (pending.hasNext() && count < LiveTune.pinPublishPerFrame.coerceAtLeast(1)) {
                val (id, place) = pending.next()
                count++
            val old = entries[id]
            if (old != null) {
                old.marker.position = LatLng(place.lat, place.lon)
                old.marker.title = place.name; old.marker.tag = place
                val wantSmall = id != PlaceSearch.selectedId && !isMarkedId(id)
                if (!old.retiring && old.small != wantSmall) { if (wantSmall) toSmall(old, place, badgeDp) else grow(old) }
                if (old.retiring && old.small) {
                    old.retiring = false
                    val alpha = old.marker.alpha
                    animate(old, FADE_MS, { p -> old.marker.alpha = alpha + (1f - alpha) * p })
                } else if (old.retiring) {
                    old.retiring = false
                    val alpha = old.marker.alpha
                    val scale = old.frame.coerceAtLeast(0) * SCALE_STEP
                    val rotation = ((old.marker.rotation + 540f) % 360f) - 180f // shortest return to upright
                    animate(old, FADE_MS, { p ->
                        old.marker.alpha = alpha + (1f - alpha) * p
                        old.marker.rotation = rotation * (1f - p)
                        val frame = ((scale + (1f - scale) * p) / SCALE_STEP).roundToInt().coerceIn(0, MAX_FRAME)
                        if (old.frame != frame) { old.marker.setIcon(frameIcon(old, frame)); old.frame = frame }
                    })
                }
            } else {
                val small = id != PlaceSearch.selectedId && !isMarkedId(id)
                val marker = map.addMarker(MarkerOptions().position(LatLng(place.lat, place.lon)).title(place.name)
                    .icon(if (small) smallIcon(placeGlyph(place.type, place.poiType), badgeDp) else icon(0))
                    .anchor(0.5f, if (small) 0.5f else TIP / SIZE).alpha(0f)) ?: continue
                marker.tag = place
                val entry = Entry(marker).also { entries[id] = it; it.small = small }
                if (small) { animate(entry, FADE_MS, { p -> marker.alpha = p }); continue }
                grow(entry)
            }
            }
            val remaining = retiring.hasNext() || pending.hasNext()
            DiagLog.post("perf: pin publish batch n=$count main=${(System.nanoTime() - started) / 1e6}ms remaining=$remaining")
            if (remaining) postBatch { batch() }
            else onPublished()
        }
        postBatch { batch() }
    }

    /** Main-only, one outstanding frame callback; newer publications and close remove it before invalidating state. */
    private fun postBatch(block: () -> Unit) {
        pendingFrame = android.view.Choreographer.FrameCallback { pendingFrame = null; block() }
            .also { frames.postFrameCallback(it) }
    }

    /** Selected result: the existing balloon entrance (grow at the tip + sway), from the small marker or from nothing. */
    private fun grow(entry: Entry) {
        val marker = entry.marker
        entry.small = false
        marker.setAnchor(0.5f, TIP / SIZE)
        // Dropped pin (marked location, user 2026-12-08 "And dropping a pin?"): no longer the small static red balloon;
        // it takes the same balloon path below with a red pushpin badge (selectedArt), so it grows + sways like iOS.
        // Purpose (user 2026-12-08 "the icon when u tap it so it don't look like" the red Google pin): every tap path
        // (map POI tap, result marker, result row, favourite/home/work marker) ends in PlaceSearch.select -> showPins ->
        // here, so the selected pin becomes the iOS balloon of the place's own category badge (train, food, ...), with a
        // tip dot and the name under it, instead of the red pushpin + info-window callout.
        // Contract: art pixels are drawn on the pixel worker; descriptors/marker calls stay on main; a newer stop/toSmall/
        // retire invalidates the reply via the entry generation. Same captured grow+sway timing as before.
        val place = marker.tag as? PlaceResult
        stop(entry)
        val generation = entry.generation
        if (place == null) { startGrow(entry); return }
        pixelsWorker.execute {
            if (closed) return@execute
            val started = System.nanoTime()
            val art = selectedArt(place)
            DiagLog.post("selected pin art type=${place.type} glyph=${placeGlyph(place.type, place.poiType)} worker=${(System.nanoTime() - started) / 1e6}ms")
            main.post {
                if (closed || entry.generation != generation || entry.small || entry.retiring) return@post
                entry.art = art; entry.frame = -1
                marker.setAnchor(0.5f, art.anchorY)
                startGrow(entry)
            }
        }
    }

    private fun startGrow(entry: Entry) {
        val marker = entry.marker
        animate(entry, ENTER_MS, { p ->
            val ms = p * ENTER_MS
            val frame = (sample(ms, SCALE) / SCALE_STEP).roundToInt().coerceIn(0, MAX_FRAME)
            if (entry.frame != frame) { marker.setIcon(frameIcon(entry, frame)); entry.frame = frame }
            marker.rotation = sample(ms, SWAY)
            marker.alpha = (ms / FADE_MS).coerceIn(0f, 1f)
        }) {
            marker.setIcon(frameIcon(entry, SETTLED_FRAME)); entry.frame = SETTLED_FRAME
            marker.rotation = 0f; marker.alpha = 1f
        }
    }

    /** Main-only: the entry's own balloon frame when it has art, else the shared red frame. */
    private fun frameIcon(entry: Entry, frame: Int): BitmapDescriptor = entry.art?.let { a ->
        a.icons.getOrPut(frame) { BitmapDescriptorFactory.fromBitmap(checkNotNull(a.frames[frame])) }
    } ?: icon(frame)

    /** Worker-only. iOS selected balloon (maps.apple.com/iOS screenshots 2026-12-08: Penn Station train, LaGuardia plane,
     * McCarren tree, Refuge disco, Ichiran ramen): the place's category badge enlarged, a white rim following the badge's
     * own shape (round, or rounded square for transit), a short white tail, a category-coloured dot with white ring on the
     * place, and the name centred under it (max 2 lines, dark text on a white halo). Badge = placeGlyph (VectorKit
     * style-11 artwork); its fill colour is sampled above the glyph for the dot. The label is not scaled by the grow. */
    private fun selectedArt(place: PlaceResult): Art {
        val key = "${place.id}|${place.name}|${place.type}|${LiveTune.selectedPinLabelSp}|${LiveTune.selectedPinRingRatio}|${LiveTune.selectedPinLabelMaxDp}"
        lastArt?.takeIf { it.key == key }?.let { return it }
        val marked = isMarkedId(place.id)
        val badge = if (marked) droppedPinBadge()
            else BitmapFactory.decodeResource(res, placeGlyph(place.type, place.poiType), BitmapFactory.Options().apply { inScaled = false })
        val r = 59f / 2f
        val k = 2f * r * 0.87f / (IOS_POI_CIRCLE_PT * IOS_POI_PX_PER_PT) // dp per badge pixel: badge circle = old inner disc
        val bw = badge.width * k; val bh = badge.height * k
        val fill = badge.getPixel(badge.width / 2, (badge.height / 2 - IOS_POI_CIRCLE_PT * IOS_POI_PX_PER_PT * 0.37f).roundToInt()
            .coerceIn(0, badge.height - 1)) or 0xFF000000.toInt()
        val text = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            typeface = Typeface.DEFAULT_BOLD; textSize = LiveTune.selectedPinLabelSp; color = 0xFF1C1C1E.toInt(); textAlign = Paint.Align.CENTER
        }
        val halo = Paint(text).apply { style = Paint.Style.STROKE; strokeWidth = 3f; strokeJoin = Paint.Join.ROUND; color = Color.WHITE }
        // Dropped pin: no name under it (the traced iOS dropped pin shows only balloon + ground dot).
        val lines = if (marked) emptyList() else wrapLabel(place.name, text, LiveTune.selectedPinLabelMaxDp)
        val w = maxOf(SIZE, (lines.maxOfOrNull { text.measureText(it) } ?: 0f) + 8f)
        val h = TIP + DOT_R + 4f + text.fontSpacing * lines.size + 4f
        val pxW = (w * density).roundToInt().coerceAtLeast(1); val pxH = (h * density).roundToInt().coerceAtLeast(1)
        val cx = w / 2f
        val ringW = bw * LiveTune.selectedPinRingRatio; val ringH = bh * LiveTune.selectedPinRingRatio
        // Place by the CIRCLE, not the PNG box: the 114 px box is mostly transparent padding (circle = 19 pt = 38 px,
        // centred). Sizing from the box put the balloon ~70 dp too high and clipped its top (user phone shots 2026-12-08).
        val ringR = IOS_POI_CIRCLE_PT * IOS_POI_PX_PER_PT * k * LiveTune.selectedPinRingRatio / 2f
        val cy = TIP - DOT_R - 3f - 7f - ringR // tail (7) + gap (3) above the dot
        val white = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = Color.WHITE }
        val silhouette = Paint(Paint.ANTI_ALIAS_FLAG or Paint.FILTER_BITMAP_FLAG).apply {
            colorFilter = PorterDuffColorFilter(Color.WHITE, PorterDuff.Mode.SRC_IN)
        }
        val bitmapPaint = Paint(Paint.ANTI_ALIAS_FLAG or Paint.FILTER_BITMAP_FLAG)
        val dot = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = fill }
        val tail = Path().apply {
            moveTo(cx - 7f, cy + ringR - 4f); lineTo(cx, TIP - DOT_R - 3f); lineTo(cx + 7f, cy + ringR - 4f); close()
        }
        val frames = HashMap<Int, Bitmap>()
        for (f in 0..MAX_FRAME) {
            val bmp = Bitmap.createBitmap(pxW, pxH, Bitmap.Config.ARGB_8888)
            val c = Canvas(bmp)
            c.scale(density, density)
            var y = TIP + DOT_R + 4f - text.ascent()
            lines.forEach { c.drawText(it, cx, y, halo); c.drawText(it, cx, y, text); y += text.fontSpacing }
            c.save()
            c.scale(f * SCALE_STEP, f * SCALE_STEP, cx, TIP)
            c.drawCircle(cx, TIP, DOT_R + 1.3f, white); c.drawCircle(cx, TIP, DOT_R, dot)
            c.drawPath(tail, white)
            c.drawBitmap(badge, null, RectF(cx - ringW / 2f, cy - ringH / 2f, cx + ringW / 2f, cy + ringH / 2f), silhouette)
            c.drawBitmap(badge, null, RectF(cx - bw / 2f, cy - bh / 2f, cx + bw / 2f, cy + bh / 2f), bitmapPaint)
            c.restore()
            frames[f] = bmp
        }
        return Art(key, frames, TIP / h).also { lastArt = it }
    }

    /** Worker-only. "Dropped pin badge": red disc (LiveTune.markedPinColor) with a thin white edge and a white pushpin
     * (round head + tapering needle), laid out like an iOS badge PNG (114 px box, 19 pt circle at 2 px/pt) so
     * selectedArt sizes, rims and colours it exactly like a category badge. Shape per the maps.apple.com dropped-pin
     * trace (reference_apple_pin_traced_shape_sway_2026_07_13). */
    private fun droppedPinBadge(): Bitmap {
        val box = 114
        val bmp = Bitmap.createBitmap(box, box, Bitmap.Config.ARGB_8888)
        val c = Canvas(bmp)
        val cx = box / 2f; val cy = box / 2f; val r = IOS_POI_CIRCLE_PT * IOS_POI_PX_PER_PT / 2f
        val p = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = Color.WHITE }
        c.drawCircle(cx, cy, r, p)
        p.color = LiveTune.markedPinColor; c.drawCircle(cx, cy, r - 1.5f, p)
        p.color = Color.WHITE
        c.drawCircle(cx, cy - r * 0.20f, r * 0.27f, p)
        c.drawPath(Path().apply {
            moveTo(cx - r * 0.13f, cy + r * 0.02f); lineTo(cx + r * 0.13f, cy + r * 0.02f); lineTo(cx, cy + r * 0.50f); close()
        }, p)
        return bmp
    }

    /** Greedy word wrap to at most 2 lines of maxWidth; the second line is ellipsized. */
    private fun wrapLabel(name: String, paint: Paint, maxWidth: Float): List<String> {
        val lines = ArrayList<String>()
        var line = ""
        for (word in name.split(' ').filter { it.isNotEmpty() }) {
            val next = if (line.isEmpty()) word else "$line $word"
            if (paint.measureText(next) <= maxWidth || line.isEmpty()) line = next
            else { lines += line; line = word }
        }
        if (line.isNotEmpty()) lines += line
        if (lines.size <= 2) return lines
        var second = lines.drop(1).joinToString(" ")
        while (second.isNotEmpty() && paint.measureText("$second…") > maxWidth) second = second.dropLast(1)
        return listOf(lines[0], "${second.trimEnd()}…")
    }

    /** Unselected result (user 2026-12-04 "icon too big / wrong icon"): iOS shows search results as small category
     * markers and only the selected place as the 59-unit balloon (applemaps-ui-extract PinBalloon collapsedFrac 23/59). */
    private fun toSmall(entry: Entry, place: PlaceResult, badgeDp: Float) {
        stop(entry)
        entry.small = true; entry.frame = -1; entry.art = null
        entry.marker.rotation = 0f; entry.marker.alpha = 1f
        entry.marker.setAnchor(0.5f, 0.5f)
        entry.marker.setIcon(smallIcon(placeGlyph(place.type, place.poiType), badgeDp))
    }

    /** Small marker = the iOS POI badge from placeGlyph (VectorKit style-11 artwork, 2 px per iOS point), scaled so a
     * 19 pt iOS circle is LiveTune.resultMarkerDp across; transit squares (22 pt) stay proportionally larger as on iOS.
     * The PNG box is centred on the badge, so the existing 0.5/0.5 anchor keeps the badge on the place. */
    private fun smallIcon(badge: Int, dp: Float): BitmapDescriptor = smallIcons.getOrPut(BadgeKey(badge, dp)) {
        BitmapDescriptorFactory.fromBitmap(checkNotNull(badgePixels[BadgeKey(badge, dp)]))
    }

    private fun prepareBadge(key: BadgeKey): Bitmap {
        val src = BitmapFactory.decodeResource(res, key.badge, BitmapFactory.Options().apply { inScaled = false })
        val k = key.dp * density / IOS_POI_CIRCLE_PT / IOS_POI_PX_PER_PT
        val w = (src.width * k).roundToInt().coerceAtLeast(1); val h = (src.height * k).roundToInt().coerceAtLeast(1)
        return Bitmap.createScaledBitmap(src, w, h, true)
    }

    /** Purpose/Contract: fixed-duration tween driver; invalidate before cancel, since cancel invokes end.
     * Invocation: entrance, exit and fade reversal. Verification: platform cancellation contract reviewed. */
    private fun animate(entry: Entry, durationMs: Long, update: (Float) -> Unit, end: () -> Unit = {}) {
        stop(entry)
        val generation = entry.generation
        val animator = ValueAnimator.ofFloat(0f, 1f)
        entry.animation = animator
        animator.duration = durationMs
        animator.interpolator = LinearInterpolator()
        animator.addUpdateListener { if (!closed && entry.generation == generation) update(it.animatedValue as Float) }
        animator.addListener(object : AnimatorListenerAdapter() {
            override fun onAnimationEnd(animation: Animator) {
                if (!closed && entry.generation == generation) { entry.animation = null; end() }
            }
        })
        animator.start()
    }

    private fun stop(entry: Entry) {
        entry.generation++
        entry.animation?.let { it.removeAllUpdateListeners(); it.removeAllListeners(); it.cancel() }
        entry.animation = null
    }

    /** Purpose/Contract: explicit activity teardown, not a visual exit; no callback may touch a dead map.
     * Invocation: rebind/onDestroy. Verification: every animator is invalidated before its marker is removed. */
    fun close() {
        if (closed) return
        closed = true
        publication++
        pendingFrame?.let { frames.removeFrameCallback(it) }; pendingFrame = null
        wantedIds = emptySet()
        pixelsWorker.shutdownNow()
        entries.values.forEach { stop(it); it.marker.tag = null; it.marker.remove() }
        entries.clear(); icons.clear(); markedIcons.clear(); smallIcons.clear(); badgePixels.clear(); pinPixels.clear(); markPixels.clear()
    }

    /** Purpose/Visual: adapt the existing Apple-reference circle/ring/tip/pushpin to Google's bitmap API.
     * Invocation: entrance frames and marked grow's settled frame; marked style uses the same canvas and anchor.
     * Contract: 0.05 scale steps, maximum 25 cached frames per style; marked size/colors/dot use LiveTune.
     * Verification: original drawing geometry read; pixel fidelity and bitmap upload cost pending device test. */
    private fun icon(frame: Int, marked: Boolean = false): BitmapDescriptor = (if (marked) markedIcons else icons).getOrPut(frame) {
        BitmapDescriptorFactory.fromBitmap(checkNotNull((if (marked) markPixels else pinPixels)[frame]))
    }

    /** Worker-only pixel counterpart of icon; all Canvas/Path/Paint allocation stays off main. */
    private fun drawPin(frame: Int, marked: Boolean): Bitmap {
        val pixels = (SIZE * density).roundToInt().coerceAtLeast(1)
        val bitmap = Bitmap.createBitmap(pixels, pixels, Bitmap.Config.ARGB_8888)
        val canvas = Canvas(bitmap)
        canvas.scale(pixels / SIZE, pixels / SIZE)
        canvas.scale(frame * SCALE_STEP, frame * SCALE_STEP, SIZE / 2f, TIP)
        val r = (if (marked) LiveTune.markedPinDiameterDp else 59f) / 2f
        val cx = SIZE / 2f
        val cy = TIP - (if (marked) LiveTune.markedPinStemDp else 11f) - r
        val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = if (marked) LiveTune.markedPinForeground else Color.WHITE }
        canvas.drawCircle(cx, cy, r, paint)
        canvas.drawPath(Path().apply {
            moveTo(cx - r * 0.32f, cy + r - 2f); lineTo(cx, TIP)
            lineTo(cx + r * 0.32f, cy + r - 2f); close()
        }, paint)
        paint.color = if (marked) LiveTune.markedPinColor else Color.rgb(255, 59, 48)
        canvas.drawCircle(cx, cy, r * 0.87f, paint)
        paint.color = if (marked) LiveTune.markedPinForeground else Color.WHITE
        if (marked) {
            canvas.drawCircle(cx, cy, r * LiveTune.markedPinDotRatio, paint)
            return bitmap
        }
        canvas.drawCircle(cx, cy - r * 0.20f, r * 0.27f, paint)
        canvas.drawPath(Path().apply {
            moveTo(cx - r * 0.13f, cy + r * 0.02f); lineTo(cx + r * 0.13f, cy + r * 0.02f)
            lineTo(cx, cy + r * 0.50f); close()
        }, paint)
        return bitmap
    }

    private fun sample(ms: Float, points: Array<FloatArray>): Float {
        for (i in 1 until points.size) {
            val a = points[i - 1]; val b = points[i]
            if (ms <= b[0]) return a[1] + (b[1] - a[1]) * ((ms - a[0]) / (b[0] - a[0])).coerceIn(0f, 1f)
        }
        return points.last()[1]
    }

    private companion object {
        // Original first trace ends at 91717 - 90606 ms. Exit fade reuses MapKit's 200 ms transition.
        const val ENTER_MS = 1111L
        const val FADE_MS = 200L
        const val SIZE = 96f
        const val TIP = 88f
        const val SCALE_STEP = 0.05f
        const val MAX_FRAME = 24
        const val SETTLED_FRAME = 20
        const val DOT_R = 3.5f // selected balloon's category dot on the place (dp); the marker anchor is its centre
        val SCALE = arrayOf(floatArrayOf(0f, 0f), floatArrayOf(88.4f, 1.1532571f),
            floatArrayOf(117.7f, 1.046758f), floatArrayOf(170.4f, 0.979018f), floatArrayOf(324.2f, 1f))
        val SWAY = arrayOf(floatArrayOf(0f, -4.5743f), floatArrayOf(88.4f, -2.5148f),
            floatArrayOf(117.7f, -1.3276f), floatArrayOf(170.4f, -0.1591f), floatArrayOf(324.2f, 2.1054f),
            floatArrayOf(385.4f, 1.2311f), floatArrayOf(433.6f, 0.3574f), floatArrayOf(482.4f, -0.4194f),
            floatArrayOf(519.3f, -0.7955f), floatArrayOf(593.5f, -1.0223f), floatArrayOf(654.7f, -1.0307f),
            floatArrayOf(694.5f, -0.8541f), floatArrayOf(767.2f, -0.1750f), floatArrayOf(813.5f, 0.3059f),
            floatArrayOf(1023.1f, 0.1557f), floatArrayOf(1111f, 0f))
    }
}
