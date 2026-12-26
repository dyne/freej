#pragma once
#include "qualification.h"
#include "history.h"
#include <layout_fit.h>

namespace freej_gpu {
inline AutoWorkload auto_workload(const CanvasInput& in,std::size_t outputs,bool picture=false) {
    AutoWorkload w{auto_composite,in.width,in.height};
    if(!in.clear)w.features|=auto_history;
    if(outputs>1)w.features|=auto_multi_output;
    if(picture||in.picture)w.features|=auto_picture;
    for(const auto& draw:in.draws) {
        if(draw.hidden)continue;
        if(draw.blit_name=="ALPHA"||draw.blit_name=="SRCALPHA" ||
           (draw.placement.enabled&&draw.placement.opacity<255))w.features|=auto_alpha;
        if(draw.rotating||draw.zooming||draw.antialias || (draw.placement.enabled&&
           (draw.placement.width!=draw.geometry.w||draw.placement.height!=draw.geometry.h||
            draw.placement.fit!=int(LayoutFit::stretch))))w.features|=auto_transform;
        if(draw.filtered)w.features|=auto_cpu_effect;
        if(draw.frame&&draw.frame->planes)w.features|=auto_planes;
        if(!draw.cpu_reason.empty() || (draw.blit_name!="SDL"&&draw.blit_name!="ALPHA"&&draw.blit_name!="SRCALPHA") ||
           (draw.placement.enabled&&(draw.placement.fit<0||draw.placement.fit>int(LayoutFit::stretch))))
            w.features|=std::uint64_t(1)<<63;
    }
    return w;
}
}
