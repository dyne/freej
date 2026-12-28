// SPDX-License-Identifier: GPL-3.0-or-later
#include "image_analysis_js.h"
#include <js/Array.h>
#include <js/GCAPI.h>
#include <js/Object.h>
#include <js/PropertyAndElement.h>
#include <js/PropertyDescriptor.h>
#include <js/experimental/TypedData.h>
#include <jsfriendapi.h>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace freej_image {

Image snapshot(SDL_Surface *surface) {
    if (!surface) throw std::invalid_argument("analyze requires an open image");
    check_size(surface->w, surface->h);
    Image image{surface->w, surface->h, Bytes(surface->w * surface->h * 4)};
    if (!SDL_LockSurface(surface)) throw std::runtime_error(SDL_GetError());
    bool ok = SDL_ConvertPixels(image.width, image.height, surface->format, surface->pixels,
                                surface->pitch, SDL_PIXELFORMAT_RGBA32, image.pixels.data(), image.width*4);
    SDL_UnlockSurface(surface);
    if (!ok) throw std::runtime_error(SDL_GetError());
    return image;
}

namespace {

int integer(const char *key, JS::HandleValue value, int low = 0, int high = std::numeric_limits<int>::max()) {
    if (!value.isNumber() || !(value.toNumber() >= low && value.toNumber() <= high) ||
        std::trunc(value.toNumber()) != value.toNumber())
        throw std::invalid_argument(std::string(key) + " must be an integer in [" +
                                    std::to_string(low) + ", " + std::to_string(high) + "]");
    return int(value.toNumber());
}

bool options(JSContext *cx, JS::HandleValue value, Options &out) {
    JS::RootedObject prototype(cx);
    if (!JS_GetClassPrototype(cx, JSProto_Object, &prototype)) return false;
    if (!value.isObject() || !prototype || JS::GetClass(&value.toObject()) != JS::GetClass(prototype))
        throw std::invalid_argument("analysis options must be a plain object");
    JS::RootedObject object(cx, &value.toObject());
    JS::RootedIdVector keys(cx);
    if (!js::GetPropertyKeys(cx, object, JSITER_OWNONLY | JSITER_SYMBOLS, &keys)) return false;
    bool hasColor = false, hasTolerance = false;
    for (auto key : keys) {
        JS::RootedId id(cx, key);
        JS::RootedValue name(cx), v(cx);
        JS::Rooted<mozilla::Maybe<JS::PropertyDescriptor>> property(cx);
        if (!JS_IdToValue(cx, id, &name) || !JS_GetOwnPropertyDescriptorById(cx, object, id, &property))
            return false;
        if (property.isNothing() || !property->isDataDescriptor())
            throw std::invalid_argument("expected analysis options with data properties");
        v.set(property->value());
        std::string k;
        if (!js_get_string(cx, name, k)) return false;
        if (k == "mode") {
            std::string mode;
            if (!js_get_string(cx, v, mode)) return false;
            if (mode == "light") out.mode = Selection::light;
            else if (mode == "dark") out.mode = Selection::dark;
            else if (mode == "color") out.mode = Selection::color;
            else if (mode == "alpha") out.mode = Selection::alpha;
            else if (mode == "edges") out.mode = Selection::edges;
            else throw std::invalid_argument("mode must be light, dark, color, alpha or edges");
        } else if (k == "color") {
            out.color = integer(k.c_str(),v);
            hasColor = true;
        } else if (k == "tolerance") {
            out.tolerance = integer(k.c_str(),v);
            hasTolerance = true;
        } else if (k == "threshold") out.threshold = integer(k.c_str(),v);
        else if (k == "edgeThreshold") out.edgeThreshold = integer(k.c_str(),v);
        else if (k == "cornerThreshold") out.cornerThreshold = integer(k.c_str(),v);
        else if (k == "minDistance") out.minDistance = integer(k.c_str(),v);
        else if (k == "maxPoints") out.maxPoints = integer(k.c_str(),v);
        else if (k == "minArea") out.minArea = integer(k.c_str(),v);
        else if (k == "maxRegions") out.maxRegions = integer(k.c_str(),v);
        else throw std::invalid_argument("unknown analysis option: " + k);
    }
    if ((out.mode == Selection::color) != hasColor || (hasTolerance && !hasColor))
        throw std::invalid_argument("use color and optional tolerance with mode 'color'");
    return true;
}

template<class T, class Create>
bool plane(JSContext *cx, JS::HandleObject result, const char *name, const std::vector<T> &values, Create create) {
    JS::RootedObject array(cx, create(cx, values.size()));
    if (!array) return false;
    {
        JS::AutoCheckCannotGC noGC;
        bool shared;
        auto *data = JS_GetArrayBufferViewData(array, &shared, noGC);
        std::memcpy(data, values.data(), values.size()*sizeof(T));
    }
    return JS_DefineProperty(cx, result, name, array, JSPROP_ENUMERATE);
}

bool geometry(JSContext *cx, JS::HandleObject result, const Analysis &out) {
    JS::RootedObject points(cx, JS::NewArrayObject(cx, out.points.size()));
    JS::RootedObject regions(cx, JS::NewArrayObject(cx, out.regions.size()));
    if (!points || !regions) return false;
    for (unsigned i = 0; i < out.points.size(); ++i) {
        const auto &p = out.points[i];
        JS::RootedObject obj(cx, JS_NewPlainObject(cx));
        if (!obj || !JS_DefineProperty(cx,obj,"x",p.x,JSPROP_ENUMERATE) ||
            !JS_DefineProperty(cx,obj,"y",p.y,JSPROP_ENUMERATE) ||
            !JS_DefineProperty(cx,obj,"score",p.score,JSPROP_ENUMERATE) ||
            !JS_SetElement(cx,points,i,obj)) return false;
    }
    for (unsigned i = 0; i < out.regions.size(); ++i) {
        const auto &r = out.regions[i];
        JS::RootedObject obj(cx, JS_NewPlainObject(cx));
        JS::RootedObject contours(cx, JS::NewArrayObject(cx,r.contours.size()));
        JS::RootedValue complete(cx, JS::BooleanValue(r.complete));
        if (!obj || !contours || !JS_DefineProperty(cx,obj,"id",i+1,JSPROP_ENUMERATE) ||
            !JS_DefineProperty(cx,obj,"x",r.x,JSPROP_ENUMERATE) ||
            !JS_DefineProperty(cx,obj,"y",r.y,JSPROP_ENUMERATE) ||
            !JS_DefineProperty(cx,obj,"width",r.width,JSPROP_ENUMERATE) ||
            !JS_DefineProperty(cx,obj,"height",r.height,JSPROP_ENUMERATE) ||
            !JS_DefineProperty(cx,obj,"area",r.area,JSPROP_ENUMERATE) ||
            !JS_DefineProperty(cx,obj,"cx",r.cx,JSPROP_ENUMERATE) ||
            !JS_DefineProperty(cx,obj,"cy",r.cy,JSPROP_ENUMERATE) ||
            !JS_DefineProperty(cx,obj,"complete",complete,JSPROP_ENUMERATE) ||
            !JS_DefineProperty(cx,obj,"contours",contours,JSPROP_ENUMERATE) ||
            !JS_SetElement(cx,regions,i,obj)) return false;
        for (unsigned j = 0; j < r.contours.size(); ++j) {
            const auto &ring = r.contours[j];
            JS::RootedObject coordinates(cx, JS::NewArrayObject(cx,ring.size()));
            if (!coordinates || !JS_SetElement(cx,contours,j,coordinates)) return false;
            for (unsigned k = 0; k < ring.size(); ++k)
                if (!JS_SetElement(cx,coordinates,k,ring[k])) return false;
        }
    }
    return JS_DefineProperty(cx,result,"points",points,JSPROP_ENUMERATE) &&
           JS_DefineProperty(cx,result,"regions",regions,JSPROP_ENUMERATE);
}

bool read_frame(JSContext *cx, JS::HandleValue input, Image &image) {
    if (!input.isObject()) throw std::invalid_argument("expected a straight RGBA frame");
    JS::RootedObject frame(cx, &input.toObject());
    JS::RootedValue v(cx);
    if (!JS_GetProperty(cx, frame, "width", &v)) return false;
    image.width = integer("width",v,1,16384);
    if (!JS_GetProperty(cx, frame, "height", &v)) return false;
    image.height = integer("height",v,1,16384);
    check_size(image.width,image.height);
    if (!JS_GetProperty(cx, frame, "stride", &v)) return false;
    if (!v.isUndefined()) integer("stride",v,4*image.width,4*image.width);
    if (!JS_GetProperty(cx, frame, "alpha", &v)) return false;
    if (!v.isUndefined()) {
        std::string alpha;
        if (!js_get_string(cx,v,alpha)) return false;
        if (alpha != "straight") throw std::invalid_argument("analysis requires straight RGBA");
    }
    if (!JS_GetProperty(cx, frame, "pixels", &v)) return false;
    std::size_t count = image.width*image.height*4;
    if (!v.isObject() || !JS_IsUint8Array(&v.toObject()) || JS_GetTypedArrayLength(&v.toObject()) != count)
        throw std::invalid_argument("pixels must be a Uint8Array of width*height*4 bytes");
    JS::AutoCheckCannotGC noGC;
    bool shared;
    auto *pixels = JS_GetUint8ArrayData(&v.toObject(), &shared, noGC);
    if (shared || !pixels) throw std::invalid_argument("pixels must be unshared and attached");
    image.pixels.assign(pixels,pixels+count);
    return true;
}

} // namespace

