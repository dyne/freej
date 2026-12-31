/*  FreeJ
 *  (c) Copyright 2001-2009 Denis Roio <jaromil@dyne.org>
 *
 * This source code is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Public License as published 
 * by the Free Software Foundation; either version 3 of the License,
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
#include "editor/gpu_options.h"
#include "editor/project.h"
#include "engine/playback.h"
#include "engine/interrupt_signal.h"
#include "gpu/device_policy.h"
#if FREEJ_GPU_CLI_VULKAN
#include "gpu/device_probe.h"
#include "gpu/editor_export.h"
#include "gpu/editor_review.h"
#include "gpu/live.h"
#endif
#if FREEJ_GPU_CLI_RECORDING
#include "gpu/record_cli.h"
#endif

#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <getopt.h>
#include "engine/frame_diagnostics.h"
#include "engine/live_show.h"
#include "engine/frame_storage.h"
#include <sdl_screen.h>
#include <dirent.h>
#include <assert.h>
#include <errno.h>
#include <chrono>
#include <charconv>
#include <exception>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <jsparser.h>
#include <context.h>
#ifdef WITH_AUDIO
#include <audio_pipewire.h>
#endif

#include <video_encoder.h>
#include <plugger.h>
#include <jutils.h>
//#include <fps.h>

#include <impl_layers.h>
#include <impl_screens.h>
#include <impl_video_encoders.h>



//[of]cli options parser:commandline

/* ================ command line options
   (scroll down about 100 lines for the real stuff)
 */

static const char *help =
" .  Usage: freej [options] [layers]\n"
" .         freej edit --help   headless local editing commands\n"
" .\n"
" .   -h   print this help\n"
" .   --gpu auto|off|vulkan   GPU selection (default off; live Vulkan opt-in)\n"
#if FREEJ_GPU_CLI_VULKAN
" .       compiled drivers: vulkan; native Metal/Direct3D qualification unavailable\n"
#else
" .       compiled drivers: none; explicit vulkan fails before playback\n"
#endif
" .   --gpu-info   diagnose selection and exit without opening a show\n"
" .   --frame-stats=NEW_FILE [--frame-stats-limit=N] before command\n"
" .                optional buffered JSONL; no stdout or existing-file output\n"
" .       auto keeps CPU for unqualified devices; no hardware classes enabled\n"
" .       probe readiness does not prove a rendered GPU frame\n"
" .   --record-vaapi FILE.mkv --record-frames N [--record-device /dev/dri/renderD128]\n"
" .                finite GPU show recording; requires --gpu vulkan\n"
" .   --record-show NEW.mkv     record the live SDL canvas (FFV1 video)\n"
" .   --pacing deadline|legacy  live run(0) timing (default legacy)\n"
" .   --scheduler live|timeline   startup policy (default live)\n"
" .       timeline accepts one local movie; select live next launch to roll back\n"
" .   -v   version information\n"
" .   -D   debug verbosity level - default 1\n"
" .   -s   size of screen - default 400x300\n"
" .   -S   screen type - default 'sdl'\n"
" .   -a   initialize audio (using native PipeWire)\n"
" .   -n   start with deactivated layers\n"
" .   -f   <frame_per_second>  select global fps for freej\n"
" .   -F   start in fullscreen\n"
#ifdef WITH_OPENGL
" .   -g   experimental opengl engine! (better pow(2) res as 256x256)\n"
#endif
" .   -j   <javascript.js>  execute a javascript file\n"
" .   -p   <processing.pde> execute a processing script (experimental)\n"
" .\n";

static const char *short_options = "-hvD:gas:S:nj:p:cgf:F";
static const option long_options[]={{"scheduler",required_argument,nullptr,1000},
  {"gpu",required_argument,nullptr,1001},{"gpu-info",no_argument,nullptr,1002},
  {"record-vaapi",required_argument,nullptr,1003},{"record-frames",required_argument,nullptr,1004},
  {"record-device",required_argument,nullptr,1005},
  {"record-show",required_argument,nullptr,1006},{"pacing",required_argument,nullptr,1007},
  {nullptr,0,nullptr,0}};
