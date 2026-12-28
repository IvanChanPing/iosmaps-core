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
 * Visual: selected place = "iOS category balloon" (selectedArt): the place's own badge (train/food/...) enlarged with a white
 * rim and short tail, a coloured dot on the place and the name under it. Unselected result = its small badge. Long press = the
 * red pin (droppedArt): head and tail grow, rise and sway, the dot grows last and never moves, nothing fades.
 * Motion = iOS 26 (24B156) itself, read in VectorKit 2026-12-24: md::LabelAnimator::setupBalloonAnimation 0x1b6ec90fc with the
 * table animationParams 0x1b772e938 (types 10-14), createMorphAnimation 0x1b74b7c9c, addRotateAnimation 0x1b74b81f8 and
 * md::IconLabelPart::layoutForDisplay 0x1b67ee67c. See poseIn / poseOut. It replaces a trace of Apple's website.
 * Contract: map calls are main-thread only; one worker prepares bitmap pixels. Identity retains unchanged pins.
 * Generations guard animations/publication; close removes the pending frame callback and stops the pixel worker.
 * Removed pins lose their tag/title immediately, leave as on iOS (see leave), then remove only if still unwanted.
 * Fixed-time curves, never a physics animation. Verification: compiled in CI; not seen on a phone.
 */
internal class ResultPinMotion(private val map: GoogleMap, private val density: Float, private val res: android.content.res.Resources) {
    private class Entry(val marker: Marker) {   // marker: the small badge, or the balloon's head while selected
        var small = false // true = unselected small category marker, false = selected balloon
        var animation: ValueAnimator? = null
        var generation = 0
        var retiring = false
        var art: Art? = null
        var parts: Parts? = null
        var time = 0f   // seconds into the balloon's entrance
        var from = 0f   // size of the icon it grows out of, relative to the balloon; 0 = no icon there (dropped pin)
        var tilt = 0f   // degrees
        var turn = 0f   // degrees it leans right now
        var size = 1f   // of a small badge that is going away
        var folded = false       // red pin of a long press only: its card is closed, so it is the small icon on the place
        var look = Look(0f, 0f, 0f, 0f, 0f)   // red pin only: how it is drawn right now
    }
    /** The other pieces of a selected balloon: tail + picture, dot on the place, name, the small badge it grew out of, and the shadow of its head. */
    private class Parts(val front: Marker, val dot: Marker, val label: Marker?, var old: Marker?, val shadow: Marker) {
        val all get() = listOfNotNull(front, dot, label, old, shadow)
    }
    /** Per-place selected balloon, drawn on the worker. centre = middle of the head above the place, ring = its width, dp. */
    private class Art(val key: String, val head: Bitmap, val front: Bitmap, val dot: Bitmap, val label: Bitmap?, val labelV: Float,
                      val centre: Float, val ring: Float, val dropped: Boolean = false)
    /** Red pin: size of the head, height above the place (1 = open), tail out from behind the head (0..1), size of the dot, lean in degrees. */
    private class Look(val scale: Float, val rise: Float, val tail: Float, val dot: Float, val turn: Float)
    /** The same under every pin; under all its other pieces and moving with the head. */
    private val shadowArt by lazy { val px = (FRONT * density).roundToInt()
        Bitmap.createBitmap(px, px, Bitmap.Config.ARGB_8888).also { val c = Canvas(it); c.scale(density, density); c.translate(FRONT / 2f, FRONT_TIP - RISE); PinDiscs.shadow(c) } }
    private var lastArt: Art? = null // worker-only: reuse when the same place is reselected
    private val entries = linkedMapOf<String, Entry>()
    private val smallIcons = mutableMapOf<BadgeKey, BitmapDescriptor>()
    @Volatile private var closed = false
    private val main = android.os.Handler(android.os.Looper.getMainLooper())
    private val frames = android.view.Choreographer.getInstance()
    private var pendingFrame: android.view.Choreographer.FrameCallback? = null
    private val pixelsWorker = java.util.concurrent.Executors.newSingleThreadExecutor()
    private data class BadgeKey(val badge: Int, val dp: Float)
    private val badgePixels = java.util.concurrent.ConcurrentHashMap<BadgeKey, Bitmap>()
    private var publication = 0
    private var wantedIds = emptySet<String>()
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
        if (missing.isEmpty()) publish(snapshot, dp, request, onPublished)
        else pixelsWorker.execute {
            val started = System.nanoTime()
            missing.forEach { key -> if (!closed) badgePixels.getOrPut(key) { prepareBadge(key) } }
            DiagLog.post("perf: pin badge pixels n=${missing.size} worker=${(System.nanoTime() - started) / 1e6}ms")
            main.post { if (!closed && request == publication) publish(snapshot, dp, request, onPublished) }
        }
    }

    private fun publish(places: List<PlaceResult>, badgeDp: Float, request: Int, onPublished: () -> Unit) {
        val wanted = places.associateBy { it.id }
        val open = PlaceSearch.selectedId?.let { wanted[it] }
        com.iosmaps.core.NativeCore.setPinnedPlace(AppleSearch.muidOf(open?.id) ?: 0L, open?.name?.takeUnless { isMarkedId(open.id) }.orEmpty(), open?.lat ?: 0.0, open?.lon ?: 0.0)
        com.iosmaps.core.NativeCore.setHikingPlace(open?.lat ?: Double.NaN, open?.lon ?: Double.NaN)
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
                // Purpose/Contract: replacing a mark is immediate, so two marked pins never coexist; without a new one it leaves like every pin.
                // Invocation: same reconciliation as results; Visual: one red mark. Verification: source/PSI.
                if (isMarkedId(id) && wanted.keys.any(::isMarkedId)) { stop(entry); entries.remove(id); drop(entry); entry.marker.remove(); continue }
                entry.retiring = true
                val hasIcon = (entry.marker.tag as? PlaceResult)?.poiType != null
                entry.marker.hideInfoWindow(); entry.marker.tag = null; entry.marker.title = null
                entry.parts?.all?.forEach { it.tag = null }
                if (entry.small) entry.parts?.old?.icon?.let { settleSmall(entry, it) }
                leave(entry, hasIcon) {
                    if (entry.retiring && entries[id] === entry && id !in wantedIds) {
                        entries.remove(id); drop(entry); entry.marker.remove()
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
                old.parts?.all?.forEach { it.position = old.marker.position; it.tag = place }
                if (isMarkedId(id)) {   // open while its card is open, else the small icon
                    val folded = id != PlaceSearch.selectedId
                    if (old.retiring || old.folded != folded) {
                        val returns = old.retiring
                        old.retiring = false; old.folded = folded
                        if (old.parts != null) whenInSight(old) { turnInto(old) } else if (returns) grow(old)   // else grow is still drawing and looks at folded itself
                    }
                    continue
                }
                val wantSmall = id != PlaceSearch.selectedId && !isMarkedId(id)
                if (!old.retiring && old.small != wantSmall) { if (wantSmall) toSmall(old, place, badgeDp) else grow(old) }
                if (old.retiring && old.small) {
                    old.retiring = false
                    val alpha = old.marker.alpha; val size = old.size
                    animate(old, FADE_MS, { p -> old.size = size + (1f - size) * p; old.marker.pose(old.size, 0f, 0f, alpha + (1f - alpha) * p) })
                } else if (old.retiring) {
                    old.retiring = false
                    if (old.parts == null) grow(old) else whenInSight(old) { play(old, old.time, 0f) }   // null: it left before its pictures were drawn
                }
            } else {
                val small = id != PlaceSearch.selectedId && !isMarkedId(id)
                val marker = map.addMarker(MarkerOptions().position(LatLng(place.lat, place.lon)).title(place.name)
                    .icon(if (small) smallIcon(placeGlyph(place.type, place.poiType), badgeDp) else null)
                    .anchor(0.5f, 0.5f).alpha(0f))
                marker.tag = place
                val entry = Entry(marker).also { entries[id] = it; it.small = small; it.folded = isMarkedId(id) && id != PlaceSearch.selectedId }
                if (small) { whenInSight(entry) { animate(entry, FADE_MS, { p -> marker.alpha = p }) }; continue }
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

    /** Selected place: the balloon grows out of its small badge, out of the map's own icon, or (dropped pin) out of the ground.
     * Every tap path (map icon, result marker, result row, favourite/home/work) ends in PlaceSearch.select -> showPins -> here.
     * Pixels are drawn on the worker, map calls stay on main; a newer stop/toSmall/retire makes the reply void. */
    private fun grow(entry: Entry) {
        val marker = entry.marker
        entry.small = false
        val place = marker.tag as? PlaceResult ?: return
        stop(entry)
        val generation = entry.generation
        pixelsWorker.execute {
            if (closed) return@execute
            val started = System.nanoTime()
            val art = selectedArt(place); shadowArt
            DiagLog.post("selected pin art type=${place.type} glyph=${placeGlyph(place.type, place.poiType)} worker=${(System.nanoTime() - started) / 1e6}ms")
            main.post {
                if (closed || entry.generation != generation || entry.small || entry.retiring) return@post
                val badge = entry.parts?.old?.icon ?: marker.icon.takeIf { entry.parts == null }   // the small badge on screen now
                drop(entry)
                entry.art = art
                entry.from = if (isMarkedId(place.id)) 0f else (if (badge != null) LiveTune.resultMarkerDp else IOS_POI_CIRCLE_PT) / art.ring
                entry.tilt = (Math.random().toFloat() * 9f + 9f) * if (Math.random() < 0.5) -1f else 1f
                marker.setAnchor(0.5f, 1f); marker.zIndex = 1f; marker.setIcon(BitmapDescriptorFactory.fromBitmap(art.head))
                entry.parts = Parts(part(entry, BitmapDescriptorFactory.fromBitmap(art.front), FRONT_TIP / FRONT, if (art.dropped) 0.95f else 1.1f).also { it.touchable = false },
                    part(entry, BitmapDescriptorFactory.fromBitmap(art.dot), 0.5f, 0.9f),
                    art.label?.let { part(entry, BitmapDescriptorFactory.fromBitmap(it), art.labelV, 0.8f) },
                    badge?.let { part(entry, it, 0.5f, 1.2f) },
                    part(entry, BitmapDescriptorFactory.fromBitmap(shadowArt), FRONT_TIP / FRONT, 0.75f).also { it.touchable = false })
                if (art.dropped) {
                    setLook(entry, Look(0f, 0f, 0f, 0f, 0f))
                    whenInSight(entry) { turnInto(entry) }
                    return@post
                }
                poseIn(entry, 0f, 1f)
                whenInSight(entry) { play(entry, 0f, 1f) }
            }
        }
    }

    /** Runs [start] as soon as the pin's place is in sight (owner 2026-12-25 "pin ani shoul wait til on scr": it played while the map was still on its
     * way). One look at all waiting pins per frame while the map moves, five a second while it stands still; stop() makes a waiting start void. */
    private val waiting = LinkedHashMap<Entry, Pair<Int, () -> Unit>>()
    private var looking = false
    private var lookedAt = -1.0
    private fun whenInSight(entry: Entry, start: () -> Unit) {
        if (map.inSight(listOf(entry.marker.position))[0]) { waiting.remove(entry); start(); return }
        waiting[entry] = entry.generation to start
        if (!looking) { looking = true; main.post { look() } }
    }
    private fun look() {
        waiting.entries.removeAll { (entry, wait) -> entry.generation != wait.first }
        if (closed || waiting.isEmpty()) { looking = false; waiting.clear(); return }
        val pins = waiting.entries.map { it.key to it.value.second }
        val seen = map.inSight(pins.map { it.first.marker.position })
        pins.forEachIndexed { i, (entry, start) -> if (seen[i]) { waiting.remove(entry); start() } }
        val frame = com.iosmaps.core.NativeCore.mapCamera()[0]
        main.postDelayed({ look() }, if (frame != lookedAt) 16L else 200L); lookedAt = frame
    }

    private fun part(entry: Entry, icon: BitmapDescriptor, v: Float, z: Float): Marker =
        map.addMarker(MarkerOptions().position(entry.marker.position).icon(icon).anchor(0.5f, v).zIndex(z).alpha(0f)).also { it.tag = entry.marker.tag }

    private fun drop(entry: Entry) { entry.parts?.all?.forEach { it.tag = null; it.remove() }; entry.parts = null }

    /** The entrance from second [start] on; [fade] < 1: a pin that was fading away comes back within 200 ms. */
    private fun play(entry: Entry, start: Float, fade: Float) {
        val seconds = maxOf(IN_SECONDS - start, FADE_MS / 1000f)
        animate(entry, (seconds * 1000).toLong(), { p ->
            val gone = seconds * p
            poseIn(entry, start + gone, fade + (1f - fade) * (gone * 1000f / FADE_MS).coerceAtMost(1f))
        }) { poseIn(entry, IN_SECONDS, 1f) }
    }

    /** The balloon [t] seconds after the tap, as iOS plays it (animationParams, "in" of types 11-14 and "out" of type 10):
     * head: seen within 0.1 s, grows from the old icon's size in 0.5 s and rises from the place to its own height in 0.4 s,
     * both a little too far and back; tail and picture fade in from 0.2 to 0.3 s; from 0.2 s on it swings twice around the
     * place, dying out over 1.5 s, by a random 9 to 18 degrees to a random side; the dot pops up from 0.3 to 0.5 s; the old
     * icon grows along and is gone after 0.1 s; the name fades in over 0.5 s. */
    private fun poseIn(entry: Entry, t: Float, fade: Float) {
        val art = entry.art ?: return; val parts = entry.parts ?: return
        entry.time = t
        val scale = entry.from + (1f - entry.from) * over(t / 0.5f)
        val rise = over(t / 0.4f)
        val shift = -(rise - scale) * art.centre * density
        val swing = (t - 0.2f) / 1.5f
        val turn = if (swing <= 0f || swing >= 1f) 0f
            else entry.tilt * Math.pow(2.0, -6.0 * swing).toFloat() * kotlin.math.sin(4.0 * Math.PI * swing).toFloat()
        entry.turn = turn
        entry.marker.pose(scale, shift, turn, quadOut(t / 0.1f) * fade)
        parts.shadow.pose(scale, shift, turn, quadOut(t / 0.1f) * fade)
        parts.front.pose(scale, shift, turn, quadOut((t - 0.2f) / 0.1f) * fade)
        parts.dot.pose(over((t - 0.3f) / 0.2f), 0f, 0f, if (t > 0.3f) fade else 0f)
        parts.label?.pose(1f, 0f, 0f, (t / 0.5f).coerceIn(0f, 1f).let { it * it } * fade)
        parts.old?.let { old ->
            if (entry.from > 0f) old.pose(1f + (1f / entry.from - 1f) * over(t / 0.4f), -rise * art.centre * density, 0f, (1f - quadOut(t / 0.1f)) * fade)
        }
    }

    /** Red pin of a long press, nothing fades (owner 2026-12-28). Every move starts from how the pin looks now, so it can be opened and closed
     * in the middle of a move. Open: times of [poseIn], the tail slides out from behind the head. Closed (table "out"; same as foldPin on the web
     * map): dot gone in 0.2 s, tail back behind the head in 0.1 s, the head comes down in 0.3 s and shrinks in 0.4 s to the small icon, which stays. */
    private fun turnInto(entry: Entry) {
        val a = entry.look
        fun mix(from: Float, to: Float, p: Float) = from + (to - from) * p
        DiagLog.post("dropped pin ${if (entry.folded) "shrinks to its small icon" else "opens"}")
        if (entry.folded) animate(entry, 400L, { p ->
            val t = p * 0.4f
            setLook(entry, Look(mix(a.scale, FOLDED, over(t / 0.4f)), mix(a.rise, 0f, quadOut(t / 0.3f)), mix(a.tail, 0f, quadOut(t / 0.1f)),
                mix(a.dot, 0f, quadOut(t / 0.2f)), mix(a.turn, 0f, quadOut(t / 0.3f))))
        })
        else {
            val tilt = entry.tilt
            animate(entry, (IN_SECONDS * 1000).toLong(), { p ->
                val t = p * IN_SECONDS; val swing = (t - 0.2f) / 1.5f
                val sway = if (swing <= 0f || swing >= 1f) 0f
                    else tilt * Math.pow(2.0, -6.0 * swing).toFloat() * kotlin.math.sin(4.0 * Math.PI * swing).toFloat()
                setLook(entry, Look(mix(a.scale, 1f, over(t / 0.5f)), mix(a.rise, 1f, over(t / 0.4f)), mix(a.tail, 1f, quadOut((t - 0.2f) / 0.1f)),
                    mix(a.dot, 1f, over((t - 0.3f) / 0.2f)), mix(a.turn, 0f, quadOut(t / 0.2f)) + sway))
            })
        }
    }

    private fun setLook(entry: Entry, look: Look) {
        val parts = entry.parts ?: return
        entry.look = look
        val shift = -(look.rise - look.scale) * RISE * density
        entry.marker.pose(look.scale, shift, look.turn, 1f)
        parts.shadow.pose(look.scale, shift, look.turn, 1f)
        parts.front.pose(look.scale, shift - TUCK * (1f - look.tail) * look.scale * density, look.turn, 1f)
        parts.dot.pose(look.dot, 0f, 0f, if (look.dot > 0f) 1f else 0f)
    }

    /** Back to the small badge, [t] = 0..0.4 s (animationParams, "out" of types 11-14 and "in" of type 10): the balloon shrinks
     * onto the place; tail, picture and dot go within 0.1 s, the head from 0.2 to 0.3 s while the badge comes back. */
    private fun poseOut(entry: Entry, t: Float) {
        val art = entry.art ?: return; val parts = entry.parts ?: return
        val size = over(t / 0.4f); val height = 1f - quadOut(t / 0.3f)
        val scale = 1f + (entry.from - 1f) * size
        val shift = -(height - scale) * art.centre * density
        val swap = quadOut((t - 0.2f) / 0.1f)
        val turn = entry.turn * (1f - quadOut(t / 0.1f))   // OURS: closed while it still swings, it straightens up first
        entry.marker.pose(scale, shift, turn, 1f - swap)
        parts.shadow.pose(scale, shift, turn, 1f - swap)
        parts.front.pose(scale, shift, turn, 1f - quadOut(t / 0.1f))
        parts.dot.pose(1f, 0f, 0f, 1f - quadOut(t / 0.1f))
        parts.label?.pose(1f, 0f, 0f, 1f - quadOut(t / 0.3f))
        parts.old?.pose(1f / entry.from + (1f - 1f / entry.from) * size, -height * art.centre * density, 0f, swap)
    }

    /** A pin goes away (card closed, search cleared). iOS 26 (24B156): deselecting keeps the label and turns the balloon back into the place's own icon
     * (Label::setSelected 0x1b6b3ae98, setupBalloonAnimation "out"), 0.4 s = poseOut; the map draws that icon itself, so the balloon only shrinks onto
     * it. A label with nothing to turn into (cross fade type 8 in AnimatedCrossFadeLabelPart 0x1b6afeec8) shrinks and fades within 0.2 s: "out" of
     * types 16 (icon) and 15 (text). INFERRED: which places have an icon = Apple gave a POI type. A balloon that is still growing fades as it is. */
    private fun leave(entry: Entry, hasIcon: Boolean, end: () -> Unit) {
        val art = entry.art; val parts = entry.parts; val alpha = entry.marker.alpha
        DiagLog.post("pin leaves small=${entry.small} icon=$hasIcon t=${entry.time}")
        when {
            art?.dropped == true && parts != null -> {
                val a = entry.look
                animate(entry, FADE_MS, { p -> val left = 1f - quadOut(p); setLook(entry, Look(a.scale * left, a.rise * left, a.tail, a.dot * left, a.turn)) }, end)
            }
            entry.small || art == null || parts == null -> animate(entry, FADE_MS, { p ->
                entry.size = 1f - quadOut(p); entry.marker.pose(entry.size, 0f, 0f, alpha * entry.size) }, end)
            entry.time < 0.5f -> animate(entry, FADE_MS, { p -> poseIn(entry, entry.time, 1f - p) }, end)
            hasIcon -> {
                parts.old?.let { it.tag = null; it.remove() }; parts.old = null
                entry.from = IOS_POI_CIRCLE_PT / art.ring
                animate(entry, 400L, { p -> poseOut(entry, p * 0.4f) }, end)
            }
            else -> animate(entry, FADE_MS, { p ->
                val left = 1f - quadOut(p)
                entry.marker.pose(left, 0f, entry.turn, left); parts.front.pose(left, 0f, entry.turn, left)
                parts.shadow.pose(left, 0f, entry.turn, left)
                parts.dot.pose(left, 0f, 0f, left); parts.label?.pose(1f, 0f, 0f, left)
            }, end)
        }
    }

    /** iOS EaseOvershootOut 0x1b71bfa78: bezier (0.47, 0.86, 0.39, 1.28). */
    private val overshoot = android.view.animation.PathInterpolator(0.47f, 0.86f, 0.39f, 1.28f)
    private fun over(x: Float) = if (x <= 0f) 0f else if (x >= 1f) 1f else overshoot.getInterpolation(x)
    private fun quadOut(x: Float) = x.coerceIn(0f, 1f).let { (2f - it) * it }

    /** Worker-only. iOS selected balloon (maps.apple.com/iOS screenshots 2026-12-08: Penn Station train, LaGuardia plane,
     * McCarren tree, Refuge disco, Ichiran ramen): the place's category badge enlarged, a white rim following the badge's
     * own shape (round, or rounded square for transit), a short white tail, a category-coloured dot with white ring on the
     * place, and the name centred under it (max 2 lines, dark text on a white halo). Badge = placeGlyph (VectorKit
     * style-11 artwork); its fill colour is sampled above the glyph for the dot. Head, front (tail + picture), dot
     * and name are separate pictures, because iOS moves them separately. */
    private fun selectedArt(place: PlaceResult): Art {
        val key = "${place.id}|${place.name}|${place.type}|${place.poiType}|${LiveTune.selectedPinLabelSp}|${LiveTune.selectedPinRingRatio}|${LiveTune.selectedPinLabelMaxDp}"
        lastArt?.takeIf { it.key == key }?.let { return it }
        if (isMarkedId(place.id)) return droppedArt(key).also { lastArt = it }
        // Apple's largest drawing of the picture on its coloured disc (assets/pins); the map's badge, 38 px wide with rim and shadow, only where there is none.
        val glyph = placeGlyph(place.type, place.poiType)
        val large = PinDiscs.slotOf(place)?.let { PinDiscs.saved(res, it, PinDiscs.PX.toInt(), 0f, true) } ?: PinDiscs.of(res, glyph, place.poiType)
        val badge = large ?: BitmapFactory.decodeResource(res, glyph, BitmapFactory.Options().apply { inScaled = false })
        val across = if (large != null) PinDiscs.PX else IOS_POI_CIRCLE_PT * IOS_POI_PX_PER_PT // the circle, in badge pixels
        val k = 60f / across // dp per badge pixel: the circle is 60 across, as in the iPhone app (shop pin measured 2026-12-28)
        val bw = badge.width * k; val bh = badge.height * k
        val fill = badge.getPixel(badge.width / 2, (badge.height / 2 - across * 0.37f).roundToInt()
            .coerceIn(0, badge.height - 1)) or 0xFF000000.toInt()
        val text = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            typeface = Typeface.DEFAULT_BOLD; textSize = LiveTune.selectedPinLabelSp; color = 0xFF1C1C1E.toInt(); textAlign = Paint.Align.CENTER
        }
        val halo = Paint(text).apply { style = Paint.Style.STROKE; strokeWidth = 3f; strokeJoin = Paint.Join.ROUND; color = Color.WHITE }
        val lines = wrapLabel(place.name, text, LiveTune.selectedPinLabelMaxDp)
        val cx = SIZE / 2f
        val ringW = bw * LiveTune.selectedPinRingRatio; val ringH = bh * LiveTune.selectedPinRingRatio
        // Place by the CIRCLE, not the PNG box: the 114 px box is mostly transparent padding (circle = 19 pt = 38 px,
        // centred). Sizing from the box put the balloon ~70 dp too high and clipped its top (user phone shots 2026-12-08).
        val ringR = across * k * LiveTune.selectedPinRingRatio / 2f
        val cy = TIP - RISE
        val white = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = Color.WHITE }
        // The badge's solid shape in one colour. Its soft shadow (less than half see-through) is left out: tinted, it was a square of colour.
        fun shape(color: Int) = Paint(Paint.ANTI_ALIAS_FLAG or Paint.FILTER_BITMAP_FLAG).apply {
            colorFilter = if (large != null) android.graphics.PorterDuffColorFilter(color, android.graphics.PorterDuff.Mode.SRC_IN) else android.graphics.ColorMatrixColorFilter(floatArrayOf(0f, 0f, 0f, 0f, Color.red(color).toFloat(),
                0f, 0f, 0f, 0f, Color.green(color).toFloat(), 0f, 0f, 0f, 0f, Color.blue(color).toFloat(), 0f, 0f, 0f, 6f, -765f))
        }
        val silhouette = shape(Color.WHITE)
        val bitmapPaint = Paint(Paint.ANTI_ALIAS_FLAG or Paint.FILTER_BITMAP_FLAG)
        val dot = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = fill }
        val tail = tailPath().apply { offset(cx, cy) }
        fun picture(w: Float, h: Float, draw: Canvas.() -> Unit): Bitmap =
            Bitmap.createBitmap((w * density).roundToInt().coerceAtLeast(1), (h * density).roundToInt().coerceAtLeast(1), Bitmap.Config.ARGB_8888)
                .also { val c = Canvas(it); c.scale(density, density); c.draw() }   // Canvas has a density of its own
        fun Canvas.badge(w: Float, h: Float, paint: Paint) = drawBitmap(badge, null, RectF(cx - w / 2f, cy - h / 2f, cx + w / 2f, cy + h / 2f), paint)
        val disc = shape(fill)
        val head = picture(SIZE, TIP) { badge(ringW, ringH, silhouette); badge(bw * 0.94f, bh * 0.94f, disc) }   // no picture in it yet
        // Larger than the head: the badge's shadow reaches past it and was cut off in a straight line.
        val front = picture(FRONT, FRONT) { translate(FRONT / 2f - cx, FRONT_TIP - TIP); drawPath(tail, white); badge(bw, bh, bitmapPaint) }
        val dotR = DOT_R + 2f
        val dotArt = picture(2f * dotR + 2f, 2f * dotR + 2f) { drawCircle(dotR + 1f, dotR + 1f, dotR, white); drawCircle(dotR + 1f, dotR + 1f, DOT_R, dot) }
        val nameH = text.fontSpacing * lines.size + 4f
        val name = if (lines.isEmpty()) null else picture(lines.maxOf { text.measureText(it) } + 8f, nameH) {
            var y = 2f - text.ascent(); val middle = (lines.maxOf { text.measureText(it) } + 8f) / 2f
            lines.forEach { drawText(it, middle, y, halo); drawText(it, middle, y, text); y += text.fontSpacing }
        }
        return Art(key, head, front, dotArt, name, -(DOT_R + 2f) / nameH, TIP - cy, 2f * ringR).also { lastArt = it }
    }

    /** The white tail that flows out of a pin's ring, dp; 0,0 = middle of the head. Measured in the iPhone app, the same for every pin. */
    private fun tailPath() = Path().apply {
        moveTo(-11f, 32f); cubicTo(-7f, 33.4f, -4f, 36.5f, -1.1f, 40.7f); quadTo(0f, 41.8f, 1.1f, 40.7f); cubicTo(4f, 36.5f, 7f, 33.4f, 11f, 32f); close()
    }

    /** Worker-only. The red pin of a long press, drawn as in the iPhone app (measured in its finished pin at 3x, 2026-12-28, in points = dp):
     * disc 60 from pink to red with a white pushpin, white ring 68, middle of the head 49 above the place, a tail that flows out of the
     * ring, red dot 6 in a white ring 10. No name under it. front = the tail only; it lies under the head and slides out of it.
     * Same drawing as the web map (modern-atlas/vector/dropped.js). */
    private fun droppedArt(key: String): Art {
        fun picture(w: Float, h: Float, draw: Canvas.(Paint) -> Unit): Bitmap =
            Bitmap.createBitmap((w * density).roundToInt().coerceAtLeast(1), (h * density).roundToInt().coerceAtLeast(1), Bitmap.Config.ARGB_8888)
                .also { val c = Canvas(it); c.scale(density, density); c.draw(Paint(Paint.ANTI_ALIAS_FLAG).apply { color = Color.WHITE }) }
        val needle = Path().apply {
            moveTo(-2.35f, 0f); lineTo(2.35f, 0f); lineTo(1.65f, 16.7f); quadTo(1.5f, 18f, 0f, 18f); quadTo(-1.5f, 18f, -1.65f, 16.7f); close()
        }
        val head = picture(SIZE, TIP) { white ->
            translate(SIZE / 2f, TIP - RISE)
            drawCircle(0f, 0f, 34f, white)
            drawCircle(0f, 0f, 30f, Paint(Paint.ANTI_ALIAS_FLAG).apply {
                shader = android.graphics.LinearGradient(0f, -30f, 0f, 30f, 0xFFF96DA3.toInt(), DROPPED_RED, android.graphics.Shader.TileMode.CLAMP) })
            drawCircle(0f, -9.7f, 8f, white); drawPath(needle, white)
        }
        val front = picture(FRONT, FRONT) { white -> translate(FRONT / 2f, FRONT_TIP - RISE); drawPath(tailPath(), white) }
        val dot = picture(12f, 12f) { white -> drawCircle(6f, 6f, 5f, white); drawCircle(6f, 6f, 3f, Paint(Paint.ANTI_ALIAS_FLAG).apply { color = DROPPED_RED }) }
        return Art(key, head, front, dot, null, 0f, RISE, 68f, dropped = true)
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
        entry.small = true
        val icon = smallIcon(placeGlyph(place.type, place.poiType), badgeDp)
        val parts = entry.parts; val art = entry.art
        if (parts == null || art == null) { settleSmall(entry, icon); return }
        entry.from = badgeDp / art.ring
        parts.old?.setIcon(icon) ?: run { parts.old = part(entry, icon, 0.5f, 1.2f) }
        animate(entry, 400L, { p -> poseOut(entry, p * 0.4f) }) { settleSmall(entry, icon) }
    }

    private fun settleSmall(entry: Entry, icon: BitmapDescriptor) {
        entry.marker.setAnchor(0.5f, 0.5f); entry.marker.zIndex = 0f; entry.marker.setIcon(icon)
        entry.marker.pose(1f, 0f, 0f, 1f)
        drop(entry); entry.art = null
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
        entries.values.forEach { stop(it); drop(it); it.marker.tag = null; it.marker.remove() }
        entries.clear(); smallIcons.clear(); badgePixels.clear()
    }

    private companion object {
        const val IN_SECONDS = 1.7f   // the swing ends last: 0.2 + 1.5 s
        const val FADE_MS = 200L
        const val SIZE = 96f
        const val TIP = 92f
        const val FRONT = 176f      // picture of tail + badge with its shadow, dp square
        const val FRONT_TIP = 132f  // the place in it, from the top
        const val DOT_R = 3f // selected balloon's category dot on the place (dp); the marker anchor is its centre
        const val RISE = 49f   // middle of a selected pin's head above the place, dp
        const val TUCK = 11f           // its tail starts this far up, hidden behind the head, dp
        const val FOLDED = 16f / 68f   // the closed red pin: a 16 pt icon, its open head is 68 pt (measured in Apple Maps 2026-12-28)
        const val DROPPED_RED = 0xFFD30B2C.toInt()
    }
}
