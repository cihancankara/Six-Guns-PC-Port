#include "cpu.hpp"
#include "graphics.hpp"
#include "surface.hpp"
#include "archive.hpp"
#include "playback.hpp"
#include "posix.hpp"
#include <GLES3/gl3.h>

// No game generated translation units in this executable.
extern "C" void sg_install(SgFunction*) {}
extern "C" void sg_install_extra(SgFunction*) {}
extern "C" uint64_t check_access(uint8_t*,uint8_t*,uint64_t,int);

using namespace sg;
template<class F> void rejects(F f){
    try{f();}catch(const std::exception&){return;}
    throw std::runtime_error("expected rejection");
}
void memory(Cpu& cpu){
    u8 flags[]={3,3};
    std::array<u8,8192> arena{};
    require(check_access(flags,arena.data(),4093,1)==42,"unaligned read");
    flags[1]=1;
    rejects([&]{check_access(flags,arena.data(),4093,1);});
    flags[1]=0;
    rejects([&]{check_access(flags,arena.data(),4093,0);});
    rejects([&]{check_access(flags,arena.data(),UINT64_MAX,0);});
    cpu.map(0x10000,8192);
    cpu.store<u64>(0x10004,87);
    cpu.protect(0x10000,4096,UC_PROT_READ);
    require(cpu.load<u64>(0x10004)==87,"guest memory");
    rejects([&]{cpu.store<u32>(0x10004,0);});
    cpu.release(0x10000,8192);
    rejects([&]{cpu.load<u64>(0x10004);});
    cpu.map(0x10000,8192);
    require(cpu.load<u64>(0x10004)==0,"reused address was not cleared");
    for(int i=0;i<3;i++){
        Buffer test(13,42);
        auto addr=cpu.mapFile(test);
        require(cpu.load<u8>(addr+12)==42,"file mapping");
        rejects([&]{cpu.store<u8>(addr+1,0);});
        cpu.unmapFile(addr,test.size());
        rejects([&]{cpu.load<u8>(addr);});
    }
}
void rendering(Cpu& cpu){
    auto area=fit(3072,1920);
    require(area.x==0 && area.y==96 && area.w==3072 && area.h==1728,"letterboxing");
    Surface surface;surface.open(nullptr);
    Graphics gpu(160,90);
    gpu.clearAndVerify(true);
    auto call=[&](string_view name,std::initializer_list<u64> args){
        int i=0;for(auto x:args)cpu.set(i++,x);
        while(i<8)cpu.set(i++,0);
        return gpu.shaderCommand(cpu,name).value();
    };
    gpu.setState("glStencilFunc",GL_ALWAYS,1,255,0);
    gpu.setState("glStencilOpSeparate",GL_FRONT_AND_BACK,GL_KEEP,GL_KEEP,GL_REPLACE);
    auto resource=[&](string_view name,std::initializer_list<u64> args){
        int i=0;for(auto x:args)cpu.set(i++,x);
        gpu.resourceCommand(cpu,name);
    };
    resource("glGenTextures",{1,0x10400});
    auto tex=cpu.load<u32>(0x10400);
    gpu.setState("glBindTexture",GL_TEXTURE_2D,tex,0,0);
    cpu.store<u64>(0x10500,0);
    resource("glCompressedTexImage2D",{GL_TEXTURE_2D,0,0x8d64,4,4,0,8,0x10500});
    gpu.setState("glTexParameteri",GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST,0);
    auto program=call("glCreateProgram",{});
    auto shader=[&](u32 kind,const string& source){
        auto id=call("glCreateShader",{kind});
        cpu.store<u64>(0x10000,0x10100);
        cpu.put(0x10100,{reinterpret_cast<const u8*>(source.c_str()),source.size()+1});
        call("glShaderSource",{id,1,0x10000,0});
        call("glCompileShader",{id});
        call("glAttachShader",{program,id});
        call("glDeleteShader",{id});
    };
    shader(GL_VERTEX_SHADER,"attribute vec2 point; void main(){gl_Position=vec4(point,0.,1.);}");
    shader(GL_FRAGMENT_SHADER,"precision mediump float; void main(){gl_FragColor=vec4(0.,1.,0.,1.);}");
    const u8 attr[]="point";
    cpu.put(0x10000,attr);
    call("glBindAttribLocation",{program,0,0x10000});
    call("glLinkProgram",{program});
    call("glUseProgram",{program});
    const float verts[]={-1,-1,1,-1,0,1};
    cpu.put(0x10200,{reinterpret_cast<const u8*>(verts),sizeof verts});
    call("glVertexAttribPointer",{0,2,GL_FLOAT,0,0,0x10200});
    gpu.setState("glEnableVertexAttribArray",0,0,0,0);
    call("glDrawArrays",{GL_TRIANGLES,0,3});
    gpu.finishDisplay();
    require(gpu.readPixel(80,45)==0xff00ff00,"triangle pixel");
    require(gpu.readPixel(1,1)==0,"outside triangle");
    const u8 indices[]={0,1,2};
    cpu.put(0x10300,indices);
    call("glDrawElements",{GL_TRIANGLES,3,GL_UNSIGNED_BYTE,0x10300});
    require(gpu.drawCount()==2,"draw count");
    require(gpu.integer(GL_ELEMENT_ARRAY_BUFFER_BINDING)==0,"index staging leaked");
    resource("glGenBuffers",{1,0x10410});
    auto buffer=cpu.load<u32>(0x10410);
    gpu.setState("glBindBuffer",GL_ELEMENT_ARRAY_BUFFER,buffer,0,0);
    resource("glBufferData",{GL_ELEMENT_ARRAY_BUFFER,3,0x10300,GL_STATIC_DRAW});
    call("glDrawElements",{GL_TRIANGLES,3,GL_UNSIGNED_BYTE,0});
    rejects([&]{call("glDrawElements",{GL_TRIANGLES,4,GL_UNSIGNED_BYTE,0});});
    resource("glDeleteBuffers",{1,0x10410});
    resource("glDeleteTextures",{1,0x10400});
    gpu.finishDisplay();
    gpu.present(&surface);
    DisplaySettings defaults;
    require(defaults.height==900 && defaults.fps==25,"default display");
    gpu.configure(defaults,0,nullptr);
    gpu.clearAndVerify(true);
    gpu.present(&surface);
    std::cout<<"Graphics test passed on "<<glGetString(GL_RENDERER)<<"\n";
}
int main(int argc,char** argv) try {
    require(SDL_Init(SDL_INIT_AUDIO)==0,SDL_GetError());
    struct Quit{~Quit(){SDL_Quit();}} quit;
    Playback audio(44100,12,2,false);
    audio.play();
    require(audio.write(string(4096,0))>=0,"audio queue");
    audio.pause(true);
    auto cpu=std::make_unique<Cpu>();
    memory(*cpu);
    rendering(*cpu);
    require(sha256({})=="e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855","hash");
    require(mac::base64("YWI=")=="ab","base64");
    rejects([]{mac::base64("!");});
    rejects([]{Zip z(Bytes{});});
    if(argc==2){
        Package apk(argv[1]);
        Zip z(apk.bytes());
        require(z.contains("lib/arm64-v8a/libAndroid.so"),"ARM64 library missing");
        std::cout<<"Verified APK with "<<z.size()<<" members\n";
    }
    std::cout<<"Memory, audio and package checks passed\n";
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