freej_engine::SchedulerMode scheduler=freej_engine::SchedulerMode::live;
bool scheduler_selected=false,size_selected=false;
std::vector<std::string> input_files;
std::string recording_path,recording_device;
std::string live_record_path;
bool pacing_selected=false, deadline_pacing=false;
std::int64_t recording_frames=0;
bool recording_requested=false,recording_path_selected=false,recording_device_selected=false;

/* this is the global FreeJ context */
Context *freej = NULL;

// the runtime will open one screen by default
ViewPort *screen = NULL;
char screen_name[16];

int   debug_level = 0;
int   width = 400;
int   height = 300;
int   magn = 0;
std::string javascript; // script filename
char  processing[512]; // script filename

int fps = 25;

bool startstate = true;
bool gtkgui = false;

int audiomode = 0;
bool fullscreen = false;
bool opengl = false;

// Parse on a private argv before Context construction or legacy -j file checks.
// getopt consumes option arguments and respects --, so filenames cannot become
// GPU options. Leave the legacy parser and its behavior alone when absent.
static bool is_script_path(const char *path);
static std::optional<int> gpu_startup(int argc, char **argv) {
  using namespace freej_gpu;
  std::vector<char *> arguments(argv, argv + argc);
  arguments.push_back(nullptr);
  Mode mode = Mode::off;
  bool selected=false, info=false, seen=false, compatible=true, help_requested=false, version_requested=false, scheduler_seen=false;
  std::string screen_type="sdl", startup_scheduler="live", invalid;bool recording=false;
  std::string record_invalid;unsigned scripts=0,sources=0,sizes=0,rates=0;
  auto record_integer=[](std::string_view value,int &result) {
    auto parsed=std::from_chars(value.data(),value.data()+value.size(),result);
    return parsed.ec==std::errc{} && parsed.ptr==value.data()+value.size() && result>0;
  };
  const int saved_opterr=opterr;
  opterr=0; optind=0;
  for (;;) {
    const int before=optind ? optind : 1;
    const int code=getopt_long(argc,arguments.data(),short_options,long_options,nullptr);
    if (code == -1) break;
    const std::string token=arguments[before];
    if (code == 1001 || code == 1002) {
      seen=true;
      if ((code == 1001 && token != "--gpu" && !token.starts_with("--gpu=")) ||
          (code == 1002 && token != "--gpu-info")) {
        invalid="GPU options require their full names"; continue;
      }
      if (code == 1002) { info=true; continue; }
      if (selected) { invalid="--gpu may be selected only once"; continue; }
      selected=true;
      try { mode=parse_mode(optarg); }
      catch (const std::exception &failure) { invalid=failure.what(); }
    } else if(code>=1003 && code<=1005) {
      seen=true;recording=true;recording_requested=true;
      const std::string name=code==1003?"--record-vaapi":code==1004?"--record-frames":"--record-device";
      if(token!=name && !token.starts_with(name+"="))invalid="recording options require their full names";
      if(!*optarg)invalid="recording option values must not be empty";
    } else if (code == 1006 || code == 1007) {
      const std::string name=code==1006?"--record-show":"--pacing";
      if ((token!=name && !token.starts_with(name+"=")) || !*optarg) {
        fprintf(stderr,"Show startup: %s requires a value and its full name\n",name.c_str()); return 2;
      }
      if (code==1006) {
        if (!live_record_path.empty()) { fprintf(stderr,"Duplicate --record-show\n"); return 2; }
        live_record_path=optarg;
      } else {
        const std::string_view value=optarg;
        if (pacing_selected || (value!="deadline" && value!="legacy")) {
          fprintf(stderr,"Show startup: expected one --pacing deadline or legacy\n"); return 2;
        }
        pacing_selected=true;
        deadline_pacing=value=="deadline";
      }
    } else if (code == '?') {
      if (token.starts_with("--pacing") || token.starts_with("--record-show")) {
        fprintf(stderr,"Invalid live show option\n"); return 2;
      }
      if(token.starts_with("--record"))seen=true;
      if (token.starts_with("--gp")) seen=true;
      invalid="invalid option or missing argument";
    } else if (code == 'S') screen_type=optarg;
    else if (code == 1000) {
      startup_scheduler=optarg;
      if (scheduler_seen || (startup_scheduler != "live" && startup_scheduler != "timeline"))
        invalid="scheduler requires one live or timeline selection";
      scheduler_seen=true;
    }
    else if (code == 'g') compatible=false;
    else if(code=='s') {
      std::string_view value=optarg;auto split=value.find('x');int w=0,h=0;
      if(++sizes>1 || split==std::string_view::npos || !record_integer(value.substr(0,split),w) ||
         !record_integer(value.substr(split+1),h) || w>4096 || h>4096 || w%2 || h%2 ||
         std::uint64_t(w)*h*4>32*1024*1024)record_invalid="recording size requires one even WIDTHxHEIGHT within 4096 and 32 MiB";
    }
    else if(code=='f') {int value=0;if(++rates>1 || !record_integer(optarg,value) || value>1000)record_invalid="recording fps requires one integer 1..1000";}
    else if(code=='j')++scripts;
    else if(code==1) {if(is_script_path(optarg))++scripts;else ++sources;}
    else if(code=='p')record_invalid="processing scripts are unavailable for finite recording";
    else if (code == 'h') help_requested=true;
    else if (code == 'v') version_requested=true;
  }
  optind=0; opterr=saved_opterr;
  if ((!live_record_path.empty() || pacing_selected) &&
      (!invalid.empty() || recording || startup_scheduler!="live" || scripts!=1 || sources || screen_type!="sdl" ||
       !compatible || (!live_record_path.empty() && selected && mode!=Mode::off))) {
    fprintf(stderr,"Show startup: use one -j show with the live SDL viewport and CPU recording\n");
    return 2;
  }
  if (!seen) return std::nullopt;
  if (!invalid.empty()) {
    fprintf(stderr,"GPU startup: %s\n",invalid.c_str()); return 2;
  }
  if (help_requested) { fprintf(stdout,"%s",help); return 0; }
  if (version_requested) { fprintf(stdout,"%s %s\n",PACKAGE,VERSION); return 0; }
  if(recording && (scripts>1 || (scripts==0 && sources==0)))record_invalid="recording requires one show script or at least one source; duplicate scripts are unsupported";
  if(recording && !record_invalid.empty()) {fprintf(stderr,"GPU startup: %s\n",record_invalid.c_str());return 2;}
  if (info && !selected) mode=Mode::automatic;
  compatible=compatible && screen_type == "sdl" && startup_scheduler == "live";
  if(recording && (!selected || mode!=Mode::vulkan || info || !compatible || !FREEJ_GPU_CLI_RECORDING)) {
    fprintf(stderr,"GPU startup: VA-API recording requires native live --gpu vulkan and a supported Linux compatibility build\n");return 2;
  }
  constexpr bool compiled=FREEJ_GPU_CLI_VULKAN;
  Observation observation;
#if FREEJ_GPU_CLI_VULKAN
  if (mode != Mode::off && compatible) observation=probe(mode).observation;
#endif
  auto decision=select(mode,compiled,compatible,info,observation);
#if FREEJ_GPU_CLI_VULKAN
  const bool headless=observation.video_driver=="offscreen" || observation.video_driver=="dummy";
  if(!info && !headless && mode==Mode::vulkan && decision.available && observation.draw_verified) {
    enable_live();decision.status=0;decision.reason="live-opt-in";
  }
  if(!info && !headless && mode==Mode::automatic && decision.available) {
    enable_qualified_live(observation);decision.reason="qualified-benefit";
  }
#endif
  fprintf(stderr,"%s\n",describe(mode,compiled,observation,decision).c_str());
  if (info || decision.status) return decision.status;
  return std::nullopt;
}

