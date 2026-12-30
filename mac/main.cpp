#include "android.hpp"
#include "performance.hpp"
#include "surface.hpp"
#include <sys/file.h>
#include <fcntl.h>
#include <unistd.h>
#include <fstream>
#include <deque>

namespace fs=std::filesystem;
namespace sg {
namespace {
using Touch=Android::Touch;
struct Click{Touch what;u32 x,y;};
struct Lock {
    int fd;
    explicit Lock(const fs::path& p):fd(open(p.c_str(),O_RDWR|O_CREAT|O_CLOEXEC|O_NOFOLLOW,0600)){
        if(fd<0 || flock(fd,LOCK_EX|LOCK_NB)!=0){
            if(fd>=0)close(fd);
            throw std::runtime_error("Cannot lock profile. Close any other running copy of Six-Guns.");
        }
    }
    ~Lock(){close(fd);}
};
struct SessionLog:std::streambuf {
    std::ofstream file;
    std::streambuf* old;
    size_t remaining=2<<20;
    explicit SessionLog(const fs::path& name):file(name),old(std::cout.rdbuf(this)){}
    ~SessionLog()override{std::cout.rdbuf(old);}
    std::streamsize xsputn(const char* p,std::streamsize n)override{
        auto count=std::min<size_t>(n,remaining);
        if(count){file.write(p,count);remaining-=count;}
        return n;
    }
    int overflow(int c)override{
        if(c!=EOF && remaining){file.put(char(c));--remaining;}
        return 0;
    }
    int sync()override{file.flush();return 0;}
};
unsigned key(SDL_Keycode k){
    if(k>=SDLK_a&&k<=SDLK_z)return 'A'+k-SDLK_a;
    if(k==SDLK_LSHIFT||k==SDLK_RSHIFT)return 16;
    if(k==SDLK_ESCAPE || k==SDLK_SPACE)return unsigned(k);
    return 0;
}
void run(const fs::path& home,const GameFiles& files,SDL_Window* win,Surface& surface){
    using Clock=std::chrono::steady_clock;
    auto prefs=home/"graphics.ini";
    auto options=DisplaySettings::readFile(prefs);
    if(!fs::exists(prefs)){options.height=900;options.fps=25;}
    options.height=std::clamp(options.height,720,1080);
    options.xess=0;options.xessFg=false;options.aa=AntiAliasing::Off;options.anisotropy=1;
    auto fullscreen=[&](bool yes){
        if(SDL_SetWindowFullscreen(win,yes?SDL_WINDOW_FULLSCREEN_DESKTOP:0)!=0)
            throw std::runtime_error(SDL_GetError());
    };
    if(options.fullscreen)fullscreen(true);
    auto file=home/"offline.sav";
    Zip apk(files.apk->bytes());
    PcInput controls;
    Perf::verbose=false;
    auto engine=std::make_unique<Android>();
    auto& host=*engine;
    host.startDirect(apk,files.expansions());
    host.playAudio=hostOption("SG_AUDIO")!="off";
    host.muteAudio=hostOption("SG_AUDIO")=="mute";
    host.loadProfile(file);
    if(fs::is_regular_file(file))fs::copy_file(file,home/"previous.sav",fs::copy_options::overwrite_existing);
    host.useAsyncCommit();
    const int w=options.width(),h=options.height;
    host.lifecycle(w,h);
    host.usePcInput(controls);
    host.video.current=options;
    bool manual=false,locked=false,down=false,active=true,world=false,done=false,typing=false;
    std::deque<Click> events;
    auto reset=[&]{
        controls.cancel();host.cancelClick();events.clear();
        if(down)events.push_back({Touch::Up,0,0});
        down=false;
    };
    auto cursor=[&]{
        bool alt=SDL_GetModState()&KMOD_ALT;
        controls.cursor(manual||alt);
        bool want=active && world && !manual && !alt && !host.editing();
        if(want!=locked){
            reset();
            if(SDL_SetRelativeMouseMode(want?SDL_TRUE:SDL_FALSE)==0)locked=want;
        }
    };
    auto click=[&](Touch action,int x,int y){
        int sw=0,sh=0;SDL_GetWindowSize(win,&sw,&sh);
        auto box=fit(sw,sh);if(box.w<=0||box.h<=0)return;
        x-=box.x;y-=box.y;
        if(action==Touch::Down){
            if(x<0||y<0||x>=box.w||y>=box.h)return;
            down=true;
        }else if(!down)return;
        if(action==Touch::Up)down=false;
        Click p{action,u32(std::clamp(x,0,box.w-1)*w/box.w),u32(std::clamp(y,0,box.h-1)*h/box.h)};
        if(action==Touch::Move && !events.empty() && events.back().what==action)events.back()=p;
        else if(events.size()<128)events.push_back(p);
        else reset();
    };
    auto next=Clock::now(),sample=next;
    unsigned count=0;
    SDL_StopTextInput();
    while(!done){
        SDL_Event e{};
        while(SDL_PollEvent(&e)){
            if(e.type==SDL_QUIT){done=true;break;}
            if(e.type==SDL_WINDOWEVENT){
                switch(e.window.event){
                case SDL_WINDOWEVENT_CLOSE:done=true;break;
                case SDL_WINDOWEVENT_FOCUS_LOST:case SDL_WINDOWEVENT_MINIMIZED:
                    active=false;reset();cursor();host.checkpoint();break;
                case SDL_WINDOWEVENT_FOCUS_GAINED:active=true;cursor();next=Clock::now();break;
                }
            }
            if(!active)continue;
            if(e.type==SDL_KEYDOWN||e.type==SDL_KEYUP){
                auto k=e.key.keysym.sym;
                bool pressed=e.type==SDL_KEYDOWN;
                if(!pressed){controls.key(key(k),false);cursor();continue;}
                if(e.key.repeat && !typing)continue;
                if(k==SDLK_q && (e.key.keysym.mod&KMOD_GUI)){done=true;break;}
                if(k==SDLK_F9){manual=!manual;cursor();}
                else if(k==SDLK_F11){
                    host.video.current.fullscreen=!host.video.current.fullscreen;
                    host.video.draft.fullscreen=host.video.current.fullscreen;
                    host.video.applied=true;
                }else if(k==SDLK_F10){SDL_SetWindowSize(win,w,h);}
                else if(typing || !world){
                    if(k==SDLK_RETURN||k==SDLK_BACKSPACE||k==SDLK_ESCAPE)host.key(char(k));
                }else if(locked || (PcInput::button(key(k))&PcInput::menus))controls.key(key(k),true);
                cursor();
            }else if(e.type==SDL_TEXTINPUT && typing){
                for(char c:e.text.text){if(!c)break;if(c>=32&&c<127)host.key(c);}
            }else if(e.type==SDL_MOUSEWHEEL){
                int delta=std::clamp(e.wheel.y,-6,6)*120;
                if(e.wheel.direction==SDL_MOUSEWHEEL_FLIPPED)delta=-delta;
                if(locked)controls.wheel(delta,SDL_GetModState()&KMOD_CTRL);
                else host.pcMapWheel(delta);
            }else if(e.type==SDL_MOUSEMOTION){
                if(locked)controls.motion(e.motion.xrel,e.motion.yrel);
                else if(down)click(Touch::Move,e.motion.x,e.motion.y);
            }else if(e.type==SDL_MOUSEBUTTONDOWN || e.type==SDL_MOUSEBUTTONUP){
                bool press=e.type==SDL_MOUSEBUTTONDOWN;
                if(locked){
                    if(e.button.button==SDL_BUTTON_LEFT)controls.key(1,press);
                    if(e.button.button==SDL_BUTTON_RIGHT)controls.key(2,press);
                }else if(e.button.button==SDL_BUTTON_LEFT)click(press?Touch::Down:Touch::Up,e.button.x,e.button.y);
            }
        }
        if(done)break;
        if(!active){SDL_Delay(40);continue;}
        if(!events.empty()){
            auto p=events.front();events.pop_front();
            if(p.what==Touch::Down && host.editing())host.key('\r');
            host.pointer(p.what,p.x,p.y);
        }
        const auto before=host.drawCount();
        host.frame(true);
        if(host.video.applied){
            auto& d=host.video.current;
            fullscreen(d.fullscreen);
            if(!d.writeFile(prefs))std::cerr<<"Could not save video settings\n";
            host.video.applied=false;
        }
        if(typing!=host.editing()){
            typing=host.editing();if(typing)SDL_StartTextInput();else SDL_StopTextInput();
        }
        auto ui=host.ui();
        world=ui.pcWorld() && !host.video.open() && !(ui.tutorial && ui.tip==33);
        cursor();
        host.checkpoint();
        auto draws=host.drawCount()-before;
        if(draws && host.present(&surface,draws))++count;
        auto now=Clock::now();
        if(now-sample>=std::chrono::seconds(5)){
            auto elapsed=std::chrono::duration<double>(now-sample).count();
            std::cout<<format("presented {:.1f} fps, {}x{}, target {}\n",count/elapsed,
                host.video.current.width(),host.video.current.height,host.video.current.fps)<<std::flush;
            sample=now;count=0;
        }
        next+=std::chrono::nanoseconds(1000000000/host.video.current.fps);
        if(now>next)next=now;
        else std::this_thread::sleep_until(next);
    }
    SDL_SetRelativeMouseMode(SDL_FALSE);
    host.checkpoint();host.finishCommit();host.drain();
}
}
}
int main(int argc,char** argv){
    using namespace sg;
    const bool verify=argc>1 && string_view(argv[1])=="--verify-files";
    const bool probe=argc>1 && string_view(argv[1])=="--check-engine";
    try{
        if(probe){
            require(argc==3,"Use --check-engine path/to/Six-Guns.apk");
            Package file(argv[2]);
            Zip apk(file.bytes());
            // Isolated JNI loading test only. Do not enter the lifecycle, open
            // a profile, load a level or write to the application directory.
            auto engine=std::make_unique<Android>();
            engine->startDirect(apk,{});
            std::cout<<"Engine startup through JNI_OnLoad passed. Game data was not tested.\n";
            return 0;
        }
        if(verify){
            GameFiles::open(argc>2?fs::path(argv[2]):fs::path("GameFiles"));
            std::cout<<"All three files matched.\n";return 0;
        }
        const auto* user=std::getenv("HOME");
        require(user && *user,"Missing home directory");
        const auto home=fs::path(user)/"Library/Application Support/SixGunsIntel";
        fs::create_directories(home/"GameFiles");
        Lock lock(home/"profile.lock");
        SessionLog log(home/"session.log");
        struct Quit{~Quit(){SDL_Quit();}} quit;
        require(SDL_Init(SDL_INIT_VIDEO|SDL_INIT_EVENTS)==0,SDL_GetError());
        if(SDL_InitSubSystem(SDL_INIT_AUDIO)!=0)std::cerr<<"Audio unavailable. Using timed fallback.\n";
        auto dir=home/"GameFiles";
        if(argc==2)dir=fs::absolute(argv[1]);
        else if(fs::is_empty(dir)){
            std::unique_ptr<char,decltype(&SDL_free)> base(SDL_GetBasePath(),SDL_free);
            if(base){
                auto bundle=fs::path(base.get()).lexically_normal();
                while(!bundle.empty() && bundle!=bundle.root_path() && bundle.extension()!=".app")bundle=bundle.parent_path();
                auto sibling=bundle.parent_path()/"GameFiles";
                if(bundle.extension()==".app" && fs::is_directory(sibling))dir=sibling;
            }
        }
        auto files=GameFiles::open(dir);
        std::unique_ptr<SDL_Window,decltype(&SDL_DestroyWindow)> win(
            SDL_CreateWindow("Six-Guns",SDL_WINDOWPOS_CENTERED,SDL_WINDOWPOS_CENTERED,1152,648,
              SDL_WINDOW_METAL|SDL_WINDOW_RESIZABLE|SDL_WINDOW_ALLOW_HIGHDPI),SDL_DestroyWindow);
        require(bool(win),SDL_GetError());
        Surface surface;surface.open(win.get());
        run(home,files,win.get(),surface);
        return 0;
    }catch(const std::exception& ex){
        std::cerr<<ex.what()<<'\n';
        if(!probe && !verify)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR,"Six-Guns • Intel Mac",ex.what(),nullptr);
        return 2;
    }
}
