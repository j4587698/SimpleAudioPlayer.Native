/*
 * Runtime regression tests for libaudio_player.
 *
 * Build against a compiled library, for example:
 *   cc -I Native/src Native/tests/native_tests.c -L <lib-dir> -laudio_player -o native_tests
 * No audio hardware is required: miniaudio falls back to its null backend.
 * Set SAP_TEST_REQUIRE_FFMPEG=1 for FFmpeg builds so FFmpeg-only checks cannot be skipped.
 */
#if defined(__linux__)
#define _GNU_SOURCE
#elif defined(__APPLE__)
#define _DARWIN_C_SOURCE
#endif

#include <errno.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#include <time.h>
#if defined(__APPLE__)
#include <malloc/malloc.h>
#elif defined(__GLIBC__)
#include <malloc.h>
#endif
#endif

#include "audio_recorder.h"

enum { RATE = 44100, BYTES_PER_SECOND = RATE * 4, HEADER_SIZE = 44, MAX_SECONDS = 30 };

/* ---------- platform helpers ---------- */

#if defined(_WIN32)
typedef HANDLE test_thread;
typedef DWORD test_thread_id;

static void sleep_ms(int ms) { Sleep((DWORD)ms); }

static uint64_t now_ms(void)
{
    LARGE_INTEGER counter, frequency;
    QueryPerformanceCounter(&counter);
    QueryPerformanceFrequency(&frequency);
    return (uint64_t)(counter.QuadPart * 1000 / frequency.QuadPart);
}

static test_thread_id current_thread(void) { return GetCurrentThreadId(); }
static int same_thread(test_thread_id a, test_thread_id b) { return a == b; }
static void set_env(const char* name, const char* value)
{
    char assignment[256];
    snprintf(assignment, sizeof(assignment), "%s=%s", name, value);
    _putenv(assignment);
}

typedef struct { void (*fn)(void*); void* arg; } thread_start;

static DWORD WINAPI thread_entry(void* p)
{
    thread_start start = *(thread_start*)p;
    free(p);
    start.fn(start.arg);
    return 0;
}

static int thread_create(test_thread* thread, void (*fn)(void*), void* arg)
{
    thread_start* start = (thread_start*)malloc(sizeof(*start));
    if (!start) return 0;
    start->fn = fn;
    start->arg = arg;
    *thread = CreateThread(NULL, 0, thread_entry, start, 0, NULL);
    if (!*thread) {
        free(start);
        return 0;
    }
    return 1;
}

static void thread_join(test_thread thread)
{
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
}
#else
typedef pthread_t test_thread;
typedef pthread_t test_thread_id;

static void sleep_ms(int ms)
{
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
    }
}

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static test_thread_id current_thread(void) { return pthread_self(); }
static int same_thread(test_thread_id a, test_thread_id b) { return pthread_equal(a, b); }
static void set_env(const char* name, const char* value) { setenv(name, value, 1); }

typedef struct { void (*fn)(void*); void* arg; } thread_start;

static void* thread_entry(void* p)
{
    thread_start start = *(thread_start*)p;
    free(p);
    start.fn(start.arg);
    return NULL;
}

static int thread_create(test_thread* thread, void (*fn)(void*), void* arg)
{
    thread_start* start = (thread_start*)malloc(sizeof(*start));
    if (!start) return 0;
    start->fn = fn;
    start->arg = arg;
    if (pthread_create(thread, NULL, thread_entry, start) != 0) {
        free(start);
        return 0;
    }
    return 1;
}

static void thread_join(test_thread thread) { pthread_join(thread, NULL); }
#endif

