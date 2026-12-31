#include <config.h>
#include "show_object_bindings.h"
#ifdef HAVE_WINDOWS
#include "windows/layer_bindings.inc"
#else
/*  FreeJ
 *  (c) Copyright 2001-2005 Denis Roio aka jaromil <jaromil@dyne.org>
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
 * "$Id: freej.cpp 654 2005-08-18 16:52:47Z jaromil $"
 *
 */

#include <jsparser.h>
#include <callbacks_js.h>
#include <jsparser_data.h>
#include <layer.h>
#include <cmath>
//#include <fps.h>
#include <blitter.h>
#include "show_contract.h"
#include <frei0r_freej.h>


DECLARE_CLASS("Layer", layer_class);

namespace freej_show::object_host {
NativeLayer *layer(JSContext *cx, JS::HandleValue value, Receiver receiver) {
  auto *native = static_cast<Layer *>(js_get_native(cx, value, &layer_class));
  if (!native)
    JS_ReportErrorASCII(cx, "%s requires an instance of Layer",
                       receiver == Receiver::method ? "Method" : "Property");
  return native;
}

bool change_activity(JSContext *cx, NativeLayer &layer, LayerAction action) {
  layer.active = action == LayerAction::start || action == LayerAction::activate;
  if (action == LayerAction::start) {
    auto *owner = js_get_owner(cx);
    if (owner && !owner->show_frame_output && !layer.is_running() &&
        (!owner->show_in_callback || !layer.samples_on_show_clock()))
      layer.start();
  } else if (action == LayerAction::stop) {
    layer.stop();
  }
  return true;
}

bool move(JSContext *, NativeLayer &layer, int x, int y) {
  layer.set_position(x, y);
  return true;
}

bool place(JSContext *cx, NativeLayer &layer, const Placement &placement) {
  std::lock_guard<Layer> lock(layer);
  if (!layer.blitter) {
    JS_ReportErrorUTF8(cx, "in function 'layer_place': 'attach the layer to a screen before placing it'");
    return false;
  }
  layer.blitter->set_placement(placement.box, placement.fit, placement.opacity);
  layer.need_crop = true;
  return true;
}

bool blit(JSContext *, NativeLayer &layer, const std::string &operation) {
  layer.set_blit(operation.c_str());
  return true;
}

bool attach_filter(JSContext *, NativeLayer &layer, const FilterReference &filter) {
  if (filter->inuse()) {
    error("filter %s is already in use", filter->proto->name);
    return true;
  }
  filter->apply(&layer);
  return true;
}

bool dimension(JSContext *, NativeLayer &layer, bool height, int &value) {
  value = height ? layer.geo.h : layer.geo.w;
  return true;
}
}

JSFunctionSpec layer_methods[] = {
    ENTRY_METHODS(layer_class),
    JS_FN("get_blit", (js_method<layer_get_blit, &layer_class>), 0, 0),
    JS_FN("set_blit_value", (js_method<layer_set_blit_value, &layer_class>), 1, 0),
    JS_FN("get_blit_value", (js_method<layer_get_blit_value, &layer_class>), 0, 0),
    JS_FN("fade_blit_value", (js_method<layer_fade_blit_value, &layer_class>), 2, 0),
    JS_FN("rem_filter", (js_method<layer_rem_filter, &layer_class>), 1, 0),
    JS_FN("rotate", (js_method<layer_rotate, &layer_class>), 1, 0),
    JS_FN("zoom", (js_method<layer_zoom, &layer_class>), 2, 0),
    JS_FN("fit", (js_method<layer_fit, &layer_class>), 0, 0),
    JS_FS_END
};

JSPropertySpec layer_properties[] = {
  // r/w
  JS_PSGS("x", (js_property<&layer_class, layer_get_x>), (js_property<&layer_class, layer_set_x, true>), JSPROP_ENUMERATE | JSPROP_PERMANENT),
  JS_PSGS("y", (js_property<&layer_class, layer_get_y>), (js_property<&layer_class, layer_set_y, true>), JSPROP_ENUMERATE | JSPROP_PERMANENT),
  JS_PSGS("fps", (js_property<&layer_class, layer_get_fps>), (js_property<&layer_class, layer_set_fps, true>), JSPROP_ENUMERATE | JSPROP_PERMANENT),
  JS_PSGS("name", (js_property<&layer_class, layer_get_name>), (js_property<&layer_class, layer_set_name, true>), JSPROP_ENUMERATE | JSPROP_PERMANENT),
  // ro
  JS_PSG("filename", (js_property<&layer_class, layer_get_filename>), JSPROP_ENUMERATE | JSPROP_PERMANENT),
  JS_PSG("filters", (js_property<&layer_class, layer_list_filters>), JSPROP_ENUMERATE | JSPROP_PERMANENT),
  JS_PSG("parameters", (js_property<&layer_class, layer_list_parameters>), JSPROP_ENUMERATE | JSPROP_PERMANENT),
  // TODO: blits - list_blits
  JS_PS_END
};



