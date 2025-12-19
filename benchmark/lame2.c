/* frontend/parallel_lame.c */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <stdint.h>
#include <unistd.h>
#include "lame.h"

#define MAX_THREADS 128

/* 簡化的 WAV 標頭結構 */
typedef struct __attribute__((packed)) {
    char riff_id[4];
    uint32_t riff_size;
    char wave_id[4];
    char fmt_id[4];
    uint32_t fmt_size;
    uint16_t format_tag;
    uint16_t channels;
    uint32_t sample_rate;
    uint32_t bytes_per_second;
    uint16_t block_align;
    uint16_t bits_per_sample;
    char data_id[4];
    uint32_t data_size;
} WavHeader;

/* 傳遞給執行緒的參數 */
typedef struct {
    int thread_id;
    const short *pcm_left;
    const short *pcm_right;
    long num_samples;
    char output_filename[256];
    int sample_rate;
    int channels;
    int bitrate;
    int is_last_chunk; /* 標記是否為最後一個區塊 */
} thread_data_t;

/* 執行緒工作函數 */
void* encode_chunk_thread(void* arg) {
    thread_data_t* data = (thread_data_t*)arg;
    int mp3_buffer_size = (int)(1.25 * data->num_samples + 7200);
    unsigned char* mp3_buffer = malloc(mp3_buffer_size);

    if (!mp3_buffer) {
        fprintf(stderr, "Thread %d: Memory allocation failed\n", data->thread_id);
        return NULL;
    }

    /* 1. 初始化 LAME */
    lame_t gfp = lame_init();
    if (!gfp) {
        free(mp3_buffer);
        return NULL;
    }

    /* 2. 設定參數 */
    lame_set_in_samplerate(gfp, data->sample_rate);
    lame_set_num_channels(gfp, data->channels);
    lame_set_brate(gfp, data->bitrate);
    lame_set_VBR(gfp, vbr_default);
    lame_set_VBR_q(gfp, 2);
    lame_set_mode(gfp, JOINT_STEREO);

    /* 重要：關閉 VBR tag 寫入，避免每個片段都寫入 Xing header */
    lame_set_bWriteVbrTag(gfp, 0);

    if (lame_init_params(gfp) < 0) {
        fprintf(stderr, "Thread %d: LAME init params failed\n", data->thread_id);
        lame_close(gfp);
        free(mp3_buffer);
        return NULL;
    }

    FILE* outf = fopen(data->output_filename, "wb");
    if (!outf) {
        fprintf(stderr, "Thread %d: Cannot open output file\n", data->thread_id);
        lame_close(gfp);
        free(mp3_buffer);
        return NULL;
    }

    /* 3. 編碼 PCM 資料 */
    int bytes_encoded = lame_encode_buffer(gfp, data->pcm_left, data->pcm_right, data->num_samples, mp3_buffer, mp3_buffer_size);
    if (bytes_encoded > 0) {
        fwrite(mp3_buffer, 1, bytes_encoded, outf);
    }

    /* 4. Flush (清空緩衝區) */
    /* 關鍵：如果不是最後一個區塊，使用 nogap flush 來保持位元流的連續性(盡可能)並重設 reservoir */
    /* 如果是最後一個區塊，使用標準 flush 來寫入最後的 padding */
    int bytes_flushed;
    if (data->is_last_chunk) {
        bytes_flushed = lame_encode_flush(gfp, mp3_buffer, mp3_buffer_size);
    } else {
        bytes_flushed = lame_encode_flush_nogap(gfp, mp3_buffer, mp3_buffer_size);
    }

    if (bytes_flushed > 0) {
        fwrite(mp3_buffer, 1, bytes_flushed, outf);
    }

    /* 5. 清理 */
    fclose(outf);
    lame_close(gfp);
    free(mp3_buffer);

    // printf("Thread %d finished. Samples: %ld\n", data->thread_id, data->num_samples);
    return NULL;
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "Usage: %s <input.wav> <output.mp3> [num_threads]\n", argv[0]);
        return 1;
    }

    const char* infile = argv[1];
    const char* outfile = argv[2];
    int num_threads;
    if (argc >= 4) {
        num_threads = atoi(argv[3]);
    } else {
        num_threads = sysconf(_SC_NPROCESSORS_ONLN);
        if (num_threads <= 0) num_threads = 4;
    }

    if (num_threads < 1 || num_threads > MAX_THREADS) num_threads = 4;

    /* 讀取 WAV 檔案 */
    FILE* inf = fopen(infile, "rb");
    if (!inf) {
        fprintf(stderr, "Error opening input file\n");
        return 1;
    }

    WavHeader header;
    fread(&header, 1, sizeof(header), inf);

    /* 簡單檢查 (僅支援 16-bit 立體聲) */
    if (header.channels != 2 || header.bits_per_sample != 16) {
        fprintf(stderr, "Error: Only supports 16-bit stereo WAV files for this demo.\n");
        fclose(inf);
        return 1;
    }

    long total_samples = header.data_size / 4; /* 16-bit * 2 channels = 4 bytes per sample */
    short* pcm_data = malloc(header.data_size);
    fread(pcm_data, 1, header.data_size, inf);
    fclose(inf);

    /* 分離左右聲道 */
    short* pcm_left = malloc(total_samples * sizeof(short));
    short* pcm_right = malloc(total_samples * sizeof(short));
    for (long i = 0; i < total_samples; i++) {
        pcm_left[i] = pcm_data[i * 2];
        pcm_right[i] = pcm_data[i * 2 + 1];
    }
    free(pcm_data);

    /* 準備執行緒 */
    pthread_t threads[MAX_THREADS];
    thread_data_t t_data[MAX_THREADS];
    long samples_per_thread = total_samples / num_threads;

    printf("Starting parallel encoding with %d threads...\n", num_threads);

    for (int i = 0; i < num_threads; i++) {
        t_data[i].thread_id = i;
        t_data[i].sample_rate = header.sample_rate;
        t_data[i].channels = header.channels;
        t_data[i].bitrate = 192; /* 預設 128kbps */
        t_data[i].pcm_left = pcm_left + (i * samples_per_thread);
        t_data[i].pcm_right = pcm_right + (i * samples_per_thread);

        /* 最後一個執行緒處理剩下的所有樣本 */
        if (i == num_threads - 1) {
            t_data[i].num_samples = total_samples - (i * samples_per_thread);
            t_data[i].is_last_chunk = 1;
        } else {
            t_data[i].num_samples = samples_per_thread;
            t_data[i].is_last_chunk = 0;
        }

        sprintf(t_data[i].output_filename, "temp_chunk_%d.mp3", i);
        pthread_create(&threads[i], NULL, encode_chunk_thread, &t_data[i]);
    }

    /* 等待執行緒完成 */
    for (int i = 0; i < num_threads; i++) {
        pthread_join(threads[i], NULL);
    }


    /* 合併檔案 */
    FILE* final_out = fopen(outfile, "wb");
    char buffer[4096];
    for (int i = 0; i < num_threads; i++) {
        FILE* chunk = fopen(t_data[i].output_filename, "rb");
        size_t n;
        while ((n = fread(buffer, 1, sizeof(buffer), chunk)) > 0) {
            fwrite(buffer, 1, n, final_out);
        }
        fclose(chunk);
        remove(t_data[i].output_filename); /* 刪除暫存檔 */
    }
    fclose(final_out);

    free(pcm_left);
    free(pcm_right);
    printf("Encoding finished: %s\n", outfile);

    return 0;
}