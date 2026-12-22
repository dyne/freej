# Native device lifetime

`DeviceOwner` is private executable code. Construct, explicitly start/retry,
retire and destroy it on the native SDL thread captured at executable startup.
It owns its loader reference, properties, balanced SDL video reference, device,
and optional validation window. It never calls global `SDL_Quit`. CPU Contexts
have independent lifetimes; creating a Context does not create a GPU device.
No live GPU rendering is enabled here.

Workers may call `operate(generation, work)` or request a window claim. These
synchronous requests use the same SDL main-thread dispatcher as `SdlScreen`.
The callback checks native thread identity even if SDL runs it inline. Requests
from workers without an event subsystem, or callbacks cancelled by shutdown,
fail without calling a driver. Callback exceptions return to the submitting
stack instead of crossing SDL's C callback boundary. The owner itself cannot
move to another thread. Never destroy it from a worker waiting for the main
thread; arrange native retirement after the producer has stopped.

`uninitialized` owns no device. A successful explicit `start` creates a fresh
monotonic generation and enters `ready`. This means a device is owned; only
the separate shader self-test establishes operational readiness. An admitted
operation borrows the device for its callback only. Release every draw resource
and settle submitted work before that callback returns. Never retain this
borrowed pointer, including in an asynchronous completion callback.

`request_stop(generation)` is the worker shutdown operation. It publishes a
monotonic generation stamp without waiting or calling SDL. A stopped ready
generation reports `retiring` and rejects new operations. Existing callbacks
finish their fenced work and release resources before device destruction.
The stop stamp is never reset: a delayed older request cannot stop a replacement
or overwrite a newer stop. Admission checks both the state and supplied
generation. `start` publishes ready before rechecking stop, so a concurrent stop
cannot be overwritten by ready publication. A normal native retirement ends
in `uninitialized`; an operation/claim failure ends in `failed` after cleanup.
Only a subsequent explicit native `start`, after producers and requests settle,
can retry. A stale observation cannot qualify that replacement.

Shutdown releases the window claim, destroys the owned window, destroys the
device, releases video, unloads the extra loader reference and frees properties.
Draw-resource RAII completes before owner cleanup. The probe consumes submitted
command buffers even when submission fails, releases fences, and discards a
result stopped after submission. Device destruction precedes the owner's SDL
video shutdown. External global SDL shutdown must follow destruction of all
owners; it cannot safely cancel their lifetime contract.

`probe()` dispatches its entire owner construction, self-test and teardown to
the native thread. Concurrent probes serialize there and hold independent SDL
references; they never borrow a live Context's window or device. SDL's hardware
filter includes virtual devices and does not establish physical acceleration.

## Host and JS ordering for L5–L7

`Context::cafudda` and timeline playback reserve the JS owner, then return native
work through `script_thread::on_host`. GPU dispatch must follow that host path;
it must never reserve or enter JS from an SDL callback. The JS caller's mailbox
pumps SDL while waiting on native work. `Context::join_threaded` similarly
unlocks its worker mutex before pumping SDL, allowing a pending native window
request to finish before joining. `frame_step` presents after layer planning;
it must not submit or wait with a list, layer, JS, audio or surface lock held.

Before a future viewport releases its window or SDL video reference, stop its
GPU producers, drain admitted callbacks/fences, and retire its native owner.
Track generation on every retained texture, target and completion. A failed
claim or stopped generation cannot be reused. Window ownership, resource
retirement and native dispatch must remain valid during JS host re-entry.

The present probe/owner stays outside libfreej. On Linux with system mozjs, its
executable retains the existing mozjs dependency directly to keep environment
interposition valid. Moving GPU calls into libfreej or exposing them to SDK
consumers requires resolving the documented library-side setenv boundary first.
No GPU handle or ownership field was added to installed SDK headers.
