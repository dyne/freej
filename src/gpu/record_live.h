#pragma once
#include "record_sink.h"
class ViewPort;
namespace freej_gpu {
// Explicit staged consumer of the last committed logical canvas. Call only
// after its tick committed, on the native owner, with no engine/list/JS locks.
// No active recorder, pressure and rejected requests cause zero readbacks.
RecordingSubmit record_live(ViewPort&,RecordingSink&,RecordingStamp,const std::vector<float>&);
}
