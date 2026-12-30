#include "lunasvg_layer.h"

#ifdef WITH_LUNASVG

#include "svg_pixels.h"
#include "engine/frame_diagnostics.h"
#include "engine/frame_storage.h"

#include <factory.h>

#include <filesystem>
#include <fstream>
#include <limits>
#include <string>

namespace {

void *make_lunasvg_layer() { return static_cast<Layer *>(new LunaSvgLayer); }

void unpack(const freej::SvgDocument::Frame &frame, std::vector<std::uint32_t> &words) {
    using namespace freej_engine::observation;
    Phase conversion(Stage::conversion);
    words.resize(std::size_t(frame.width) * frame.height);
    for (int y = 0; y < frame.height; ++y) {
        const auto *rgba = frame.pixels.data() + std::size_t(y) * frame.stride;
        auto *row = words.data() + std::size_t(y) * frame.width;
        for (int x = 0; x < frame.width; ++x, rgba += 4)
            row[x] = freej_pixels::unpack_rgba(rgba);
    }
    conversion.payload(frame.pixels.size());
}

} // namespace

void register_lunasvg_layer() {
    static const int registered = Factory<Layer>::register_instantiator(
        "SVGLayer", "lunasvg", make_lunasvg_layer);
    (void)registered;
}

LunaSvgLayer::LunaSvgLayer() {
    set_name("SVG");
    type = UNKNOWN;
}

LunaSvgLayer::~LunaSvgLayer() {
    close();
}

bool LunaSvgLayer::init(int width, int height, int bpp) {
    // Geometry stores pitch in a uint16_t, and PlutoVG limits either axis to < 32768.
    constexpr int max_width = std::numeric_limits<std::uint16_t>::max() / 4;
    constexpr int max_height = (1 << 15) - 1;
    if (width <= 0 || width > max_width || height <= 0 || height > max_height ||
        (bpp != 0 && bpp != 32))
        return false;
    std::lock_guard<Layer> layer_lock(*this);
    std::lock_guard drawing_lock(drawing_mutex_);
    if (opened || screen || is_running())
        return false;
    return Layer::init(width, height, 32);
}

bool LunaSvgLayer::open(const char *file) {
    if (!file || !*file)
        return false;

    std::error_code status_error;
    if (!std::filesystem::is_regular_file(file, status_error))
        return false;

    std::ifstream input(file, std::ios::binary | std::ios::ate);
    const std::streamoff size = input.tellg();
    std::string xml;
    if (size <= 0 || static_cast<std::uintmax_t>(size) > freej::SvgDocument::maxXmlBytes ||
        static_cast<std::uintmax_t>(size) > xml.max_size() ||
        size > std::numeric_limits<std::streamsize>::max() || !input.seekg(0))
        return false;
    xml.resize(static_cast<std::size_t>(size));
    if (!input.read(xml.data(), size))
        return false;
    return replace_document(xml, file);
}

bool LunaSvgLayer::load_svg(std::string_view xml) {
    return replace_document(xml, "");
}

bool LunaSvgLayer::replace_document(std::string_view xml, const char *filename) {
    auto candidate = std::make_unique<freej::SvgDocument>();
    if (!candidate->load(xml))
        return false;

    std::lock_guard<Layer> layer_lock(*this);
    std::lock_guard drawing_lock(drawing_mutex_);
    if (!geo.bytesize)
        return false;
    document_ = std::move(candidate);
    published_raster_.reset();
    set_filename(filename);
    opened = true;
    return true;
}

void LunaSvgLayer::close() {
    // The filter chain can still be using filter_input_. Join without holding
    // either lock, then retire the artwork and the most recent published frame.
    stop();
    std::lock_guard<Layer> layer_lock(*this);
    std::lock_guard drawing_lock(drawing_mutex_);
    clear_frame();
    document_.reset();
    published_raster_.reset();
    opened = false;
}

freej::SvgDocument::Handle LunaSvgLayer::by_id(const std::string &id) {
    std::lock_guard lock(drawing_mutex_);
    return document_ ? document_->byId(id) : freej::SvgDocument::Handle{};
}

bool LunaSvgLayer::set_matrix(freej::SvgDocument::Handle part, freej::SvgDocument::Matrix matrix) {
    std::lock_guard lock(drawing_mutex_);
    return document_ && document_->setMatrix(part, matrix);
}

std::shared_ptr<const freej::SvgDocument::Frame> LunaSvgLayer::render_element(
    freej::SvgDocument::Handle part, freej::SvgDocument::Target target) {
    std::lock_guard lock(drawing_mutex_);
    return document_ ? document_->renderElement(part, target) : nullptr;
}

std::shared_ptr<const freej::SvgDocument::Frame> LunaSvgLayer::sample_raster() {
    if (!document_) return {};
    using namespace freej_engine::observation;
    const auto before = document_->stats().frameRasters;
    Phase raster(Stage::raster);
    auto frame = document_->render({geo.w, geo.h, freej::SvgDocument::Fit::Contain});
    raster.count(Counter::calls, document_->stats().frameRasters - before);
    return frame;
}

bool LunaSvgLayer::publish_retained_frame() {
    std::lock_guard<Layer> layer_lock(*this);
    std::lock_guard filters_lock(filters);
    if (filters.len() || geo.bpp != 32 || geo.bytewidth != unsigned(geo.w) * 4)
        return false;
    std::lock_guard drawing_lock(drawing_mutex_);
    const auto raster = sample_raster();
    if (!raster) {
        clear_frame();
        return true;
    }
    auto current = frames_->acquire();
    if (current && current->retained_svg && published_raster_.lock() == raster &&
        buffer == current->pixels.data())
        return true;
    auto frame = std::make_shared<freej_engine::Frame>();
    frame->layout = {geo.w, geo.h, geo.bytewidth, freej_engine::FrameFormat::rgba32};
    frame->retained_svg = true;
    unpack(*raster, frame->pixels);
    buffer = frame->pixels.data();
    frames_->publish(std::move(frame));
    published_raster_ = raster;
    return true;
}

void *LunaSvgLayer::feed() {
    std::shared_ptr<const freej::SvgDocument::Frame> frame;
    {
        std::lock_guard lock(drawing_mutex_);
        frame = sample_raster();
    }
    if (!frame)
        return nullptr;

    // The document owns its cached straight RGBA frame. Filters get a fresh,
    // mutable native-word copy on every feed, including cache hits.
    unpack(*frame, filter_input_);
    return filter_input_.data();
}

#endif
