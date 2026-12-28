package com.iosmaps.rea

import androidx.compose.foundation.gestures.AnchoredDraggableState
import androidx.compose.foundation.gestures.FlingBehavior
import androidx.compose.foundation.gestures.ScrollScope
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.input.nestedscroll.NestedScrollConnection
import androidx.compose.ui.input.nestedscroll.NestedScrollSource
import androidx.compose.ui.unit.Velocity

/** The existing main card's three presentation sizes; anchors use negative height in pixels. */
internal enum class HomeCardDetent { Small, Medium, Large }

/**
 * Purpose: coordinate the home card with its scrolling Places/Recents/Guides body.
 * Invocation: MainScreen attaches this connection above HomeCard's verticalScroll content.
 * Contract: reuse Foundation's anchored position and fling behavior. Consume upward user movement
 * before the body until the card is expanded, then allow body scrolling. Consume only unused
 * downward movement after the body reaches its top. Return actual pixel/velocity consumption;
 * horizontal movement and non-user scroll updates pass through. No new backend actions.
 * Before vertical user deltas, notify the current onUserInput callback solely to cancel stale close work;
 * do not send deltas/flings through that callback. Keep the connection stable when its callback changes.
 * Visual: one continuous vertical gesture expands the panel, scrolls its contents, returns to the
 * top, and collapses to the search/profile row; the header keeps its scale throughout.
 * Verification: Foundation 1.10.0 public contracts and source-only checks. Touch, nested fling and
 * rendered fidelity require device verification; this is an Android presentation implementation.
 */
@Composable
internal fun rememberHomeCardNestedScroll(
    state: AnchoredDraggableState<HomeCardDetent>,
    flingBehavior: FlingBehavior,
    onUserInput: () -> Unit,
): NestedScrollConnection {
    val userInput = rememberUpdatedState(onUserInput)
    return remember(state, flingBehavior) {
    object : NestedScrollConnection {
        override fun onPreScroll(available: Offset, source: NestedScrollSource): Offset {
            if (source == NestedScrollSource.UserInput && available.y != 0f) userInput.value()
            return if (source == NestedScrollSource.UserInput && available.y < 0f) {
                Offset(0f, state.dispatchRawDelta(available.y))
            } else Offset.Zero
        }

        override fun onPostScroll(
            consumed: Offset,
            available: Offset,
            source: NestedScrollSource,
        ): Offset = if (source == NestedScrollSource.UserInput) {
            if (available.y != 0f) userInput.value()
            Offset(0f, state.dispatchRawDelta(available.y))
        } else Offset.Zero

        override suspend fun onPreFling(available: Velocity): Velocity =
            if (available.y < 0f && state.requireOffset() > state.anchors.minPosition()) {
                Velocity(0f, consumeHomeCardFling(state, flingBehavior, available.y))
            } else Velocity.Zero

        override suspend fun onPostFling(consumed: Velocity, available: Velocity): Velocity =
            Velocity(0f, consumeHomeCardFling(state, flingBehavior, available.y))
    }
}
}

/**
 * Purpose: give nested flings the same settling owner as direct card drags.
 * Invocation: the connection's pre/post fling callbacks, including zero-velocity releases.
 * Contract: run the supplied Foundation FlingBehavior inside anchoredDrag's mutation boundary.
 * Its ScrollScope applies only bounded movement and returns actual consumption. Cancellation
 * propagates to the caller; updated anchors are read on every movement. No detached animation job.
 * Visual: settling uses MainScreen's explicit tween and the same three anchors as header dragging.
 * Verification: follows the public ScrollScope/FlingBehavior contract and the mutation boundary
 * used by Foundation 1.10.0 AnchoredDraggable.kt; no app compilation or real gesture test yet.
 */
private suspend fun consumeHomeCardFling(
    state: AnchoredDraggableState<HomeCardDetent>,
    flingBehavior: FlingBehavior,
    velocity: Float,
): Float {
    var remaining = velocity
    state.anchoredDrag {
        val dragScope = this
        val scrollScope = object : ScrollScope {
            override fun scrollBy(pixels: Float): Float {
                val previous = state.requireOffset()
                val next = (previous + pixels).coerceIn(
                    state.anchors.minPosition(),
                    state.anchors.maxPosition(),
                )
                dragScope.dragTo(next)
                return next - previous
            }
        }
        with(flingBehavior) { remaining = scrollScope.performFling(velocity) }
    }
    return velocity - remaining
}
