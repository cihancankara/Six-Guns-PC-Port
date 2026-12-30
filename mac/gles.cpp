// Use the Android GLES entry points directly on ANGLE/Metal.
// Only offsets into checked guest buffers are ever submitted to GL.
#include "graphics.hpp"
#include "cpu.hpp"
#include "parallel.hpp"
#include "surface.hpp"
#include <GLES3/gl3.h>
#include <set>

namespace sg {
namespace {
#include "texture.inl"
void checkGL(string_view where){
    if(auto e=glGetError()) throw Unsupported(format("{}: GL {:#x}",where,e));
}
float scalar(Cpu& cpu,int i){return std::bit_cast<float>(u32(cpu.reg(UC_ARM64_REG_S0+i)));}
void checkShader(GLuint id,bool program){
    GLint success{};
    if(program)glGetProgramiv(id,GL_LINK_STATUS,&success);
    else glGetShaderiv(id,GL_COMPILE_STATUS,&success);
    if(!success){
        char log[2048]{};
        if(program)glGetProgramInfoLog(id,sizeof log,nullptr,log);
        else glGetShaderInfoLog(id,sizeof log,nullptr,log);
        throw Unsupported(string(program?"Link failed: ":"Shader failed: ")+log);
    }
}
void gen(Cpu& cpu,u32 count,u64 addr,void(*fn)(GLsizei,GLuint*)){
    require(count<=4096,"object count");
    std::vector<GLuint> ids(count);
    fn(count,ids.data());cpu.put(addr,raw(ids));
}
auto list(Cpu& cpu,u32 count,u64 addr){
    require(count<=4096,"object count");
    std::vector<GLuint> ids(count);
    fetchArray(cpu,addr,ids);return ids;
}
}
struct Graphics::State {
    GLuint frame=0,depth=0,color=0,guest=0,vbo=0,ibo=0,program=0,streamIndices=0;
    GLint logicalW,logicalH,width=0,height=0,unpack=4;
    GLint viewport[4]{},scissor[4]{};
    u32 draws=0,characters=0;
    bool vsync=true;
    std::set<u32> characterPrograms;
    struct Attribute {
        bool enabled=false,defined=false;
        GLuint vbo=0,stream=0,size=0,type=0,stride=0;
        bool normalized=false;
        u64 offset=0;
        Buffer staging;
    };
    std::array<Attribute,32> attributes{};
    std::map<GLuint,Buffer> buffers;
    Buffer indices;
    explicit State(int w,int h):logicalW(w),logicalH(h){
        viewport[2]=scissor[2]=w;viewport[3]=scissor[3]=h;
        glGenFramebuffers(1,&frame);
        glGenRenderbuffers(1,&depth);
        glGenRenderbuffers(1,&color);
        resize(w,h);
    }
    ~State(){
        for(auto& a:attributes)if(a.stream)glDeleteBuffers(1,&a.stream);
        if(streamIndices)glDeleteBuffers(1,&streamIndices);
        glDeleteFramebuffers(1,&frame);glDeleteRenderbuffers(1,&depth);glDeleteRenderbuffers(1,&color);
    }
    void applyViewport() const {
        auto box=[&](const GLint* rect,auto set){
            auto scale=[&](int n){return guest?n:int(std::lround(double(n)*height/logicalH));};
            set(scale(rect[0]),scale(rect[1]),scale(rect[2]),scale(rect[3]));
        };
        box(viewport,glViewport);box(scissor,glScissor);
    }
    void bind(GLuint id){
        require(id!=frame,"reserved host framebuffer");
        guest=id;
        glBindFramebuffer(GL_FRAMEBUFFER,guest?guest:frame);
        applyViewport();
    }
    void resize(int w,int h){
        if(w==width && h==height)return;
        require(w>0 && h>0 && w<=3840 && h<=2160,"invalid render size");
        GLint previous=0;glGetIntegerv(GL_RENDERBUFFER_BINDING,&previous);
        width=w;height=h;
        glBindFramebuffer(GL_FRAMEBUFFER,frame);
        glBindRenderbuffer(GL_RENDERBUFFER,color);
        glRenderbufferStorage(GL_RENDERBUFFER,GL_RGBA8,w,h);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_RENDERBUFFER,color);
        glBindRenderbuffer(GL_RENDERBUFFER,depth);
        glRenderbufferStorage(GL_RENDERBUFFER,GL_DEPTH24_STENCIL8,w,h);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER,GL_DEPTH_STENCIL_ATTACHMENT,GL_RENDERBUFFER,depth);
        require(glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE,"render target incomplete");
        glBindRenderbuffer(GL_RENDERBUFFER,previous);
        bind(guest);
        checkGL("resize");
    }
    void draw(Cpu& cpu,bool indexed){
        const u32 mode=cpu.arg(0),count=cpu.arg(indexed?1:2);
        if(count==0)return;
        const u32 first=indexed?0:cpu.arg(1),type=indexed?cpu.arg(2):0;
        require(mode<=6 && count<=1000000 && first<=1000000,"draw extent");
        const void* pointer=nullptr;
        u32 top=first+count-1;
        bool arrays=false;
        for(auto& a:attributes) if(a.enabled && !a.vbo) arrays=true;
        if(indexed){
            const auto off=cpu.arg(3);
            const u32 step=type==GL_UNSIGNED_SHORT?2:type==GL_UNSIGNED_BYTE?1:type==GL_UNSIGNED_INT?4:0;
            require(step && !(off%step),"index format");
            Bytes span;
            if(ibo){
                span=slice(buffers.at(ibo),off,count*step);
                pointer=reinterpret_cast<const void*>(off);
            }else{
                indices.resize(count*step);
                cpu.get(off,indices);span=indices;
            }
            if(arrays){
                top=0;
                for(u32 i=0;i<count;++i){
                    u32 j=0;std::memcpy(&j,span.data()+i*step,step);
                    top=std::max(top,j);
                }
                require(top<=1000000,"vertex index bound");
            }
        }
        for(GLuint i=0;i<attributes.size();++i){
            auto& a=attributes[i];
            if(!a.enabled)continue;
            require(a.defined,"unset vertex attribute");
            if(a.vbo)continue;
            u32 bytes=0;
            switch(a.type){
                case GL_BYTE:case GL_UNSIGNED_BYTE:bytes=1;break;
                case GL_SHORT:case GL_UNSIGNED_SHORT:case GL_HALF_FLOAT:bytes=2;break;
                case GL_FLOAT:case GL_FIXED:bytes=4;break;
                default:throw Unsupported("vertex component format");
            }
            const u64 packed=a.size*bytes, length=packed+u64(top)*(a.stride?a.stride:packed);
            require(length<=64ull<<20,"vertex buffer limit");
            a.staging.resize(length);
            cpu.get(a.offset,a.staging);
            if(!a.stream)glGenBuffers(1,&a.stream);
            glBindBuffer(GL_ARRAY_BUFFER,a.stream);
            glBufferData(GL_ARRAY_BUFFER,length,a.staging.data(),GL_STREAM_DRAW);
            glVertexAttribPointer(i,a.size,a.type,a.normalized,a.stride,nullptr);
        }
        if(arrays)glBindBuffer(GL_ARRAY_BUFFER,vbo);
        if(indexed){
            // Use a real element buffer on Metal even for client indices.
            if(!ibo){
                if(!streamIndices)glGenBuffers(1,&streamIndices);
                glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,streamIndices);
                glBufferData(GL_ELEMENT_ARRAY_BUFFER,indices.size(),indices.data(),GL_STREAM_DRAW);
            }
            glDrawElements(mode,count,type,pointer);
            if(!ibo)glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,0);
        }
        else glDrawArrays(mode,first,count);
        ++draws;if(characterPrograms.contains(program))++characters;
    }
};
Graphics::Graphics(u32 w,u32 h):gpu(std::make_unique<State>(w,h)){}
Graphics::~Graphics()=default;
void Graphics::configure(const DisplaySettings& d,u64,GraphicsMenu* menu){
    if(menu){menu->srAvailable=false;menu->fgAvailable=false;}
    gpu->resize(d.width(),d.height);
    if(d.vsync!=gpu->vsync){
        eglSwapInterval(eglGetCurrentDisplay(),d.vsync?1:0);gpu->vsync=d.vsync;
    }
}
void Graphics::prepareMaterials(Bytes,bool){} // Compile the actual guest GLSL at glCompileShader.
bool Graphics::startScene(bool,u32,u32,bool,bool){return false;} // Draw every frame.
void Graphics::finishScene(bool){}
Graphics::XeStats Graphics::xeStats()const{return {};}
u64 Graphics::motionFrames()const{return 0;}
u32 Graphics::drawCount()const{return gpu->draws;}
u32 Graphics::characterDrawCount()const{return gpu->characters;}
void Graphics::finishDisplay(){checkGL("finish display");}
void Graphics::finishFrame(bool wait){if(wait)glFinish();else glFlush();}
void Graphics::present(void* window){
    auto& target=*static_cast<Surface*>(window);
    auto [w,h]=target.extent();
    if(w<2 || h<2)return;
    const auto box=fit(w,h);
    bool scissor=glIsEnabled(GL_SCISSOR_TEST);
    GLboolean mask[4];glGetBooleanv(GL_COLOR_WRITEMASK,mask);
    glDisable(GL_SCISSOR_TEST);glColorMask(true,true,true,true);
    glBindFramebuffer(GL_READ_FRAMEBUFFER,gpu->frame);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,0);
    const GLfloat black[]={0,0,0,1};glClearBufferfv(GL_COLOR,0,black);
    glBlitFramebuffer(0,0,gpu->width,gpu->height,box.x,box.y,box.x+box.w,box.y+box.h,GL_COLOR_BUFFER_BIT,GL_LINEAR);
    gpu->bind(gpu->guest);
    if(scissor)glEnable(GL_SCISSOR_TEST);
    glColorMask(mask[0],mask[1],mask[2],mask[3]);
    checkGL("present");target.swap();
}
u32 Graphics::readPixel(u32 x,u32 y){
    require(x<u32(gpu->width) && y<u32(gpu->height),"pixel bounds");
    u32 pixel{};glReadPixels(x,gpu->height-1-y,1,1,GL_RGBA,GL_UNSIGNED_BYTE,&pixel);
    checkGL("read pixel");return pixel;
}
void Graphics::clearAndVerify(bool test){
    if(test)glClearColor(64.f/255.f,128.f/255.f,1,1);
    glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
    if(test){
        require(readPixel(0,0)==0xffff8040u,"RGBA readback mismatch");
        glClearColor(0,0,0,0);
        glClear(GL_COLOR_BUFFER_BIT);
    }
}
string Graphics::query(u32 token)const{
    if(token==GL_EXTENSIONS)return {};
    if(token==GL_VERSION)return "OpenGL ES 2.0";
    if(auto text=glGetString(token))return reinterpret_cast<const char*>(text);
    throw Unsupported("GLES device query");
}
u32 Graphics::integer(u32 token)const{
    if(token==GL_FRAMEBUFFER_BINDING)return gpu->guest;
    if(token==GL_NUM_COMPRESSED_TEXTURE_FORMATS)return 0;
    switch(token){
    case GL_MAX_TEXTURE_IMAGE_UNITS:case GL_MAX_TEXTURE_SIZE:case GL_MAX_CUBE_MAP_TEXTURE_SIZE:
    case GL_MAX_VERTEX_ATTRIBS:case GL_RED_BITS:case GL_GREEN_BITS:case GL_BLUE_BITS:
    case GL_ALPHA_BITS:case GL_DEPTH_BITS:case GL_STENCIL_BITS:case GL_RENDERBUFFER_BINDING:
    case GL_ARRAY_BUFFER_BINDING:case GL_ELEMENT_ARRAY_BUFFER_BINDING:case GL_CURRENT_PROGRAM:
    case GL_ACTIVE_TEXTURE:case GL_TEXTURE_BINDING_2D:case GL_UNPACK_ALIGNMENT:case GL_PACK_ALIGNMENT:{
        GLint n{};glGetIntegerv(token,&n);return n;
    }
    default:throw Unsupported(format("glGetIntegerv({:#x})",token));
    }
}
void Graphics::setState(string_view n,u32 a,u32 b,u32 c,u32 d){
    auto f=[](u32 x){return std::bit_cast<float>(x);};
    auto& s=*gpu;
    if(n=="glClearColor")glClearColor(f(a),f(b),f(c),f(d));
    else if(n=="glClearDepthf")glClearDepthf(f(a));
    else if(n=="glClearStencil")glClearStencil(a);
    else if(n=="glStencilFunc")glStencilFunc(a,b,c);
    else if(n=="glStencilOpSeparate")glStencilOpSeparate(a,b,c,d);
    else if(n=="glDepthRangef")glDepthRangef(f(a),f(b));
    else if(n=="glLineWidth")glLineWidth(f(a));
    else if(n=="glDepthMask")glDepthMask(a);
    else if(n=="glDepthFunc")glDepthFunc(a);
    else if(n=="glClear")glClear(a);
    else if(n=="glColorMask")glColorMask(a,b,c,d);
    else if(n=="glActiveTexture")glActiveTexture(a);
    else if(n=="glBindTexture")glBindTexture(a,b);
    else if(n=="glTexParameteri")glTexParameteri(a,b,c);
    else if(n=="glEnable")glEnable(a);
    else if(n=="glDisable")glDisable(a);
    else if(n=="glBindFramebuffer")s.bind(b);
    else if(n=="glBindRenderbuffer")glBindRenderbuffer(a,b);
    else if(n=="glEnableVertexAttribArray"){s.attributes.at(a).enabled=true;glEnableVertexAttribArray(a);}
    else if(n=="glDisableVertexAttribArray"){s.attributes.at(a).enabled=false;glDisableVertexAttribArray(a);}
    else if(n=="glBindBuffer"){
        require(a==GL_ARRAY_BUFFER || a==GL_ELEMENT_ARRAY_BUFFER,"invalid binding");
        (a==GL_ARRAY_BUFFER?s.vbo:s.ibo)=b;glBindBuffer(a,b);
    }
    else if(n=="glFrontFace")glFrontFace(a);
    else if(n=="glCullFace")glCullFace(a);
    else if(n=="glBlendFunc")glBlendFunc(a,b);
    else if(n=="glBlendFuncSeparate")glBlendFuncSeparate(a,b,c,d);
    else if(n=="glBlendEquation")glBlendEquation(a);
    else if(n=="glGenerateMipmap")glGenerateMipmap(a);
    else if(n=="glPixelStorei"){
        require((a==GL_PACK_ALIGNMENT || a==GL_UNPACK_ALIGNMENT) && (b==1||b==2||b==4||b==8),"pixel alignment");
        if(a==GL_UNPACK_ALIGNMENT)s.unpack=b;
        glPixelStorei(a,b);
    }
    else if(n=="glViewport" || n=="glScissor"){
        require(c<=32768 && d<=32768,"viewport size");
        GLint* v=n=="glViewport"?s.viewport:s.scissor;
        v[0]=a;v[1]=b;v[2]=c;v[3]=d;s.applyViewport();
    }else throw Unsupported("unsupported GLES command "+string(n));
}
void Graphics::resourceCommand(Cpu& cpu,string_view n){
    auto& s=*gpu;
    const u32 a=cpu.arg(0),b=cpu.arg(1),c=cpu.arg(2),d=cpu.arg(3);
    if(n=="glGenTextures")gen(cpu,a,cpu.arg(1),glGenTextures);
    else if(n=="glGenBuffers")gen(cpu,a,cpu.arg(1),glGenBuffers);
    else if(n=="glDeleteTextures")glDeleteTextures(a,list(cpu,a,cpu.arg(1)).data());
    else if(n=="glDeleteBuffers"){
        auto ids=list(cpu,a,cpu.arg(1));
        for(auto id:ids){
            s.buffers.erase(id);
            if(id==s.vbo)s.vbo=0;
            if(id==s.ibo)s.ibo=0;
            for(auto& attrib:s.attributes)if(id && id==attrib.vbo)attrib.defined=false;
        }
        glDeleteBuffers(a,ids.data());
    }else if(n=="glBufferData" || n=="glBufferSubData"){
        const bool create=n=="glBufferData";
        const u64 len=cpu.arg(create?1:2),at=create?0:cpu.arg(1),data=cpu.arg(create?2:3);
        auto id=a==GL_ARRAY_BUFFER?s.vbo:s.ibo;
        require(id && (a==GL_ARRAY_BUFFER || a==GL_ELEMENT_ARRAY_BUFFER) && len<=64ull<<20,"buffer limits");
        // Indices may be drawn with guest-side attributes. Keep an index mirror
        // to bound each upload without a GPU-to-CPU readback.
        auto& buf=s.buffers[id];
        if(create)buf.assign(len,0);
        require(at<=buf.size() && len<=buf.size()-at && (data || create || !len),"buffer update bounds");
        if(data && len)cpu.get(data,std::span(buf).subspan(at,len));
        if(create)glBufferData(a,len,data?buf.data():nullptr,d);
        else if(len)glBufferSubData(a,at,len,buf.data()+at);
    }else{
        const bool sub=n=="glTexSubImage2D",compressed=n=="glCompressedTexImage2D";
        const u32 w=cpu.arg(sub?4:3),h=cpu.arg(sub?5:4),fmt=cpu.arg(6),type=cpu.arg(7);
        auto ptr=cpu.arg(compressed?7:8);
        require(w<=8192 && h<=8192 && b<=13 && a==GL_TEXTURE_2D,"texture size/target");
        if(compressed){
            const u64 len=8ull*((w+3)/4)*((h+3)/4);
            require(c==0x8d64 && ptr && cpu.arg(6)==len,"ETC1 payload");
            auto rgba=decodeEtc1(cpu.bytes(ptr,len),w,h);
            glPixelStorei(GL_UNPACK_ALIGNMENT,1);
            glTexImage2D(a,b,GL_RGBA,w,h,0,GL_RGBA,GL_UNSIGNED_BYTE,rgba.data());
            glPixelStorei(GL_UNPACK_ALIGNMENT,s.unpack);
        }else{
            auto size=pixelWidth(fmt,type);
            require(size && (sub || c==fmt),"texture pixel format");
            auto stride=up(w*size,s.unpack);
            Buffer data;
            if(ptr && w && h)data=cpu.bytes(ptr,stride*(h-1)+w*size);
            if(sub){
                require(ptr||!w||!h,"empty texture update");
                glTexSubImage2D(a,b,c,d,w,h,fmt,type,data.data());
            }else glTexImage2D(a,b,c,w,h,0,fmt,type,ptr?data.data():nullptr);
        }
    }
    checkGL(n);
}
std::optional<u64> Graphics::shaderCommand(Cpu& cpu,string_view n){
    auto& s=*gpu;
    const u32 a=cpu.arg(0),b=cpu.arg(1),c=cpu.arg(2),d=cpu.arg(3);
    if(n=="glCreateShader")return glCreateShader(a);
    if(n=="glCreateProgram")return glCreateProgram();
    if(n=="glGetAttribLocation" || n=="glGetUniformLocation"){
        auto key=cpu.text(cpu.arg(1),256);
        return u32(n=="glGetAttribLocation"?glGetAttribLocation(a,key.c_str()):glGetUniformLocation(a,key.c_str()));
    }
    if(n=="glCheckFramebufferStatus")return glCheckFramebufferStatus(a);
    if(n=="glFlush")glFlush();
    else if(n=="glFinish")glFinish();
    else if(n=="glReleaseShaderCompiler")glReleaseShaderCompiler();
    else if(n=="glGenFramebuffers")gen(cpu,a,cpu.arg(1),glGenFramebuffers);
    else if(n=="glGenRenderbuffers")gen(cpu,a,cpu.arg(1),glGenRenderbuffers);
    else if(n=="glDeleteFramebuffers"){
        auto ids=list(cpu,a,cpu.arg(1));
        for(auto i:ids){
            require(i!=s.frame,"reserved framebuffer");
            if(i==s.guest)s.bind(0);
        }
        glDeleteFramebuffers(a,ids.data());
    }else if(n=="glDeleteRenderbuffers"){
        auto ids=list(cpu,a,cpu.arg(1));
        for(auto i:ids)require(i!=s.depth && i!=s.color,"reserved render target");
        glDeleteRenderbuffers(a,ids.data());
    }else if(n=="glRenderbufferStorage")glRenderbufferStorage(a,b==0x81a7?GL_DEPTH_COMPONENT24:b,c,d);
    else if(n=="glFramebufferTexture2D")glFramebufferTexture2D(a,b,c,d,cpu.arg(4));
    else if(n=="glFramebufferRenderbuffer")glFramebufferRenderbuffer(a,b,c,d);
    else if(n=="glShaderSource"){
        require(b<=256,"shader segments");
        string source;
        for(u32 i=0;i<b;++i){
            const u64 ptr=cpu.load<u64>(cpu.arg(2)+i*8);
            auto len=cpu.arg(3)?cpu.load<int>(cpu.arg(3)+4*i):-1;
            require(len<=262144,"shader length");
            if(len<0)source+=cpu.text(ptr,262144);
            else if(len){auto block=cpu.bytes(ptr,len);source.append(block.begin(),block.end());}
            require(source.size()<=1048576,"combined shader size");
        }
        GLint len=GLint(source.size());const char* ptr=source.data();
        glShaderSource(a,1,&ptr,&len);
    }else if(n=="glCompileShader"){glCompileShader(a);checkShader(a,false);}
    else if(n=="glGetShaderiv" || n=="glGetProgramiv"){
        GLint v=0;
        if(n=="glGetShaderiv")glGetShaderiv(a,b,&v);else glGetProgramiv(a,b,&v);
        cpu.store<GLint>(cpu.arg(2),v);
    }else if(n=="glGetShaderInfoLog" || n=="glGetProgramInfoLog"){
        require(b<=1048576,"shader log size");GLsizei len=0;
        std::vector<char> log(b+1);
        if(n=="glGetShaderInfoLog")glGetShaderInfoLog(a,b,&len,log.data());else glGetProgramInfoLog(a,b,&len,log.data());
        if(cpu.arg(2))cpu.store<GLsizei>(cpu.arg(2),len);
        if(b)cpu.put(cpu.arg(3),raw(log).first(len+1));
    }else if(n=="glAttachShader")glAttachShader(a,b);
    else if(n=="glDetachShader")glDetachShader(a,b);
    else if(n=="glBindAttribLocation")glBindAttribLocation(a,b,cpu.text(cpu.arg(2),256).c_str());
    else if(n=="glLinkProgram"){
        glLinkProgram(a);checkShader(a,true);
        if(glGetUniformLocation(a,"diffuseMap")>=0 && glGetUniformLocation(a,"maskMap")>=0 &&
           glGetUniformLocation(a,"alphaMap")>=0)s.characterPrograms.insert(a);
    }else if(n=="glDeleteShader")glDeleteShader(a);
    else if(n=="glDeleteProgram"){s.characterPrograms.erase(a);glDeleteProgram(a);}
    else if(n=="glUseProgram"){glUseProgram(a);s.program=a;}
    else if(n=="glUniformMatrix4fv"){
        if(a==UINT32_MAX)return 0;
        require(b<=256 && !c,"matrix bounds");
        std::vector<float> v(16*b);fetchArray(cpu,cpu.arg(3),v);glUniformMatrix4fv(a,b,GL_FALSE,v.data());
    }else if(n.starts_with("glUniform")){
        if(a==UINT32_MAX)return 0;
        auto sig=n.substr(9);
        require(sig.size()>=2 && sig[0]>='1' && sig[0]<='4',"uniform dimensions");
        const unsigned k=sig[0]-'0',count=sig.ends_with('v')?b:1;
        require(count<=256,"uniform count");
        if(sig.substr(1)=="f" || sig.substr(1)=="fv"){
            std::array<GLfloat,1024> v;
            if(sig.ends_with('v'))cpu.get(cpu.arg(2),{reinterpret_cast<u8*>(v.data()),k*count*4});
            else for(unsigned i=0;i<k;++i)v[i]=scalar(cpu,i);
            const auto calls=std::array{glUniform1fv,glUniform2fv,glUniform3fv,glUniform4fv};
            calls[k-1](GLint(a),count,v.data());
        }else if(sig.substr(1)=="i" || sig.substr(1)=="iv"){
            std::array<GLint,1024> v;
            if(sig.ends_with('v'))cpu.get(cpu.arg(2),{reinterpret_cast<u8*>(v.data()),k*count*4});
            else for(unsigned i=0;i<k;++i)v[i]=GLint(cpu.arg(i+1));
            const auto calls=std::array{glUniform1iv,glUniform2iv,glUniform3iv,glUniform4iv};
            calls[k-1](GLint(a),count,v.data());
        }else throw Unsupported("uniform type");
    }else if(n=="glVertexAttribPointer"){
        auto& attr=s.attributes.at(a);
        require(b>=1 && b<=4 && cpu.arg(4)<=2048,"vertex format");
        attr.defined=true;attr.size=b;attr.type=c;attr.normalized=bool(d);
        attr.offset=cpu.arg(5);attr.stride=cpu.arg(4);attr.vbo=s.vbo;
        if(s.vbo)glVertexAttribPointer(a,b,c,d,attr.stride,reinterpret_cast<const void*>(attr.offset));
    }else if(n.starts_with("glVertexAttrib")){
        const auto suffix=n.substr(14);
        require(suffix.size()>=2 && suffix[0]>='1' && suffix[0]<='4' &&
            (suffix.substr(1)=="f"||suffix.substr(1)=="fv"),"generic attribute");
        unsigned k=suffix[0]-'0';std::array<float,4> v{0,0,0,1};
        if(suffix.ends_with('v'))cpu.get(cpu.arg(1),{reinterpret_cast<u8*>(v.data()),4*k});
        else for(unsigned i=0;i<k;++i)v[i]=scalar(cpu,i);
        glVertexAttrib4fv(a,v.data());
    }else if(n=="glDrawArrays" || n=="glDrawElements"){
        s.draw(cpu,n=="glDrawElements");
        return 0;
    }else return std::nullopt;
    return 0;
}
}
