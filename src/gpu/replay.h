#pragma once
#include "history.h"
namespace freej_gpu {
// Draw only frozen post-filter bytes. Never enters an original Layer producer.
freej_engine::FrameLease replay_cpu(const CanvasInput&,const freej_engine::FrameLease&);
}
