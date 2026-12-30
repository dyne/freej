/* Explicit frame operations shared with freej-edit's IDs, pN controls and order.
 * include("lib/picture.js"); See doc/scripting-picture.md for clocks and scope.
 */
var Picture = (function () {
    "use strict";
    var inventory;
    function catalog() { return inventory || (inventory = picture_catalog()); }
    function descriptor(id) {
        var found = catalog().effects.filter(function (row) { return row.id === id; });
        if (found.length !== 1) throw new Error("unknown stable plugin ID: " + id);
        return found[0];
    }
    function seconds(clock) {
        if (clock && typeof clock === "object") {
            if (!Number.isSafeInteger(clock.frame) || clock.frame < 0 || !clock.cadence ||
                !Number.isSafeInteger(clock.cadence.num) || clock.cadence.num < 1 ||
                !Number.isSafeInteger(clock.cadence.den) || clock.cadence.den < 1)
                throw new Error("frame clock requires nonnegative frame and positive rational cadence");
            clock = clock.frame * clock.cadence.den / clock.cadence.num;
        }
        if (typeof clock !== "number" || !Number.isFinite(clock) || clock < 0)
            throw new Error("clock must be finite nonnegative seconds");
        return clock;
    }
    function keyTime(t) {
        if (!t || !Number.isSafeInteger(t.num) || t.num < 0 || !Number.isSafeInteger(t.den) || t.den < 1)
            throw new Error("key time requires nonnegative rational seconds");
        return {num: BigInt(t.num), den: BigInt(t.den)};
    }
    function distance(a, b) { return a.num * b.den - b.num * a.den; }
    function approximate(t) { return Number(t.num) / Number(t.den); }
    function normalized(value) {
        if (typeof value !== "number" || !Number.isFinite(value) || value < 0 || value > 1)
            throw new Error("progress must be a normalized number in [0,1]");
        return value;
    }
    function ratio(time, begin, end, frameTime) {
        if (!frameTime) return (time - approximate(begin)) / (approximate(end) - approximate(begin));
        var n = distance(frameTime, begin) * end.den, d = frameTime.den * distance(end, begin);
        function gcd(a, b) { return b ? gcd(b, a % b) : a; }
        var common = gcd(n < 0n ? -n : n, d);
        return Number(n / common) / Number(d / common);
    }
    function control(value, time, clock) {
        if (typeof value === "function") return value(time, clock);
        if (!value || Array.isArray(value) || typeof value !== "object") return value;
        if (!Array.isArray(value.keys) || ["hold", "linear", "ease-in-out"].indexOf(value.interpolation) < 0)
            throw new Error("control requires value, interpolation and ordered keys");
        if (value.interpolation !== "hold" && (typeof value.value !== "number" ||
                value.keys.some(function (key) { return typeof key.value !== "number"; })))
            throw new Error("only numeric controls permit interpolated keys");
        var previous = null;
        var keys = value.keys.map(function (key) {
            var tick = keyTime(key.at);
            if (previous && distance(tick, previous) <= 0n) throw new Error("keys must have strictly increasing times");
            previous = tick;
            return {time: tick, value: key.value};
        });
        var frameTime = clock && typeof clock === "object" ?
            {num: BigInt(clock.frame) * BigInt(clock.cadence.den), den: BigInt(clock.cadence.num)} : null;
        var result = value.value;
        previous = null;
        for (var i = 0; i < keys.length; ++i) {
            var key = keys[i];
            if (frameTime ? distance(frameTime, key.time) < 0n : time < approximate(key.time)) {
                if (!previous || value.interpolation === "hold") return result;
                if (typeof result !== "number" || typeof key.value !== "number")
                    throw new Error("only numeric controls permit interpolated keys");
                var p = ratio(time, previous, key.time, frameTime);
                if (value.interpolation === "ease-in-out") p = p * p * (3 - 2 * p);
                return result + (key.value - result) * p;
            }
            result = key.value; previous = key.time;
        }
        return result;
    }
    function values(params, time, clock) {
        var out = {};
        Object.keys(params).forEach(function (key) {
            // Construction has no caller clock. Validate callback values on the first sample.
            if (clock !== undefined || typeof params[key] !== "function")
                out[key] = control(params[key], time, clock);
        });
        return out;
    }
    function savedControls(params) {
        var out = {};
        Object.keys(params).forEach(function (key) {
            var value = params[key];
            if (typeof value === "function") throw new Error("live fader has no saved expansion; supply keyframes");
            out[key] = value && !Array.isArray(value) && typeof value === "object" ?
                value : {value: value, interpolation: "hold", keys: []};
        });
        return out;
    }
    function unwrap(value) { return value instanceof Node ? value.native : value; }
    var nativeTypes = {
        'native:source': {width:[1,8192,true],height:[1,8192,true],seed:[0,4294967295,true]},
        'native:solid': {width:[1,8192,true],height:[1,8192,true],color:[0,4294967295,true]},
        'native:brightness': {amount:[-1,1]}, 'native:contrast': {amount:[0,2]},
        'native:saturation': {amount:[0,2]}, 'native:chroma-key': {key:'rgb',threshold:[0,1],softness:[0,1]},
        'native:gaussian-blur': {radius:[0,8,true]},
        'native:invert': {}, 'native:sobel': {},
        'native:convolution3x3': {weights:'kernel',bias:[-2147483648,2147483647,true],preset:'convolution-preset'},
        'native:glow': {radius:[0,8,true],threshold:[0,255,true],spread:[0,255,true],gain:[0,255,true],color:[0,16777215,true]},
        'native:crossfade': {progress:[0,1]}, 'native:wipe-left': {progress:[0,1]},
        'native:wipe-right': {progress:[0,1]}, 'native:wipe-up': {progress:[0,1]},
        'native:wipe-down': {progress:[0,1]}, 'native:luma-matte': {progress:[0,1]}
    };
    function nativeValues(id, params, time, clock) {
        var types = nativeTypes[id], result = {};
        if (!types) throw new Error('unknown native operation: '+id);
        if (!params || typeof params !== 'object' || Array.isArray(params)) throw new Error('native parameters must be an object');
        var convolution = id === 'native:convolution3x3';
        var has = Object.prototype.hasOwnProperty;
        if (convolution && has.call(params, 'preset') && (has.call(params, 'weights') || has.call(params, 'bias')))
            throw new Error('a native convolution preset cannot be combined with weights or bias');
        function typed(key, value) {
            var type = types[key];
            if (type === 'rgb') {
                if (!Array.isArray(value) || value.length !== 3 || value.some(function(v) {
                    return typeof v !== 'number' || !Number.isFinite(v) || v < 0 || v > 1;
                })) throw new Error('native parameter '+key+' requires three RGB numbers');
            } else if (type === 'kernel') {
                if (!Array.isArray(value) || value.length !== 9 || Array.from(value).some(function(v) {
                    return !Number.isInteger(v) || v < -32768 || v > 32767;
                })) throw new Error('convolution weights require nine signed 16-bit integers');
            } else if (type === 'convolution-preset') {
                if (value !== 'sharpen' && value !== 'edge') throw new Error('invalid native convolution preset');
            } else if (typeof value !== 'number' || !Number.isFinite(value) || value < type[0] || value > type[1] ||
                       (type[2] && !Number.isInteger(value))) throw new Error('native parameter '+key+' is out of range');
            return value;
        }
        Object.keys(params).forEach(function(key) {
            if (!Object.prototype.hasOwnProperty.call(types,key)) throw new Error('unknown native parameter: '+key);
            var value = params[key];
            if (typeof value === 'function') {
                if (clock !== undefined) result[key] = typed(key, value(time,clock));
                // Native construction requires a color. Until the first
                // sample, use transparent black for an explicit live color.
                else if (id === 'native:solid' && key === 'color') result[key] = 0;
                // Zero taps let construction validate a static bias without
                // treating pending live weights as the default identity.
                else if (convolution && key === 'weights') result[key] = Array(9).fill(0);
            } else {
                if (value && !Array.isArray(value) && typeof value === 'object') {
                    typed(key,value.value);
                    if (Array.isArray(value.keys)) value.keys.forEach(function(k) { typed(key,k.value); });
                }
                result[key] = typed(key,control(value,time,clock));
            }
        });
        return result;
    }
    function Node(id, inputs, params, native) {
        this.id = id; this.inputs = inputs.slice(); this.params = native && params !== undefined ? params : (params || {});
        this.isNative = !!native;
        this.native = picture_create(id, JSON.stringify(native ? nativeValues(id,this.params,0) : values(this.params, 0)), inputs.map(unwrap), !!native);
        this.disposed = false; this.screen = null;
    }
    function validateGraph(root) {
        var visiting = [], done = [], heights = [];
        function height(node) {
            if (!(node instanceof Node)) return 0;
            if (visiting.indexOf(node) >= 0) throw new Error('picture graph cycle');
            var old = done.indexOf(node); if (old >= 0) return heights[old];
            visiting.push(node);
            var h = 1;
            node.inputs.forEach(function(input) { h = Math.max(h,1+height(input)); });
            visiting.pop();
            if (h > 64) throw new Error('picture graph exceeds 64 operations');
            done.push(node); heights.push(h); return h;
        }
        height(root);
    }
    Node.prototype.update = function (time, visited, clock) {
        if (this.disposed) throw new Error("disposed picture operation; create a new node to re-enter");
        if (visited.indexOf(this) >= 0) return;
        visited.push(this);
        this.inputs.forEach(function (input) { if (input instanceof Node) input.update(time, visited, clock); });
        picture_update(this.native, JSON.stringify(this.isNative ? nativeValues(this.id,this.params,time,clock) : values(this.params, time, clock)));
    };
    Node.prototype.sample = function (clock) {
        var time = seconds(clock); validateGraph(this); this.update(time, [], clock);
        return picture_sample(this.native, time);
    };
    Node.prototype.render = function (screen, clock) {
        var time = seconds(clock); validateGraph(this); this.update(time, [], clock);
        picture_sample(this.native, time, screen);
        if (this.screen && this.screen !== screen) picture_clear(this.screen, this.native);
        this.screen = screen; return this;
    };
    Node.prototype.set = function (params) { this.params = params; return this; };
    Node.prototype.reset = function () {
        if (this.disposed) throw new Error("disposed picture operation; create a new node to re-enter");
        picture_update(this.native, undefined); return this;
    };
    Node.prototype.dispose = function () {
        if (this.disposed) return;
        if (this.screen) picture_clear(this.screen, this.native);
        picture_update(this.native, null);
        this.inputs = []; this.params = {}; this.screen = null; this.disposed = true;
    };
    function filter(target, id, params) {
        if (descriptor(id).plugin_type !== "filter") throw new Error("filter requires a one-input filter: " + id);
        return new Node(id, [target], params);
    }
    function mix(id, inputs, params) {
        var kind = descriptor(id).plugin_type;
        if (kind !== "mixer2" && kind !== "mixer3") throw new Error("mix requires a mixer: " + id);
        return new Node(id, inputs, params);
    }
    var styles = {dissolve: "xfade0r", wipe: "sleid0r_wipe-left", push: "sleid0r_push-left"};
    ["wipe", "push"].forEach(function (type) {
        ["left", "right", "up", "down"].forEach(function (direction) {
            styles[type + "-" + direction] = "sleid0r_" + type + "-" + direction;
        });
    });
    function style(name) {
        if (!Object.prototype.hasOwnProperty.call(styles, name)) throw new Error("unknown transition style: " + name);
        var id = "builtin:" + styles[name], d = descriptor(id);
        if (d.plugin_type !== "mixer2" || !d.parameters.some(function (p) { return p.id === "p1" && p.type === "number"; }))
            throw new Error("transition dependency lacks numeric p1: " + id);
        return id;
    }
    function transition(from, to, options) {
        var progress = options.progress, id = style(options.style || "dissolve");
        var initial = typeof progress === "function" ? {} : {p1: normalized(control(progress, 0, 0))};
        var node = mix(id, [from, to], initial);
        node.set({p1: function (time, clock) { return normalized(control(progress, time, clock)); }});
        node.progress = function (value) { progress = value; return node; };
        return node;
    }
    function placement(id, plugin, params, clock) {
        descriptor(plugin);
        var result = {id: id, plugin: plugin, bypass: false, parameters: savedControls(params || {})};
        if (clock !== undefined) {
            if (clock !== "local" && clock !== "project") throw new Error("expected local or project clock");
            result.clock = clock;
        }
        return result;
    }
    function savedTransition(id, outgoing, incoming, options) {
        return {id: id, outgoing: outgoing, incoming: incoming, inputs: [outgoing, incoming],
            plugin: style(options.style || "dissolve"), parameters: {}, overlap: options.overlap,
            progress: {parameter: "p1", from: normalized(options.from === undefined ? 0 : options.from),
                to: normalized(options.to === undefined ? 1 : options.to)}, easing: options.easing || "linear"};
    }
    function native(id, inputs, params) {
        if (!Array.isArray(inputs)) throw new Error('expected explicit ordered inputs array');
        var node = new Node(id,inputs,params,true);
        if (nativeTypes[id].progress) node.progress = function(value) {
            node.params=Object.assign({},node.params,{progress:value}); return node;
        };
        return node;
    }
    return {catalog: catalog, filter: filter, mix: mix, transition: transition, native: native,
        placement: placement, savedTransition: savedTransition, seconds: seconds,
        valueAt: function (value, clock) { return control(value, seconds(clock), clock); }};
}());