static bool is_script_path(const char *path) {
  const char *extension = strrchr(path, '.');
  return extension && (strcasecmp(extension, ".js") == 0 || strcasecmp(extension, ".freej") == 0);
}

// Reuse the live parser's grammar, without opening inputs, changing argv or
// selecting GPU/recording state. Attached/clustered -j arguments and positional
// scripts have exactly the same ownership as in cmdline(). Only enabled stats
// use this preflight; the normal startup parser still owns command behavior.
static int edit_argument(int argc,char **argv) {
  for (int i=1;i<argc;++i) {
    const std::string_view arg=argv[i];
    if (arg=="edit") return i;
    if (arg=="--gpu") ++i;
    else if (!arg.starts_with("--gpu=")) break;
  }
  return 0;
}

static void protect_diagnostic_paths(int argc, char **argv, const std::filesystem::path &destination) {
  using namespace freej_engine::observation;
  if (edit_argument(argc,argv)) {
    protect_command_paths(argc, argv, destination);
    return;
  }
  std::vector<char *> arguments(argv, argv + argc);
  arguments.push_back(nullptr);
  struct Restore {
    int errors = opterr, option = optopt;
    char *argument = optarg;
    ~Restore() { optind = 0; opterr = errors; optopt = option; optarg = argument; }
  } restore;
  opterr = 0; optind = 0;
  for (;;) {
    const int code = getopt_long(argc, arguments.data(), short_options, long_options, nullptr);
    if (code == -1) break;
    if (code == 'j' || code == 'p' || code == 1003 || code == 1006 || (code == 1 && is_script_path(optarg)))
      protect_path(destination, optarg);
  }
#ifdef HAVE_DARWIN
  for (; optind < argc; ++optind)
    if (is_script_path(arguments[optind])) protect_path(destination, arguments[optind]);
#endif
}

