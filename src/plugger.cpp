/*  FreeJ
 *  (c) Copyright 2001-2002 Denis Rojo aka jaromil <jaromil@dyne.org>
 *
 * This source code is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Public License as published 
 * by the Free Software Foundation; either version 2 of the License,
 * or (at your option) any later version.
 *
 * This source code is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * Please refer to the GNU Public License for more details.
 *
 * You should have received a copy of the GNU Public License along with
 * this source code; if not, write to:
 * Free Software Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 *
 * "$Id$"
 *
 */

#include <config.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <memory>
#include <map>
#include <vector>
#include <stdexcept>
#include <sys/types.h>
#ifdef HAVE_WINDOWS
#include <algorithm>
#include <filesystem>
#include <string_view>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#undef ERROR
#endif
#if !defined(HAVE_WINDOWS) && !defined(FREEJ_FREI0R_BUNDLED) && defined(WITH_FREI0R)
#include <dirent.h>
#endif

#ifdef WITH_FREI0R
#include <frei0r.h>
#endif

#include <plugger.h>
#ifndef HAVE_WINDOWS
#include <context.h>
#endif
#include <jutils.h>
#include <frei0r_freej.h>
#ifdef FREEJ_FREI0R_BUNDLED
#include <frei0r/bundle.h>
#include <frei0r-inventory.h>
#endif

struct Plugger::State {
  std::vector<std::string> directories;
  struct Registration {
    std::shared_ptr<Filter> effect;
    bool source;
  };
  std::map<std::string, Registration> effects;
  std::map<std::string, std::string> failures;
#ifdef HAVE_WINDOWS
  struct DllCandidate {
    std::string path;
    bool packaged;
    std::shared_ptr<Freior> effect;
    std::string error;
    Freior *load() {
      if (!effect && error.empty()) {
        auto plugin = std::make_shared<Freior>();
        if (plugin->open(path.data())) effect = std::move(plugin);
        else error = plugin->open_failure;
      }
      return effect.get();
    }
  };
  std::map<std::string, std::vector<DllCandidate>> dlls;
  bool dll_paths_read = false;
  void discover_dlls();
#endif
};

#ifdef HAVE_WINDOWS
void Plugger::State::discover_dlls() {
  if (dll_paths_read) return;
  dll_paths_read = true;
  namespace fs = std::filesystem;
  const auto utf8 = [](const fs::path &path) {
    const auto bytes = path.u8string();
    return std::string(bytes.begin(), bytes.end());
  };
  const auto scan = [&](const fs::path &root, bool packaged) {
    if (!root.is_absolute()) {
      warning("FREI0R_PATH entry must be an absolute directory: %s", utf8(root).c_str());
      return;
    }
    std::error_code error;
    if (!fs::is_directory(root, error)) {
      if (!packaged) warning("cannot scan frei0r DLL directory: %s", utf8(root).c_str());
      return;
    }
    for (const auto *group : {L"", L"filter", L"generator", L"mixer2", L"mixer3"}) {
      const auto directory = *group ? root / group : root;
      std::vector<fs::path> files;
      if (!fs::is_directory(directory, error)) continue;
      for (fs::directory_iterator entry(directory, error), end; entry != end && !error; entry.increment(error)) {
        auto extension = entry->path().extension().wstring();
        for (auto &character : extension)
          if (character >= L'A' && character <= L'Z') character += L'a' - L'A';
        std::error_code status_error;
        if (extension == L".dll" && entry->is_regular_file(status_error)) files.push_back(entry->path());
      }
      if (error) warning("cannot read frei0r DLL directory: %s", utf8(directory).c_str());
      std::sort(files.begin(), files.end());
      for (const auto &file : files)
        dlls[utf8(file.stem())].push_back({utf8(file), packaged, {}, {}});
    }
  };

  if (const wchar_t *configured = _wgetenv(L"FREI0R_PATH")) {
    std::wstring_view paths(configured);
    while (!paths.empty()) {
      const auto separator = paths.find(L';');
      const fs::path root(paths.substr(0, separator));
      paths.remove_prefix(separator == paths.npos ? paths.size() : separator + 1);
      if (!root.empty()) scan(root, false);
    }
  }
  // The executable and its plugin directory move together in Setup and the ZIP.
  std::wstring executable(260, L'\0');
  for (;;) {
    const auto length = GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
    if (!length) break;
    if (length < executable.size()) {
      executable.resize(length);
      scan(fs::path(executable).parent_path() / L"frei0r-1", true);
      break;
    }
    executable.resize(executable.size() * 2);
  }
}

