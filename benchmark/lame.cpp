#include "lame.h"
#include <iostream>
#include <cstdio>
#include <chrono>
#include <iomanip>
#include <string>
#include <sstream>
#include <algorithm>
#include <ctime>

using namespace std;

const int PCM_SIZE = 8192;
const int MP3_SIZE = 8192;

void encode(string wavFile, string mp3File) {
    int read, write;

    FILE *pcm = fopen(wavFile.c_str(), "rb");
    if (!pcm) {
        cout << "Error opening file: " << wavFile << endl;
        return;
    }
    std::size_t found = wavFile.rfind(".wav");

    FILE *mp3 = fopen(mp3File.c_str(), "wb");

    short int pcm_buffer[PCM_SIZE * 2];
    unsigned char mp3_buffer[MP3_SIZE];

    lame_t lame = lame_init();
    // Read sample rate and num channels from WAV header
    fseek(pcm, 22, SEEK_SET);
    short num_channels;
    fread(&num_channels, sizeof(short), 1, pcm);
    fseek(pcm, 24, SEEK_SET);
    int sample_rate;
    fread(&sample_rate, sizeof(int), 1, pcm);
    
    cout << "Number of channels: " << num_channels << endl;
    cout << "Sample rate: " << sample_rate << endl;

    fseek(pcm, 0, SEEK_SET); // Reset to beginning
    lame_set_in_samplerate(lame, sample_rate);
    lame_set_num_channels(lame, num_channels);
    lame_set_VBR(lame, vbr_default);
    lame_set_VBR_q(lame, 2);
    lame_init_params(lame);

    int bytes_per_sample = 2 * num_channels; // 2 bytes per channel per sample

    do {
        read = fread(pcm_buffer, bytes_per_sample, PCM_SIZE, pcm);
        if (read == 0) {
            write = lame_encode_flush(lame, mp3_buffer, MP3_SIZE);
        } else if (read > 0) {
            if (num_channels == 1) {
                write = lame_encode_buffer(lame, pcm_buffer, NULL, read, mp3_buffer, MP3_SIZE);
            } else if (num_channels == 2) {
                write = lame_encode_buffer_interleaved(lame, pcm_buffer, read, mp3_buffer, MP3_SIZE);
            } else {
                cout << "Unsupported number of channels: " << num_channels << endl;
                break;
            }
        } else {
            break;
        }
        fwrite(mp3_buffer, write, 1, mp3);
    } while (read != 0);
    
    if (read >= 0 && write >= 0)
        cout << "Encoding Finished for [ " << wavFile << " ]" << endl;
    else
        cout << "Encoding Error for [ " << wavFile << " ]" << endl;

    lame_close(lame);
    fclose(mp3);
    fclose(pcm);
}

int main(int argc, char *argv[]) {
    // encode a sample wav file
    if (argc != 3) {
        cout << "Usage: " << argv[0] << " <input wav file> <output mp3 file>" << endl;
        return 1;
    }
    encode(argv[1], argv[2]);
    return 0;
}