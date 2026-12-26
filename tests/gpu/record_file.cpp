#include "gpu/record_file.h"
#include <iostream>
#include <chrono>
using namespace freej_gpu;
int main(int argc,char **argv)try {
  if(argc<4)throw std::runtime_error("encoder fault destination [protected input]");
  RecordingFileOptions options;options.destination=argv[3];
  const std::string encoder=argv[1],fault=argv[2];
  if(encoder!="vaapi")options.test_encoder=encoder;
  options.device="/freej-no-such-vaapi-device";
  if(fault!="none" && fault!="cancel" && fault!="empty" && fault!="missing-audio" && fault!="collapsed" && fault!="late-cancel" && fault!="budget" && fault!="audio-budget")options.test_fault=fault;
  if(argc>4)options.inputs.push_back(argv[4]);
  auto backend=std::make_shared<RecordingFile>(options);RecordingSink sink;
  RecordingConfig c;c.width=16;c.height=16;c.channels=2;c.sample_rate=48000;
  c.time_base_num=1;c.time_base_den=30000;c.format=freej_engine::FrameFormat::bgra32;c.byte_limit=1024*1024;
  if(fault=="collapsed") {c.channels=0;c.sample_rate=0;c.time_base_den=5000;}
  if(fault=="budget")c.byte_limit=1024;
  if(fault=="audio-budget") {c.width=4096;c.height=2046;c.channels=1;c.sample_rate=44100;
    c.time_base_den=1;c.byte_limit=32*1024*1024;}
  if(!sink.start(c,backend)) {std::cerr<<backend->error()<<'\n';return 2;}
  const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(15);
  auto wait=[&] {
    if(std::chrono::steady_clock::now()>deadline)throw std::runtime_error("bounded recording fixture deadline");
    backend->wait_for_progress(std::chrono::milliseconds(10));
  };
  for(int n=0;n<(fault=="empty"?0:12);++n) {
    auto image=std::make_shared<freej_engine::Frame>();image->layout={16,16,64,freej_engine::FrameFormat::bgra32};
    for(int y=0;y<16;++y)for(int x=0;x<16;++x) {
      const unsigned colors[]={0xffff0000,0xff00ff00,0xff0000ff,0xffffffff};image->pixels.push_back(colors[(y/8)*2+x/8]);
    }
    RecordingStamp stamp;stamp.frame=n;stamp.pts=n*1001;stamp.duration=1001;
    stamp.first_sample=(std::int64_t(n)*8008+4)/5;stamp.end_sample=(std::int64_t(n+1)*8008+4)/5;
    std::vector<float> audio((stamp.end_sample-stamp.first_sample)*2,float(n)/32.f);
    if(fault=="missing-audio" || fault=="collapsed") {stamp.first_sample=stamp.end_sample=0;audio.clear();}
    if(fault=="collapsed") {stamp.pts=n;stamp.duration=1;}
    for(;;) {
      auto result=sink.submit(stamp,audio,[&]{return image;});
      if(result==RecordingSubmit::queued)break;
      if(result!=RecordingSubmit::backpressure)throw std::runtime_error("submit failure: "+backend->error());
      if(sink.poll()==RecordingProgress::failed)throw std::runtime_error(backend->error());wait();
    }
    if(sink.poll()==RecordingProgress::failed)throw std::runtime_error(backend->error());
  }
  if(fault=="late-cancel") {
    while(sink.size() || backend->stats().frames!=12) {sink.poll();wait();}
    if(sink.finish()!=RecordingProgress::pending || !backend->wait_worker_done_for_test())throw std::runtime_error("late cancellation fixture");
    sink.cancel();if(backend->publish())throw std::runtime_error("late cancelled recording published");
    std::cerr<<"late cancellation rejected publication\n";return 3;
  }
  for(;;) {
    const auto progress=sink.finish();
    if(progress==RecordingProgress::complete)break;
    if(progress==RecordingProgress::failed)throw std::runtime_error(backend->error());wait();
  }
  if(!backend->publish([&]{return fault=="cancel";}))throw std::runtime_error(backend->error());
  const auto stats=backend->stats();
  if(stats.frames!=12 || stats.audio_samples!=19220 || stats.staged_bytes!=12288)throw std::runtime_error("recording counters");
  std::cout<<"recording PASS frames="<<stats.frames<<" audio="<<stats.audio_samples<<" staged="<<stats.staged_bytes<<" upload="<<stats.upload_bytes<<'\n';
  return 0;
}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 3;}