/* Bytes currently allocated by the C runtime, or -1 when the platform has no cheap query. */
static long long heap_in_use(void)
{
#if defined(_WIN32)
    HANDLE heaps[256];
    DWORD count = GetProcessHeaps(256, heaps);
    if (count == 0 || count > 256) return -1;
    long long bytes = 0;
    for (DWORD i = 0; i < count; i++) {
        PROCESS_HEAP_ENTRY entry;
        memset(&entry, 0, sizeof(entry));
        if (!HeapLock(heaps[i])) continue;
        while (HeapWalk(heaps[i], &entry)) {
            if (entry.wFlags & PROCESS_HEAP_ENTRY_BUSY) bytes += (long long)entry.cbData;
        }
        HeapUnlock(heaps[i]);
    }
    return bytes;
#elif defined(__APPLE__)
    malloc_statistics_t stats;
    malloc_zone_statistics(NULL, &stats);
    return (long long)stats.size_in_use;
#elif defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 33))
    struct mallinfo2 info = mallinfo2();
    return (long long)(info.uordblks + info.hblkhd);
#else
    return -1;
#endif
}

static int wait_until(atomic_int* value, int target, int timeout_ms)
{
    uint64_t start = now_ms();
    while (atomic_load(value) < target) {
        if (now_ms() - start >= (uint64_t)timeout_ms) return 0;
        sleep_ms(2);
    }
    return 1;
}

/* ---------- test reporting ---------- */

static int failures;
static int test_failed;
static int test_skipped;
static const char* test_name;

static void begin_test(const char* name)
{
    test_name = name;
    test_failed = 0;
    test_skipped = 0;
}

static void expect(int ok, const char* format, ...)
{
    if (ok) return;
    va_list args;
    va_start(args, format);
    printf("  %s: ", test_name);
    vprintf(format, args);
    printf("\n");
    va_end(args);
    test_failed = 1;
}

static void skip_test(const char* reason)
{
    printf("  %s: %s\n", test_name, reason);
    test_skipped = 1;
}

static void end_test(void)
{
    if (test_failed) {
        failures++;
        printf("FAIL %s\n", test_name);
    } else if (test_skipped) {
        printf("SKIP %s\n", test_name);
    } else {
        printf("PASS %s\n", test_name);
    }
}

/* ---------- in-memory WAV source ---------- */

static unsigned char wav[HEADER_SIZE + MAX_SECONDS * BYTES_PER_SECOND];
static int wav_length;
static int wav_position;
static int wav_seekable = 1;
static int length_tag;
static atomic_int length_calls;
static atomic_int length_userdata_ok;
static test_thread_id owner_thread;
static atomic_int gate_armed;
static atomic_int gate_entered;
static atomic_int gate_released;

static void put16(int offset, unsigned value)
{
    wav[offset] = (unsigned char)value;
    wav[offset + 1] = (unsigned char)(value >> 8);
}

static void put32(int offset, unsigned value)
{
    put16(offset, value & 0xFFFFu);
    put16(offset + 2, value >> 16);
}

static ma_result read_wav(ma_decoder* decoder, void* buffer, size_t bytes, size_t* bytes_read)
{
    (void)decoder;
    *bytes_read = 0;
    /* Blocks the first background read after arming to simulate a slow network source. */
    if (!same_thread(current_thread(), owner_thread) && atomic_exchange(&gate_armed, 0)) {
        uint64_t start = now_ms();
        atomic_store(&gate_entered, 1);
        while (!atomic_load(&gate_released)) {
            if (now_ms() - start > 10000) return MA_IO_ERROR;
            sleep_ms(1);
        }
    }
    if (wav_position >= wav_length) return MA_AT_END;
    if (bytes > (size_t)(wav_length - wav_position)) bytes = (size_t)(wav_length - wav_position);
    memcpy(buffer, wav + wav_position, bytes);
    wav_position += (int)bytes;
    *bytes_read = bytes;
    return MA_SUCCESS;
}

static ma_result seek_wav(ma_decoder* decoder, ma_int64 offset, ma_seek_origin origin)
{
    (void)decoder;
    if (!wav_seekable) return MA_NOT_IMPLEMENTED;
    ma_int64 base = origin == ma_seek_origin_current ? wav_position : origin == ma_seek_origin_end ? wav_length : 0;
    ma_int64 position = base + offset;
    if (position < 0 || position > wav_length) return MA_INVALID_ARGS;
    wav_position = (int)position;
    return MA_SUCCESS;
}

static ma_result tell_wav(ma_decoder* decoder, ma_int64* position)
{
    (void)decoder;
    *position = wav_position;
    return MA_SUCCESS;
}