void cmdline(int argc, char **argv) {
  int res;
  FILE *fd; // tmp fd for checks

  /* initializing defaults */
  javascript.clear();
  processing[0]            = 0;

  debug_level              = 0;

  // default screen
  snprintf(screen_name, 16, "sdl");

  const auto add_input = [](const char *path) {
    if (is_script_path(path))
      javascript = path;
    else
      input_files.emplace_back(path);
  };

  do {
//    res = getopt_long (argc, argv, short_options); TODO getopt_long
    res = getopt_long(argc, argv, short_options,long_options,nullptr);
    switch(res) {
    case 1001: case 1002: case 1006: case 1007: // Already validated before runtime setup.
      break;
    case 1003:
      if(recording_path_selected || !*optarg)throw std::runtime_error("record destination requires one nonempty path");
      recording_path_selected=true;recording_path=optarg;break;
    case 1004: {
      char *end=nullptr;errno=0;auto value=strtoll(optarg,&end,10);
      if(recording_frames || errno || !end || *end || value<=0 || value>1000000)throw std::runtime_error("record frames requires one integer 1..1000000");
      recording_frames=value;break;
    }
    case 1005:
      if(recording_device_selected || !*optarg)throw std::runtime_error("record device requires one nonempty path");
      recording_device_selected=true;recording_device=optarg;break;
    case 1000:
      if (scheduler_selected) throw freej_edit::Error("invalid_request","/scheduler","scheduler may be selected only once at startup");
      scheduler=freej_engine::parse_scheduler(optarg); scheduler_selected=true;
      break;
    case 'h':
      fprintf(stdout, "%s", help);
      fprintf(stdout,
" .  Layers available:\n"
" .   you can specify any number of files or devices to be loaded,\n"
" .   this binary is compiled to support the following layer formats:\n");
      fprintf(stdout, "%s", freej->layers_description);
      fprintf(stdout, " .  Screens available:\n");
      fprintf(stdout, "%s", freej->screens_description);
      exit(freej_engine::observation::before_exit(0, "help"));
      break;
    case 'v':
      fprintf(stderr,"\n");
      exit(freej_engine::observation::before_exit(0, "version"));
      break;
    case 'D':
      debug_level = atoi(optarg);
      if(debug_level>3) {
	warning("debug verbosity ranges from 1 to 3\n");
	debug_level = 3;
      }
      break;

    case 's':
      size_selected=true;
      sscanf(optarg,"%ux%u",&width,&height);
//      freej.screen->resize(width,height);
      /* what the fuck ???
      if(width<320) {
	error("display width can't be smaller than 400 pixels");
	width = 320;
      }
      if(height<240) {
	error("display height can't be smaller than 300 pixels");
	width = 240;
      }
      */
      break;
    case 'S':
      snprintf(screen_name, 16, "%s", optarg);
      break;

    case 'a':
      audiomode = 1;
      break;

    case 'm':
      sscanf(optarg,"%u",&magn);
      magn -= 1;
      magn = (magn>3) ? 3 : (magn<1) ? 0 : magn;
      break;

    case 'n':
      startstate = false;
      break;

    case 'c': // Accepted for existing commands.
      break;

     case 'f':
      sscanf (optarg, "%u", &fps);
      break;

    case 'F':
      fullscreen = true;
//      freej.screen->fullscreen();
      break;

   case 'j':
      fd = fopen(optarg,"r");
      if(!fd) {
	if(recording_requested || pacing_selected || !live_record_path.empty()) throw std::runtime_error("recording show script could not be opened");
	error("can't open JS file '%s': %s", optarg, strerror(errno));
	error("missing script, fatal error.");
	exit(freej_engine::observation::before_exit(0, "missing-script"));
      }
      else {
	javascript = optarg;
	fclose(fd);
      }
      break;

   case 'p':
      fd = fopen(optarg,"r");
      if(!fd) {
	error("processing script file not found '%s': %s", optarg, strerror(errno));
      } else {
	snprintf(processing,512,"%s",optarg);
	fclose(fd);
      }
      break;

#ifdef WITH_OPENGL
    case 'g':
      opengl = true;
      break;
#endif

      
    case '?':
      if (optopt==1000) throw freej_edit::Error("invalid_request","/scheduler","scheduler requires live or timeline");
      warning("unrecognized option: %s",optarg);
      break;

    case 1:
      add_input(optarg);
      break;

    default:
      // act("received commandline parser code %i with optarg %s",res,optarg);
      break;
    }
  } while (res != -1);

#ifdef HAVE_DARWIN
  for (; optind < argc; ++optind)
    add_input(argv[optind]);
#endif
}


