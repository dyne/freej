function insist(v, why) { if (!v) throw new Error(why); }
var evidence = {errors: []};
function bad(label, text, work) {
    try { work(); } catch(e) {
        insist(String(e).indexOf(text) >= 0, label + ': ' + e);
        evidence.errors.push(label); return;
    }
    throw new Error('accepted ' + label);
}
function source(params) { return Picture.native('native:source', [], params || {width:17, height:9, seed:0x40102030}); }
var freshSoft = new Screen('soft');
insist(freshSoft.initialized === false, 'fresh soft screen must be uninitialized');
bad('uninitialized screen','uninitialized screen',function(){Picture.native('native:brightness',[freshSoft],{});});
freshSoft.init(17,9);
var softGrade = Picture.native('native:brightness',[freshSoft],{});
insist(softGrade.sample(0).pixels.every(function(v){return v===0;}), 'initialized empty soft screen'); softGrade.dispose();
var a = source(), b = source({width:17,height:9,seed:0xff102080});
var solid = Picture.native('native:solid', [], {width:17,height:9,color:0x12348700});
evidence.solid = [solid.sample(0), solid.sample(.256), solid.sample(0)];
solid.dispose();
var solidCalls = [];
var liveSolid = Picture.native('native:solid', [], {width:17,height:9,color:function(time, clock) {
    solidCalls.push([time, clock]);
    if (time === 1) return -1;
    if (time === 2) return 4294967296;
    if (time === 3) return 1.5;
    if (time === 4) return '255';
    return time === .256 ? 0x408060ff : 0x12348700;
}});
insist(solidCalls.length === 0, 'live solid reads color at sample time');
var solidPair = Picture.native('native:crossfade', [liveSolid, liveSolid], {progress:.5});
evidence.liveSolid = [solidPair.sample(0), solidPair.sample(.256), solidPair.sample(.256)];
for (var invalidColorTime = 1; invalidColorTime <= 4; ++invalidColorTime)
    bad('invalid live solid color ' + invalidColorTime, 'color', function(){ solidPair.sample(invalidColorTime); });
evidence.liveSolid.push(solidPair.sample(0));
evidence.liveSolidCalls = solidCalls;
solidPair.dispose(); liveSolid.dispose();
evidence.source = a.sample(.5);
evidence.operations = {};
[['brightness',{amount:.1}],['contrast',{amount:1.5}],['saturation',{amount:.5}],
 ['chroma-key',{key:[.1,.2,0],threshold:.1,softness:.3}],['gaussian-blur',{radius:1}]].forEach(function(row) {
    var node = Picture.native('native:'+row[0],[a],row[1]);
    evidence.operations[row[0]] = node.sample(.5); node.dispose();
});
['crossfade','wipe-left','wipe-right','wipe-up','wipe-down','luma-matte'].forEach(function(id) {
    var node = Picture.native('native:'+id,id === 'luma-matte' ? [a,b,a] : [a,b],{progress:.5});
    evidence.operations[id] = node.sample(.5); node.dispose();
});
insist(JSON.stringify(evidence.source) === JSON.stringify(a.sample(.5)), 'held clock');
var identityKernel = Picture.native('native:convolution3x3',[a],{});
insist(JSON.stringify(identityKernel.sample(.5)) === JSON.stringify(evidence.source), 'identity convolution');
identityKernel.dispose();
bad('convolution shape','nine',function(){Picture.native('native:convolution3x3',[a],{weights:[0,256,0]});});
bad('convolution widening','16-bit',function(){Picture.native('native:convolution3x3',[a],{weights:[65536,0,0,0,0,0,0,0,0]});});
bad('convolution accumulator','accumulator',function(){Picture.native('native:convolution3x3',[a],{bias:2147483647});});
bad('convolution preset conflict','preset',function(){Picture.native('native:convolution3x3',[a],{preset:'edge',bias:0});});
bad('unexpected convolution preset','preset',function(){Picture.native('native:convolution3x3',[a],{preset:'edge\0'});});
var kernelSource = Picture.native('native:solid', [], {width:17, height:9, color:0x45123075});
var kernelBias = 2147483264;
var exactKernel = [0,0,0,0,1,0,0,0,0];
var staticKernel = Picture.native('native:convolution3x3',[kernelSource],{weights:exactKernel,bias:kernelBias});
var expectedKernel = staticKernel.sample(0);
insist(expectedKernel.pixels.every(function(v){return v===0x75ffffff;}), 'valid accumulator boundary');
var kernelCalls = [];
var liveKernel = Picture.native('native:convolution3x3',[kernelSource],{
    weights:function(time, clock) {
        kernelCalls.push([time, clock]);
        return time === 1 ? [0,0,0,0,2,0,0,0,0] : exactKernel;
    }, bias:kernelBias
});
var sharedKernel = Picture.native('native:crossfade',[liveKernel,liveKernel],{progress:.5});
insist(kernelCalls.length === 0, 'live convolution weights are deferred');
insist(JSON.stringify(sharedKernel.sample(0)) === JSON.stringify(expectedKernel), 'live and static convolution pixels');
bad('live convolution accumulator','accumulator',function(){sharedKernel.sample(1);});
insist(JSON.stringify(sharedKernel.sample(2)) === JSON.stringify(expectedKernel), 'live convolution recovers');
insist(JSON.stringify(kernelCalls) === JSON.stringify([[0,0],[1,1],[2,2]]), 'live convolution called once per shared tick');
var keyedKernel = Picture.native('native:convolution3x3',[kernelSource],{weights:exactKernel,
    bias:{value:kernelBias,interpolation:'hold',keys:[{at:{num:1,den:1},value:kernelBias+1}]}});
