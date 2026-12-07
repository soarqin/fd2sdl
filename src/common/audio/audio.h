#ifndef FD_AUDIO_H
#define FD_AUDIO_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* SDL 音频核心。资源解码器只需实现 render source；设备、bus 增益、
 * voice 调度和离线验证由本层统一管理。 */

typedef enum {
    FD2_AUDIO_BUS_MUSIC = 0,
    FD2_AUDIO_BUS_SFX = 1,
    FD2_AUDIO_BUS_COUNT = 2,
} fd2_audio_bus;

typedef size_t (*fd2_audio_source_render_fn)(void *userdata,
                                              float *stereo,
                                              size_t frames);

typedef enum {
    FD2_AUDIO_RETIRE_FINISHED,
    FD2_AUDIO_RETIRE_STOPPED,
    FD2_AUDIO_RETIRE_REPLACED,
    FD2_AUDIO_RETIRE_STOLEN,
    FD2_AUDIO_RETIRE_DROPPED,
    FD2_AUDIO_RETIRE_DESTROYED,
} fd2_audio_retire_reason;

typedef void (*fd2_audio_source_retire_fn)(void *userdata,
                                            fd2_audio_retire_reason reason);

typedef struct {
    fd2_audio_source_render_fn render;
    fd2_audio_source_retire_fn retire;
    void *userdata;
} fd2_audio_source;

typedef struct {
    int sample_rate;       /* 默认48000；H：整数ns投影要求<=1e9 Hz */
    int open_device;       /* 0=null/offline，非 0=尝试 SDL playback device */
    int allow_null;        /* device 打开失败时是否保留 null backend */
} fd_audio_config;

typedef struct fd2_audio fd2_audio;

typedef enum {
    FD2_AUDIO_ERROR_NONE,
    FD2_AUDIO_ERROR_OPEN,
    FD2_AUDIO_ERROR_RESUME,
    FD2_AUDIO_ERROR_PUT,
    FD2_AUDIO_ERROR_CLOCK,
    FD2_AUDIO_ERROR_BACKLOG,
    FD2_AUDIO_ERROR_SOURCE,
    FD2_AUDIO_ERROR_OUTPUT, /* 输出接收失败。 */
} fd2_audio_error;

/* 单App主线程owner。live沿已初始化bios_clock epoch，不reset；offline显式
 * 新scope reset(0,0)，两Audio不得并存。Open/Resume失败且allow_null非零时，
 * 保源逻辑但不提交设备，不自动重开。设备迁移仍由SDL负责。
 * sample0创建锚与500ms SDL输入队列上限是H策略，不是原硬件时序结论。 */
struct fd_audio_output;
/* 构造时读取宿主选项。设置和路径只在本次调用内借用。 */
fd2_audio *fd_audio_create_with_output(const fd_audio_config *config, const struct fd_audio_output *output);
void fd2_audio_destroy(fd2_audio *audio);
/* 仅表示持有stream，不保证设备当前可听或不存在历史写流错误。 */
int fd2_audio_has_device(const fd2_audio *audio);
int fd2_audio_sample_rate(const fd2_audio *audio);
/* 读取生命周期首个设备/输出/clock错误，不清除、不关闭或重放source。
 * 返回0；参数无效返回-1且不修改输出。严格create失败仍返回NULL。 */
int fd2_audio_get_first_error(const fd2_audio *audio, fd2_audio_error *error);
/* 同Audio整个生命周期的传输观察；不代表可听、OS真实队列峰或capture窗口。
 * queue_samples仅计GetQueued>=0，peak仅为这些Put之前实际查询的字节峰；
 * successful_puts包括quiet等长零提交；drop只计500ms积压丢新chunk。
 * 首错沿唯一owner保留；getter纯copy，不sync/查询SDL/推进clock，坏参数无写。
 * 同App线程，可在quiesce/clock_close后、AudioDestroy前读取。 */
typedef struct fd2_audio_transport_stats {
    fd2_audio_error first_error;
    uint64_t queue_samples, queue_peak_bytes, successful_puts, backlog_drop_chunks;
} fd2_audio_transport_stats;
int fd2_audio_get_transport_stats(const fd2_audio *audio,fd2_audio_transport_stats *stats);

