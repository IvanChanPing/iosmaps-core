package com.iosmaps.rea

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import android.os.Build
import android.widget.Toast
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.platform.LocalContext

/** Purpose: actual place More actions, sharing the header's existing Android chooser behavior.
 * Invocation: either place-card More button or header Share. Contract: store only the selected PlaceResult;
 * membership changes use FavouritePlaces/PlaceCollections, and copy uses Android's plain-text clipboard.
 * Visual: existing white rounded action dialog, with only applicable removal/address actions.
 * Verification: source/syntax review; real sharing/clipboard/persistence/UI acceptance pending. */
object PlaceActions {
    var morePlace by mutableStateOf<PlaceResult?>(null); private set
    fun open(place: PlaceResult) { morePlace = place }
    fun close() { morePlace = null }
    /** Purpose/Invocation: header, marked-card Share and More/Copy link share the same coordinate URL.
     * Contract: marked locations use Apple ll=; regular places retain their existing Google link.
     * Verification: source/PSI; actual Android Sharesheet pending. */
    fun link(place: PlaceResult) = if (isMarkedId(place.id)) "https://maps.apple.com/?ll=${place.lat},${place.lon}"
        else "https://maps.google.com/?q=${place.lat},${place.lon}"

    fun share(context: Context, place: PlaceResult) {
        DiagLog.post(if (isMarkedId(place.id)) "mark: share" else "place share")
        val text = "${place.name}\n${link(place)}"
        context.startActivity(Intent.createChooser(Intent(Intent.ACTION_SEND).setType("text/plain").putExtra(Intent.EXTRA_TEXT, text), null))
    }

    fun copy(context: Context, label: String, text: String) {
        context.getSystemService(ClipboardManager::class.java).setPrimaryClip(ClipData.newPlainText(label, text))
        if (Build.VERSION.SDK_INT < 33) Toast.makeText(context, "Copied", Toast.LENGTH_SHORT).show()
    }
}

/** Purpose/Visual: place More menu with Share, Copy link/address and existing-membership removal actions.
 * Invocation: MainScreen hosts once outside the animated pill. Contract: actions use the captured place ID;
 * removal is never a toggle that could accidentally add membership. Cancel/Back leave stored data unchanged.
 * Verification: source call-path review; Android clipboard/chooser and real UI acceptance pending. */
@Composable
internal fun PlaceMoreHost() {
    val place = PlaceActions.morePlace ?: return
    val context = LocalContext.current
    CollectionDialog(place.name, PlaceActions::close) {
        CollectionAction("Share") { PlaceActions.close(); PlaceActions.share(context, place) }
        CollectionAction("Copy link") { PlaceActions.copy(context, place.name, PlaceActions.link(place)); PlaceActions.close() }
        place.address?.takeIf { it.isNotBlank() }?.let { address ->
            CollectionAction("Copy address") { PlaceActions.copy(context, place.name, address); PlaceActions.close() }
        }
        if (FavouritePlaces.contains(place.id)) {
            CollectionAction("Remove favourite") {
                if (FavouritePlaces.contains(place.id)) FavouritePlaces.toggle(context, place)
                PlaceActions.close()
            }
        }
        PlaceCollections.items.filter { collection -> collection.places.any { it.id == place.id } }.forEach { collection ->
            key(collection.id) {
                CollectionAction("Remove from ${collection.name}") {
                    PlaceCollections.remove(context, collection.id, place.id); PlaceActions.close()
                }
            }
        }
        CollectionAction("Cancel", onClick = PlaceActions::close)
    }
}
