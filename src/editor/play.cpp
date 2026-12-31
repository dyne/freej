#include "play.h"
#include "play_profile.h"
#include "play_progress.h"
#include "preview_index.h"
#include "mix.h"
#include "render.h"
#include "review_notes.h"
#include "project_yaml.h"
#include "play_gpu.h"
#include "../engine/interrupt_watcher.h"
#ifdef _WIN32
#include "../windows/presenter.h"
#include "../gpu/editor_review.h"
#endif
#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <algorithm>
#include <charconv>
#include <chrono>
#include <iostream>
#include <optional>
#include <string_view>
#include <utility>

namespace freej_edit {
namespace {
using namespace freej_engine;
using Clock = std::chrono::steady_clock;

Rational parse_time(const std::string &text) {
  if (text.size()!=8 || text[2]!=':' || text[5]!=':' ||
      text.find_first_not_of("0123456789:")!=std::string::npos ||
      text.find(':',6)!=std::string::npos || std::count(text.begin(),text.end(),':')!=2 ||
      text[3]>'5' || text[6]>'5')
    throw Error("invalid_request","/time","expected HH:MM:SS");
  return Rational(std::stoi(text.substr(0,2))*3600+std::stoi(text.substr(3,2))*60+std::stoi(text.substr(6)));
}

std::string timecode(Rational t) {
  auto ms=t*Rational(1000);
  long long value=ms.num/ms.den;
  char out[48];
  std::snprintf(out,sizeof(out),"%s%02lld:%02lld:%02lld.%03lld",value<0?"-":"",
      std::abs(value/3600000),std::abs(value/60000)%60,std::abs(value/1000)%60,std::abs(value%1000));
  return out;
}

void check(bool ok,const char *operation) {
  if (!ok) throw Error("playback_error","/play",std::string(operation)+": "+SDL_GetError());
}

template<typename T,void (*destroy)(T *)>
using Handle=std::unique_ptr<T,decltype(destroy)>;

struct NoteDraft {
  Json position;
  std::string text, composition, error;
  std::size_t caret=0;

  std::size_t previous() const {
    auto index=caret;
    if (index) {
      do { --index; } while (index && (std::uint8_t(text[index])&0xc0)==0x80);
    }
    return index;
  }
  std::size_t next() const {
    auto index=caret;
    if (index<text.size()) {
      do { ++index; } while (index<text.size() && (std::uint8_t(text[index])&0xc0)==0x80);
    }
    return index;
  }
  void insert(std::string_view input) {
    if (input.size()>review_note_text_limit-text.size()) {
      error="Note is limited to 4096 UTF-8 bytes";
      return;
    }
    text.insert(caret,input);
    caret+=input.size();
    composition.clear();
    error.clear();
  }
  void edit(SDL_Keycode key) {
    switch (key) {
      case SDLK_LEFT: caret=previous(); break;
      case SDLK_RIGHT: caret=next(); break;
      case SDLK_HOME: caret=0; break;
      case SDLK_END: caret=text.size(); break;
      case SDLK_BACKSPACE: {
        const auto start=previous();
        text.erase(start,caret-start);
        caret=start;
        error.clear();
        break;
      }
      case SDLK_DELETE: text.erase(caret,next()-caret); error.clear(); break;
    }
  }
};

struct NoteFont {
  bool initialized=TTF_Init();
  Handle<TTF_Font,TTF_CloseFont> font{nullptr,TTF_CloseFont};

  explicit NoteFont(const SequenceLayout &layout) {
    if (!initialized) return;
    if (const auto *base=SDL_GetBasePath()) {
      const auto path=std::filesystem::path(base)/FREEJ_EDITOR_FONT;
      font.reset(TTF_OpenFont(path.string().c_str(),15));
    }
    if (!font) font.reset(TTF_OpenFont("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",15));
    if (!font && !layout.titles.empty()) font.reset(TTF_OpenFont(layout.titles.front().font.c_str(),15));
  }
  ~NoteFont() {
    font.reset();
    if (initialized) TTF_Quit();
  }
};

constexpr SDL_Color review_ink{242,246,251,255};
constexpr SDL_Color review_focus{139,217,207,255};

struct ReturnedNote {
  std::size_t layout;
  std::int64_t frame;
  std::string heading,original,source,comment;
};

std::string visible_prefix(const std::string &text,std::size_t limit) {
  if (text.size()<=limit) return text;
  auto end=limit-3;
  while (end && (std::uint8_t(text[end])&0xc0)==0x80) --end;
  return text.substr(0,end)+"...";
}

enum class ReviewControl { none, layout, note, approve, reload };
enum class ApprovalControl { none, confirm, cancel };

// Audio has an independent lifetime: failure to acquire the default output
// must not prevent validation or video presentation. A successful stream stays
// paused until the player has prepared and anchored its first picture.
struct AudioOutput {
  Handle<SDL_AudioStream,SDL_DestroyAudioStream> stream{nullptr,SDL_DestroyAudioStream};
  bool initialized=false,failed_episode=false;

  ~AudioOutput() {
    stream.reset();
    if (initialized) SDL_QuitSubSystem(SDL_INIT_AUDIO);
  }
  void swap(AudioOutput &other) noexcept {
    stream.swap(other.stream);
    std::swap(initialized,other.initialized);
    std::swap(failed_episode,other.failed_episode);
  }
  Handle<SDL_AudioStream,SDL_DestroyAudioStream> open(int channels,int rate) {
    PlayProgress::Phase opening("opening audio output");
    auto *profile=PlayProfile::active;
    PlayTimer timer(profile ? &profile->device_open_ms : nullptr);
    Handle<SDL_AudioStream,SDL_DestroyAudioStream> candidate{nullptr,SDL_DestroyAudioStream};
    const char *operation="initialize audio output";
    if (initialized || (initialized=SDL_InitSubSystem(SDL_INIT_AUDIO))) {
      operation="open default audio output";
      SDL_AudioSpec spec{SDL_AUDIO_F32,channels,rate};
      candidate.reset(SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,&spec,nullptr,nullptr));
    }
    if (candidate) {
      failed_episode=false;
    } else {
      const std::string reason=SDL_GetError();
      const auto *driver=SDL_GetCurrentAudioDriver();
      if (!failed_episode) {
        PlayDiagnostics::print("FreeJ warning: cannot %s (%s; backend %s). Playing without sound. "
            "Check the default audio device and SDL_AUDIO_DRIVER, then reload (R) to retry.",
            operation,reason.c_str(),driver ? driver : "unavailable");
      }
      failed_episode=true;
      if (initialized && !stream) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        initialized=false;
      }
    }
    return candidate;
  }
};

struct ApprovalPrompt {
  std::string layout,revision;
  bool confirm_focused=true;
  ApprovalControl pressed=ApprovalControl::none;
};

struct Devices {
  Handle<SDL_Window,SDL_DestroyWindow> window{nullptr,SDL_DestroyWindow};
  Handle<SDL_Surface,SDL_DestroySurface> ui{nullptr,SDL_DestroySurface};
  Handle<SDL_Renderer,SDL_DestroyRenderer> renderer{nullptr,SDL_DestroyRenderer};
  Handle<SDL_Texture,SDL_DestroyTexture> texture{nullptr,SDL_DestroyTexture};
  std::unique_ptr<ReviewGpu> gpu;
  float font_scale=1;
  std::uint64_t composite_uploads=0;
  ReviewGpu::Present gpu_state=ReviewGpu::Present::submitted;
  const char *gpu_failure_reason="review-submit";
  bool gpu_prepared=false,presentation_failed=false;
  AudioOutput &output;
  Handle<SDL_AudioStream,SDL_DestroyAudioStream> &audio;
  std::string name_line,sequence_line,source_line,title,review_status;
  bool named,switchable,proposal;
  bool hovered=false,paused=false;
  ReviewControl focused=ReviewControl::none,pressed=ReviewControl::none;
  bool show_returned_note=false;
  std::optional<NoteDraft> draft;
  std::optional<ApprovalPrompt> approval;
  std::optional<NoteFont> note_font;
  std::optional<ReturnedNote> returned_note;
  int width=0,height=0;
  int footer,min_width;
  SDL_FRect switch_button{},note_button{},approve_button{},reload_button{},save_button{},confirm_button{},cancel_button{};