static ma_result wav_size(void* userdata, int64_t* length)
{
    atomic_fetch_add(&length_calls, 1);
    if (userdata == &length_tag) atomic_store(&length_userdata_ok, 1);
    *length = wav_length;
    return MA_SUCCESS;
}

static ma_result load_wav(AudioContext* ctx, int milliseconds, int seekable)
{
    wav_length = HEADER_SIZE + (int)((int64_t)milliseconds * BYTES_PER_SECOND / 1000);
    wav_position = 0;
    wav_seekable = seekable;
    memset(wav + HEADER_SIZE, 0, (size_t)(wav_length - HEADER_SIZE));
    memcpy(wav, "RIFF", 4);
    put32(4, (unsigned)(wav_length - 8));
    memcpy(wav + 8, "WAVEfmt ", 8);
    put32(16, 16);
    put16(20, 1);
    put16(22, 2);
    put32(24, RATE);
    put32(28, BYTES_PER_SECOND);
    put16(32, 4);
    put16(34, 16);
    memcpy(wav + 36, "data", 4);
    put32(40, (unsigned)(wav_length - HEADER_SIZE));
    atomic_store(&length_calls, 0);
    atomic_store(&length_userdata_ok, 0);
    return audio_init_decoder(ctx, read_wav, seek_wav, tell_wav, wav_size, seekable ? MA_TRUE : MA_FALSE, &length_tag);
}

/* ---------- player helpers ---------- */

static AudioContext* player;
static atomic_int completions;
static atomic_int reload_in_callback;
static atomic_int callback_loads;

static void on_stop(void)
{
    atomic_fetch_add(&completions, 1);
    if (atomic_exchange(&reload_in_callback, 0)) {
        /* C callers may start the next track directly from the stop callback (device thread). */
        if (load_wav(player, 150, 1) == MA_SUCCESS && audio_play(player) == MA_SUCCESS) {
            atomic_fetch_add(&callback_loads, 1);
        }
    }
}

static AudioContext* open_player(void)
{
    atomic_store(&completions, 0);
    atomic_store(&reload_in_callback, 0);
    atomic_store(&callback_loads, 0);
    player = audio_context_create();
    if (!player) {
        expect(0, "audio_context_create failed");
        return NULL;
    }
    ma_result result = audio_init_device(player, on_stop, NULL, ma_format_f32, 2, RATE);
    if (result != MA_SUCCESS) {
        expect(0, "audio_init_device rc=%d", result);
        audio_cleanup(player);
        player = NULL;
        return NULL;
    }
    set_volume(player, 0);
    return player;
}

static void close_player(void)
{
    if (player) audio_cleanup(player);
    player = NULL;
}

static double position_seconds(AudioContext* ctx)
{
    double value = -1;
    ma_result result = get_time(ctx, &value);
    return result == MA_SUCCESS ? value : -1;
}

/* ---------- tests ---------- */

static int require_ffmpeg;

static void test_length_callback_userdata(void)
{
    begin_test("length callback receives the userdata passed to audio_init_decoder");
    AudioContext* ctx = open_player();
    if (ctx) {
        ma_result result = load_wav(ctx, 300, 1);
        expect(result == MA_SUCCESS, "load rc=%d", result);
        if (result == MA_SUCCESS && atomic_load(&length_calls) == 0) {
            if (require_ffmpeg) {
                expect(0, "the length callback was not called");
            } else {
                skip_test("this build does not query the length callback (no FFmpeg)");
            }
        } else if (result == MA_SUCCESS) {
            expect(atomic_load(&length_userdata_ok), "the callback did not receive the userdata");
        }
    }
    close_player();
    end_test();
}

static void test_play_after_end_restarts(void)
{
    begin_test("play after the end restarts a seekable track");
    AudioContext* ctx = open_player();
    if (ctx) {
        ma_result result = load_wav(ctx, 300, 1);
        expect(result == MA_SUCCESS, "load rc=%d", result);
        expect(audio_play(ctx) == MA_SUCCESS, "first play failed");
        expect(wait_until(&completions, 1, 5000), "first playback did not complete");
        audio_stop(ctx);
        result = audio_play(ctx);
        expect(result == MA_SUCCESS, "second play rc=%d", result);
        expect(wait_until(&completions, 2, 5000), "replay did not complete (completions=%d time=%.3f)",
            atomic_load(&completions), position_seconds(ctx));
        audio_stop(ctx);
    }
    close_player();
    end_test();
}

