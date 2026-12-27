#pragma once

#include "../preview_sheet.h"
#include "project.h"

namespace freej_edit {
freej_preview::Frames preview_frames(std::string_view input);
void check_sheet_path(const std::filesystem::path &output);
Json publish_sheet(freej_preview::Sheet &sheet,const freej_preview::Frames &frames,
                   const std::filesystem::path &output);
Json preview_sheet(const Project &project,const freej_preview::Frames &frames,
                   const std::filesystem::path &output);
}