  Devices(const Project &p,const SequenceLayout &layout,bool proposed,AudioOutput &audio_output,std::string gpu_mode,float ui_scale)
    :output(audio_output),audio(output.stream),named(!layout.id.empty()),switchable(p.layouts.size()>1),proposal(proposed),footer((named ? 72 : 40)+(proposal ? 24 : 0)),
      min_width(switchable ? 460 : named ? 360 : 190) {
    font_scale=ui_scale;
    SDL_Rect desktop{};
    check(SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(),&desktop),"get desktop dimensions");
    const double scale=std::min({1.,desktop.w*0.9/layout.width,(desktop.h*0.9-footer)/layout.height});
    window.reset(SDL_CreateWindow("FreeJ",std::max(min_width,int(layout.width*scale)),
                                  std::max(1,int(layout.height*scale))+footer,SDL_WINDOW_RESIZABLE));
    check(bool(window),"open review window");
    if (named) set_note_window_minimum(false);
#ifdef _WIN32
    const auto display=freej_windows::selected_display();
    gpu_mode="off";
#ifdef FREEJ_GPU_REVIEW
    if(display=="vulkan") {
      freej_gpu::install_editor_review();
      gpu_mode=display;
    }
#endif
#endif
    if(gpu_mode!="off") {
      if(!review_gpu_factory && gpu_mode=="vulkan")throw Error("unavailable_capability","/gpu","editor GPU vulkan compiled out");
      bool eligible=std::strcmp(sequence_preview_reason(p,layout),"none")==0;
      gpu=select_review_gpu(window.get(),gpu_mode,eligible);
      if(!eligible) {gpu.reset();PlayDiagnostics::print("review_gpu fallback=editor-ineligible");}
      else if(!review_gpu_factory)PlayDiagnostics::print("review_gpu fallback=compiled-out");
      else if(gpu_mode=="auto")PlayDiagnostics::print("review_gpu fallback=qualification-unknown");
    }
    if(!gpu) {
#ifdef _WIN32
      renderer.reset(freej_windows::create_display(window.get(),display));
      if (!renderer) renderer.reset(SDL_CreateRenderer(window.get(),"software"));
#else
      renderer.reset(SDL_CreateRenderer(window.get(),nullptr));
#endif
      check(bool(renderer),"create renderer");
    }
#ifdef _WIN32
    if (!freej_windows::display_driver.empty())
      std::cerr << "FreeJ display=" << (gpu ? "vulkan" : SDL_GetRendererName(renderer.get()))
                << " composition=" << (gpu ? "vulkan" : "cpu") << '\n';
#endif
  }
  ~Devices() {
    if(PlayProfile::active)PlayDiagnostics::print("review_present full_composite_uploads=%llu",(unsigned long long)composite_uploads);
    gpu.reset();
  }
  void use_cpu(const char *reason) {
    if(!gpu)return;
    texture.reset();renderer.reset();ui.reset();gpu.reset();
    width=height=0;
    renderer.reset(SDL_CreateRenderer(window.get(),nullptr));
    check(bool(renderer),"restore CPU review renderer");
    gpu_state=ReviewGpu::Present::submitted;
    presentation_failed=false;gpu_prepared=false;
    PlayDiagnostics::print("review_gpu fallback=%s",reason);
  }
  ReviewGpu::Present prepare_ui() {
    int w,h;
    if(!SDL_GetWindowSizeInPixels(window.get(),&w,&h))return ReviewGpu::Present::failed;
    if(w<1 || h<1)return ReviewGpu::Present::deferred;
    if(w>8192 || h>8192 || std::uint64_t(w)*h*4>64*1024*1024)return ReviewGpu::Present::failed;
    if(ui && ui->w==w && ui->h==h)return ReviewGpu::Present::submitted;
    // Keep the accepted UI alive until both replacements exist. Allocation
    // failure follows the same immutable-picture fallback as a failed submit.
    Handle<SDL_Surface,SDL_DestroySurface> surface{SDL_CreateSurface(w,h,SDL_PIXELFORMAT_RGBA32),SDL_DestroySurface};
    if(!surface)return ReviewGpu::Present::failed;
    Handle<SDL_Renderer,SDL_DestroyRenderer> next{SDL_CreateSoftwareRenderer(surface.get()),SDL_DestroyRenderer};
    if(!next)return ReviewGpu::Present::failed;
    renderer.reset();ui=std::move(surface);renderer=std::move(next);
    return ReviewGpu::Present::submitted;
  }
  void set_note_window_minimum(bool editing) {
    const auto min_w=int((editing ? std::max(min_width,240) : (named ? min_width : 0))*font_scale);
    const auto min_h=int((editing ? footer+136 : (named ? footer+32 : 0))*font_scale);
    check(SDL_SetWindowMinimumSize(window.get(),min_w,min_h),"set review window minimum size");
  }
  void show(const Frame &picture,const std::string &label,const std::string &name,
      std::string sequence,std::string source,bool is_paused,bool show_note,std::string status={}) {
    name_line=name;
    sequence_line=std::move(sequence);
    source_line=std::move(source);
    title=label;
    paused=is_paused;
    show_returned_note=show_note;
    review_status=std::move(status);
    if (!paused && focused!=ReviewControl::layout && focused!=ReviewControl::reload) focused=ReviewControl::none;
    if (!gpu && (width!=int(picture.layout.width) || height!=int(picture.layout.height))) {
      width=int(picture.layout.width);
      height=int(picture.layout.height);
      texture.reset(SDL_CreateTexture(renderer.get(),SDL_PIXELFORMAT_ARGB8888,SDL_TEXTUREACCESS_STREAMING,width,height));
      check(bool(texture),"create preview texture");
    }
    if(!gpu){check(SDL_UpdateTexture(texture.get(),nullptr,picture.pixels.data(),picture.layout.stride_bytes),"upload composite");++composite_uploads;}
    refresh();
  }
  void refresh() {
    redraw();
    if(gpu && gpu_state!=ReviewGpu::Present::submitted)return;
    auto label=title;
    if (show_returned_note) label+=" | "+returned_note->heading+" | "+returned_note->original+" | "+returned_note->source;
    if (draft) label+=draft->error.empty() ? " | Add note" : " | Add note | "+draft->error;
    else if (approval) label+=" | Approve "+approval->layout+" | Revision "+approval->revision+" | Confirm approval";
    else if (!review_status.empty()) label+=" | "+review_status;
    check(SDL_SetWindowTitle(window.get(),label.c_str()),"set review timecode");
  }
  void color(SDL_Color color) {
    check(SDL_SetRenderDrawColor(renderer.get(),color.r,color.g,color.b,color.a),"set review color");
  }
  void text(float x,float y,float scale,const std::string &value) {
    auto *r=renderer.get();
    check(SDL_SetRenderScale(r,scale*font_scale,scale*font_scale) && SDL_RenderDebugText(r,x/scale,y/scale,value.c_str())
        && SDL_SetRenderScale(r,font_scale,font_scale),"draw review text");
  }
  void draw_layout_footer(int w,float area) {
    auto *r=renderer.get();
    const SDL_FRect panel{0,area,float(w),float(footer)};
    check(SDL_SetRenderDrawColor(r,21,31,43,255) && SDL_RenderFillRect(r,&panel),"draw review footer");
    constexpr float button_width=194;
    switch_button={w-button_width-12,area+20,button_width,32};
    const auto columns=std::size_t(std::max(4.f,((switchable || paused ? switch_button.x : w)-24)/12));
    const auto name=name_line.size()<=columns ? name_line : name_line.substr(0,columns-3)+"...";
    check(SDL_SetRenderDrawColor(r,242,246,251,255),"set review text color");
    text(12,area+9,1.5f,name);
    text(12,area+31,1.25f,sequence_line);
    text(12,area+50,1.25f,source_line);
    if (!switchable) return;
    const auto fill=pressed==ReviewControl::layout ? SDL_Color{58,87,98,255} :
        hovered ? SDL_Color{45,67,81,255} : SDL_Color{36,52,66,255};
    check(SDL_SetRenderDrawColor(r,fill.r,fill.g,fill.b,fill.a) && SDL_RenderFillRect(r,&switch_button),
        "draw layout switch");
    const auto border=focused==ReviewControl::layout ? review_focus : SDL_Color{104,127,144,255};
    check(SDL_SetRenderDrawColor(r,border.r,border.g,border.b,border.a) && SDL_RenderRect(r,&switch_button),
        "draw layout switch border");
    if (focused==ReviewControl::layout) {
      const SDL_FRect focus{switch_button.x-3,switch_button.y-3,switch_button.w+6,switch_button.h+6};
      check(SDL_RenderRect(r,&focus),"draw keyboard focus");
    }
    check(SDL_SetRenderDrawColor(r,242,246,251,255),"set layout switch text color");
    text(switch_button.x+12,switch_button.y+11,1.25f,"Switch layout (L)");
  }
  bool hits_switch(SDL_Event event) const {
    return switchable && hits(event,switch_button);
  }
  ReviewControl control_at(const SDL_Event &event) const {
    if (named && hits(event,reload_button)) return ReviewControl::reload;
    if (hits_switch(event)) return ReviewControl::layout;
    if (!proposal && paused && hits(event,note_button)) return ReviewControl::note;
    if (!proposal && paused && named && hits(event,approve_button)) return ReviewControl::approve;
    return ReviewControl::none;
  }
  ApprovalControl approval_control_at(const SDL_Event &event) const {
    if (hits(event,confirm_button)) return ApprovalControl::confirm;
    if (hits(event,cancel_button)) return ApprovalControl::cancel;
    return ApprovalControl::none;
  }
  bool hits(SDL_Event event,const SDL_FRect &button) const {
    int ww,wh,pw,ph;
    check(SDL_GetWindowSize(window.get(),&ww,&wh) && SDL_GetWindowSizeInPixels(window.get(),&pw,&ph),"read pointer dimensions");
    const float sx=float(pw)/ww/font_scale,sy=float(ph)/wh/font_scale;
    if(event.type==SDL_EVENT_MOUSE_MOTION){event.motion.x*=sx;event.motion.y*=sy;}
    else {event.button.x*=sx;event.button.y*=sy;}
    const SDL_FPoint point=event.type==SDL_EVENT_MOUSE_MOTION ? SDL_FPoint{event.motion.x,event.motion.y} :
        SDL_FPoint{event.button.x,event.button.y};
    return SDL_PointInRectFloat(&point,&button);
  }
  void button(const SDL_FRect &rect,const std::string &label,bool focus=false) {
    auto *r=renderer.get();
    color({36,52,66,255});
    check(SDL_RenderFillRect(r,&rect),"draw review button");
    color(focus ? review_focus : SDL_Color{104,127,144,255});
    check(SDL_RenderRect(r,&rect),"draw review button border");
    color(review_ink);
    text(rect.x+8,rect.y+(rect.h-8)/2,1,label);
  }
  float note_text(const std::string &value,std::size_t caret,const SDL_Rect &bounds) {
    auto *r=renderer.get();
    if (value.empty()) return float(bounds.x);
    auto *font=note_font->font.get();
    if (font) {
      const auto prefix=value.substr(0,caret);
      int prefix_width=0;
      if (!prefix.empty()) check(TTF_GetStringSize(font,prefix.data(),prefix.size(),&prefix_width,nullptr),"measure note caret");
      Handle<SDL_Surface,SDL_DestroySurface> glyphs{
        TTF_RenderText_Blended(font,value.data(),value.size(),review_ink),SDL_DestroySurface};
      check(bool(glyphs),"render note text");
      Handle<SDL_Texture,SDL_DestroyTexture> ink{SDL_CreateTextureFromSurface(r,glyphs.get()),SDL_DestroyTexture};
      const auto offset=std::max(0,prefix_width-bounds.w+2);
      const SDL_FRect dest{float(bounds.x-offset),float(bounds.y+(bounds.h-glyphs->h)/2),
          float(glyphs->w),float(glyphs->h)};
      check(ink && SDL_RenderTexture(r,ink.get(),nullptr,&dest),"draw note text");
      return float(bounds.x+prefix_width-offset);
    }
    std::string ascii;
    std::size_t before=0;
    const char *from=value.data();
    auto remaining=value.size();
    while (remaining) {
      if (value.size()-remaining<caret) ++before;
      auto code=SDL_StepUTF8(&from,&remaining);
      ascii+=code>=32 && code<127 ? char(code) : '?';
    }
    const auto prefix_width=int(before*8);
    const auto offset=std::max(0,prefix_width-bounds.w+2);
    text(bounds.x-offset,bounds.y+(bounds.h-8)/2,1,ascii);
    return float(bounds.x+prefix_width-offset);
  }
  void draw_note_editor(int width,float picture_bottom) {
    auto *r=renderer.get();
    const float w=std::min(width-16,560);
    const float x=(width-w)/2;
    const float y=std::max(0.f,picture_bottom-132);
    const SDL_FRect panel{x,y,w,124};
    color({21,31,43,255});
    check(SDL_RenderFillRect(r,&panel),"draw note editor");
    color({104,127,144,255});
    check(SDL_RenderRect(r,&panel),"draw note editor border");
    color(review_ink);
    text(x+12,y+10,1.25f,"Add note");
    const SDL_FRect field{x+12,y+28,w-24,30};
    color({10,18,28,255});
    check(SDL_RenderFillRect(r,&field),"draw note input");
    color(review_focus);
    check(SDL_RenderRect(r,&field),"draw note input focus");
    const SDL_Rect inset{int(field.x)+6,int(field.y)+2,int(field.w)-12,int(field.h)-4};
    check(SDL_SetRenderClipRect(r,&inset),"clip note input");
    auto value=draft->text;
    value.insert(draft->caret,draft->composition);
    color(review_ink);
    const auto caret=note_text(value,draft->caret+draft->composition.size(),inset);
    color(review_focus);
    check(SDL_RenderLine(r,caret,field.y+6,caret,field.y+24) && SDL_SetRenderClipRect(r,nullptr),"draw note caret");
    if (!draft->error.empty()) {
      color({255,204,175,255});
      const auto columns=std::size_t((w-24)/8);
      auto message=draft->error;
      if (message.size()>columns) message=message.substr(0,columns-3)+"...";
      text(x+12,y+64,1,message);
    }
    save_button={x+12,y+84,96,26};
    cancel_button={x+116,y+84,88,26};
    button(save_button,"Save note");
    button(cancel_button,"Cancel");
  }
  void draw_returned_note(int w,float panel_y,float area) {
    auto *r=renderer.get();
    const SDL_FRect panel{0,panel_y,float(w),area-panel_y};
    color({30,43,56,255});
    check(SDL_RenderFillRect(r,&panel),"draw review note");
    const auto columns=std::size_t(std::max(4,(w-24)/8));
    color(review_focus);
    text(12,panel_y+9,1,visible_prefix(returned_note->heading,columns));
    color(review_ink);
    text(12,panel_y+25,1,visible_prefix(returned_note->original,columns));
    const SDL_Rect comment{12,int(panel_y)+38,std::max(1,w-24),22};
    check(SDL_SetRenderClipRect(r,&comment),"clip review note");
    note_text(visible_prefix(returned_note->comment,columns*2),0,comment);
    check(SDL_SetRenderClipRect(r,nullptr),"reset review note clip");
  }
  void draw_approval(int w,float area) {
    const auto width=std::min(380.f,float(w-24));
    const float x=(w-width)/2, y=std::max(0.f,area-106);
    const SDL_FRect panel{x,y,width,98};
    color({21,31,43,255});
    check(SDL_RenderFillRect(renderer.get(),&panel),"draw approval confirmation");
    color(review_focus);
    check(SDL_RenderRect(renderer.get(),&panel),"draw approval confirmation border");
    color(review_ink);
    text(x+12,y+11,1.25f,"Approve layout");
    text(x+12,y+32,1,visible_prefix(approval->layout,std::size_t((width-24)/8)));
    text(x+12,y+47,1,"Revision "+approval->revision);
    confirm_button={x+12,y+66,152,22};
    cancel_button={x+172,y+66,68,22};
    button(confirm_button,"Confirm approval",approval->confirm_focused);
    button(cancel_button,"Cancel",!approval->confirm_focused);
  }
  void draw_review_status(int w,float picture_bottom) {
    const auto columns=std::size_t(std::max(4,(w-16)/8));
    auto first=review_status.substr(0,columns);
    std::string second;
    if (review_status.size()>columns) {
      const auto space=first.rfind(' ');
      if (space!=std::string::npos) {
        first.resize(space);
        second=visible_prefix(review_status.substr(space+1),columns);
      } else {
        first=visible_prefix(review_status,columns);
      }
    }
    const float height=second.empty() ? 22 : 34;
    const SDL_FRect strip{0,std::max(0.f,picture_bottom-height),float(w),height};
    color({21,31,43,255});
    check(SDL_RenderFillRect(renderer.get(),&strip),"draw review status");
    color(review_ink);
    text(8,strip.y+7,1,first);
    if (!second.empty()) text(8,strip.y+19,1,second);
  }
  void redraw() {
    if (!texture && !gpu) return;
    if(gpu && (presentation_failed || !gpu_prepared)) {
      gpu_state=presentation_failed?ReviewGpu::Present::failed:ReviewGpu::Present::deferred;return;
    }
    if(gpu) {
      gpu_state=prepare_ui();
      if(gpu_state!=ReviewGpu::Present::submitted) {
        if(gpu_state==ReviewGpu::Present::failed) {
          presentation_failed=true;gpu_failure_reason="review-ui";
        }
        return;
      }
    }
    auto *r=renderer.get();
    int w,h;
    check(SDL_GetRenderOutputSize(r,&w,&h),"read window size");
    w=int(w/font_scale);h=int(h/font_scale);
    check(SDL_SetRenderScale(r,font_scale,font_scale),"scale review controls");
    float area=std::max(1,h-footer);
    const auto footer_top=area+(proposal ? 24 : 0);
    const auto picture_bottom=show_returned_note ? std::max(1.f,area-64) : area;
    float scale=std::min(float(w)/width,picture_bottom/height);
    SDL_FRect image{(w-width*scale)/2,(picture_bottom-height*scale)/2,width*scale,height*scale};
    check(SDL_SetRenderDrawColor(r,0,0,0,gpu?0:255) && SDL_RenderClear(r) && (gpu || SDL_RenderTexture(r,texture.get(),nullptr,&image)),
        "draw composite");
    if (proposal) {
      const SDL_FRect strip{0,area,float(w),24};
      color({74,49,12,255});
      check(SDL_RenderFillRect(r,&strip),"draw proposal indicator");
      color({255,222,154,255});
      text(8,area+8,1,"PROPOSAL - NOT SAVED");
    }
    if (named) draw_layout_footer(w,footer_top);
    else {
      check(SDL_SetRenderDrawColor(r,255,255,255,255)
          && SDL_RenderDebugText(r,5,footer_top+3,paused && !proposal ? name_line.substr(0,std::max(1,(w-128)/8)).c_str() : name_line.c_str())
          && SDL_RenderDebugText(r,5,footer_top+15,sequence_line.c_str())
          && SDL_RenderDebugText(r,5,footer_top+27,source_line.c_str()),"draw review footer");
    }
    if (named) {
      reload_button={float(w-204),footer_top+55,70,15};
      button(reload_button,"Reload",focused==ReviewControl::reload);
    }
    if (paused && !proposal) {
      note_button=named ? SDL_FRect{float(w-126),area+55,114,15} :
          SDL_FRect{float(w-122),area+2,114,14};
      button(note_button,"Add note (N)",focused==ReviewControl::note);
      if (named) {
        approve_button={float(w-172),area+2,160,15};
        button(approve_button,"Approve layout (A)",focused==ReviewControl::approve);
      }
    }
    if (show_returned_note) draw_returned_note(w,picture_bottom,area);
    if (draft) draw_note_editor(w,area);
    else if (approval) draw_approval(w,area);
    else if (!review_status.empty()) draw_review_status(w,picture_bottom);
    check(SDL_RenderPresent(r),"present composite");
    if(gpu) {
      const SDL_FRect destination{image.x*font_scale,image.y*font_scale,image.w*font_scale,image.h*font_scale};
      try {gpu_state=gpu->present(ui.get(),destination);}
      catch(const std::exception &) {gpu_state=ReviewGpu::Present::failed;}
      if(gpu_state==ReviewGpu::Present::failed)presentation_failed=true;
      if(gpu_state!=ReviewGpu::Present::submitted)return;
    }
    if (auto *profile=PlayProfile::active) profile->presented();
    if (auto *progress=PlayProgress::active) progress->presented();
  }
};