bool describe(JSContext *cx, const Image &image, unsigned argc, const JS::HandleValueArray &argv,
              JS::MutableHandleValue rval) {
    Options config;
    if (argc > 1) throw std::invalid_argument("expected at most one analysis options object");
    if (argc && !options(cx,argv[0],config)) return false;
    auto out = analyze(image,config);
    JS::RootedObject result(cx, JS_NewPlainObject(cx));
    if (!result || !JS_DefineProperty(cx,result,"width",image.width,JSPROP_ENUMERATE) ||
        !JS_DefineProperty(cx,result,"height",image.height,JSPROP_ENUMERATE) ||
        !JS_DefineProperty(cx,result,"stride",image.width*4,JSPROP_ENUMERATE) ||
        !JS_DefineProperty(cx,result,"threshold",out.threshold,JSPROP_ENUMERATE) ||
        !plane(cx,result,"pixels",image.pixels,JS_NewUint8Array) ||
        !plane(cx,result,"luma",out.luma,JS_NewUint8Array) ||
        !plane(cx,result,"contrast",out.contrast,JS_NewUint8Array) ||
        !plane(cx,result,"strength",out.strength,JS_NewUint8Array) ||
        !plane(cx,result,"edges",out.edges,JS_NewUint8Array) ||
        !plane(cx,result,"gx",out.gx,JS_NewInt16Array) ||
        !plane(cx,result,"gy",out.gy,JS_NewInt16Array) ||
        !plane(cx,result,"labels",out.labels,JS_NewUint16Array) ||
        !geometry(cx,result,out)) return false;
    rval.setObject(*result);
    return true;
}

bool analyze_rgba(JSContext *cx, unsigned argc, JS::Value *vp) {
    auto args = JS::CallArgsFromVp(argc,vp);
    try {
        if (!argc) throw std::invalid_argument("analyze_rgba requires an RGBA frame");
        Image image{};
        return read_frame(cx,args[0],image) &&
               describe(cx,image,argc-1,JS::HandleValueArray::subarray(args,1,argc-1),args.rval());
    } catch (const std::bad_alloc &) {
        JS_ReportOutOfMemory(cx);
    } catch (const std::exception &e) {
        JS_ReportErrorUTF8(cx,"%s",e.what());
    }
    return false;
}

} // namespace freej_image