const char *Plugger::frei0r_kind(int kind) {
  switch (kind) {
    case F0R_PLUGIN_TYPE_FILTER: return "filter";
    case F0R_PLUGIN_TYPE_SOURCE: return "generator";
    case F0R_PLUGIN_TYPE_MIXER2: return "mixer2";
    case F0R_PLUGIN_TYPE_MIXER3: return "mixer3";
    default: return "unavailable";
  }
}

std::string Plugger::packaged_dll_path(const std::string &id) const {
  for (const auto &candidate : state->dlls.at(id))
    if (candidate.packaged && candidate.effect) return candidate.path;
  throw std::runtime_error("missing packaged frei0r DLL: " + id);
}

std::vector<Plugger::DllInfo> Plugger::dll_inventory() {
  state->discover_dlls();
  std::vector<DllInfo> result;
  for (auto &[id, candidates] : state->dlls) {
    for (auto &candidate : candidates) {
      auto *effect = candidate.load();
      result.push_back({id, candidate.path, effect ? frei0r_kind(effect->info.plugin_type) : "unavailable",
                        candidate.error});
    }
  }
  return result;
}

std::shared_ptr<FilterInstance> Plugger::create_windows_effect(const std::string &identity, int kind) {
  std::string id = identity;
  const bool builtin = id.starts_with("builtin:");
  const bool dll = id.starts_with("dll:");
  if (builtin) id.erase(0, 8);
  if (dll) id.erase(0, 4);
  const bool source = kind == F0R_PLUGIN_TYPE_SOURCE;
  std::string rejection;
  bool wrong_kind = false;
  {
    state->discover_dlls();
    auto match = state->dlls.find(id);
    if (match == state->dlls.end() && !source)
      match = std::find_if(state->dlls.begin(), state->dlls.end(), [&](const auto &entry) {
        return !strcasecmp(entry.first.c_str(), id.c_str());
      });
    if (match != state->dlls.end()) {
      for (auto &candidate : match->second) {
        // Legacy builtin: IDs select the packaged DLL even with custom overrides.
        if (builtin && !candidate.packaged) continue;
        auto *effect = candidate.load();
        if (effect && effect->info.plugin_type == kind) {
          effect->registry_owner_ = candidate.effect;
          return std::make_shared<FilterInstance>(effect);
        }
        if (effect) wrong_kind = true;
        if (!rejection.empty()) rejection += "; ";
        rejection += candidate.path + ": " +
            (effect ? std::string("expected frei0r ") + frei0r_kind(kind) + ", found " +
                          frei0r_kind(effect->info.plugin_type) : candidate.error);
      }
    }
  }
  if (!dll && wrong_kind)
    throw std::runtime_error((source ? "GeneratorLayer requires a frei0r source registration: " :
                              "registration is not a one-input layer filter: ") + identity);
  if (!rejection.empty()) throw std::runtime_error("cannot use frei0r DLL " + identity + ": " + rejection);
  if (dll) throw std::runtime_error("frei0r DLL not found in FREI0R_PATH: " + id);
  throw std::runtime_error((source ? "GeneratorLayer requires a frei0r source registration: " :
      "unknown filter registration: ") + identity);
}

std::shared_ptr<FilterInstance> Plugger::create_generator(const std::string &identity) {
  return create_windows_effect(identity, F0R_PLUGIN_TYPE_SOURCE);
}
#endif

