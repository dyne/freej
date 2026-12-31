#ifndef FREEJ_EDITOR_PLAY_H
#define FREEJ_EDITOR_PLAY_H
#include <chrono>
#include <filesystem>
namespace freej_edit {
#ifdef _WIN32
void play_project(const std::filesystem::path &path, bool allow_scripts);
#endif
int play_command(int argc,char **argv,bool screen_preview=false,
    std::chrono::steady_clock::time_point entered=std::chrono::steady_clock::now());
}
#endif
