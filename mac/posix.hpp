#pragma once
// Small POSIX adapter for the existing Android service implementation.
// Times passed to those services are counted in 100 ns units.
#include "base.hpp"
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>
#include <strings.h>
#include <cstdio>
#include <ctime>
namespace sg {
namespace mac {
std::array<u8,32> hash(Bytes input);
void fillRandom(std::span<u8>);
string base64(string_view input);
string signer(string_view encoded);
u8* mapFile(const std::filesystem::path&,size_t);
inline u64 ticks(clockid_t id) {
    timespec t{};
    require(clock_gettime(id,&t)==0,"clock_gettime");
    return u64(t.tv_sec)*10000000+t.tv_nsec/100;
}
}
using ULONGLONG=u64;
using DWORD=u32;
using __time64_t=std::time_t;
inline auto _mkgmtime64(std::tm* t){return timegm(t);}
inline auto _mktime64(std::tm* t){return std::mktime(t);}
inline int _localtime64_s(std::tm* t,const std::time_t* v){return !localtime_r(v,t);}
inline int _gmtime64_s(std::tm* t,const std::time_t* v){return !gmtime_r(v,t);}
inline u16 _byteswap_ushort(u16 v){return __builtin_bswap16(v);}
inline u32 _byteswap_ulong(u32 v){return __builtin_bswap32(v);}
inline u64 _byteswap_uint64(u64 v){return __builtin_bswap64(v);}
inline void Sleep(u32 ms){std::this_thread::sleep_for(std::chrono::milliseconds(ms));}
inline void QueryInterruptTimePrecise(u64* v){
#ifdef __APPLE__
    *v=mac::ticks(CLOCK_MONOTONIC);
#else
    *v=mac::ticks(CLOCK_BOOTTIME);
#endif
}
inline void QueryUnbiasedInterruptTimePrecise(u64* v){
#ifdef __APPLE__
    *v=mac::ticks(CLOCK_UPTIME_RAW);
#else
    *v=mac::ticks(CLOCK_MONOTONIC);
#endif
}
inline int QueryUnbiasedInterruptTime(u64* v){QueryUnbiasedInterruptTimePrecise(v);return 1;}
inline u64 GetTickCount64(){u64 t; QueryInterruptTimePrecise(&t);return t/10000;}
struct FILETIME {u32 dwLowDateTime,dwHighDateTime;};
inline FILETIME packedTime(u64 v){return {u32(v),u32(v>>32)};}
inline void GetSystemTimePreciseAsFileTime(FILETIME* t){*t=packedTime(mac::ticks(CLOCK_REALTIME)+116444736000000000ull);}
inline int GetCurrentProcess(){return RUSAGE_SELF;}
inline bool GetProcessTimes(int who,FILETIME*,FILETIME*,FILETIME* kernel,FILETIME* user){
    rusage use{};
    if(getrusage(who,&use))return false;
    auto pack=[](timeval tv){return packedTime(u64(tv.tv_sec)*10000000+tv.tv_usec*10);};
    *kernel=pack(use.ru_stime);*user=pack(use.ru_utime);return true;
}
inline auto GetCurrentThreadId(){return std::this_thread::get_id();}
inline unsigned GetCurrentProcessorNumber(){
#ifdef __linux__
    return unsigned(std::max(0,sched_getcpu()));
#else
    // Darwin does not expose a supported CPU number. Disable this diagnostic.
    return 0;
#endif
}
enum {MEM_COMMIT,PAGE_READWRITE,MEM_DECOMMIT,MOVEFILE_REPLACE_EXISTING=1,MOVEFILE_WRITE_THROUGH=2};
inline void* VirtualAlloc(void* p,u64 n,int,int){
    return mprotect(p,n,PROT_READ|PROT_WRITE)==0?p:nullptr;
}
inline int VirtualFree(void* p,u64 n,int){
    // Replace only pages in the allocation owned and validated by Cpu::release.
    // Fresh anonymous pages are zeroed even when the virtual address is reused.
    return mmap(p,n,PROT_NONE,MAP_PRIVATE|MAP_FIXED|MAP_ANON,-1,0)==p;
}
inline int MoveFileExW(const char* temp,const char* path,int){
    int fd=open(temp,O_WRONLY|O_CLOEXEC|O_NOFOLLOW);
    if(fd<0)return 0;
    const bool ok=fsync(fd)==0;
    close(fd);
    return ok && rename(temp,path)==0;
}
}
#ifdef __APPLE__
#include <mach/mach.h>
#include <sys/sysctl.h>
#endif
namespace sg {
struct MEMORYSTATUSEX {size_t length; u64 ullTotalPhys{},ullAvailPhys{};};
inline bool GlobalMemoryStatusEx(MEMORYSTATUSEX* out){
#ifdef __APPLE__
    size_t n=sizeof(out->ullTotalPhys);
    if(sysctlbyname("hw.memsize",&out->ullTotalPhys,&n,nullptr,0))return false;
    vm_statistics64_data_t stats{};
    mach_msg_type_number_t count=HOST_VM_INFO64_COUNT;
    auto host=mach_host_self();
    auto status=host_statistics64(host,HOST_VM_INFO64,reinterpret_cast<host_info64_t>(&stats),&count);
    mach_port_deallocate(mach_task_self(),host);
    if(status!=KERN_SUCCESS)return false;
    out->ullAvailPhys=(u64(stats.free_count)+stats.inactive_count)*sysconf(_SC_PAGESIZE);
#else
    out->ullTotalPhys=u64(sysconf(_SC_PHYS_PAGES))*sysconf(_SC_PAGESIZE);
    out->ullAvailPhys=u64(sysconf(_SC_AVPHYS_PAGES))*sysconf(_SC_PAGESIZE);
#endif
    return true;
}
}
