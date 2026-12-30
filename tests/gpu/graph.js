function insist(v,why) {if(!v)throw new Error(why);}
var output=new Screen(), rows=[], calls=0;
var inventory=Picture.catalog().effects;
var builtin=inventory.some(function(e){return e.id==='builtin:xfade0r';});
var mixer=builtin?'builtin:xfade0r':inventory.filter(function(e){return e.display_name==='Transition_fixture';})[0].id;
function src(seed){return Picture.native('native:source',[],{width:32,height:16,seed:seed===undefined?0x40102030:seed});}
function native(id,inputs,params){return Picture.native('native:'+id,inputs,params||{});}
function plug(a,b){return Picture.mix(mixer,[a,b],builtin?{p1:.5}:{});}
var flushSource=new Screen('soft');flushSource.init(8,8);
var flushFirst=native('crossfade',[flushSource,flushSource],{progress:0});
var flush=native('crossfade',[flushFirst,flushFirst],{progress:0});
function settle(){insist(flush.sample(0).pixels.length===64,'validation fence observation');}
function run(name,node) {
    settle();
    var before=calls;node.render(output,.125);var render=picture_trace();
    var frame=node.sample(.125),sample=picture_trace();
    rows.push({name:name,render:render,sample:sample,frame:frame,calls:calls-before});
    // Explicit validation observation settles real fences between cases. It is
    // separate from the measured full-canvas render and sample boundaries.
    settle();
    // Keep roots alive so the separate native capture observes the final render.
    return node;
}
var a=src(),b=src(0x80104060),c=src(0x201080a0);
var allnative=native('contrast',[native('gaussian-blur',[native('brightness',[a],{amount:.1})],{radius:1})],{amount:1.2});
run('all-native',allnative);
run('convolution',native('convolution3x3',[a],{weights:[-105,261,0,142,-185,0,73,99,-13],bias:-1093}));
run('glow',native('glow',[a],{radius:4,threshold:192,spread:48,gain:173,color:0x49d7ff}));
var hidden=src(0x00102030);
run('invert',native('invert',[hidden]));
run('sobel',native('sobel',[hidden]));
if(builtin) {
    for (var pair of [['invert','invert0r'],['sobel','sobel']]) {
        var reference=Picture.filter(hidden,'builtin:'+pair[1],{}).sample(.125);
        insist(JSON.stringify(reference.pixels)===JSON.stringify(rows.find(function(row) {
            return row.name===pair[0];
        }).frame.pixels), 'real provider differs from native '+pair[0]);
    }
}
run('all-plugin',plug(plug(a,b),b));
run('plugin-gpu',native('contrast',[native('brightness',[plug(a,b)],{amount:.1})],{amount:1.2}));
var up=native('brightness',[a],{amount:.1});
run('gpu-plugin-gpu',native('gaussian-blur',[native('contrast',[plug(up,b)],{amount:1.2})],{radius:1}));
function grade(input, length) {
    var effects=['brightness','contrast','saturation'], amounts=[.035,1.08,.72];
    for(var i=0;i<length;++i)input=native(effects[i%3],[input],{amount:amounts[i%3]});
    return input;
}
for(var length of [1,3,8,9])run('chain-'+length,grade(a,length));
run('chain-key',grade(native('chroma-key',[grade(a,3)],{key:[.7,.65,.17],threshold:.065}),3));
run('chain-no-key',grade(grade(a,3),3));
run('chain-plugin',grade(plug(grade(a,3),b),3));
var fork=grade(a,2);
run('chain-fork',native('luma-matte',[grade(fork,2),grade(fork,3),fork],{progress:.5}));
run('chain-repeat',native('crossfade',[fork,fork],{progress:.5}));
var shared=native('brightness',[a],{amount:function(){++calls;gc();return .1;}});
run('diamond',native('crossfade',[native('contrast',[shared],{amount:1.2}),native('saturation',[shared],{amount:.5})],{progress:.5}));
run('mixer2',native('wipe-right',[a,b],{progress:.5}));
run('mixer3',native('luma-matte',[a,b,c],{progress:.5}));
run('cpu-diamond',native('crossfade',[plug(up,b),plug(up,b)],{progress:.5}));
if(builtin)run('plugin-mixer3',native('contrast',[native('brightness',[Picture.mix('builtin:RGB',[a,b,c],{})],{amount:.1})],{amount:1.2}));
// Screen reads the ordinary stack, never a previously rendered graph.
var ordinary=native('brightness',[output],{amount:0});
var first=ordinary.sample(0);settle();ordinary.render(output,0);settle();
insist(JSON.stringify(first)===JSON.stringify(ordinary.sample(0)),'screen feedback');
run('screen-source',ordinary);
var counted=plug(up,b);
var last=run('shared-plugin',native('crossfade',[counted,counted],{progress:.5}));
var clockScreen=new Screen('soft');clockScreen.init(32,16);
var largeClock=plug(clockScreen,clockScreen).sample(1e12);
rows.push({name:'large-clock',sample:picture_trace(),frame:largeClock});
if(!builtin) {
    // More than 256 nodes, but shallow: preserve the existing CPU graph contract.
    var leaves=[];for(var i=0;i<130;++i)leaves.push(plug(a,b));
    while(leaves.length>1) {
        var next=[];for(var j=0;j<leaves.length;j+=2)next.push(j+1<leaves.length?plug(leaves[j],leaves[j+1]):leaves[j]);
        leaves=next;
    }
    var broad=leaves[0].sample(.125),broadTrace=picture_trace();
    insist(broad.pixels.length===512 && broadTrace.pluginCalls===259 && broadTrace.gpuNodes===0,'broad CPU graph');
    rows.push({name:'broad',sample:broadTrace,frame:broad});
}
echo('GRAPH:'+JSON.stringify({rows:rows,builtin:builtin}));quit();
