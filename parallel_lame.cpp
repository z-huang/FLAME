#include &lt;lame/lame.h&gt;
#include &lt;iostream&gt;
#include &lt;vector&gt;
#include &lt;thread&gt;
#include &lt;mutex&gt;
#include &lt;fstream&gt;
#include &lt;cstdint&gt;
#include &lt;string&gt;

struct EncodeTask {
    std::vector&lt;int16_t&gt; samples;
    std::vector&lt;unsigned char&gt; output;
    int sampleRate;
    int channels;
    int bitrate;
};

std::mutex outputMutex;
std::vector&lt;unsigned char&gt; globalOutput;

void encodeBlock(EncodeTask task) {
    lame_t lame = lame_init();
    lame_set_in_samplerate(lame, task.sampleRate);
    lame_set_num_channels(lame, task.channels);
    lame_set_brate(lame, task.bitrate);
    lame_set_mode(lame, STEREO);
    lame_set_quality(lame, 2); // Good quality
    lame_init_params(lame);

    int numSamples = task.samples.size() / task.channels;
    task.output.resize(numSamples * 5 / 4 + 7200); // Estimate output size

    int encodedBytes = lame_encode_buffer_interleaved(
        lame,
        task.samples.data(),
        numSamples,
        task.output.data(),
        task.output.size()
    );

    task.output.resize(encodedBytes);

    // Append to global output
    std::lock_guard&lt;std::mutex&gt; lock(outputMutex);
    globalOutput.insert(globalOutput.end(), task.output.begin(), task.output.end());

    lame_close(lame);
}

int main(int argc, char* argv[]) {
    if (argc != 5) {
        std::cerr &lt;&lt; "Usage: " &lt;&lt; argv[0] &lt;&lt; " input.wav output.mp3 sampleRate channels" &lt;&lt; std::endl;
        return 1;
    }

    std::string inputFile = argv[1];
    std::string outputFile = argv[2];
    int sampleRate = std::stoi(argv[3]);
    int channels = std::stoi(argv[4]);
    int bitrate = 192; // Default bitrate

    // Read input file (assuming raw PCM for simplicity)
    std::ifstream inFile(inputFile, std::ios::binary);
    if (!inFile) {
        std::cerr &lt;&lt; "Cannot open input file" &lt;&lt; std::endl;
        return 1;
    }

    std::vector&lt;int16_t&gt; allSamples;
    int16_t sample;
    while (inFile.read(reinterpret_cast&lt;char*&gt;(&amp;sample), sizeof(sample))) {
        allSamples.push_back(sample);
    }

    int totalSamples = allSamples.size();
    int samplesPerBlock = sampleRate * channels; // 1 second blocks
    int numBlocks = (totalSamples + samplesPerBlock - 1) / samplesPerBlock;

    std::vector&lt;std::thread&gt; threads;
    std::vector&lt;EncodeTask&gt; tasks(numBlocks);

    for (int i = 0; i &lt; numBlocks; ++i) {
        int start = i * samplesPerBlock;
        int end = std::min(start + samplesPerBlock, totalSamples);
        tasks[i].samples.assign(allSamples.begin() + start, allSamples.begin() + end);
        tasks[i].sampleRate = sampleRate;
        tasks[i].channels = channels;
        tasks[i].bitrate = bitrate;

        threads.emplace_back(encodeBlock, tasks[i]);
    }

    for (auto&amp; t : threads) {
        t.join();
    }

    // Write output
    std::ofstream outFile(outputFile, std::ios::binary);
    if (!outFile) {
        std::cerr &lt;&lt; "Cannot open output file" &lt;&lt; std::endl;
        return 1;
    }

    outFile.write(reinterpret_cast&lt;const char*&gt;(globalOutput.data()), globalOutput.size());

    std::cout &lt;&lt; "Encoding complete." &lt;&lt; std::endl;
    return 0;
}