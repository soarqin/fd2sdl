/* 纯observer边界：合成submission样本/文件协议/并发stop，不是成功Put资格。 */
#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS
#endif
#include "audio.h"
#include "audio_pcm_capture.h"
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif
#define CHECK(x) do{if(!(x)){fprintf(stderr,"check failed %s:%d: %s (%s)\n",__FILE__,__LINE__,#x,SDL_GetError());return 1;}}while(0)
static char base[2048];static unsigned next_case;
static unsigned pid(void){
#ifdef _WIN32
return GetCurrentProcessId();
#else
return (unsigned)getpid();
#endif
}
static void path(char *out,const char *dir,const char *name) {
    int written=snprintf(out,2200,"%s/%s",dir,name);
    if (written<0 || written>=2200) abort();
}
static int file_exists(const char *p){SDL_PathInfo x;return SDL_GetPathInfo(p,&x);}
static int new_case(char *out) {
    int written=snprintf(out,2048,"%s/case-%02u",base,next_case++);
    return written>=0 && written<2048 && SDL_CreateDirectory(out) ? 0 : -1;
}
static int write_text(const char *p,const char *text){SDL_IOStream *f=SDL_IOFromFile(p,"wb");if(!f)return -1;int ok=SDL_WriteIO(f,text,strlen(text))==strlen(text);if(!SDL_CloseIO(f))ok=0;return ok?0:-1;}
static int start(const char *dir,unsigned owner){char p[2200],s[64];path(p,dir,"start");snprintf(s,sizeof(s),"%u\n",owner);return write_text(p,s);}
static int stop(const char *dir){char p[2200];path(p,dir,"stop");return write_text(p,"stop\n");}
static int wait_file(const char *dir,const char *name,unsigned ms){char p[2200];path(p,dir,name);uint64_t end=SDL_GetTicks()+ms;while(!file_exists(p)){if(SDL_GetTicks()>=end)return 0;SDL_Delay(2);}return 1;}
/* Windows 上文件名可能在 MoveFileW 返回前就可见。先等报告出现，再回收发布线程。 */
static int finish_capture(fd2_audio_pcm_capture *capture, const char *dir, unsigned ms) {
    int published = wait_file(dir, "summary.json", ms);
    fd2_audio_pcm_capture_close(capture);
    return published;
}
static int contains(const char *dir, const char *name, const char *part) {
    char p[2200];
    path(p, dir, name);
    char *data = SDL_LoadFile(p, NULL);
    int found = data && strstr(data, part);
    SDL_free(data);
    return found;
}
static uint32_t u32(const unsigned char *p){return p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static void samples(float *a){for(unsigned i=0;i<512;i++){a[i*2]=.25f;a[i*2+1]=-.25f;}}
static int ready(fd2_audio_pcm_capture *c,const char *dir){float a[1024];samples(a);uint64_t end=SDL_GetTicks()+1000;char p[2200];path(p,dir,"ready.json");while(!file_exists(p)){fd2_audio_pcm_capture_push(c,a,512);SDL_Delay(2);if(SDL_GetTicks()>=end)return 0;}return 1;}
static int inspect_wave(const char *dir){char p[2200];path(p,dir,"app-mix.wav");FILE *f=fopen(p,"rb");CHECK(f);unsigned char h[44];CHECK(fread(h,1,44,f)==44);CHECK(!memcmp(h,"RIFF",4)&&!memcmp(h+8,"WAVEfmt ",8));CHECK(u32(h+24)==48000&&h[20]==1&&h[22]==2&&h[34]==16);unsigned bytes=u32(h+40);CHECK(bytes&&bytes%4==0);unsigned char sample[4];for(unsigned i=0;i<bytes/4;i++){CHECK(fread(sample,1,4,f)==4);CHECK(sample[0]==0&&sample[1]==32&&sample[2]==0&&sample[3]==224);}CHECK(fgetc(f)==EOF);fclose(f);return 0;}
static int normal(void){char dir[2048];CHECK(!new_case(dir));fd2_audio_pcm_capture *c=fd2_audio_pcm_capture_open(dir,48000,2000,0);CHECK(c);float a[1024],saved[1024];samples(a);memcpy(saved,a,sizeof(a));fd2_audio_pcm_capture_push(c,a,512);CHECK(!start(dir,pid()));CHECK(ready(c,dir));fd2_audio_pcm_capture_push(c,a,512);CHECK(!memcmp(a,saved,sizeof(a)));CHECK(!stop(dir));CHECK(finish_capture(c,dir,1000));CHECK(contains(dir,"summary.json","\"ok\":true"));CHECK(contains(dir,"summary.json","\"device_output_validated\":false"));CHECK(contains(dir,"summary.json","\"A8_validated\":false"));CHECK(contains(dir,"summary.json","fd2-app-mix-capture-v3"));CHECK(contains(dir,"summary.json","after_successful_SDL_PutAudioStreamData"));CHECK(contains(dir,"summary.json","first_submission_qpc"));CHECK(!inspect_wave(dir));return 0;}
static int reject_config(void){char dir[2048],bad[2200];CHECK(!new_case(dir));CHECK(!fd2_audio_pcm_capture_open(dir,44100,100,0));CHECK(!fd2_audio_pcm_capture_open(dir,48000,0,0));CHECK(!fd2_audio_pcm_capture_open(dir,48000,120001,0));path(bad,dir,"original_game");CHECK(SDL_CreateDirectory(bad));CHECK(!fd2_audio_pcm_capture_open(bad,48000,100,0));path(bad,dir,"app-mix.wav");CHECK(!write_text(bad,"KEEP"));CHECK(!fd2_audio_pcm_capture_open(dir,48000,100,0));return 0;}
static int wrong_owner(void){char dir[2048];CHECK(!new_case(dir));fd2_audio_pcm_capture *c=fd2_audio_pcm_capture_open(dir,48000,1000,0);CHECK(c);CHECK(!start(dir,pid()+1));CHECK(finish_capture(c,dir,1000));CHECK(contains(dir,"summary.json","wrong_start_pid"));CHECK(!contains(dir,"summary.json","\"ok\":true"));return 0;}
static int no_callback(void){char dir[2048];CHECK(!new_case(dir));fd2_audio_pcm_capture *c=fd2_audio_pcm_capture_open(dir,48000,1000,0);CHECK(c);CHECK(!start(dir,pid()));CHECK(finish_capture(c,dir,3800));CHECK(contains(dir,"summary.json","no_successful_submission"));CHECK(contains(dir,"summary.json","\"frames\":0"));return 0;}
static int bad_chunk(int nonfinite){char dir[2048],p[2200];CHECK(!new_case(dir));fd2_audio_pcm_capture *c=fd2_audio_pcm_capture_open(dir,48000,nonfinite?1000:1,0);CHECK(c);CHECK(!start(dir,pid()));float a[1024];samples(a);if(nonfinite)a[3]=NAN;path(p,dir,"summary.json");uint64_t end=SDL_GetTicks()+1000;while(!file_exists(p)){fd2_audio_pcm_capture_push(c,a,nonfinite?512:49);SDL_Delay(2);CHECK(SDL_GetTicks()<end);}fd2_audio_pcm_capture_close(c);CHECK(contains(dir,"summary.json",nonfinite?"nonfinite_mix":"buffer_capacity"));CHECK(!contains(dir,"summary.json","\"ok\":true"));return 0;}
static int early_stop(void){char dir[2048];CHECK(!new_case(dir));fd2_audio_pcm_capture *c=fd2_audio_pcm_capture_open(dir,48000,1000,0);CHECK(c);CHECK(!stop(dir));CHECK(finish_capture(c,dir,1000));CHECK(contains(dir,"summary.json","stop_before_start"));return 0;}
static int output_collision(void){char dir[2048],p[2200];CHECK(!new_case(dir));fd2_audio_pcm_capture *c=fd2_audio_pcm_capture_open(dir,48000,2000,0);CHECK(c);CHECK(!start(dir,pid()));CHECK(ready(c,dir));path(p,dir,"app-mix.wav");CHECK(!write_text(p,"KEEP"));CHECK(!stop(dir));CHECK(finish_capture(c,dir,1000));CHECK(contains(dir,"summary.json","io_error"));FILE *f=fopen(p,"rb");CHECK(f);char b[5]={0};CHECK(fread(b,1,5,f)==4&&!strcmp(b,"KEEP"));fclose(f);return 0;}
/* 通过启动检查后才出现的临时文件属于另一写入者。 */
static int temporary_output_collision(void) {
    char dir[2048], tmp[2200];
    CHECK(!new_case(dir));
    fd2_audio_pcm_capture *capture = fd2_audio_pcm_capture_open(dir,48000,2000,0);
    CHECK(capture);
    path(tmp, dir, "summary.json.tmp");
    CHECK(!write_text(tmp, "KEEP"));
    fd2_audio_pcm_capture_close(capture);
    CHECK(contains(dir, "summary.json.tmp", "KEEP"));
    path(tmp, dir, "summary.json");
    CHECK(!file_exists(tmp));
    return 0;
}
typedef struct{fd2_audio_pcm_capture *c;SDL_AtomicInt quit;} Producer;
static int SDLCALL producer(void *u) {
    Producer *p = u;
    float a[1024];
    samples(a);
    /* 48 kHz 每毫秒只有 48 帧。保留密集提交，避免等候文件发布时提前耗尽两秒容量。
     * 容量溢出由 bad_chunk(0) 单独验证。 */
    while (!SDL_GetAtomicInt(&p->quit)) {
        fd2_audio_pcm_capture_push(p->c, a, 48);
        SDL_Delay(1);
    }
    return 0;
}
static int concurrent_stop(void) {
    char dir[2048];
    CHECK(!new_case(dir));
    fd2_audio_pcm_capture *c = fd2_audio_pcm_capture_open(dir, 48000, 2000, 0);
    CHECK(c);
    CHECK(!start(dir, pid()));
    Producer p = {.c = c};
    SDL_Thread *t = SDL_CreateThread(producer, "synthetic-observer-submission", &p);
    int ready_seen = t && wait_file(dir, "ready.json", 1000);
    if (ready_seen) SDL_Delay(20);
    int published = ready_seen && !stop(dir) && wait_file(dir, "summary.json", 1200);
    SDL_SetAtomicInt(&p.quit, 1);
    if (t) SDL_WaitThread(t, NULL);
    fd2_audio_pcm_capture_close(c);
    CHECK(published);
    CHECK(contains(dir, "summary.json", "\"ok\":true"));
    CHECK(contains(dir, "summary.json", "\"submission_quiescent\":true"));
    CHECK(!inspect_wave(dir));
    return 0;
}
static int utf8_paths(void){char dir[2048],p[2200];CHECK(!new_case(dir));path(p,dir,"采集证据");CHECK(SDL_CreateDirectory(p));fd2_audio_pcm_capture *c=fd2_audio_pcm_capture_open(p,48000,2000,1);CHECK(c);CHECK(!start(p,pid()));CHECK(ready(c,p));CHECK(!stop(p));CHECK(finish_capture(c,p,1000));char wavepath[2200];path(wavepath,p,"app-mix.wav");size_t size=0;void *b=SDL_LoadFile(wavepath,&size);CHECK(b&&size>44);CHECK(u32((unsigned char*)b+24)==48000);SDL_free(b);return 0;}
static int backlog_error(void){char dir[2048];CHECK(!new_case(dir));fd2_audio_pcm_capture *c=fd2_audio_pcm_capture_open(dir,48000,2000,0);CHECK(c);CHECK(!start(dir,pid()));CHECK(ready(c,dir));fd2_audio_pcm_capture_output_dropped(c);CHECK(finish_capture(c,dir,1000));CHECK(contains(dir,"summary.json","audio_backlog_dropped"));CHECK(!contains(dir,"summary.json","\"ok\":true"));return 0;}
static int offline_boundary(void){
CHECK(SDL_UnsetEnvironmentVariable(SDL_GetEnvironment(),"FD2SDL_APP_PCM_CAPTURE_DIR"));
fd2_audio_config config={48000,0,1,0};fd2_audio *a=fd2_audio_create(&config);CHECK(a);float x[8];CHECK(fd2_audio_render_offline(a,x,4)==4);for(unsigned i=0;i<8;i++)CHECK(x[i]==0);fd2_audio_destroy(a);
CHECK(SDL_SetEnvironmentVariable(SDL_GetEnvironment(),"FD2SDL_APP_PCM_CAPTURE_DIR",base,true));
CHECK(!fd2_audio_create(&config));
CHECK(SDL_UnsetEnvironmentVariable(SDL_GetEnvironment(),"FD2SDL_APP_PCM_CAPTURE_DIR"));
return 0;}
int main(int argc,char **argv){CHECK(argc==2);CHECK(SDL_Init(0));snprintf(base,sizeof(base),"%s/%llu-%u",argv[1],(unsigned long long)SDL_GetPerformanceCounter(),pid());CHECK(SDL_CreateDirectory(base));CHECK(!reject_config());CHECK(!normal());CHECK(!wrong_owner());CHECK(!no_callback());CHECK(!bad_chunk(0));CHECK(!bad_chunk(1));CHECK(!early_stop());CHECK(!output_collision());CHECK(!temporary_output_collision());CHECK(!concurrent_stop());CHECK(!utf8_paths());CHECK(!offline_boundary());CHECK(!backlog_error());SDL_Quit();printf("audio_pcm_capture_test:collision and boundary checks passed; synthetic-only; no device/GUI\nartifacts:%s\n",base);return 0;}