/* ===================================== */

// scandir selection for .js or .freej
#if defined (HAVE_DARWIN) || defined (HAVE_FREEBSD)
int script_selector(struct dirent *dir)
#else
int script_selector(const struct dirent *dir) 
#endif
{
  return is_script_path(dir->d_name);
}


// load all default scripts in $DATADIR/freej and ~/.freej
int scripts(char *path) {
  char *dir;
  struct dirent **filelist;
  int found;

  dir = strtok(path,":");
  do {
    found = scandir(dir,&filelist,script_selector,alphasort);
    if(found<0) {
      error("loading default scripts: scandir error: %s", strerror(errno));
      return(-1);
    }
    /* .so files found, check if they are plugins */
    while(found--) {
      char temp[256];
      snprintf(temp,255,"%s/%s",dir,filelist[found]->d_name);
      // if it exist is a default one: source it
      freej->open_script(temp);
    }
  } while(( dir = strtok(NULL,":") ));

  return 1;
}
//[js]

// SDL cannot dispatch a quit event while the main thread is inside a show.
static std::jthread watch_live_interrupt(Context &context) {
  return std::jthread([&context](std::stop_token stop) {
    while (!stop.stop_requested()) {
      if (freej_engine::InterruptSignal::requested()) {
        context.quit = true;
        if (context.js)
          context.js->stop();
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  });
}

static int live_main(int argc,char **argv,const std::string *rehearsal_script=nullptr) {
  if (const auto status=gpu_startup(argc,argv)) return *status;
  std::optional<freej_engine::InterruptSignal> interrupt;
  std::vector<std::unique_ptr<Layer>> command_line_layers;
  std::unique_ptr<Context> context;
  bool gpu_show_failed=false;
  try {
    interrupt.emplace(recording_requested);
    context = std::make_unique<Context>();
    freej = context.get();
  } catch (const std::exception& failure) {
    error("%s", failure.what());
    return 1;
  }

  notice("%s version %s   free the veejay",PACKAGE,VERSION);
  act("FreeJ video mixer :: %s", PACKAGE_URL);
  act("Copyright (C) 2001-2026 by Dyne.org foundation");
  act("Designed, written and maintained by Denis Roio <jaromil@dyne.org>");
  act("----------------------------------------------");

  std::shared_ptr<const freej_edit::Project> timeline_project;
  try {
    cmdline(argc,argv);
    if(recording_requested && (!recording_path_selected || !recording_frames || processing[0] || !startstate))
      throw std::runtime_error("recording requires both --record-vaapi FILE.mkv and --record-frames N");
    if (freej_engine::InterruptSignal::requested()) return 130;
    if (scheduler==freej_engine::SchedulerMode::timeline) {
      if (input_files.size()!=1 || processing[0])
        throw freej_edit::Error("unavailable_capability","/input","timeline playback requires exactly one local movie; live shows/devices require live scheduler");
      auto project=std::make_shared<freej_edit::Project>(freej_edit::movie_project(input_files.front(),freej_edit::Rational(fps)));
      if (size_selected && (width!=project->width || height!=project->height))
        throw freej_edit::Error("unavailable_capability","/canvas","timeline playback currently requires the movie's native dimensions");
      width=project->width; height=project->height; timeline_project=std::move(project);
    }
  } catch (const std::exception &failure) {
    if (freej_engine::InterruptSignal::requested()) return 130;
    error("Scheduler startup: %s",failure.what());
    return 2;
  }
  if (freej_engine::InterruptSignal::requested()) return 130;
  set_debug(debug_level);
  notice("Scheduler: %s",freej_engine::scheduler_name(scheduler));

  ViewPort *viewport = freej->script_screen(screen_name);
  if (!viewport) {
    error("Could not create viewport backend '%s'", screen_name);
    return 1;
  }
  if (!viewport->init(width, height, 32) || !freej->add_screen(viewport)) {
#if FREEJ_GPU_CLI_VULKAN
    if(freej_gpu::live_failed())return 2;
#endif
    return 1;
  }
  std::shared_ptr<freej_engine::LiveShow> live;
  if (!live_record_path.empty() || deadline_pacing) {
    try {
      if (!dynamic_cast<SdlScreen *>(viewport)) throw std::runtime_error("live show requires SDL");
      live=std::make_shared<freej_engine::LiveShow>();
      if (!live_record_path.empty())
        live->recording=std::make_unique<freej_show::LiveRecording>(live_record_path);
      live->deadline=deadline_pacing;
      freej_engine::FrameAccess::live_show(*viewport)=live;
    } catch (const std::exception &failure) {
      error("Live show: %s",failure.what());
      return 2;
    }
  }
  bool live_failed=false;
  screen = viewport;
  if (fullscreen) screen->fullscreen();

#if FREEJ_GPU_CLI_RECORDING
  if(recording_requested) {
    int status=0;
    {
      auto watcher=watch_live_interrupt(*freej);
      try {
        freej_gpu::RecordingFileOptions options;options.destination=recording_path;options.device=recording_device;
#ifdef FREEJ_RECORDING_SOFTWARE_FIXTURE
        options.test_encoder="ffv1";
        if(const auto *fault=getenv("FREEJ_RECORDING_TEST_FAULT"))options.test_fault=fault;
#endif
        freej_gpu::record_show_setup(*freej,std::move(options),recording_frames,fps,javascript,input_files);
      }catch(const std::exception &failure) {error("Recording: %s",failure.what());status=2;}
    }
    fflush(stdout);context.reset();freej=nullptr;command_line_layers.clear();
#ifdef WITH_AUDIO
    PipeWireClient::PackUpAndGoHome();
#endif
    return freej_engine::InterruptSignal::requested()?130:status;
  }
#endif

  if (scheduler==freej_engine::SchedulerMode::timeline) {
    int status=0;
    try {
      freej_engine::PlaybackSession playback(std::move(context),scheduler,timeline_project);
      auto watcher = watch_live_interrupt(*freej);
      if (!freej_engine::InterruptSignal::requested())
        freej->config_check("keyboard.js");
      if (!freej->quit && !javascript.empty()) {
        freej->interactive=false; freej->open_script(javascript.data()); freej->interactive=true;
      }
      freej->fps.set(fps);
      freej->pause=!startstate;
      while (!freej->quit) playback.cafudda();
      fflush(stdout);
    } catch (const std::exception &failure) {
      error("Timeline playback: %s",failure.what()); status=2;
    }
    freej=nullptr;
#ifdef WITH_AUDIO
    PipeWireClient::PackUpAndGoHome();
#endif
    return freej_engine::InterruptSignal::requested() ? 130 : status;
  }

  {
    auto watcher = watch_live_interrupt(*freej);
    if (!freej_engine::InterruptSignal::requested())
      freej->config_check("keyboard.js");

    freej->show_fps_num=fps;
    freej->fps.set(fps);
    if (!freej->quit && (rehearsal_script || !javascript.empty())) {
      std::string script=rehearsal_script ? *rehearsal_script : javascript;
      freej->interactive = false;
      if (!freej->open_script(script.data()) && live) {
        live_failed=true;
        freej->quit=true;
      }
      freej->interactive = true;
    }

    if (!freej->quit && processing[0]) {
      freej->interactive = false;
      char command[1024];
      snprintf(command,sizeof(command),"include(\"processing.js\");script = read_file(\"%s\");Processing(script);",processing);
      freej->js->parse(command);
      freej->interactive = true;
    }

    freej->start_running = startstate;
    for (auto &path : input_files) {
      if (freej->quit) break;
      func("creating layer for file %s", path.c_str());
      std::unique_ptr<Layer> layer(freej->open(path.data()));
      if (layer && freej->screen && freej->screen->add_layer(layer.get())) {
        layer->fps.set(fps);
        if (!startstate)
          layer->active = false;
        if (layer->start() == 0)
          command_line_layers.push_back(std::move(layer));
        else
          freej->screen->rem_layer(layer.get());
      }
    }

    try {
      while (!freej->quit) { freej->cafudda(1.0); freej_engine::observation::returned(); }
    } catch (const std::exception &failure) {
      error("Live show: %s",failure.what());
      live_failed=true;
      gpu_show_failed=std::string(failure.what()).starts_with("GPU live");
    }
  }

  if (live && live->recording && !live_failed && !freej_engine::InterruptSignal::requested()) {
    try { live->recording->finish(); }
    catch (const std::exception &failure) { error("Live recording: %s",failure.what()); live_failed=true; }
  }
  fflush(stdout);
  context.reset();
  freej=nullptr;
  command_line_layers.clear();
#ifdef WITH_AUDIO
  PipeWireClient::PackUpAndGoHome();
#endif
#if FREEJ_GPU_CLI_VULKAN
  gpu_show_failed=gpu_show_failed || freej_gpu::live_failed();
#endif
  if (freej_engine::InterruptSignal::requested()) return 130;
  if (gpu_show_failed || (live && live_failed)) return 2;
  return live && live->recording ? 0 : 1;
}

static int main_impl(int argc,char **argv) {
  const int editor=edit_argument(argc,argv);
  if (!editor) return live_main(argc,argv);
  freej_edit::EditorGpuOptions gpu;
#if FREEJ_GPU_CLI_VULKAN
  gpu.file.factory=freej_gpu::create_editor_export;
  gpu.review.factory=freej_gpu::create_editor_review;
#endif
  if (editor>1) {
    const std::string_view option=argv[1];
    const bool separate=option=="--gpu";
    if (editor!=(separate ? 3 : 2)) {
      fprintf(stderr,"GPU startup: duplicate --gpu\n");
      return 2;
    }
    const char *value=separate ? argv[2] : argv[1]+6;
    try { freej_gpu::parse_mode(value); }
    catch (const std::invalid_argument &error) {
      fprintf(stderr,"GPU startup: %s\n",error.what());
      return 2;
    }
    gpu.file.mode=*freej_edit::parse_editor_gpu(value);
    gpu.review.mode=gpu.file.mode;
  }
  return freej_edit::cli(argc-editor,argv+editor,[](const std::string &show) {
    VideoEncoder::set_rehearsal_mode(true);
    char program[]="freej";
    char *arguments[]{program,nullptr};
    // Forward the validated path without the legacy -j filename buffer.
    return live_main(1,arguments,&show);
  },gpu);
}

int main(int argc,char **argv) {
  return freej_engine::observation::cli(argc, argv, [&] { return main_impl(argc, argv); },
#if FREEJ_GPU_CLI_VULKAN
    "unverified"
#else
    "cpu-fallback-compiled-out"
#endif
#ifdef FREEJ_DIAGNOSTICS_TESTING
    , freej_engine::observation::testing_clock
#else
    , nullptr
#endif
    , protect_diagnostic_paths
  );
}
