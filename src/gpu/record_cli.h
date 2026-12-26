#pragma once
#include "record_file.h"
class Context;
namespace freej_gpu {
void record_show(Context&,RecordingFileOptions,std::int64_t frames,const std::function<void()> &validate_inputs={});
void record_show_setup(Context&,RecordingFileOptions,std::int64_t frames,int fps,
                       const std::string &script,const std::vector<std::string>&inputs);
}
