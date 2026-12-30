#include "playback.hpp"
#include <SDL.h>
namespace sg {
struct Playback::Device {
    SDL_AudioDeviceID id{};
    u32 align{}, perSecond{};
    bool active=false;
    ~Device(){if(id) SDL_CloseAudioDevice(id);}
};
Playback::Playback(u32 rate,u32 mask,u32 fmt,bool mute) {
    if(mute || !SDL_WasInit(SDL_INIT_AUDIO))return;
    SDL_AudioSpec spec{};
    spec.channels=mask==12?2:1;
    spec.freq=int(rate);
    spec.samples=1024;
    spec.format=fmt==2?AUDIO_S16LSB:AUDIO_U8;
    auto d=std::make_unique<Device>();
    d->align=spec.channels*(fmt==2?2:1);
    d->perSecond=rate*d->align;
    d->id=SDL_OpenAudioDevice(nullptr,0,&spec,nullptr,0);
    if(d->id) device=std::move(d);
    else std::cerr<<"Audio unavailable: "<<SDL_GetError()<<'\n';
}
Playback::~Playback()=default;
void Playback::play(){
    if(device){device->active=true;SDL_PauseAudioDevice(device->id,0);}
}
void Playback::pause(bool flush){
    if(!device)return;
    device->active=false;
    SDL_PauseAudioDevice(device->id,1);
    if(flush)SDL_ClearQueuedAudio(device->id);
}
int Playback::write(string_view pcm){
    if(!device || pcm.size()>(1<<20) || pcm.size()%device->align)return -1;
    if(pcm.empty())return 0;
    auto& d=*device;
    auto ms=u64(SDL_GetQueuedAudioSize(d.id))*1000/d.perSecond;
    if(ms>220)return d.active?-2:-1;
    if(SDL_QueueAudio(d.id,pcm.data(),Uint32(pcm.size()))<0)return -1;
    if(!d.active)return -1;
    ms+=pcm.size()*1000/d.perSecond;
    return ms>110?int(std::min<u64>(100,ms-110)):0;
}
}