/* sync沿共享BIOS关闭每个精确IRQ前与最终now的音频前缀，不渲染未来。
 * 0=clock推进成功；输出故障另查首错且不阻源逻辑，-1=owner/clock输入失败。
 * now是当前live SDL输入或offline已到虚拟输入，只读，不推进clock。
 * 仅主线程调用；timer/source callback不得重入控制或sync。 */
int fd2_audio_sync(fd2_audio *audio);
uint64_t fd2_audio_now_ns(const fd2_audio *audio);
/* 通用混音路径已关闭的采样帧数。读取不推进时钟，与是否持有设备无关。 */
uint64_t fd2_audio_committed_frames(const fd2_audio *audio);

/* 参数合法后先sync关闭旧前缀，再同步提交。render/retire均在本主线程，
 * 有界且不可重入Audio控制。source/userdata有效至retire，retire可为空。
 * null、quiet及输出错误不停止render或AIL；500ms积压丢新chunk且记BACKLOG，
 * 保已提交队列，不追补；需后续实测峰值/零丢弃才能签可听反馈。 */
int fd2_audio_play_source(fd2_audio *audio, fd2_audio_bus bus,
                          fd2_audio_source source, float gain);
/* 只使用空闲混音通道。返回 0 时接管 source，达到 SFX 上限或无空位时返回 1，
 * 参数或时钟错误返回 -1。非零返回均由调用方保留 source 的所有权。
 * voice_id 可为空，提交成功时写入当前 audio 实例内的非零编号。
 * sfx_group 可为空，非空时以调用方提供的地址标识一组音效。 */
int fd2_audio_try_play_sfx(fd2_audio *audio, fd2_audio_source source, float gain,
                           unsigned limit, const void *sfx_group, uint64_t *voice_id);
/* 先提交已到达的音频，再停止指定 SFX。返回 1 表示已停止，0 表示该编号已不在播，
 * -1 表示参数或时钟错误。编号仅在当前 audio 实例的本次播放期间有效。 */
int fd2_audio_stop_sfx(fd2_audio *audio, uint64_t voice_id);
/* 在同一个采样边界停止该组音效。组地址须保持有效至本组全部音源退役。
 * 返回 0 表示已完成，-1 表示参数或时钟错误。 */
int fd2_audio_stop_sfx_group(fd2_audio *audio, const void *sfx_group);
int fd2_audio_stop_bus(fd2_audio *audio, fd2_audio_bus bus);
/* bus增益同样先关闭旧前缀再同步写入，不另存无时间戳命令。 */
int fd2_audio_set_bus_gain(fd2_audio *audio, fd2_audio_bus bus, float gain);
/* 只读已接受目标，不表示设备已应用。无效参数返回-1且不修改输出。 */
int fd2_audio_get_bus_gain_target(const fd2_audio *audio, fd2_audio_bus bus,
                                  float *gain);
/* MUSIC 总线上同时播放一条可替换的音源。 */
int fd2_audio_play_music_source(fd2_audio *audio, fd2_audio_source source,
                                float gain);
/* 安装失败后的借用撤销：同owner按render/retire/userdata完整身份移除，
 * 退休原因为DROPPED；不advance，不依赖已失败的clock，不清首错。
 * 仅关已到达输出前缀，不是普通stop或整bus取消。返回移除数，非法输入-1。 */
int fd2_audio_abandon_source(fd2_audio *audio,fd2_audio_source source);
int fd2_audio_stop_music(fd2_audio *audio);
typedef enum {
    FD2_AUDIO_MUSIC_STOPPED, FD2_AUDIO_MUSIC_PLAYING, FD2_AUDIO_MUSIC_PAUSED
} fd2_audio_music_state;
/* 查询已提交的状态。暂停先关闭旧前缀，再冻结音乐源；SFX 继续推进。 */
fd2_audio_music_state fd2_audio_music_status(fd2_audio *audio);
int fd2_audio_pause_music(fd2_audio *audio, int paused);
int fd2_audio_set_master_gain(fd2_audio *audio, float gain);

/* 仅open_device=0的确定性离线输出，交错float32 stereo。
 * 以同一bios_clock external虚拟输入推进；不读取wall time、不阻塞等设备。
 * 所有公开 API 均要求 fd2_audio 生命周期由同一主线程管理；offline render、
 * producer API 和 destroy 不得互相并发。 */
size_t fd2_audio_render_offline(fd2_audio *audio, float *stereo,
                                size_t frames);

#ifdef __cplusplus
}
#endif

#endif /* FD_AUDIO_H */
