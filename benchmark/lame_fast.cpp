#include "lame.h"
#include <iostream>
#include <vector>
#include <thread>
#include <string>
#include <algorithm>
#include <mutex>
#include <cstdio>

using namespace std;

// MP3 Frame size is fixed
const int FRAME_SIZE = 1152; 

struct EncodeResult {
    int index; 
    vector<unsigned char> data;
};

void encode_worker(const short* full_pcm, size_t total_samples, 
                   size_t start_sample, size_t end_sample, 
                   int num_channels, int sample_rate, 
                   int chunk_index, int total_chunks,
                   vector<EncodeResult>& results, mutex& result_mutex) {

    lame_t lame = lame_init();
    lame_set_in_samplerate(lame, sample_rate);
    lame_set_num_channels(lame, num_channels);
    lame_set_VBR(lame, vbr_default);
    lame_set_VBR_q(lame, 2);
    // ENABLE RESERVOIR (Quality is high)
    lame_set_disable_reservoir(lame, 0); 
    lame_init_params(lame);

    vector<unsigned char> thread_output;
    unsigned char mp3_buffer[16384];

    // --- STEP 1: SMART WARMUP ---
    // We only warm up if we are NOT the first chunk.
    if (start_sample > 0) {
        size_t warmup_len = 2000; // ~2 frames of warmup
        size_t w_start = (start_sample > warmup_len) ? start_sample - warmup_len : 0;
        size_t w_samples = start_sample - w_start;

        // Feed warmup data
        // We do NOT store this output.
        unsigned char dummy[16384];
        if (num_channels == 1)
            lame_encode_buffer(lame, full_pcm + w_start, NULL, w_samples, dummy, 16384);
        else
            lame_encode_buffer_interleaved(lame, (short*)(full_pcm + w_start * num_channels), w_samples, dummy, 16384);

        // --- THE MAGIC FIX ---
        // This function flushes the BIT RESERVOIR but keeps the FILTER STATE.
        // It ensures the next frame (the real one) starts with 'main_data_begin = 0'
        // effectively making it independent of the warmup frames we just threw away.
        lame_encode_flush_nogap(lame, dummy, 16384); 
    }

    // --- STEP 2: REAL ENCODING ---
    size_t current = start_sample;
    while (current < end_sample) {
        size_t remain = end_sample - current;
        int chunk = min((size_t)FRAME_SIZE, remain); // Process in frame-sized chunks

        int written = 0;
        if (num_channels == 1)
            written = lame_encode_buffer(lame, full_pcm + current, NULL, chunk, mp3_buffer, 16384);
        else
            written = lame_encode_buffer_interleaved(lame, (short*)(full_pcm + current * num_channels), chunk, mp3_buffer, 16384);

        if (written > 0) thread_output.insert(thread_output.end(), mp3_buffer, mp3_buffer + written);
        current += chunk;
    }

    // --- STEP 3: CLEAN FINISH ---
    // If this is the LAST chunk, we do a full flush (padding allowed).
    // If this is a MIDDLE chunk, we use 'flush_nogap' to seal the frame cleanly without padding.
    int flush_len = 0;
    if (chunk_index == total_chunks - 1) {
        flush_len = lame_encode_flush(lame, mp3_buffer, 16384);
    } else {
        flush_len = lame_encode_flush_nogap(lame, mp3_buffer, 16384);
    }

    if (flush_len > 0) {
        thread_output.insert(thread_output.end(), mp3_buffer, mp3_buffer + flush_len);
    }

    lame_close(lame);

    lock_guard<mutex> lock(result_mutex);
    results.push_back({chunk_index, move(thread_output)});
}

void encode_parallel(string wavFile, string mp3File, int num_threads) {
    FILE *pcm = fopen(wavFile.c_str(), "rb");
    if (!pcm) return;

    // Standard Header Parse
    fseek(pcm, 22, SEEK_SET); short num_channels; fread(&num_channels, 2, 1, pcm);
    fseek(pcm, 24, SEEK_SET); int sample_rate; fread(&sample_rate, 4, 1, pcm);
    fseek(pcm, 0, SEEK_END); long total_samples = (ftell(pcm) - 44) / (2 * num_channels);
    fseek(pcm, 44, SEEK_SET); 
    vector<short> all_data(total_samples * num_channels);
    fread(all_data.data(), 2, all_data.size(), pcm);
    fclose(pcm);

    // ALIGNMENT: Split points MUST be multiples of 1152 (MP3 Frame Size)
    // This combined with flush_nogap ensures 0 padding.
    size_t chunk_frames = (total_samples / FRAME_SIZE) / num_threads;
    size_t samples_per_thread = chunk_frames * FRAME_SIZE;

    vector<thread> threads;
    vector<EncodeResult> results;
    mutex result_mutex;

    cout << "Encoding " << total_samples << " samples with " << num_threads << " threads..." << endl;

    size_t start = 0;
    for (int i = 0; i < num_threads; ++i) {
        size_t end = start + samples_per_thread;
        // Last thread takes the rest
        if (i == num_threads - 1) end = total_samples;

        threads.emplace_back(encode_worker, 
            all_data.data(), total_samples, 
            start, end, 
            num_channels, sample_rate, 
            i, num_threads,
            ref(results), ref(result_mutex));
            
        start = end;
    }

    for (auto &t : threads) t.join();

    sort(results.begin(), results.end(), [](const EncodeResult &a, const EncodeResult &b) {
        return a.index < b.index;
    });

    string mp3file = mp3File;
    FILE *mp3 = fopen(mp3file.c_str(), "wb");
    for (const auto &res : results) fwrite(res.data.data(), 1, res.data.size(), mp3);
    fclose(mp3);
    cout << "Finished Seamless Encode: " << mp3file << endl;
}

int main(int argc, char *argv[]) {
    if (argc < 3) {
        cerr << "Usage: " << argv[0] << " <input.wav> <output.mp3> [thread_num]" << endl;
        return 1;
    }
    string input = argv[1];
    string output = argv[2];
    int thread_num;
    if (argc >= 4) {
        thread_num = stoi(argv[3]);
    } else {
        thread_num = thread::hardware_concurrency();
        if (thread_num == 0) thread_num = 4;
    }
    encode_parallel(input, output, thread_num);
    return 0;
}