function insist(v,why) {if(!v)throw Error(why);}
var output=new Screen(),record={kind:OBSERVE_CASE,traces:[],calls:0};
function make(seed) {
    var source=Picture.native('native:source',[],{width:32,height:16,seed:seed===undefined?0x00102030:seed});
    var grade=Picture.native('native:brightness',[source],{amount:function(){++record.calls;gc();return 0;}});
    return Picture.native('native:contrast',[grade],{amount:1});
}
function render(node) {node.render(output,.125);record.traces.push(picture_trace());}
var root=null;
if(OBSERVE_CASE==='gc') {
    var before=picture_trace().finalizedOperations;
    (function(){var loose=make();render(loose);})();
    gc();gc();record.finalized=picture_trace().finalizedOperations-before;
    insist(record.finalized>=3,'forced collection finalized unreachable native operations');
} else {
    root=make();render(root);
    if(OBSERVE_CASE==='repeat')for(var i=0;i<5;++i)render(root);
    if(OBSERVE_CASE==='sample' || OBSERVE_CASE==='worker') {
        record.sample=root.sample(.125);record.traces.push(picture_trace());
        insist(record.sample.pixels.some(function(v){return (v>>>24)===0 && (v&0xffffff)!==0;}),'hidden RGB preserved');
    }
    if(OBSERVE_CASE==='source' || OBSERVE_CASE==='worker-source' || OBSERVE_CASE==='broad-source' || OBSERVE_CASE==='broad-worker-source') {
        var old=root;root=Picture.native('native:brightness',[output],{amount:0});
        if(OBSERVE_CASE.indexOf('broad-')===0)root=Picture.native('native:contrast',[root],{amount:1});
        render(root);record.sample=root.sample(.125);record.traces.push(picture_trace());old.dispose();
    }
    if(OBSERVE_CASE==='dispose' || OBSERVE_CASE==='empty' || OBSERVE_CASE==='broad-retire')root.dispose();
    if(OBSERVE_CASE==='replace') {
        var old=root;root=make(0xff102080);render(root);old.dispose();old=null;gc();gc();
    }
    if(OBSERVE_CASE==='reject') {
        var bad=Picture.native('native:source',[],{width:31,height:16});
        try {bad.render(output,0);throw Error('accepted bad extent');}catch(e){insist(String(e).indexOf('geometry')>=0,'extent error');}
        var soft=new Screen('soft');soft.init(1,1);
        try {picture_sample(soft,0,output);throw Error('accepted raw bad extent');}catch(e){insist(String(e).indexOf('geometry')>=0,'raw extent error');}
        bad=Picture.native('native:brightness',[root],{amount:function(){throw Error('control sentinel');}});
        try {bad.render(output,0);throw Error('accepted bad control');}catch(e){insist(String(e).indexOf('control sentinel')>=0,'control error');}
    }
}
echo('OBSERVATION:'+JSON.stringify(record));quit();
