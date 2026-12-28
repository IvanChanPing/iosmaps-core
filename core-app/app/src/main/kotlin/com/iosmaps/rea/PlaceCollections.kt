package com.iosmaps.rea

import android.content.Context
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.window.Dialog
import org.json.JSONArray
import org.json.JSONObject
import java.util.UUID

data class CollectionPlace(val id: String, val name: String)
data class PlaceCollection(val id: String, val name: String, val places: List<CollectionPlace>)

/** Purpose: local named collections with stable collection/place IDs, independent of favourite membership.
 * Invocation: startup load, place-card Add picker, and Your Guides list. Main-thread mutations persist one JSON
 * snapshot through the existing SharedPreferences/apply pattern. Creating a collection includes its first place.
 * Picker state holds only a PlaceResult, never an Activity; its host lives outside the animated action pill.
 * Verification: source/syntax review; Android persistence/restart and real UI acceptance pending. */
object PlaceCollections {
    private const val PREFS = "com.iosmaps.rea.collections"
    private val entries = mutableStateListOf<PlaceCollection>()
    val items: List<PlaceCollection> get() = entries
    var addingPlace by mutableStateOf<PlaceResult?>(null); private set
    fun beginAdd(place: PlaceResult) { addingPlace = place }
    fun endAdd() { addingPlace = null }

    fun load(context: Context) {
        val array = JSONArray(context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getString("items", "[]"))
        entries.clear()
        for (i in 0 until array.length()) {
            val item = array.getJSONObject(i)
            val places = item.getJSONArray("places")
            entries.add(PlaceCollection(item.getString("id"), item.getString("name"),
                (0 until places.length()).map { j -> places.getJSONObject(j).let { CollectionPlace(it.getString("id"), it.getString("name")) } }))
        }
    }

    fun create(context: Context, name: String, place: PlaceResult) {
        val title = name.trim(); if (title.isEmpty()) return
        entries.add(PlaceCollection(UUID.randomUUID().toString(), title, listOf(CollectionPlace(place.id, place.name))))
        save(context)
    }

    fun add(context: Context, collectionId: String, place: PlaceResult) {
        val index = entries.indexOfFirst { it.id == collectionId }; if (index < 0) return
        val collection = entries[index]
        if (collection.places.any { it.id == place.id }) return
        entries[index] = collection.copy(places = collection.places + CollectionPlace(place.id, place.name))
        save(context)
    }

    fun remove(context: Context, collectionId: String, placeId: String) {
        val index = entries.indexOfFirst { it.id == collectionId }; if (index < 0) return
        entries[index] = entries[index].let { it.copy(places = it.places.filterNot { p -> p.id == placeId }) }
        save(context)
    }

    private fun save(context: Context) {
        val array = JSONArray()
        entries.forEach { collection ->
            val places = JSONArray()
            collection.places.forEach { places.put(JSONObject().put("id", it.id).put("name", it.name)) }
            array.put(JSONObject().put("id", collection.id).put("name", collection.name).put("places", places))
        }
        context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putString("items", array.toString()).apply()
    }
}

/** Purpose/Visual: white rounded Add to collection dialog with existing collection choices and a name field.
 * Invocation: place-card Add, hosted once by MainScreen outside sheet animations. Contract: selected place snapshot
 * goes to existing/new collection by ID; blank names cannot submit; Cancel/Back dismiss without a write.
 * Verification: source wiring/syntax only; keyboard, save and restart UI acceptance pending. */