Plugger::Plugger() : state(new State) {
#if !defined(HAVE_WINDOWS) && !defined(FREEJ_FREI0R_BUNDLED)
  addsearchdir(PACKAGE_LIB_DIR);

  const char *home = getenv("HOME");
  if (home && *home)
    addsearchdir((std::string(home) + "/.freej/plugins").c_str());

#ifdef WITH_FREI0R
  addsearchdir("/usr/lib/frei0r-1");
  addsearchdir("/usr/lib64/frei0r-1");
  addsearchdir("/usr/local/lib/frei0r-1");
  addsearchdir("/opt/local/lib/frei0r-1");
#endif

#endif
}

Plugger::~Plugger() {

  func("Plugger::~Plugger()");
  for (auto &effect : state->effects) effect.second.effect->rem();
  delete state;

}

#if !defined(HAVE_WINDOWS) && !defined(FREEJ_FREI0R_BUNDLED) && defined(WITH_FREI0R)
static int selector(const struct dirent *dir)
{
  if(strstr(dir->d_name,".so")) return(1);
#ifdef HAVE_DARWIN
  else if(strstr(dir->d_name,".dylib")) return(1);
#endif
  return(0);
}
#elif defined(FREEJ_FREI0R_BUNDLED)
static const char *descriptor_id(const f0r_plugin_descriptor_t *descriptor) {
  if (!descriptor || descriptor->descriptor_size < F0R_PLUGIN_DESCRIPTOR_SIZE ||
      descriptor->descriptor_version != F0R_PLUGIN_DESCRIPTOR_VERSION ||
      !descriptor->id || !*descriptor->id)
    return nullptr;
  return descriptor->id;
}

bool Plugger::register_builtin(Context *env, const f0r_plugin_descriptor_t *descriptor) {
  const char *id = descriptor_id(descriptor);
  if (!id || state->effects.count(id)) return false;

  std::shared_ptr<Freior> fr(static_cast<Freior *>(env ? Factory<Filter>::new_instance("Frei0rFilter") :
      Factory<Filter>::new_instance("Frei0rFilter","core")));
  if (!fr || !fr->open_descriptor(descriptor)) {
    state->failures[id] = fr ? fr->open_failure : "native prototype factory unavailable";
    return false;
  }
  const bool source = fr->info.plugin_type == F0R_PLUGIN_TYPE_SOURCE;
  state->effects.emplace(id, State::Registration{fr, source});
  fr->registry_owner_ = fr;
#ifndef HAVE_WINDOWS
  if(env && fr->info.plugin_type <= F0R_PLUGIN_TYPE_SOURCE)
    (source ? env->generators : env->filters).append(fr.get());
#endif
  return true;
}
#endif

int Plugger::refresh(Context *env) {
#ifdef HAVE_WINDOWS
  // Windows owns playback layers independently of the legacy Context lists.
  if (env) return -1;
#endif
#ifdef FREEJ_FREI0R_BUNDLED
  for (size_t i = 0; i < f0r_bundle_plugin_count(); ++i) {
    const auto *descriptor = f0r_bundle_plugin_by_index(i);
    const char *id = descriptor_id(descriptor);
    if (!id || f0r_bundle_plugin_by_id(id) != descriptor) {
      warning("invalid frei0r descriptor at index %zu", i);
      continue;
    }
    if (!state->effects.count(id) && !register_builtin(env, descriptor))
      warning("cannot register built-in frei0r effect %s", id);
  }
  return 0;
#elif defined(HAVE_WINDOWS)
  state->discover_dlls();
  for (auto &[id, candidates] : state->dlls) {
    for (auto &candidate : candidates) {
      if (!candidate.packaged) continue;
      if (auto *effect = candidate.load()) {
        effect->registry_owner_ = candidate.effect;
        state->effects.emplace(id, State::Registration{candidate.effect, effect->info.plugin_type == F0R_PLUGIN_TYPE_SOURCE});
      } else state->failures[id] = candidate.error;
    }
  }
  return 0;
#elif !defined(WITH_FREI0R)
  (void)env;
  return 0;
#else

  // Keep prior registrations alive while scanning. Surviving instances also
  // retain their prototype if a path disappears or the context is destroyed.
  auto previous = std::move(state->effects);
  for (auto &entry : previous) entry.second.effect->rem();
  for (const auto &dir : state->directories) {
    struct dirent **files = nullptr;
    int count = scandir(dir.c_str(), &files, selector, alphasort);
    if (count < 0) {
      warning("cannot scan plugin directory %s", dir.c_str());
      continue;
    }
    // Keep the original reverse-alphabetical order within each directory.
    while (count--) {
      std::string file = dir + "/" + files[count]->d_name;
      free(files[count]);
      State::Registration reg{};
      auto old = previous.find(file);
      if (old != previous.end()) {
        reg = old->second;
      } else {
#ifdef WITH_FREI0R
        std::shared_ptr<Freior> fr(static_cast<Freior *>(env ? Factory<Filter>::new_instance("Frei0rFilter") :
            Factory<Filter>::new_instance("Frei0rFilter","core")));
        if (fr && fr->open(&file[0])) {
          reg = {fr, fr->info.plugin_type == F0R_PLUGIN_TYPE_SOURCE};
        }
#endif
      }
      if (reg.effect) {
        reg.effect->registry_owner_ = reg.effect;
#if defined(WITH_FREI0R) && !defined(HAVE_WINDOWS)
        if(env && static_cast<Freior *>(reg.effect.get())->info.plugin_type <= F0R_PLUGIN_TYPE_SOURCE)
          (reg.source ? env->generators : env->filters).append(reg.effect.get());
#endif
        state->effects.emplace(file, reg);
      }
    }
    free(files);
  }
#ifndef HAVE_WINDOWS
  if(env) {
    act("filters found: %u", env->filters.len());
    act("generators found: %u", env->generators.len());
  }
#endif

  return 0;
#endif
}


