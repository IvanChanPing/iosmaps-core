#pragma once
// One picture per refresh of the screen, so that finished pictures do not queue up in front of it (owner 2026-12-25 "Ca we make the touch responsivens
// bettr"). Without it the render loop went on until Android's queue was full, and every waiting picture showed the finger one refresh later.
// Android's docs on frame pacing name the same cause: "The display pipeline contains a queue of frames ... which fills up if the game is trying to
// present frames too quickly".
namespace iosmaps::ticks {
// Render thread, before the finger is read: returns when the screen has refreshed since the last call. At once when it already did (a picture that took
// longer than one refresh loses no time) and for the first picture after a rest; never later than 25 ms.
void wait();
}