static void test_play_after_end_without_seek(void)
{
    begin_test("play after the end of a non-seekable track returns MA_AT_END");
    AudioContext* ctx = open_player();
    if (ctx) {
        ma_result result = load_wav(ctx, 300, 0);
        if (result != MA_SUCCESS && !require_ffmpeg) {
            /* Without FFmpeg, miniaudio must rewind before trying its built-in WAV decoder. */
            skip_test("non-seekable sources need the FFmpeg backend");
        } else {
            expect(result == MA_SUCCESS, "load rc=%d", result);
        }
        if (result == MA_SUCCESS) {
            expect(audio_play(ctx) == MA_SUCCESS, "first play failed");
            expect(wait_until(&completions, 1, 5000), "playback did not complete");
            audio_stop(ctx);
            result = audio_play(ctx);
            expect(result == MA_AT_END, "second play rc=%d, expected %d", result, MA_AT_END);
            audio_stop(ctx);
        }
    }
    close_player();
    end_test();
}

static void test_load_while_playing_waits_for_play(void)
{
    begin_test("loading while playing does not start the new track");
    AudioContext* ctx = open_player();
    if (ctx) {
        expect(load_wav(ctx, 2300, 1) == MA_SUCCESS, "load A failed");
        expect(audio_play(ctx) == MA_SUCCESS, "play A failed");
        sleep_ms(260);
        ma_result result = load_wav(ctx, 400, 1);
        expect(result == MA_SUCCESS, "load B rc=%d", result);
        expect(get_play_state(ctx) == ma_device_state_stopped, "state after load=%d", (int)get_play_state(ctx));
        sleep_ms(800);
        double time = position_seconds(ctx);
        expect(time == 0.0, "B advanced to %.3f without play", time);
        expect(atomic_load(&completions) == 0, "completions=%d without play", atomic_load(&completions));
        expect(audio_play(ctx) == MA_SUCCESS, "play B failed");
        expect(wait_until(&completions, 1, 5000), "B did not complete after play");
        audio_stop(ctx);
    }
    close_player();
    end_test();
}

static void test_load_from_stop_callback(void)
{
    begin_test("loading and playing from the stop callback does not deadlock");
    AudioContext* ctx = open_player();
    if (ctx) {
        atomic_store(&reload_in_callback, 1);
        expect(load_wav(ctx, 120, 1) == MA_SUCCESS, "load failed");
        expect(audio_play(ctx) == MA_SUCCESS, "play failed");
        expect(wait_until(&completions, 2, 6000), "the track loaded in the callback did not complete (completions=%d)",
            atomic_load(&completions));
        expect(atomic_load(&callback_loads) == 1, "callback loads=%d", atomic_load(&callback_loads));
        audio_stop(ctx);
    }
    close_player();
    end_test();
}

enum { CALL_GET_TIME, CALL_GET_DURATION, CALL_GET_LENGTH, CALL_STOP, CALL_SEEK };

typedef struct {
    AudioContext* ctx;
    int kind;
    ma_result result;
    atomic_int done;
} api_call;

static void run_api_call(void* data)
{
    api_call* call = (api_call*)data;
    double value = 0;
    ma_uint64 frames = 0;
    switch (call->kind) {
        case CALL_GET_TIME: call->result = get_time(call->ctx, &value); break;
        case CALL_GET_DURATION: call->result = get_duration(call->ctx, &value); break;
        case CALL_GET_LENGTH: call->result = get_length_in_pcm_frames(call->ctx, &frames); break;
        case CALL_STOP: call->result = audio_stop(call->ctx); break;
        default: call->result = seek_to_time(call->ctx, 5.0); break;
    }
    atomic_store(&call->done, 1);
}