void Plugger::addsearchdir(const char *dir) {
#if !defined(HAVE_WINDOWS) && !defined(FREEJ_FREI0R_BUNDLED)
  if (dircheck(dir)) state->directories.emplace_back(dir);
#else
  (void)dir;
#endif
}

std::vector<std::pair<std::string,std::shared_ptr<Filter>>> Plugger::catalog() {
  if(state->effects.empty()) refresh(nullptr);
  std::vector<std::pair<std::string,std::shared_ptr<Filter>>> result;
  for(auto &entry:state->effects) result.emplace_back(entry.first,entry.second.effect);
  return result;
}

std::string Plugger::registration_failure(const std::string &identity) const {
  auto found = state->failures.find(identity);
  return found == state->failures.end() ? "registration rejection detail unavailable" : found->second;
}

std::shared_ptr<FilterInstance> Plugger::create_filter(const std::string &identity) {
#ifdef HAVE_WINDOWS
  return create_windows_effect(identity, F0R_PLUGIN_TYPE_FILTER);
#elif defined(WITH_FREI0R)
  if (state->effects.empty()) refresh(nullptr);
  auto found = state->effects.find(identity);
  if (found == state->effects.end())
    throw std::runtime_error("unknown filter registration: " + identity);
  auto *effect = dynamic_cast<Freior *>(found->second.effect.get());
  if (!effect || effect->info.plugin_type != F0R_PLUGIN_TYPE_FILTER)
    throw std::runtime_error("registration is not a one-input layer filter: " + identity);
  auto instance = std::make_shared<FilterInstance>(effect);
  return instance;
#else
  throw std::runtime_error("frei0r filters are unavailable: " + identity);
#endif
}

const char *Plugger::bundle_metadata(const std::string &name) const {
#ifdef FREEJ_FREI0R_BUNDLED
  if (name == "plugins") return freej_inventory_plugins;
  if (name == "manifest") return freej_inventory_manifest;
  if (name == "omissions") return freej_inventory_omissions;
  if (name == "provenance") return freej_inventory_provenance;
#endif
  return nullptr;
}

std::vector<std::pair<std::string,std::shared_ptr<Filter>>> Plugger::mixers() {
  std::vector<std::pair<std::string,std::shared_ptr<Filter>>> result;
#ifdef WITH_FREI0R
  for (auto &entry : catalog()) {
    const auto kind = static_cast<Freior *>(entry.second.get())->info.plugin_type;
    if (kind == F0R_PLUGIN_TYPE_MIXER2 || kind == F0R_PLUGIN_TYPE_MIXER3)
      result.push_back(entry);
  }
#endif
  return result;
}