JS(layer_constructor) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
  //    JSObject *this_obj;
  std::string filename;

  Layer *layer;
  /*  if (jsclass_s != OBJ_GET_CLASS(cx, obj)) {
    JS_ERROR("Sorry, this gimmik is not supported.");
    } */

  if(argc < 1)
      JS_ERROR("missing argument");

  // Open the specified source with the native layer dispatcher.
  Context *owner = js_get_owner(cx);
  if (!owner || !js_get_string(cx, argv[0], filename))
    return false;

  layer = owner->open(filename.data());
  if(!layer) {
    error("%s: cannot create a Layer using %s",__FUNCTION__, filename.c_str());
    JS_ReportErrorUTF8(cx, "can't create %s: %s", filename.c_str(),
                     strerror(errno));
    return false;
  }

  //*rval is obj but wrong class. so we cheat here our autodetect ...
  JS::RootedObject thisobj(cx, js_new_wrapper(cx, layer->jsclass));
  if (!thisobj || !js_set_private(thisobj, layer)) {
    delete layer;
    return false;
  }
  if (!js_own_layer(cx, thisobj, layer))
    return false;

  rval.set(JS::ObjectOrNullValue(thisobj));
  return true;
}

JS(selected_layer) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
  Context *owner = js_get_owner(cx);
  if (!owner)
    return false;
  ViewPort *screen = owner->screens.selected();
  if (!screen)
    JS_ERROR("no screen registered");

  Layer *layer = screen->layers.selected();
  if (!layer) {
    rval.set(JS::BooleanValue(false));
    return true;
  }
  JS::RootedObject wrapper(cx, js_layer_object(cx, layer, obj));
  if (!wrapper)
    return false;
  rval.set(JS::ObjectOrNullValue(wrapper));
  return true;
}
  

JS(layer_list_blits) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
  JS::RootedObject arr(cx);
  JSString *str;
  JS::RootedValue val(cx);
  int c = 0;
  Entry *b;

  GET_LAYER(Layer);
  if(!lay) {
    rval.set(JS::BooleanValue(false));
    return false;
  }
  
  arr = JS::NewArrayObject(cx, 0); //create void array
  if(!arr) return false;
  
  b = lay->blitter->blitlist.begin();
  while(b) {
    
    str = JS_NewStringCopyZ(cx, b->name);
    if (!str) return false;
    val = JS::StringValue(str);
    if (!JS_SetElement(cx, arr, c, val))
      return false;
    c++;
    b = b->next;
  }
  
  rval.set(JS::ObjectOrNullValue( arr ));
  return true;
}




////////////////////////////////
// Generic Layer methods

JS(layer_get_blit) {
    func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

    GET_LAYER(Layer);

    char *blit_type=lay->current_blit->name;
    JSString *str = JS_NewStringCopyZ(cx, blit_type); 
    if (!str) return false;
    rval.set(JS::StringValue(str));

    return true;
}

JS(layer_set_blit_value) {
    func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

    if(argc<1)
        JS_ERROR("missing argument");
    JS_PROP_DOUBLE(number, argv[0]);
    if (number < INT32_MIN || number > INT32_MAX)
        JS_ERROR("blit value is out of range");
    int32_t value = static_cast<int32_t>(number);

    GET_LAYER(Layer);

    Parameter *p = nullptr;
    // when this function is used we
    // assume blit has only one parameter
    // (basically we keep this for backward compat)

    if(!lay->current_blit)
      error("layer %s has no blit selected (not added yet?)", lay->name);
    else
      p = lay->current_blit->parameters.begin();

    if(!p) 
      warning("no blit parameter found on layer %s", lay->name);
    else
      p->set((void*)&value);

    return true;
}
JS(layer_fade_blit_value) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
  
  if(argc<2)
      JS_ERROR("missing argument");
  JS_PROP_DOUBLE(value, argv[0]);
  JS_PROP_DOUBLE(step, argv[1]);

  GET_LAYER(Layer);

  if(value>=2) {
    warning("blit values should be float ranged between 0.0 and 1.0");
  }
  
  //  lay->blitter.fade_value((float)step, (float)value);

  return true;
}

JS(layer_get_blit_value) {
    func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

    GET_LAYER(Layer);

	rval.setNumber(lay->current_blit->value);
    return true;
}
JS(layer_rem_filter) {
    func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

    JS_CHECK_ARGC(1);
    auto *filter_instance = static_cast<FilterInstance *>(js_get_native(cx, argv[0], &filter_class));
    if (!filter_instance)
        JS_ERROR("argument is not a Filter");

    filter_instance->rem();
    //delete filter_instance;
    //duo->instance = NULL;

    return true;
}