@Composable
internal fun CollectionPickerHost() {
    val place = PlaceCollections.addingPlace ?: return
    val context = LocalContext.current
    var name by remember(place.id) { mutableStateOf("") }
    CollectionDialog("Add to collection", PlaceCollections::endAdd) {
        BasicText(place.name, style = collectionText)
        PlaceCollections.items.forEach { collection ->
            key(collection.id) {
                CollectionAction(collection.name) {
                    PlaceCollections.add(context, collection.id, place); PlaceCollections.endAdd()
                }
            }
        }
        BasicText("New collection", style = collectionText)
        BasicTextField(name, { name = it }, singleLine = true, textStyle = collectionText,
            modifier = Modifier.fillMaxWidth().background(ChromeGlass.blueTint, RoundedCornerShape(12.dp)).padding(12.dp),
            decorationBox = { inner -> Box { if (name.isEmpty()) BasicText("Collection name", style = collectionText.copy(color = ChromeGlass.gray)); inner() } })
        CollectionAction("Create and add", enabled = name.isNotBlank()) {
            PlaceCollections.create(context, name, place); PlaceCollections.endAdd()
        }
        CollectionAction("Cancel", onClick = PlaceCollections::endAdd)
    }
}

/** Purpose/Visual: collection names/counts below Your Guides; opening shows saved places with Remove actions.
 * Invocation: home body. Contract: keys and actions use collection/place IDs, never display-name lookup;
 * opening a place reuses PlaceSearch.openPlaceId. Removing a member leaves the named collection available.
 * Verification: source/syntax only; real navigation and persistence acceptance pending. */
@Composable
internal fun CollectionsList() {
    val context = LocalContext.current
    var selectedId by remember { mutableStateOf<String?>(null) }
    Column(Modifier.fillMaxWidth().padding(horizontal = MapsUiSpacing.contentHorizontalPaddingPoints.dp)) {
        PlaceCollections.items.forEach { collection ->
            key(collection.id) { CollectionAction("${collection.name} (${collection.places.size})") { selectedId = collection.id } }
        }
    }
    val selected = PlaceCollections.items.firstOrNull { it.id == selectedId }
    if (selected != null) CollectionDialog(selected.name, { selectedId = null }) {
        if (selected.places.isEmpty()) BasicText("No places yet", style = collectionText)
        selected.places.forEach { place ->
            key(place.id) {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Box(Modifier.weight(1f)) { CollectionAction(place.name) { selectedId = null; PlaceSearch.openPlaceId(place.id) } }
                    CollectionAction("Remove") { PlaceCollections.remove(context, selected.id, place.id) }
                }
            }
        }
        CollectionAction("Done") { selectedId = null }
    }
}

private val collectionText get() = TextStyle(fontFamily = MapsTypography.family, fontSize = 17.sp, color = MapsAppearance.foreground)

/** Purpose: reuse one native Compose Dialog container for collection, place-action and profile appearance flows.
 * Visual: day/night rounded scrollable panel with bold title. Contract: Dialog owns Back/outside dismissal;
 * shared MapsAppearance colors are read when composed, while font/corner tokens retain their values.
 * Verification: source/syntax only; rendered sizing and keyboard acceptance pending. */
@Composable
internal fun CollectionDialog(title: String, onDismiss: () -> Unit, content: @Composable ColumnScope.() -> Unit) {
    Dialog(onDismissRequest = onDismiss) {
        Column(Modifier.fillMaxWidth().heightIn(max = 500.dp).background(MapsAppearance.panel, RoundedCornerShape(ChromeGlass.panelCorner))
            .padding(20.dp).verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            BasicText(title, style = collectionText.copy(fontWeight = FontWeight.Bold))
            content()
        }
    }
}

/** Purpose/Visual: blue 48 dp action row. Invocation: collection dialogs/list and the place More menu.
 * Contract: enabled gates the same native click action; no placeholder actions. Verification: runtime pending. */
@Composable
internal fun CollectionAction(label: String, enabled: Boolean = true, onClick: () -> Unit) {
    Box(Modifier.height(48.dp).clickable(enabled = enabled, role = Role.Button, onClick = onClick).padding(horizontal = 8.dp), contentAlignment = Alignment.CenterStart) {
        BasicText(label, style = collectionText.copy(color = if (enabled) ChromeGlass.blue else ChromeGlass.gray))
    }
}
