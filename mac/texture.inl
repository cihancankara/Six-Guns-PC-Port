// Shared format rules and block decoder adapted from the MIT upstream graphics.cpp.
static u32 pixelWidth(u32 fmt,u32 type) {
    if(type==0x1401) {
        if(fmt==0x1906 || fmt==0x1909) return 1; // alpha, luminance
        if(fmt==0x190a) return 2;
        if(fmt==0x1907) return 3;
        if(fmt==0x1908) return 4;
    }
    if((fmt==0x1907 && type==0x8363) || (fmt==0x1908 && (type==0x8033 || type==0x8034))) return 2;
    return 0;
}

// ETC1 blocks store RGB codes in the first three bytes and two 16-bit
// column-major selector bit planes at the end. Output is ordinary RGBA8.
static Buffer decodeEtc1(Bytes bytes,u32 w,u32 h,bool parallel=true) {
    require(w && h && w<=8192 && h<=8192 && bytes.size()==8ull*((w+3)/4)*((h+3)/4),"ETC1 size");
    static constexpr int magnitude[8][2]={{2,8},{5,17},{9,29},{13,42},{18,60},{24,80},{33,106},{47,183}};
    Buffer pixels(4ull*w*h,255);
    const u32 rows=(h+3)/4;
    auto decode=[&](u32 begin,u32 end) {
        size_t pos=8ull*begin*((w+3)/4);
        for(u32 ty=begin*4;ty<end*4;ty+=4) for(u32 tx=0;tx<w;tx+=4,pos+=8) {
            auto block=bytes.subspan(pos,8);
            int base[2][3]{};
            for(int channel=0;channel<3;++channel) {
                int v=block[channel];
                if(block[3]&2) {
                    int first=v>>3,second=first+(v&3)-(v&4);
                    require(second>=0 && second<32,"invalid ETC1 differential");
                    base[0][channel]=first*8+(first>>2);
                    base[1][channel]=second*8+(second>>2);
                } else {
                    base[0][channel]=17*(v>>4);
                    base[1][channel]=17*(v&15);
                }
            }
            int sign=256*block[4]+block[5],amount=256*block[6]+block[7];
            for(u32 y=0;y<4 && ty+y<h;++y) for(u32 x=0;x<4 && tx+x<w;++x) {
                u32 bit=1u<<(4*x+y),half=((block[3]&1)?y:x)/2;
                int table=(block[3]>>(half?2:5))&7;
                int delta=magnitude[table][(amount&bit)!=0]*((sign&bit)?-1:1);
                for(int channel=0;channel<3;++channel)
                    pixels[4*((ty+y)*w+tx+x)+channel]=u8(std::clamp(base[half][channel]+delta,0,255));
            }
        }
    };
    if(parallel && w*h>=256*256 && rows>=8){
        std::array<unsigned,4> blocks{0,1,2,3};
        std::array<std::exception_ptr,4> errors{};
        parallelFor(blocks.begin(),blocks.end(),[&](unsigned i) noexcept {
            try {decode(i*rows/4,(i+1)*rows/4);}
            catch(...){errors[i]=std::current_exception();}
        });
        for(auto error:errors)if(error)std::rethrow_exception(error);
    }else decode(0,rows);
    return pixels;
}