/// rotozooming the layer
JS(layer_rotate) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

  if(argc<1)
      JS_ERROR("missing argument");

  JS_PROP_DOUBLE(degrees, argv[0]);


  GET_LAYER(Layer);

  lay->set_rotate(degrees);

  return true;
}
JS(layer_zoom) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

  if(argc<1)
      JS_ERROR("missing argument");
  // take ymang=xmagn on .zoom(val)
  double xmagn, ymagn;
  if (!js_get_double(cx, argv[0], xmagn))
    return false;
  ymagn = xmagn;
  if (argc > 1 && !js_get_double(cx, argv[1], ymagn))
    return false;
  
  GET_LAYER(Layer);

  lay->set_zoom(xmagn,ymagn);

  return true;
}

JS(layer_fit) {
  GET_LAYER(Layer);
  lay->fit();
  return true;
}


/////////////////////////////////////////
//// Layer Properties

JSP(layer_set_x) {
    func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
    GET_LAYER(Layer);
    JS_PROP_INT(nx, vp);
    lay->set_position(nx, lay->geo.y);
    return true;
    //    rval.setNumber((double)lay->geo.x);
    return true;
}
JSP(layer_get_x) {
    func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
    GET_LAYER(Layer);
    vp.setNumber((int32_t)lay->geo.x);
    return true;
}
JSP(layer_set_y) {
    func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
    GET_LAYER(Layer);
    JS_PROP_INT(ny, vp);
    lay->set_position(lay->geo.x, ny);
    return true;
}
JSP(layer_get_y) {
    func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
    GET_LAYER(Layer);
    vp.setNumber((int32_t)lay->geo.y);
    return true;
}
JSP(layer_get_filename) {
    func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
    GET_LAYER(Layer);
    const char *text = lay->get_filename();
    JSString *str = js_new_utf8_string(cx, text, text ? strlen(text) : 0);
    if (!str)
        return false;
    vp.set(JS::StringValue(str));
    return true;
}
JSP(layer_set_name) {
    func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
    GET_LAYER(Layer);
    std::string name;
    if (!js_get_string(cx, vp, name))
        return false;
    lay->set_name(name.c_str());
    return true;
}
JSP(layer_get_name) {
    func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
    GET_LAYER(Layer);
    const char *text = lay->get_name();
    JSString *nn = js_new_utf8_string(cx, text, text ? strlen(text) : 0);
    if (!nn)
        return false;
    vp.set(JS::StringValue(nn));
    return true;
}
JSP(layer_set_fps) {
    func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
    GET_LAYER(Layer);
    JS_PROP_INT(nf, vp);
    if (nf <= 0)
        JS_ERROR("Layer fps must be positive");
    lay->fps.set(nf);
    return true;
}
JSP(layer_get_fps) {
    func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
    GET_LAYER(Layer);
    vp.setNumber((int32_t)lay->fps.get());
    return true;
}

JSP(layer_list_filters) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
  JS::RootedObject arr(cx);
  JS::RootedObject objtmp(cx);

  FilterInstance *filter_instance;

  JS::RootedValue val(cx);
  int c = 0;

  GET_LAYER(Layer);

  // no effects
  if(lay->filters.len() == 0) {
    vp.set(JS::BooleanValue(false));
    return true;
  }

  arr = JS::NewArrayObject(cx, 0); // create void array
  if(!arr)
    return false;


  filter_instance = (FilterInstance*)lay->filters.begin();

  while(filter_instance) {
  
    objtmp = js_new_wrapper(cx, &filter_class);
    
    if (!objtmp || !js_bind_filter(cx, objtmp, filter_instance))
      return false;

    val = JS::ObjectOrNullValue(objtmp);

    if (!JS_SetElement(cx, arr, c, val))

      return false;
    
    c++;

    filter_instance = (FilterInstance*)filter_instance->next;
  }

  vp.set(JS::ObjectOrNullValue( arr ));
  return true;
}  

JSP(layer_list_parameters) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
  JS::RootedObject arr(cx);
  JSString *str;
  JS::RootedValue val(cx);

  GET_LAYER(Layer);
  if(!lay->parameters) {
    vp.set(JS::BooleanValue(false));
    return true;
  }

  arr = JS::NewArrayObject(cx, 0); //create void array
  if(!arr) return false;

  Parameter *parm = (Parameter*)lay->parameters->begin();
  int c = 0;
  while(parm) {
    str = JS_NewStringCopyZ(cx, parm->name);
    if (!str) return false;
    val = JS::StringValue(str);
    if (!JS_SetElement(cx, arr, c, val))
      return false;
    c++;
    parm = (Parameter*)parm->next;
  }

  vp.set(JS::ObjectOrNullValue( arr ));
  return true;
}
#endif // HAVE_WINDOWS
