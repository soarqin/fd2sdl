/* MIT：BGM音色表缺失或资源缓冲区分配失败时，关闭FILE且不发布播放器。
 * 与正式入口共用所需资源 SAMPLE.AD，仅在本测试进程的3242B音色表读取中注入分配失败。 */
#include <SDL3/SDL.h>
#include <cstdlib>
#include <cstdio>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif
static bool bank_fail=false;static unsigned bank_faults=0;
static SDL_malloc_func original_malloc;
static void *SDLCALL fail_bank_alloc(size_t size) {
    if (bank_fail && size == 3242) {
        bank_fail = false;
        ++bank_faults;
        return nullptr;
    }
    return original_malloc(size);
}
#include "fd2/bgm.cpp"
#include "audio_clock_fixture.h"
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"line%d %s\n",__LINE__,#x);return 1;}}while(0)
static unsigned handles(){
#if defined(_WIN32)
 DWORD n=0;if(!GetProcessHandleCount(GetCurrentProcess(),&n))std::abort();return unsigned(n);
#else
 unsigned n=0;const long bound=sysconf(_SC_OPEN_MAX);for(int f=0;f<bound;++f)if(fcntl(f,F_GETFD)!=-1)++n;return n;
#endif
}
int main(){
 SDL_calloc_func calloc_fn;
 SDL_realloc_func realloc_fn;
 SDL_free_func free_fn;
 SDL_GetMemoryFunctions(&original_malloc,&calloc_fn,&realloc_fn,&free_fn);
 CHECK(SDL_SetMemoryFunctions(fail_bank_alloc,calloc_fn,realloc_fn,free_fn));
 std::array<AilInstrument,kMaxInstruments>instruments{};
 const unsigned first=handles();CHECK(!load_ail_bank("__fd2_missing_bank_resource__",instruments));CHECK(handles()==first);
 const char *bank_path="original_game/SAMPLE.AD";
 bank_fail=true;CHECK(!load_ail_bank(bank_path,instruments));CHECK(!bank_fail&&bank_faults==1&&handles()==first);
 fd2_audio_config ac{};ac.sample_rate=48000;ac.allow_null=1;
 fd2_audio*audio=fd2_audio_create(&ac);CHECK(audio&&fd2_test_audio_clock_prepare(audio)==0);
 fd2_bgm_config config{};config.fdmus_path="original_game/FDMUS.DAT";config.ail_bank_path=bank_path;config.sample_rate=48000;
 const fd2_ail_timer before=*fd2_bios_clock_ail_state();const unsigned live=handles();
 bank_fail=true;CHECK(fd2_bgm_create(audio,&config)==nullptr);CHECK(!bank_fail&&bank_faults==2&&handles()==live);
 CHECK(!std::memcmp(&before,fd2_bios_clock_ail_state(),sizeof(before)));
 CHECK(fd2_bios_clock_close()==0);fd2_audio_destroy(audio);
 std::puts("{\"passed\":true,\"families\":3,\"allocation_failures\":2,\"file_handles_preserved\":true,\"failed_create_preserves_timer\":true}");return 0;
}
