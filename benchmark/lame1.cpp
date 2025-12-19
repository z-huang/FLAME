#include "lame.h"
#include <iostream>
#include <cstdio>
#include <vector>
#include <thread>
#include <string>
#include <algorithm>
#include <queue>
#include <mutex>
#include <condition_variable>

using namespace std;

const int PCM_SIZE = 8192;
const int MP3_SIZE = 8192;

struct EncodeTask {
    short* pcm_buffer;
    int read_samples;
    vector<unsigned char> mp3_data;
    int num_channels;
    int sample_rate;
};

void encode_frame(EncodeTask &task) {
    lame_t lame = lame_init();
    lame_set_in_samplerate(lame, task.sample_rate);
    lame_set_num_channels(lame, task.num_channels);
    lame_set_VBR(lame, vbr_default);
    lame_set_VBR_q(lame, 2);
    lame_set_disable_reservoir(lame, 1); // disable bit reservoir for independent frames
    lame_init_params(lame);

    unsigned char mp3_buffer[MP3_SIZE];
    int write = 0;
    if (task.num_channels == 1) {
        write = lame_encode_buffer(lame, task.pcm_buffer, NULL, task.read_samples, mp3_buffer, MP3_SIZE);
    } else if (task.num_channels == 2) {
        write = lame_encode_buffer_interleaved(lame, task.pcm_buffer, task.read_samples, mp3_buffer, MP3_SIZE);
    }

    task.mp3_data.insert(task.mp3_data.end(), mp3_buffer, mp3_buffer + write);

    lame_close(lame);
}

void encode_parallel(string wavFile, string mp3File, int num_threads) {
    FILE *pcm = fopen(wavFile.c_str(), "rb");
    if (!pcm) {
        cerr << "Error opening file: " << wavFile << endl;
        return;
    }

    size_t found = wavFile.rfind(".wav");
    string mp3file = mp3File;
    FILE *mp3 = fopen(mp3file.c_str(), "wb");

    fseek(pcm, 22, SEEK_SET);
    short num_channels;
    fread(&num_channels, sizeof(short), 1, pcm);
    fseek(pcm, 24, SEEK_SET);
    int sample_rate;
    fread(&sample_rate, sizeof(int), 1, pcm);
    fseek(pcm, 0, SEEK_SET);

    cout << "Number of channels: " << num_channels << endl;
    cout << "Sample rate: " << sample_rate << endl;

    vector<EncodeTask> tasks;
    short pcm_buffer[PCM_SIZE * 2];

    int bytes_per_sample = 2 * num_channels;
    int read = 0;
    while ((read = fread(pcm_buffer, bytes_per_sample, PCM_SIZE, pcm)) > 0) {
        EncodeTask task;
        task.read_samples = read;
        task.num_channels = num_channels;
        task.sample_rate = sample_rate;
        task.pcm_buffer = new short[read * num_channels];
        copy(pcm_buffer, pcm_buffer + read * num_channels, task.pcm_buffer);
        tasks.push_back(move(task));
    }

    std::queue<EncodeTask*> task_queue;
    std::mutex mtx;
    std::condition_variable cv;
    bool done = false;
    for (auto &task : tasks) {
        task_queue.push(&task);
    }

    auto worker = [&]() {
        while (true) {
            std::unique_lock<std::mutex> lock(mtx);
            cv.wait(lock, [&]() { return !task_queue.empty() || done; });
            if (task_queue.empty() && done) break;
            EncodeTask* task = task_queue.front();
            task_queue.pop();
            lock.unlock();
            encode_frame(*task);
        }
    };

    vector<thread> threads;
    for (int i = 0; i < num_threads; ++i) {
        threads.emplace_back(worker);
    }

    done = true;
    cv.notify_all();

    for (auto &t : threads) {
        t.join();
    }

    for (auto &task : tasks) {
        fwrite(task.mp3_data.data(), 1, task.mp3_data.size(), mp3);
        delete[] task.pcm_buffer;
    }

    fclose(mp3);
    fclose(pcm);
    cout << "Parallel encoding finished: " << mp3file << endl;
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