class Player {
public:
  Player(Project p,Devices &devices,std::size_t layout,std::optional<std::int64_t> stop,bool timings,
      MediaVerification verification,std::stop_token interruption={})
    :p_(std::make_unique<Project>(std::move(p))),devices_(devices),
      mix_(devices.audio ? std::make_unique<AudioWindow>(*p_) : nullptr),layout_(layout),interruption_(interruption),
      clock_(picture_clock(*p_,layout_)),stop_(stop),timings_(timings),verification_(verification) {
      if (auto *profile=PlayProfile::active) profile->retained_indexes=p_->video_indexes.size();
    }

  void run(std::int64_t start,Clock::time_point loaded) {
    if (auto *profile=PlayProfile::active) {
      profile->loaded=loaded;
      profile->ready=Clock::now();
    }
    locate(start,false);
    indexes_.start(*p_);
    for (;;) {
      SDL_Event event;
      if (SDL_WaitEventTimeout(&event,paused_ ? 100 : 2)) {
        do {
          if (event.type==SDL_EVENT_QUIT || event.type==SDL_EVENT_WINDOW_CLOSE_REQUESTED) return;
          if (event.type==SDL_EVENT_WINDOW_EXPOSED || event.type==SDL_EVENT_WINDOW_RESIZED) devices_.redraw();
          if (devices_.draft) {
            edit_note(event);
            continue;
          }
          if (devices_.approval) {
            confirm_approval(event);
            continue;
          }
          if (devices_.switchable && event.type==SDL_EVENT_MOUSE_MOTION) {
            const bool hovered=devices_.hits_switch(event);
            if (hovered!=devices_.hovered) { devices_.hovered=hovered; devices_.redraw(); }
          }
          if (devices_.switchable && event.type==SDL_EVENT_WINDOW_MOUSE_LEAVE && devices_.hovered) {
            devices_.hovered=false;
            devices_.redraw();
          }
          if (event.type==SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button==SDL_BUTTON_LEFT) {
            devices_.pressed=devices_.focused=devices_.control_at(event);
            devices_.redraw();
          }
          if (event.type==SDL_EVENT_MOUSE_BUTTON_UP && event.button.button==SDL_BUTTON_LEFT) {
            const auto pressed=std::exchange(devices_.pressed,ReviewControl::none);
            if (pressed==devices_.control_at(event)) activate(pressed);
            else devices_.redraw();
          }
          if (event.type!=SDL_EVENT_KEY_DOWN || event.key.repeat) continue;
          switch (event.key.key) {
            case SDLK_ESCAPE: case SDLK_Q: return;
            case SDLK_TAB:
              focus_next();
              break;
            case SDLK_L:
              if (devices_.switchable) switch_layout();
              break;
            case SDLK_R: reload(); break;
            case SDLK_RETURN: case SDLK_KP_ENTER:
              activate(devices_.focused);
              break;
            case SDLK_N:
              if (paused_) begin_note();
              break;
            case SDLK_A:
              if (paused_ && devices_.named) begin_approval();
              break;
            case SDLK_SPACE:
              pending_location_.reset();
              deadline_target_.reset();
              if (paused_) locate(ended_ ? 0 : current_->request.frame,false);
              else {
                reset_audio();
                paused_=true;
                awaiting_anchor_=false;
                display();
              }
              break;
            case SDLK_LEFT: {
              auto began=Clock::now();
              locate(frame_at(std::max(Rational(),current_->request.begin-Rational(5))),paused_);
              if (timings_) PlayDiagnostics::print("backward_seek_ms=%.6g",ms(began,Clock::now()));
              break;
            }
            case SDLK_RIGHT:
              if (paused_) locate(std::min(current_->request.frame+1,p_->output_count()-1),true);
              break;
          }
        } while (SDL_PollEvent(&event));
      }
      check_preview_interrupt();
      indexes_.check();
      if(devices_.gpu)devices_.gpu->poll();
      if(devices_.gpu && (devices_.gpu_state!=ReviewGpu::Present::submitted || !accepted_ || current_->identity!=accepted_->identity))display();
      if(pending_location_) {
        const auto location=*pending_location_;pending_location_.reset();locate(location.first,location.second);
      }else if (!paused_ && !awaiting_anchor_) {
        if(devices_.gpu && devices_.gpu_state==ReviewGpu::Present::deferred)queue_audio(played());
        else advance();
      }
    }
  }

private:
  void reload() {
    pending_location_.reset();
    deadline_target_.reset();
    const auto began=Clock::now();
    if (auto *progress=PlayProgress::active) progress->reload();
    if (auto *profile=PlayProfile::active) {
      profile->reload_requested=began;
      profile->reload_before=profile->work();
    }
    bool committed=false;
    try {
      // Suspend consumption without discarding the old queue. Validation may
      // fail; the loaded composition, readers and PCM then remain usable.
      if (devices_.audio) check(SDL_PauseAudioStreamDevice(devices_.audio.get()),"suspend reload audio");
      const auto position=current_->request.begin;
      // Staged output owns its own SDL subsystem reference and warning state.
      // Invalid candidates can destroy it without touching the active episode,
      // device or queued clock. Publish those states only with the project.
      AudioOutput output;
      output.failed_episode=devices_.output.failed_episode;
      const PrepareAudioOutput prepare_audio=[&](int channels,int rate) {
        if (channels==p_->audio_channels && rate==p_->sample_rate && devices_.audio) return;
        output.stream=output.open(channels,rate);
      };
      auto project=std::make_unique<Project>(load_project(p_->project_path,
          devices_.proposal ? ProjectLoadMode::read_only : ProjectLoadMode::regular,
          verification_,&p_->video_indexes,prepare_audio));
      project->allow_scripts=p_->allow_scripts;
      if (!project->sequence) throw Error("invalid_request","/project","reload requires a version-2 sequence");
      auto selected=project->default_layout;
      const auto &id=p_->layouts[layout_].id;
      if (!id.empty()) {
        const auto found=std::find_if(project->layouts.begin(),project->layouts.end(),[&](const auto &layout){return layout.id==id;});
        if (found==project->layouts.end()) throw Error("invalid_request","/layout","layout "+id+" is missing; select a surviving layout before reloading");
        selected=found-project->layouts.begin();
      }
      validate_subtitle_rasters(*project);
      const auto last=project->output_count()-1;
      auto at=position*project->cadence;
      const auto frame=std::min(last,at.num/at.den);
      const bool clamped=!(position<project->finish);
      auto stop=stop_;
      if (stop) {
        auto value=Rational(*stop)*Rational(p_->cadence.den,p_->cadence.num)*project->cadence;
        stop=std::min(last,value.num/value.den);
      }
      bool pause=paused_ || clamped;
      if (stop && *stop<=frame) { pause=true; stop.reset(); }
      const bool change_audio=project->audio_channels!=p_->audio_channels || project->sample_rate!=p_->sample_rate ||
          (!devices_.audio && project->audio_channels);
      auto *audio=change_audio ? output.stream.get() : devices_.audio.get();
      auto mix=audio ? std::make_unique<AudioWindow>(*project) : nullptr;
      auto clock=picture_clock(*project,selected);
      PlayProgress::Phase prepare_picture("preparing reload picture");
      auto picture=clock->evaluate(project->request(frame,epoch_+1));
      const auto first=picture->request.first_sample;
      const auto limit=stop ? project->request(*stop).first_sample : project->sample_at(project->finish);
      const auto end=std::min(limit,first+project->sample_rate/4);
      std::vector<float> pcm;
      if (audio && !pause) {
        pcm=mix->read("master",first,end);
        if (auto *profile=PlayProfile::active) profile->device_mix_samples+=end-first;
        if (change_audio) check(SDL_PutAudioStreamData(audio,pcm.data(),int(pcm.size()*sizeof(float))),"prepare reload PCM");
      }
      const auto image_layout=picture->prepared_views.empty()?picture->views.front()->layout:picture->prepared_views.front()->layout;
      Handle<SDL_Texture,SDL_DestroyTexture> texture{nullptr,SDL_DestroyTexture};
      if(!devices_.gpu) {
        const auto &image=*picture->views.front();
        texture.reset(SDL_CreateTexture(devices_.renderer.get(),SDL_PIXELFORMAT_ARGB8888,SDL_TEXTUREACCESS_STREAMING,image.layout.width,image.layout.height));
        check(texture && SDL_UpdateTexture(texture.get(),nullptr,image.pixels.data(),image.layout.stride_bytes),"prepare reload picture");
        ++devices_.composite_uploads;
      }
      verify_watched_inputs(*project);
      reset_audio();
      // These nonthrowing swaps publish the same candidate to picture, PCM,
      // and note/approval identity. Locals destroy old readers before Project.
      p_.swap(project); mix_.swap(mix); clock_.swap(clock); current_.swap(picture);
      if (auto *profile=PlayProfile::active) profile->retained_indexes=p_->video_indexes.size();
      devices_.texture.swap(texture);
      if (change_audio) devices_.output.swap(output);
      committed=true;
      layout_=selected; stop_=stop; paused_=pause; ended_=clamped; ++epoch_;
      origin_=submitted_=first;
      devices_.width=image_layout.width; devices_.height=image_layout.height;
      devices_.named=!p_->layouts[layout_].id.empty(); devices_.switchable=p_->layouts.size()>1;
      devices_.proposal=false;
      devices_.footer=devices_.named ? 72 : 40;
      devices_.min_width=devices_.switchable ? 460 : devices_.named ? 360 : 190;
      devices_.returned_note.reset(); devices_.focused=ReviewControl::none; devices_.pressed=ReviewControl::none;
      devices_.set_note_window_minimum(false);
      reload_status_="Reloaded revision "+p_->document.at("revision").dump()+(clamped ? " | Clamped to end" : "");
      if (!paused_ && devices_.audio) {
        if (!change_audio) check(SDL_PutAudioStreamData(devices_.audio.get(),pcm.data(),int(pcm.size()*sizeof(float))),"queue reload PCM");
        if (auto *profile=PlayProfile::active) profile->device_queue_samples+=end-first;
        submitted_=end;
        if (end==limit) check(SDL_FlushAudioStream(devices_.audio.get()),"flush reload PCM");
      }
      if (auto *profile=PlayProfile::active) profile->reload_pending=true;
      awaiting_anchor_=!paused_;
      display();
      indexes_.start(*p_);
      PlayDiagnostics::print("%s | Sequence %s",reload_status_.c_str(),timecode(current_->request.begin).c_str());
    } catch (const Error &error) {
      if (error.code=="interrupted") throw;
      if (auto *progress=PlayProgress::active) progress->failed();
      if (committed) throw;
      anchored_+=Clock::now()-began;
      if (!paused_ && !awaiting_anchor_ && devices_.audio) check(SDL_ResumeAudioStreamDevice(devices_.audio.get()),"resume previous audio");
      reload_status_="Reload failed: "+error.message+" | Loaded revision "+p_->document.at("revision").dump();
      PlayDiagnostics::print("%s [%s %s]",reload_status_.c_str(),error.code.c_str(),error.field.c_str());
      display();
    } catch (const std::exception &error) {
      if (auto *progress=PlayProgress::active) progress->failed();
      if (committed) throw;
      anchored_+=Clock::now()-began;
      if (!paused_ && !awaiting_anchor_ && devices_.audio) check(SDL_ResumeAudioStreamDevice(devices_.audio.get()),"resume previous audio");
      reload_status_="Reload failed: "+std::string(error.what())+" | Loaded revision "+p_->document.at("revision").dump();
      PlayDiagnostics::print("%s",reload_status_.c_str());
      display();
    }
    if (timings_) {
      const auto *profile=PlayProfile::active;
      PlayDiagnostics::print("reload_index_result committed=%d active_indexes=%llu memory_hits=%llu disk_hits=%llu "
          "builds=%llu scan_frames=%llu hash_bytes=%llu",committed,
          (unsigned long long)p_->video_indexes.size(),
          (unsigned long long)(profile->index_memory_hits-profile->reload_before.memory_hits),
          (unsigned long long)(profile->index_disk_hits-profile->reload_before.disk_hits),
          (unsigned long long)(profile->index_builds-profile->reload_before.builds),
          (unsigned long long)(profile->index_frames-profile->reload_before.frames),
          (unsigned long long)(profile->hash_bytes-profile->reload_before.bytes));
    }
  }
  void focus_next() {
    auto &focus=devices_.focused;
    if (focus==ReviewControl::none && devices_.switchable) focus=ReviewControl::layout;
    else if (!devices_.proposal && paused_ && (focus==ReviewControl::none || focus==ReviewControl::layout)) focus=ReviewControl::note;
    else if (paused_ && devices_.named && focus==ReviewControl::note) focus=ReviewControl::approve;
    else if (devices_.named && (focus==ReviewControl::layout || focus==ReviewControl::approve || focus==ReviewControl::none)) focus=ReviewControl::reload;
    else focus=ReviewControl::none;
    devices_.redraw();
  }
  void activate(ReviewControl control) {
    switch (control) {
      case ReviewControl::layout: switch_layout(); break;
      case ReviewControl::note: if (paused_) begin_note(); break;
      case ReviewControl::approve: if (paused_) begin_approval(); break;
      case ReviewControl::reload: reload(); break;
      case ReviewControl::none: break;
    }
  }
  void begin_approval() {
    if(!visible_current())return;
    if (devices_.proposal) return;
    reload_status_.clear();
    devices_.review_status.clear();
    devices_.approval=ApprovalPrompt{p_->layouts[layout_].id,p_->document.at("revision").dump()};
    devices_.set_note_window_minimum(true);
    devices_.refresh();
  }
  void end_approval() {
    devices_.approval.reset();
    devices_.set_note_window_minimum(false);
    devices_.refresh();
  }
  void save_approval() {
    if(!visible_current())return;
    const auto began=Clock::now();
    const auto &prompt=*devices_.approval;
    try {
      const auto approval=approve_review_layout(*p_,p_->layouts[layout_]);
      devices_.review_status=std::string(approval.created ? "Approved " : "Already approved ")+
          prompt.layout+" | Revision "+prompt.revision+" | "+approval.id;
      if (timings_) PlayDiagnostics::print("approval_ms=%.6g approval=%s",ms(began,Clock::now()),approval.id.c_str());
    } catch (const Error &e) {
      devices_.review_status="Approval failed: "+e.message;
    }
    end_approval();
  }
  void confirm_approval(const SDL_Event &event) {
    if (event.type==SDL_EVENT_KEY_DOWN && !event.key.repeat) {
      if (event.key.key==SDLK_ESCAPE) end_approval();
      else if (event.key.key==SDLK_TAB) {
        devices_.approval->confirm_focused=!devices_.approval->confirm_focused;
        devices_.redraw();
      } else if (event.key.key==SDLK_RETURN || event.key.key==SDLK_KP_ENTER) {
        if (devices_.approval->confirm_focused) save_approval();
        else end_approval();
      }
    } else if (event.type==SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button==SDL_BUTTON_LEFT) {
      devices_.approval->pressed=devices_.approval_control_at(event);
    } else if (event.type==SDL_EVENT_MOUSE_BUTTON_UP && event.button.button==SDL_BUTTON_LEFT) {
      const auto pressed=std::exchange(devices_.approval->pressed,ApprovalControl::none);
      if (pressed!=devices_.approval_control_at(event)) return;
      if (pressed==ApprovalControl::confirm) save_approval();
      else if (pressed==ApprovalControl::cancel) end_approval();
    }
  }
  void begin_note() {
    if(!visible_current())return;
    if (devices_.proposal) return;
    reload_status_.clear();
    const auto &layout=p_->layouts[layout_];
    if (!devices_.note_font) devices_.note_font.emplace(layout);
    auto position=review_position(*p_,layout,current_->request,review_revision(*p_));
    devices_.set_note_window_minimum(true);
    check(SDL_StartTextInput(devices_.window.get()),"start note input");
    devices_.review_status.clear();
    devices_.draft.emplace(NoteDraft{std::move(position),{},{},{},0});
    devices_.refresh();
  }
  void finish_note(std::string status={}) {
    devices_.draft.reset();
    devices_.review_status=std::move(status);
    check(SDL_StopTextInput(devices_.window.get()),"stop note input");
    devices_.set_note_window_minimum(false);
    devices_.refresh();
  }
  void save_note() {
    if(!visible_current())return;
    auto &draft=*devices_.draft;
    if (!draft.composition.empty()) return;
    std::string id;
    try {
      id=append_review_note(p_->project_path,draft.position,draft.text);
    } catch (const Error &error) {
      draft.error=error.message;
      devices_.refresh();
      return;
    }
    finish_note("Saved "+id+" (rev "+draft.position.at("revision").at("number").dump()+")");
  }
  void edit_note(const SDL_Event &event) {
    auto &draft=*devices_.draft;
    if (event.type==SDL_EVENT_TEXT_INPUT) {
      draft.insert(event.text.text);
    } else if (event.type==SDL_EVENT_TEXT_EDITING) {
      draft.composition=event.edit.text;
    } else if (event.type==SDL_EVENT_KEY_DOWN) {
      switch (event.key.key) {
        case SDLK_ESCAPE: finish_note(); return;
        case SDLK_RETURN: case SDLK_KP_ENTER:
          if (!event.key.repeat) save_note();
          return;
        default:
          if (draft.composition.empty()) draft.edit(event.key.key);
      }
    } else if (event.type==SDL_EVENT_MOUSE_BUTTON_UP && event.button.button==SDL_BUTTON_LEFT) {
      if (devices_.hits(event,devices_.save_button)) save_note();
      else if (devices_.hits(event,devices_.cancel_button)) finish_note();
      return;
    } else return;
    devices_.refresh();
  }
  std::unique_ptr<CompositionClock> picture_clock(const Project &p,std::size_t selected) const {
    const auto &layout=p.layouts[selected];
    CompositionOptions options;
    options.stall_watchdog=true;
    options.interrupted=InterruptSignal::requested;
    options.interruption=interruption_;
    options.request_at=[&p](auto n,const auto &r){return p.request(n,r.epoch);};
    if(devices_.gpu)return sequence_preview_clock(p,layout,options);
    std::vector<std::shared_ptr<CompositionSource>> sources{review_picture_source(p,layout)};
    std::vector<CompositionView> views{{unsigned(layout.width),unsigned(layout.height),{0}}};
    return std::make_unique<CompositionClock>(std::move(sources),std::move(views),options);
  }
  static double ms(Clock::time_point a,Clock::time_point b) {
    return std::chrono::duration<double,std::milli>(b-a).count();
  }
  std::int64_t frame_at(Rational time) const {
    auto scaled=time*p_->cadence;
    return scaled.num/scaled.den;
  }
  void display() {
    if(devices_.gpu && devices_.gpu_state==ReviewGpu::Present::failed) {
      devices_.use_cpu(devices_.gpu_failure_reason);gpu_frame_.reset();cpu_frame_.reset();
      // The visible timestamp is independent of a newer rejected submission.
      // A committed reload has its own revision and must keep that identity.
      if(accepted_ && accepted_->request.revision==current_->request.revision && accepted_->request.epoch==current_->request.epoch)current_=accepted_;
    }
    if(devices_.gpu && current_->prepared_views.empty())devices_.use_cpu("editor-ineligible");
    const auto t=current_->request.begin;
    const auto &layout=p_->layouts[layout_];
    const auto &project=std::get<std::string>(p_->document.at("id").value);
    const auto &name=layout.id.empty() ? project : layout.id;
    std::string label=name+" | Sequence "+timecode(t);
    if (devices_.proposal) label="Proposal (not saved) | "+label;
    // Clip order is compositor order. The uppermost active video is the review reference.
    std::string source="--";
    if (const auto *clip=review_video_clip(*p_,t)) {
      source=timecode(clip->source_time(t));
      label+=" | "+clip->id+" source "+source;
    }
    else label+=" | No video clip";
    if (paused_) label+=ended_ ? " | End" : " | Paused";
    const auto &note=devices_.returned_note;
    const bool show_note=note && paused_ && note->frame==current_->request.frame && note->layout==layout_;
    if(devices_.gpu) {
      if(gpu_frame_!=current_->identity) {
        devices_.gpu_prepared=false;
        devices_.gpu->expect(current_->request);devices_.gpu->poll();
        try {devices_.gpu_state=devices_.gpu->prepare(current_);}
        catch(const std::exception &) {devices_.gpu_state=ReviewGpu::Present::failed;}
        if(devices_.gpu_state!=ReviewGpu::Present::submitted) {
          if(devices_.gpu_state==ReviewGpu::Present::failed)devices_.presentation_failed=true;
          if(devices_.gpu_state==ReviewGpu::Present::failed)display();
          return;
        }
        gpu_frame_=current_->identity;
        devices_.gpu_prepared=true;
      }
      devices_.width=layout.width;devices_.height=layout.height;
      Frame metadata;metadata.layout={unsigned(layout.width),unsigned(layout.height),std::size_t(layout.width)*4,FrameFormat::rgba32};
      devices_.show(metadata,label,name,"Sequence "+timecode(t),"Source   "+source,paused_,show_note,reload_status_);
    }else {
      if(!current_->prepared_views.empty() && cpu_frame_identity_!=current_->identity) {
        cpu_frame_=materialize_sequence_preview(*std::static_pointer_cast<const SequencePreview>(current_->prepared_views.front()->payload));
        cpu_frame_identity_=current_->identity;
      }
      devices_.show(current_->prepared_views.empty()?*current_->views.front():*cpu_frame_,label,name,"Sequence "+timecode(t),"Source   "+source,paused_,show_note,reload_status_);
    }
    if(devices_.gpu && devices_.gpu_state==ReviewGpu::Present::failed){display();return;}
    if(!devices_.gpu || devices_.gpu_state==ReviewGpu::Present::submitted)accepted_=current_;
    if(awaiting_anchor_ && visible_current()) {
      awaiting_anchor_=false;anchored_=Clock::now();
      if(devices_.audio)check(SDL_ResumeAudioStreamDevice(devices_.audio.get()),"start accepted audio playback");
    }
    if(deadline_target_ && (!devices_.gpu || devices_.gpu_state==ReviewGpu::Present::submitted)) {
      auto target=std::move(deadline_target_);
      if(current_->identity!=target->identity){current_=std::move(target);display();return;}
    }
    if (timings_ && paused_) PlayDiagnostics::print("%s",label.c_str());
  }
  void reset_audio() {
    auto *audio=devices_.audio.get();
    if (audio) check(SDL_PauseAudioStreamDevice(audio) && SDL_ClearAudioStream(audio),"reset audio playhead");
  }
  static void verify_watched_inputs(const Project &project) {
    // Pinned descriptors survive renames but still see in-place edits. Check
    // continuity after preparing picture and audio, before publishing them.
    for (const auto &clip:project.clips) if (clip.source.review_input) clip.source.review_input->verify();
    for (const auto &layout:project.layouts) if (layout.scene)
      for (const auto &[name,input]:layout.scene->review_inputs) input->verify();
  }
  void locate(std::int64_t frame,bool pause) {
    pending_location_.reset();
    deadline_target_.reset();
    const bool starting=!current_;
    const bool step=paused_ && pause && current_ && frame-current_->request.frame==1;
    reset_audio();
    ended_=false;
    if (stop_ && frame==*stop_) { pause=true; stop_.reset(); }
    paused_=pause;
    awaiting_anchor_=!paused_;
    try {
      const auto began=Clock::now();
      const auto *profile=PlayProfile::active;
      const auto pictures=profile ? profile->picture_ms : 0.;
      if (!step) ++epoch_;
      current_=evaluate(p_->request(frame,epoch_));
      if (auto *active=PlayProfile::active; active && !active->presented_once) {
        active->first_decode_ms=active->picture_ms-pictures;
        active->first_evaluate_ms=ms(began,Clock::now());
      }
      origin_=current_->request.first_sample;
      submitted_=origin_;
      if (!paused_) queue_audio(origin_);
    } catch (const CompositionFailure &error) {
      if(error.code!=CompositionError::capacity)throw;
      pending_location_=std::pair{frame,pause};
      if(!capacity_episode_)PlayDiagnostics::print("review_gpu deferred=clock-capacity");
      capacity_episode_=true;
      return;
    } catch (...) {
      // Rewrites that break decoding must report the same source-change error
      // as rewrites that preserve the indexed presentation timestamps.
      if (starting) verify_watched_inputs(*p_);
      throw;
    }
    if (starting) verify_watched_inputs(*p_);
    display();
  }
  void queue_audio(std::int64_t played) {
    auto *audio=devices_.audio.get();
    if (!audio) return;
    const auto limit=stop_ ? p_->request(*stop_).first_sample : p_->sample_at(p_->finish);
    const auto end=played+std::min(limit-played,std::int64_t(p_->sample_rate/4));
    if (end<=submitted_) return;
    const auto pcm=[&]() {
      auto *profile=PlayProfile::active;
      if (!profile || profile->mix_attempted) return mix_->read("master",submitted_,end);
      profile->mix_attempted=true;
      profile->tap_request_bytes=std::uint64_t(end-submitted_)*p_->audio_channels*sizeof(float);
      PlayTimer timer(&profile->first_mix_ms);
      auto tap=mix_->read("master",submitted_,end);
      profile->mix_ready=true;
      return tap;
    }();
    if (auto *profile=PlayProfile::active) profile->device_mix_samples+=end-submitted_;
    const auto bytes=(end-submitted_)*p_->audio_channels*sizeof(float);
    PlayProgress::Phase queuing("queuing device audio");
    queuing.work("queued samples",end-submitted_);
    check(SDL_PutAudioStreamData(audio,pcm.data(),int(bytes)),"queue timeline PCM");
    if (auto *profile=PlayProfile::active) profile->device_queue_samples+=end-submitted_;
    queuing.update(end-submitted_);
    submitted_=end;
    if (submitted_==limit) check(SDL_FlushAudioStream(audio),"flush final audio samples");
  }
  std::int64_t played() const {
    if (auto *audio=devices_.audio.get()) {
      if (auto *profile=PlayProfile::active) ++profile->device_clock_reads;
      int bytes=SDL_GetAudioStreamQueued(audio);
      check(bytes>=0,"read playback clock");
      return submitted_-bytes/(p_->audio_channels*int(sizeof(float)));
    }
    if (auto *profile=PlayProfile::active) ++profile->monotonic_clock_reads;
    return origin_+std::int64_t(std::chrono::duration<double>(Clock::now()-anchored_).count()*p_->sample_rate);
  }
  void switch_layout() {
    pending_location_.reset();
    deadline_target_.reset();
    layout_=(layout_+1)%p_->layouts.size();
    if(devices_.gpu)++epoch_;
    clock_=picture_clock(*p_,layout_);
    if (paused_) {
      auto request=current_->request;request.epoch=epoch_;
      current_=evaluate(request);
      display();
    } else advance(true);
  }
  void advance(bool layout_changed=false) {
    const auto sample=played();
    queue_audio(sample);
    const auto last=p_->output_count()-1;
    auto frame=std::min(stop_.value_or(last),frame_at(Rational(sample,p_->sample_rate)));
    // Keep effect history sequential during ordinary playback when presentation
    // falls behind. A switched view evaluates at the actual transport position.
    if (!layout_changed && clock_->requires_sequential_frames()) frame=std::min(frame,current_->request.frame+1);
    const bool stop_reached=stop_ && frame==*stop_;
    const bool finished=!stop_reached && frame==last && sample>=p_->sample_at(p_->finish);
    if (layout_changed || frame!=current_->request.frame || paused_ || stop_reached || finished) {
      try {current_=evaluate(p_->request(frame,epoch_));}
      catch(const CompositionFailure &error) {
        if(error.code!=CompositionError::capacity)throw;
        if(!capacity_episode_)PlayDiagnostics::print("review_gpu dropped=clock-capacity");
        capacity_episode_=true;return;
      }
      if(stop_reached){stop_.reset();paused_=true;}
      if(finished)paused_=ended_=true;
      if(stop_reached || finished)deadline_target_=current_;
      display();
    }
  }
  std::unique_ptr<Project> p_;
  std::shared_ptr<const CompositionRequest> gpu_frame_;
  CompositionLease accepted_;
  CompositionLease deadline_target_;
  FrameLease cpu_frame_;
  std::shared_ptr<const CompositionRequest> cpu_frame_identity_;
  std::optional<std::pair<std::int64_t,bool>> pending_location_;
  bool capacity_episode_=false;
  bool awaiting_anchor_=false;
  bool visible_current() const {
    return !devices_.gpu || (devices_.gpu_state==ReviewGpu::Present::submitted && accepted_ && accepted_->identity==current_->identity);
  }
  CompositionLease evaluate(const CompositionRequest &request) {
    if(devices_.gpu){devices_.gpu->expect(request);devices_.gpu->poll();}
    auto result=clock_->evaluate(request);capacity_episode_=false;return result;
  }
  Devices &devices_;
  std::unique_ptr<AudioWindow> mix_;
  std::size_t layout_;
  std::stop_token interruption_;
  std::unique_ptr<CompositionClock> clock_;
  CompositionLease current_;
  std::optional<std::int64_t> stop_;
  bool timings_,paused_=false,ended_=false;
  std::uint64_t epoch_=0;
  std::int64_t origin_=0,submitted_=0;
  Clock::time_point anchored_;
  std::string reload_status_;
  MediaVerification verification_;
  PreviewIndexWorker indexes_;
};
}