static void test_call_during_blocked_read(int kind, const char* name)
{
    begin_test(name);
    AudioContext* ctx = open_player();
    if (ctx) {
        atomic_store(&gate_entered, 0);
        atomic_store(&gate_released, 0);
        expect(load_wav(ctx, 25000, 1) == MA_SUCCESS, "load failed");
        expect(audio_play(ctx) == MA_SUCCESS, "play failed");
        atomic_store(&gate_armed, 1);
        if (!wait_until(&gate_entered, 1, 8000)) {
            expect(0, "the background read was not reached");
            atomic_store(&gate_armed, 0);
        } else {
            api_call call;
            memset(&call, 0, sizeof(call));
            call.ctx = ctx;
            call.kind = kind;
            call.result = MA_ERROR;
            test_thread thread;
            if (!thread_create(&thread, run_api_call, &call)) {
                expect(0, "thread creation failed");
            } else {
                if (kind != CALL_SEEK) {
                    /* Passing ops must not wait for the slow read; 2 s leaves room for slow CI machines. */
                    expect(wait_until(&call.done, 1, 2000), "the call waited for the blocked read");
                }
                atomic_store(&gate_released, 1);
                /* Seeking needs the source, so it may wait, but it must finish once the read returns. */
                expect(wait_until(&call.done, 1, 5000), "the call did not finish after the read returned");
                thread_join(thread);
                expect(call.result == MA_SUCCESS, "rc=%d", call.result);
            }
        }
        atomic_store(&gate_released, 1);
    }
    close_player();
    end_test();
}

typedef struct {
    int bytes;
    int cursor;
    int failed_seeks;
    int reject_seek;
    unsigned char header[HEADER_SIZE];
} sink;

static ma_result sink_write(void* userdata, const void* buffer, size_t bytes, size_t* written)
{
    sink* s = (sink*)userdata;
    if (s->cursor >= 0 && s->cursor < HEADER_SIZE) {
        size_t left = (size_t)(HEADER_SIZE - s->cursor);
        memcpy(s->header + s->cursor, buffer, bytes < left ? bytes : left);
    }
    s->bytes += (int)bytes;
    s->cursor += (int)bytes;
    *written = bytes;
    return MA_SUCCESS;
}

static ma_result sink_seek(void* userdata, int64_t offset, int origin, int64_t* cursor)
{
    sink* s = (sink*)userdata;
    if (s->reject_seek) {
        s->failed_seeks++;
        return MA_IO_ERROR;
    }
    s->cursor = (origin == 0 ? 0 : s->cursor) + (int)offset;
    if (cursor) *cursor = s->cursor;
    return MA_SUCCESS;
}

static void test_recorder_rejects_second_init(void)
{
    begin_test("a rejected second recorder init keeps the original output");
    AudioRecorderContext* recorder = audio_recorder_context_create();
    sink first, second;
    memset(&first, 0, sizeof(first));
    memset(&second, 0, sizeof(second));
    ma_result result = audio_recorder_init_stream(recorder, AUDIO_RECORDER_CONTAINER_PCM, sink_write, NULL, &first, ma_format_s16, 2, RATE, 128000);
    expect(result == MA_SUCCESS, "first init rc=%d", result);
    result = audio_recorder_init_stream(recorder, AUDIO_RECORDER_CONTAINER_PCM, sink_write, NULL, &second, ma_format_s16, 2, RATE, 128000);
    expect(result == MA_INVALID_OPERATION, "second init rc=%d", result);
    expect(audio_recorder_start(recorder) == MA_SUCCESS, "start failed");
    sleep_ms(200);
    result = audio_recorder_stop(recorder);
    expect(result == MA_SUCCESS, "stop rc=%d", result);
    expect(first.bytes > 0, "the original output received no data");
    expect(second.bytes == 0, "the rejected output received %d bytes", second.bytes);
    audio_recorder_cleanup(recorder);
    end_test();
}

