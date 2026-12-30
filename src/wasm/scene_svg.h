#pragma once

#include "svg_document.h"

#include <js/TypeDecls.h>
#include <list>

namespace freej {

// Each reactor scene owns its assets until close. JS brands the handles before
// passing document and part indices through the private scene bindings.
class SceneSvgAssets {
public:
    struct Raster {
        std::uint64_t asset;
        std::uint64_t revision;
        std::vector<std::uint32_t> words;
    };

    explicit SceneSvgAssets(SvgDocument::Target target) : target_(target) {}
    bool create(JSContext *cx, unsigned argc, JS::Value *vp);
    bool access(JSContext *cx, unsigned argc, JS::Value *vp);
    std::shared_ptr<const Raster> render(JS::HandleValue asset);
    void begin_frame() { rasters = unpacks = 0; }
    std::uint32_t rasters = 0, unpacks = 0;

private:
    SvgDocument *document(JS::HandleValue asset);
    SvgDocument::Target target_;
    std::vector<std::unique_ptr<SvgDocument>> assets_;
    std::vector<std::weak_ptr<const Raster>> borrowed_;
    std::list<std::shared_ptr<const Raster>> packed_;
    std::size_t xmlBytes_ = 0;
};

} // namespace freej