insist(JSON.stringify(keyedKernel.sample(0)) === JSON.stringify(expectedKernel), 'saved convolution initial bound');
bad('saved convolution accumulator','accumulator',function(){keyedKernel.sample(1);});
bad('live convolution preset conflict','preset',function(){
    Picture.native('native:convolution3x3',[kernelSource],{preset:'edge',weights:function(){throw Error('called at construction');}});
});
sharedKernel.dispose();liveKernel.dispose();keyedKernel.dispose();staticKernel.dispose();kernelSource.dispose();
var hiddenGlow = Picture.native('native:solid', [], {width:17, height:9, color:0xff9aff00});
var noHalo = Picture.native('native:glow',[hiddenGlow],{});
insist(noHalo.sample(0).pixels.every(function(v){return v===0x00ff9aff;}), 'hidden RGB must not emit glow');
var noGain = Picture.native('native:glow',[a],{gain:0});
insist(JSON.stringify(noGain.sample(.5)) === JSON.stringify(evidence.source), 'zero gain preserves source bytes');
bad('glow radius','radius',function(){Picture.native('native:glow',[a],{radius:9});});
bad('glow tint','color',function(){Picture.native('native:glow',[a],{color:0x1000000});});
bad('glow gain','gain',function(){Picture.native('native:glow',[a],{gain:-1});});
noGain.dispose();noHalo.dispose();hiddenGlow.dispose();
var calls = 0;
var shared = Picture.native('native:brightness', [a], {amount:function(){ ++calls; gc(); return 0; }});
var diamond = Picture.native('native:crossfade', [shared, shared], {progress:.5});
insist(JSON.stringify(diamond.sample(.5)) === JSON.stringify(evidence.source), 'diamond pixels');
evidence.calls = calls; insist(calls === 1, 'shared control evaluates once');
['brightness','contrast','saturation','chroma-key','gaussian-blur'].forEach(function(id) {
    var n = Picture.native('native:'+id,[a],{}); insist(n.sample(0).pixels.length === 153, id); n.dispose();
});
['crossfade','wipe-left','wipe-right','wipe-up','wipe-down','luma-matte'].forEach(function(id) {
    var n = Picture.native('native:'+id,id === 'luma-matte' ? [a,b,a] : [a,b],{progress:0});
    insist(JSON.stringify(n.sample(0)) === JSON.stringify(a.sample(0)), id+' first');
    n.progress(1); insist(JSON.stringify(n.sample(0)) === JSON.stringify(b.sample(0)), id+' last'); n.dispose();
});
var keys = {value:0,interpolation:'linear',keys:[{at:{num:0,den:1},value:0},{at:{num:2,den:1},value:1}]};
var frozenParams = Object.freeze({progress:.5});
var independentA = Picture.native('native:crossfade',[a,b],frozenParams);
var independentB = Picture.native('native:crossfade',[a,b],frozenParams);
var independentSample = independentB.sample(0);
independentA.progress(1);
insist(JSON.stringify(independentA.sample(0)) === JSON.stringify(b.sample(0)), 'frozen progress replacement');
insist(JSON.stringify(independentB.sample(0)) === JSON.stringify(independentSample), 'independent sibling params');
independentA.set({});
insist(JSON.stringify(independentA.sample(0)) === JSON.stringify(a.sample(0)), 'set empty restores defaults');
independentA.dispose(); independentB.dispose();
var keyed = Picture.native('native:crossfade',[a,b],{progress:keys});
insist(JSON.stringify(keyed.sample(1)) === JSON.stringify(Picture.native('native:crossfade',[a,b],{progress:.5}).sample(1)), 'key midpoint');
var color = Picture.native('native:chroma-key',[a],{key:{value:[0,1,0],interpolation:'hold',keys:[]}}); color.sample(0);
var wide = source({width:2049,height:1}); insist(wide.sample(0).pixels.length === 2049, 'native extent independent of frei0r'); wide.dispose();
var output = new Screen(); a.render(output,.5); gc(); a.render(output,.5); a.reset();
bad('unknown','unknown native operation',function(){Picture.native('builtin:brightness',[a],{});});
bad('params type','parameters must be an object',function(){Picture.native('native:brightness',[a],false);});
bad('params zero','parameters must be an object',function(){Picture.native('native:brightness',[a],0);});
bad('params string','parameters must be an object',function(){Picture.native('native:brightness',[a],'');});
bad('source arity','arity',function(){Picture.native('native:source',[a],{width:17,height:9});});
bad('solid color required','color',function(){Picture.native('native:solid',[],{width:17,height:9});});
bad('solid unsigned color','color',function(){Picture.native('native:solid',[],{width:17,height:9,color:-1});});
bad('unary arity','arity',function(){Picture.native('native:brightness',[],{});});
bad('mix arity','arity',function(){Picture.native('native:crossfade',[a],{});});
bad('matte arity','arity',function(){Picture.native('native:luma-matte',[a,b],{});});
bad('width','width',function(){source({width:0,height:9});});
bad('height','height',function(){source({width:17,height:1.5});});
bad('missing dimensions','width',function(){source({});});
bad('extent','width',function(){source({width:8193,height:9});});
bad('budget','64 MiB',function(){source({width:8192,height:8192});});
bad('typed amount','amount',function(){Picture.native('native:brightness',[a],{amount:true});});
bad('unknown parameter','unknown native parameter',function(){Picture.native('native:brightness',[a],{p1:.5});});
bad('typed color','key',function(){Picture.native('native:chroma-key',[a],{key:[0,1]});});
bad('fractional radius','radius',function(){Picture.native('native:gaussian-blur',[a],{radius:1.5});});
var failing = Picture.native('native:brightness',[a],{amount:function(){throw new Error('control sentinel');}});
bad('exception','control sentinel',function(){failing.sample(0);});
bad('nonfinite','amount',function(){Picture.native('native:brightness',[a],{amount:function(){return NaN;}}).sample(0);});
var mismatch = source({width:1,height:1});
bad('geometry','identical geometry',function(){Picture.native('native:crossfade',[a,mismatch],{}).sample(0);});
var tail = a;
for(var i=0;i<63;++i) tail = Picture.native('native:brightness',[tail],{});
tail.sample(0);
picture_sample(tail.native,0);
bad('depth','64 operations',function(){Picture.native('native:brightness',[tail],{}).sample(0);});
bad('shared deep path','64 operations',function(){Picture.native('native:crossfade',[a,tail],{}).sample(0);});
bad('native depth','64 operations',function(){picture_sample(Picture.native('native:brightness',[tail],{}).native,0);});
bad('native cached depth','64 operations',function(){picture_sample(Picture.native('native:crossfade',[a,tail],{}).native,0);});
bad('future type','amount',function(){Picture.native('native:brightness',[a],{amount:{value:0,interpolation:'hold',keys:[{at:{num:10,den:1},value:true}]}});});
bad('undefined callback','amount',function(){Picture.native('native:brightness',[a],{amount:function(){}}).sample(0);});
bad('unknown callback','unknown native parameter',function(){Picture.native('native:brightness',[a],{bad:function(){return 0;}});});
var cycle = Picture.native('native:brightness',[a],{}); cycle.inputs[0] = cycle;
bad('cycle','cycle',function(){cycle.sample(0);});
var invalidKeys = {value:[0,1,0],interpolation:'linear',keys:[]};
bad('typed keys','only numeric',function(){Picture.native('native:chroma-key',[a],{key:invalidKeys});});
var disposed = source(); disposed.dispose(); disposed.dispose();
bad('disposed','disposed',function(){disposed.sample(0);});
a.dispose(); diamond.dispose(); shared.dispose(); b.dispose(); color.dispose(); keyed.dispose();
echo('NATIVE:'+JSON.stringify(evidence)); quit();
