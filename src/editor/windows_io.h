// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <share.h>
#include <filesystem>
#include <cerrno>
#include <string>
#include <random>
#undef ERROR

namespace freej_edit::win {
namespace fs = std::filesystem;
inline std::string utf8(const fs::path &path) {
  const auto bytes=path.u8string();
  return {bytes.begin(),bytes.end()};
}
inline int fail(DWORD code) {
  errno=code==ERROR_FILE_EXISTS || code==ERROR_ALREADY_EXISTS ? EEXIST :
        code==ERROR_FILE_NOT_FOUND || code==ERROR_PATH_NOT_FOUND ? ENOENT : EACCES;
  return -1;
}
// Reserve the sibling exclusively, including when several edits race.
inline fs::path reserve(const fs::path &target, bool directory=false, const fs::path &suffix={}) {
  std::random_device random;
  for (int attempt=0;attempt<32;++attempt) {
    auto path=target.parent_path()/(L".freej-"+std::to_wstring(random())+suffix.native());
    if (directory) {
      if (CreateDirectoryW(path.c_str(),nullptr)) return path;
    } else {
      HANDLE file=CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
      if (file!=INVALID_HANDLE_VALUE) { CloseHandle(file); return path; }
    }
    auto error=GetLastError();
    if (error!=ERROR_FILE_EXISTS && error!=ERROR_ALREADY_EXISTS) {
      fail(error);
      break;
    }
  }
  return {};
}
inline int publish(const fs::path &pending,const fs::path &target,bool replace=false) {
  DWORD flags=MOVEFILE_WRITE_THROUGH | (replace ? MOVEFILE_REPLACE_EXISTING : 0);
  return MoveFileExW(pending.c_str(),target.c_str(),flags) ? 0 : fail(GetLastError());
}
inline int regular(const fs::path &path,bool lock=false) {
  HANDLE file=CreateFileW(path.c_str(),lock ? GENERIC_READ|GENERIC_WRITE : GENERIC_READ,
      FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,lock ? OPEN_ALWAYS : OPEN_EXISTING,
      FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
  if (file==INVALID_HANDLE_VALUE) return fail(GetLastError());
  BY_HANDLE_FILE_INFORMATION info{};
  if (GetFileType(file)!=FILE_TYPE_DISK || !GetFileInformationByHandle(file,&info) ||
      (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))) {
    CloseHandle(file); errno=EINVAL; return -1;
  }
  const int fd=_open_osfhandle(reinterpret_cast<intptr_t>(file),_O_BINARY | (lock ? _O_RDWR : _O_RDONLY));
  if (fd<0) CloseHandle(file);
  return fd;
}
}
#endif