#ifdef _WIN32
// An embedding app owns its console, signal handlers and diagnostics.
void play_project(const std::filesystem::path &path, bool allow_scripts) {
  AudioOutput output;
  const auto verification=MediaVerification::preview;
  auto p=load_project(path,ProjectLoadMode::regular,verification,nullptr,
      [&](int channels,int rate) { output.stream=output.open(channels,rate); });
  if (!p.sequence) throw Error("invalid_request","/project","play requires a version-2 sequence");
  p.allow_scripts=allow_scripts;
  auto selected=p.resolve_layout(std::nullopt);
  check(SDL_InitSubSystem(SDL_INIT_VIDEO),"initialize preview devices");
  struct Quit { ~Quit(){SDL_QuitSubSystem(SDL_INIT_VIDEO);} } quit;
  Devices devices(p,p.layouts[selected],false,output,"off",1);
  Player(std::move(p),devices,selected,std::nullopt,false,verification).run(0,Clock::now());
}
#endif

int play_command(int argc,char **argv,bool screen_preview,Clock::time_point entered) {
  if (argc<3) throw Error("invalid_request","/project","play requires a saved sequence");
  std::optional<Rational> start,stop;
  std::optional<std::string> layout_id,note_id,proposal;
  std::optional<std::int64_t> frame_override;
  bool timings=false,json=false,allow_scripts=false;
  std::optional<std::string> gpu_mode;
  std::optional<float> font_scale;
  for (int i=3;i<argc;++i) {
    std::string arg=argv[i];
    if(arg=="--gpu" && !gpu_mode && i+1<argc) {
      gpu_mode=argv[++i];
      if(*gpu_mode!="off" && *gpu_mode!="auto" && *gpu_mode!="vulkan")throw Error("invalid_request","/gpu","expected off, auto or vulkan");
    }
    else if(arg=="--font-scale" && !font_scale && i+1<argc) {
      const std::string value=argv[++i];
      if(value!="1" && value!="1.5")throw Error("invalid_request","/font-scale","expected 1 or 1.5");
      font_scale=value=="1"?1.f:1.5f;
    }
    else if (arg=="--start" && !start && i+1<argc) start=parse_time(argv[++i]);
    else if (arg=="--pause-at" && !stop && i+1<argc) stop=parse_time(argv[++i]);
    else if (arg=="--layout" && !layout_id && i+1<argc) layout_id=argv[++i];
    else if (screen_preview && arg=="--proposal" && !proposal && i+1<argc) {
      proposal=argv[++i];
      if (proposal->empty()) throw Error("invalid_request","/proposal","expected a patch path");
    }
    else if (arg=="--note" && !note_id && i+1<argc) {
      note_id=argv[++i];
      if (note_id->empty()) throw Error("invalid_request","/note","expected a review note ID");
    } else if (arg=="--frame" && !frame_override && i+1<argc) {
      std::string_view value=argv[++i];
      std::int64_t frame=0;
      const auto parsed=std::from_chars(value.data(),value.data()+value.size(),frame);
      if (parsed.ec!=std::errc() || parsed.ptr!=value.data()+value.size() || frame<0)
        throw Error("invalid_request","/frame","expected a nonnegative frame number");
      frame_override=frame;
    }
    else if (arg=="--allow-scripts" && !allow_scripts) allow_scripts=true;
    else if (arg=="--timings" && !timings) timings=true;
    else if (arg=="--json" && !json) json=true;
    else throw Error("invalid_request","/arguments","unknown, incomplete or repeated play option: "+arg);
  }
  if (proposal && note_id)
    throw Error("invalid_request","/arguments","proposal playback cannot return to saved review notes");
  if ((note_id && (start || stop)) || (frame_override && !note_id))
    throw Error("invalid_request","/arguments","--note supplies a paused start and --frame requires --note");
  PreviewInterrupt interrupt;
  const auto verification=screen_preview && !proposal ? MediaVerification::progressive : MediaVerification::preview;
  try {
    PlayProfile profile(timings,entered);
    PlayProgress progress(proposal ? "preparing proposal" : "loading project");
    AudioOutput output;
    const PrepareAudioOutput prepare_audio=[&](int channels,int rate) { output.stream=output.open(channels,rate); };
    auto p=[&] {
      PlayProgress::Phase loading(proposal ? "preparing proposal" : "loading project");
      PlayTimer timer(timings ? &profile.load_ms : nullptr);
      if (proposal) {
        const auto predicted=patch_project(argv[2],*proposal,true);
        // Proposal construction validates the patch and its base before exposing
        // a candidate format; negotiate as soon as that validated candidate exists.
        return load_sequence(predicted.at("project"),std::filesystem::canonical(argv[2]),
            ProjectLoadMode::read_only,MediaVerification::preview,nullptr,prepare_audio);
      }
      return load_project(argv[2],ProjectLoadMode::regular,verification,nullptr,prepare_audio);
    }();
    p.allow_scripts=allow_scripts;
    auto loaded=Clock::now();
    if (!p.sequence) throw Error("invalid_request","/project","play requires a version-2 sequence");
    auto selected=p.resolve_layout(note_id ? std::nullopt:layout_id);
    auto frame=[&](Rational t) {
      if (!(t<p.finish)) throw Error("invalid_request","/time","review time outside sequence");
      auto pos=t*p.cadence;
      return pos.num/pos.den;
    };
    std::int64_t begin=0;
    std::optional<std::int64_t> pause;
    std::optional<ReturnedNote> returned;
    if (note_id) {
      const auto note=read_review_note(p.project_path,*note_id);
      const auto revision=review_revision(p);
      auto target=locate_review_note(p,note,revision,layout_id,frame_override);
      if (!target.frame) {
        std::cout<<editor_report_text(Json::Object{{"ok",false},{"note",note},{"current_revision",revision},
            {"error",std::move(target.issue)}},json);
        return 2;
      }
      selected=target.layout;
      begin=*target.frame;
      pause=begin;
      const auto &original=note.at("position");
      const auto &label=original.at("layout").null() ? original.at("sequence") : original.at("layout");
      const auto &source=original.at("source_time");
      returned=ReturnedNote{selected,begin,*note_id+" | "+target.status+" | Revision "+revision.at("number").dump(),
          "Original "+std::get<std::string>(label.value)+" | Sequence "+timecode(review_note_time(original.at("sequence_time")))+
              " | rev "+original.at("revision").at("number").dump(),
          "Source "+(source.null() ? "--" : timecode(review_note_time(source))),
          std::get<std::string>(note.at("text").value)};
    } else {
      begin=frame(start.value_or(Rational()));
      if (stop) {
        if (*stop<start.value_or(Rational())) throw Error("invalid_request","/pause-at","pause precedes start");
        pause=frame(*stop);
      }
    }
    PlayProgress::Phase opening("opening output");
    PlayTimer device_timer(timings ? &profile.device_open_ms : nullptr);
    auto flags=SDL_INIT_VIDEO;
    check(SDL_InitSubSystem(flags),"initialize preview devices");
    struct Quit { SDL_InitFlags flags; ~Quit(){SDL_QuitSubSystem(flags);} } quit{flags};
    if (timings) PlayDiagnostics::print("play_device video_driver=%s audio_driver=%s",
        SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver() : "none",
        SDL_GetCurrentAudioDriver() ? SDL_GetCurrentAudioDriver() : "none");
    Devices devices(p,p.layouts[selected],proposal.has_value(),output,gpu_mode.value_or("off"),font_scale.value_or(1));
    interrupt.watch_window();
    device_timer.finish();
    opening.finish();
    if (returned) {
      devices.note_font.emplace(p.layouts[selected]);
      devices.returned_note=std::move(returned);
    }
    PlayProgress::Phase picture("preparing first picture");
    InterruptWatcher watch(allow_scripts,InterruptSignal::requested);
    Player(std::move(p),devices,selected,pause,timings,verification,watch.token()).run(begin,loaded);
  } catch (const CompositionFailure &error) {
    if (error.code!=CompositionError::cancelled || !InterruptSignal::requested()) throw;
  } catch (const Error &error) {
    if (error.code!="interrupted") throw;
  }
  return interrupt.exit_status();
}
}