static void record_wav(int reject_seek, sink* output, ma_result* stop_result, ma_uint64* captured_bytes)
{
    AudioRecorderContext* recorder = audio_recorder_context_create();
    memset(output, 0, sizeof(*output));
    ma_result result = audio_recorder_init_stream(recorder, AUDIO_RECORDER_CONTAINER_WAV, sink_write, sink_seek, output, ma_format_s16, 2, RATE, 128000);
    expect(result == MA_SUCCESS, "init rc=%d", result);
    output->reject_seek = reject_seek;
    expect(audio_recorder_start(recorder) == MA_SUCCESS, "start failed");
    sleep_ms(200);
    *stop_result = audio_recorder_stop(recorder);
    *captured_bytes = 4 * audio_recorder_get_captured_frames(recorder);
    audio_recorder_cleanup(recorder);
}

static void test_wav_header_failure_is_reported(void)
{
    begin_test("WAV recording reports header backfill failures");
    sink output;
    ma_result stop_result;
    ma_uint64 captured;
    record_wav(0, &output, &stop_result, &captured);
    uint32_t data_size = (uint32_t)output.header[40] | (uint32_t)output.header[41] << 8 | (uint32_t)output.header[42] << 16 | (uint32_t)output.header[43] << 24;
    expect(stop_result == MA_SUCCESS, "normal stop rc=%d", stop_result);
    expect(captured > 0 && data_size == captured, "normal header data size=%u captured=%llu", data_size, (unsigned long long)captured);

    record_wav(1, &output, &stop_result, &captured);
    expect(output.failed_seeks > 0, "the header was not backfilled");
    expect(stop_result != MA_SUCCESS, "stop reported success after %d failed seeks", output.failed_seeks);
    end_test();
}

static void test_repeated_loads_do_not_leak(void)
{
    begin_test("repeated loads do not grow the heap");
    AudioContext* ctx = open_player();
    if (ctx) {
        int ok = 1;
        long long before = -1;
        long long middle = -1;
        for (int i = 1; i <= 2100 && ok; i++) {
            ok = load_wav(ctx, 100, 1) == MA_SUCCESS;
            audio_stop(ctx);
            if (i == 100 || i == 1100) {
                /* Let the decode thread finish the short track so in-flight buffers do not skew the snapshot. */
                sleep_ms(200);
                if (i == 100) before = heap_in_use();
                else middle = heap_in_use();
            }
        }
        sleep_ms(200);
        long long after = heap_in_use();
        expect(ok, "a load failed");
        if (before < 0 || middle < 0 || after < 0) {
            skip_test("heap statistics are not available on this platform");
        } else {
            long long first = middle - before;
            long long second = after - middle;
            printf("  heap growth over 2000 loads: %lld bytes (first 1000: %lld, second 1000: %lld)\n",
                first + second, first, second);
            /* A per-load leak grows both halves (the AVPacket leak: ~100-175 KB each); allocator
               housekeeping shows up as a one-time step in only one of them. */
            expect(first < 32 * 1024 || second < 32 * 1024, "the heap grew in both halves (%lld and %lld bytes)", first, second);
        }
    }
    close_player();
    end_test();
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    owner_thread = current_thread();
    const char* ffmpeg = getenv("SAP_TEST_REQUIRE_FFMPEG");
    require_ffmpeg = ffmpeg != NULL && strcmp(ffmpeg, "1") == 0;
    set_env("SIMPLE_AUDIO_PLAYER_RECORDING_BACKEND", "simulated");

    test_length_callback_userdata();
    test_play_after_end_restarts();
    test_play_after_end_without_seek();
    test_load_while_playing_waits_for_play();
    test_load_from_stop_callback();
    test_call_during_blocked_read(CALL_GET_TIME, "get_time does not wait for a blocked read");
    test_call_during_blocked_read(CALL_GET_DURATION, "get_duration does not wait for a blocked read");
    test_call_during_blocked_read(CALL_GET_LENGTH, "get_length_in_pcm_frames does not wait for a blocked read");
    test_call_during_blocked_read(CALL_STOP, "audio_stop does not wait for a blocked read");
    test_call_during_blocked_read(CALL_SEEK, "seek_to_time finishes once a blocked read returns");
    test_recorder_rejects_second_init();
    test_wav_header_failure_is_reported();
    test_repeated_loads_do_not_leak();

    printf("%d failure(s)\n", failures);
    return failures == 0 ? 0 : 1;
}
