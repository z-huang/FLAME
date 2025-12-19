#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <dirent.h>
#include <sys/stat.h>
#include <omp.h>
#include <errno.h>
#include <math.h>
#include "lame.h"

// Simple timer helpers
static double now_sec() {
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec/1e9;
}

// WAV info structure (PCM 16-bit only for this bench)
typedef struct {
    uint16_t channels;
    uint32_t sample_rate;
    uint16_t bits_per_sample;
    uint32_t byte_rate;
    uint16_t block_align;
    uint32_t data_offset;
    uint32_t data_bytes;
} WavInfo;

static int read_wav_info(FILE* in, WavInfo* wi) {
    if (!in || !wi) return -1;
    // Check RIFF header
    char id[4]; uint32_t size;
    if (fread(id,1,4,in)!=4 || memcmp(id,"RIFF",4)!=0) return -1;
    if (fread(&size,4,1,in)!=1) return -1; (void)size;
    if (fread(id,1,4,in)!=4 || memcmp(id,"WAVE",4)!=0) return -1;

    // Find fmt chunk
    uint16_t audio_fmt=0, channels=0, bps=0; uint32_t sr=0, br=0; uint16_t align=0;
    int got_fmt = 0, got_data = 0;
    while (fread(id,1,4,in)==4 && fread(&size,4,1,in)==1) {
        if (memcmp(id,"fmt ",4)==0) {
            // read fmt
            if (size < 16) return -1;
            if (fread(&audio_fmt,2,1,in)!=1) return -1;
            if (fread(&channels,2,1,in)!=1) return -1;
            if (fread(&sr,4,1,in)!=1) return -1;
            if (fread(&br,4,1,in)!=1) return -1;
            if (fread(&align,2,1,in)!=1) return -1;
            if (fread(&bps,2,1,in)!=1) return -1;
            // skip any remaining fmt bytes
            if (size > 16) fseek(in, size-16, SEEK_CUR);
            got_fmt = 1;
        } else if (memcmp(id,"data",4)==0) {
            long pos = ftell(in);
            wi->data_offset = (uint32_t)pos;
            wi->data_bytes = size;
            // leave file positioned at start of data
            got_data = 1;
            break;
        } else {
            // skip other chunks
            fseek(in, size, SEEK_CUR);
        }
    }
    if (!got_fmt || !got_data) return -1;
    wi->channels = channels;
    wi->sample_rate = sr;
    wi->bits_per_sample = bps;
    wi->byte_rate = br;
    wi->block_align = align;
    if (audio_fmt != 1) {
        fprintf(stderr, "Unsupported WAV format (only PCM=1 supported)\n");
        return -1;
    }
    if (bps != 16) {
        fprintf(stderr, "Unsupported bits per sample: %u (only 16-bit supported)\n", bps);
        return -1;
    }
    return 0;
}

typedef enum {
    ENC_CBR = 0,
    ENC_ABR = 1,
    ENC_VBR_NEW = 2,
    ENC_VBR_OLD = 3,
    ENC_VBR_MT  = 4
} EncMode;

static MPEG_mode parse_chan_mode(const char* s, int input_channels) {
    if (!s || !*s) return (input_channels==1) ? MONO : JOINT_STEREO;
    if (strcasecmp(s, "mono") == 0) return MONO;
    if (strcasecmp(s, "stereo") == 0) return STEREO;
    if (strcasecmp(s, "joint") == 0 || strcasecmp(s, "joint_stereo") == 0) return JOINT_STEREO;
    if (strcasecmp(s, "dual") == 0 || strcasecmp(s, "dual_mono") == 0) return DUAL_CHANNEL;
    return (input_channels==1) ? MONO : JOINT_STEREO;
}

static int encode_wav_to_mp3(const char* wav_path, const char* mp3_path,
                             EncMode enc_mode,
                             int br_kbps,    /* for CBR */
                             int abr_kbps,   /* for ABR */
                             int vbrq,       /* 0..9 for VBR */
                             const char* chan_mode_opt,
                             int quality) {
    FILE* in = fopen(wav_path, "rb");
    if (!in) { perror("open wav"); return -1; }
    FILE* out = fopen(mp3_path, "wb");
    if (!out) { perror("open mp3"); fclose(in); return -1; }

    WavInfo wi;
    if (read_wav_info(in, &wi) != 0) {
        fprintf(stderr, "Failed to parse WAV: %s\n", wav_path);
        fclose(in); fclose(out); return -1;
    }
    if (fseek(in, wi.data_offset, SEEK_SET) != 0) {
        perror("fseek data"); fclose(in); fclose(out); return -1;
    }

    lame_t gfp = lame_init();
    lame_set_in_samplerate(gfp, (int)wi.sample_rate);
    lame_set_num_channels(gfp, (int)wi.channels);
    /* Channel mode: allow override via CLI */
    lame_set_mode(gfp, parse_chan_mode(chan_mode_opt, wi.channels));

    /* Select rate control mode */
    switch (enc_mode) {
        case ENC_CBR:
            lame_set_VBR(gfp, vbr_off);
            if (br_kbps <= 0) br_kbps = 192;
            lame_set_brate(gfp, br_kbps);
            break;
        case ENC_ABR:
            lame_set_VBR(gfp, vbr_abr);
            if (abr_kbps <= 0) abr_kbps = (br_kbps>0?br_kbps:192);
            lame_set_VBR_mean_bitrate_kbps(gfp, abr_kbps);
            break;
        case ENC_VBR_OLD:
            lame_set_VBR(gfp, vbr_rh);
            lame_set_VBR_quality(gfp, vbrq);
            break;
        case ENC_VBR_MT:
            lame_set_VBR(gfp, vbr_mt);
            lame_set_VBR_quality(gfp, vbrq);
            break;
        case ENC_VBR_NEW:
        default:
            lame_set_VBR(gfp, vbr_mtrh);
            lame_set_VBR_quality(gfp, vbrq);
            break;
    }

    /* Algorithmic quality (0..9), lower is better speed/quality trade-off */
    lame_set_quality(gfp, quality);
    if (lame_init_params(gfp) < 0) { fprintf(stderr,"lame_init_params failed\n"); fclose(in); fclose(out); lame_close(gfp); return -1; }

    const int chunk = 1152*4; // chunk in samples per channel
    short* pcm = (short*)malloc(sizeof(short)*chunk*wi.channels);
    unsigned char* mp3buf = (unsigned char*)malloc((size_t)(1.25*chunk*wi.channels + 7200));
    if (!pcm || !mp3buf) { fprintf(stderr,"alloc fail\n"); free(pcm); free(mp3buf); fclose(in); fclose(out); lame_close(gfp); return -1; }

    size_t bytes_left = wi.data_bytes;
    while (bytes_left > 0) {
        size_t can_read_samples = (bytes_left / (2*wi.channels)); // bytes / (2 bytes per sample * ch)
        size_t to_read = can_read_samples > (size_t)chunk ? (size_t)chunk : can_read_samples;
        size_t read_samples = fread(pcm, 2*wi.channels, to_read, in); // 16-bit frames
        if (read_samples == 0) break;
        bytes_left -= read_samples * 2 * wi.channels;
        int wrote;
        if (wi.channels == 2) {
            wrote = lame_encode_buffer_interleaved(gfp, pcm, (int)read_samples, mp3buf, (int)(1.25*chunk*wi.channels + 7200));
        } else {
            wrote = lame_encode_buffer(gfp, pcm, NULL, (int)read_samples, mp3buf, (int)(1.25*chunk*wi.channels + 7200));
        }
        if (wrote < 0) { fprintf(stderr,"encode error %d\n", wrote); free(pcm); free(mp3buf); fclose(in); fclose(out); lame_close(gfp); return -1; }
        fwrite(mp3buf, 1, (size_t)wrote, out);
    }
    int flush_bytes = lame_encode_flush(gfp, mp3buf, (int)(1.25*chunk*wi.channels + 7200));
    if (flush_bytes > 0) fwrite(mp3buf, 1, (size_t)flush_bytes, out);

    free(pcm); free(mp3buf);
    lame_close(gfp);
    fclose(in); fclose(out);
    return 0;
}

// file list utilities
typedef struct {
    char** paths;
    int count;
    int cap;
} StrList;

static void sl_init(StrList* l){ l->paths=NULL; l->count=0; l->cap=0; }
static void sl_push(StrList* l, const char* s){
    if (l->count==l->cap){ l->cap = l->cap? l->cap*2:16; l->paths = (char**)realloc(l->paths, l->cap*sizeof(char*)); }
    l->paths[l->count++] = strdup(s);
}
static void sl_free(StrList* l){ for(int i=0;i<l->count;i++) free(l->paths[i]); free(l->paths); }

static int ends_with_case(const char* s, const char* suf){
    size_t ls=strlen(s), lf=strlen(suf);
    if (lf>ls) return 0;
    const char* a=s+ls-lf; for(size_t i=0;i<lf;i++){ char c=a[i], d=suf[i]; if (c>='A'&&c<='Z') c+=32; if (d>='A'&&d<='Z') d+=32; if (c!=d) return 0; }
    return 1;
}

static int list_wavs(const char* dir, StrList* out){
    DIR* d = opendir(dir); if(!d){ perror("opendir"); return -1; }
    struct dirent* ent; char path[1024];
    while((ent=readdir(d))){
        if (strcmp(ent->d_name, ".")==0 || strcmp(ent->d_name, "..")==0) continue;
        snprintf(path,sizeof(path), "%s/%s", dir, ent->d_name);
        struct stat st; if (stat(path, &st)!=0) continue;
        if (S_ISREG(st.st_mode) && (ends_with_case(path, ".wav")||ends_with_case(path, ".wave"))) {
            sl_push(out, path);
        }
    }
    closedir(d);
    return 0;
}

static void ensure_outdir(const char* outdir){
    struct stat st; if (stat(outdir,&st)!=0){
        if (mkdir(outdir, 0775)!=0 && errno!=EEXIST) perror("mkdir outdir");
    }
}
// Note: worker thread pool replaced by OpenMP in main()

static void usage(const char* prog){
    fprintf(stderr,
        "Usage: %s --input DIR [--output DIR] [--limit N]\n"
        "             [--sequential | --threads N]\n"
        "             [--bitrate K]            # CBR kbps\n"
        "             [--abr K]                # ABR kbps\n"
        "             [--vbr N]               # New VBR (mtrh), quality 0..9\n"
        "             [--vbr-old N]           # Old VBR (rh), quality 0..9\n"
        "             [--vbr-mt N]            # MT VBR, quality 0..9\n"
        "             [--chan mono|stereo|joint|dual]\n"
        "             [--quality Q]           # algorithm quality 0..9\n"
        "             [--gpu]\n",
        prog);
}

int main(int argc, char** argv) {
    const char* input_dir = "/tmp2/b11902155/pp_fila/testcase"; // you can override
    const char* output_dir = "/tmp2/b11902155/pp_fila/bench/out";
    int limit = 10;
    int threads = 0; // 0=sequential by default
    int bitrate = 192;    /* for CBR */
    int abr_kbps = -1;    /* for ABR */
    int vbrq = -1;        /* for VBR (0..9) */
    EncMode enc_mode = ENC_CBR; /* default keep current behavior */
    const char* chan_mode_opt = NULL; /* NULL = auto */
    int quality = 2;      /* algorithmic quality */
    int gpu = 0;

    // parse args (very simple)
    for (int i=1;i<argc;i++){
        if (!strcmp(argv[i],"--input") && i+1<argc) input_dir = argv[++i];
        else if (!strcmp(argv[i],"--output") && i+1<argc) output_dir = argv[++i];
        else if (!strcmp(argv[i],"--limit") && i+1<argc) limit = atoi(argv[++i]);
        else if (!strcmp(argv[i],"--threads") && i+1<argc) threads = atoi(argv[++i]);
        else if (!strcmp(argv[i],"--sequential")) threads = 0;
    else if (!strcmp(argv[i],"--bitrate") && i+1<argc) { bitrate = atoi(argv[++i]); enc_mode = ENC_CBR; }
    else if (!strcmp(argv[i],"--abr") && i+1<argc) { abr_kbps = atoi(argv[++i]); enc_mode = ENC_ABR; }
    else if (!strcmp(argv[i],"--vbr") && i+1<argc) { vbrq = atoi(argv[++i]); enc_mode = ENC_VBR_NEW; }
    else if (!strcmp(argv[i],"--vbr-old") && i+1<argc) { vbrq = atoi(argv[++i]); enc_mode = ENC_VBR_OLD; }
    else if (!strcmp(argv[i],"--vbr-mt") && i+1<argc) { vbrq = atoi(argv[++i]); enc_mode = ENC_VBR_MT; }
    else if (!strcmp(argv[i],"--chan") && i+1<argc) { chan_mode_opt = argv[++i]; }
    else if (!strcmp(argv[i],"--quality") && i+1<argc) quality = atoi(argv[++i]);
        else if (!strcmp(argv[i],"--gpu")) gpu = 1;
        else if (!strcmp(argv[i],"-h") || !strcmp(argv[i],"--help")) { usage(argv[0]); return 0; }
        else { fprintf(stderr, "Unknown arg: %s\n", argv[i]); usage(argv[0]); return 1; }
    }

    if (gpu){
        fprintf(stderr, "GPU mode requested, but libmp3lame does not support GPU offload.\n");
        fprintf(stderr, "Consider benchmarking CPU threads or exploring specialized GPU codecs.\n");
    }

    StrList files; sl_init(&files);
    if (list_wavs(input_dir, &files)!=0){ fprintf(stderr, "Failed to list input dir: %s\n", input_dir); return 1; }
    if (files.count==0){ fprintf(stderr, "No WAV files found in %s\n", input_dir); sl_free(&files); return 1; }
    if (limit>0 && files.count>limit) files.count = limit; // simple cap

    ensure_outdir(output_dir);

    if (threads<=0){
        // sequential
        double t0 = now_sec();
        int errors = 0;
        for (int i=0;i<files.count;i++){
            const char* inpath = files.paths[i];
            const char* base = strrchr(inpath, '/'); base = base? base+1: inpath;
            char outpath[1024]; snprintf(outpath,sizeof(outpath), "%s/%s", output_dir, base);
            char* dot = strrchr(outpath, '.'); if (!dot) dot = outpath + strlen(outpath); strcpy(dot, ".mp3");
            if (encode_wav_to_mp3(inpath, outpath, enc_mode, bitrate, abr_kbps,
                                  (vbrq>=0?vbrq:2), chan_mode_opt, quality)!=0){
                fprintf(stderr, "Encode failed: %s\n", inpath); errors++;
            }
        }
        double t1 = now_sec();
        printf("Sequential %d files: %.3f s, avg: %.3f s, errors: %d\n", files.count, t1-t0, (t1-t0)/files.count, errors);
    } else {
        // OpenMP parallel encoding
        int nthreads = threads;
        if (nthreads > files.count) nthreads = files.count;
        int nfiles = files.count;
        int errors = 0;
        double t0 = now_sec();

        /* Parallel loop over file indices. Each iteration calls encode_wav_to_mp3
           which creates and destroys its own lame_t, so is safe to run concurrently. */
#pragma omp parallel for schedule(dynamic) num_threads(nthreads) reduction(+:errors)
        for (int idx = 0; idx < nfiles; idx++) {
            const char* inpath = files.paths[idx];
            const char* base = strrchr(inpath, '/'); base = base? base+1: inpath;
            char outpath[1024];
            snprintf(outpath,sizeof(outpath), "%s/%s", output_dir, base);
            // replace extension with .mp3
            char* dot = strrchr(outpath, '.'); if (!dot) dot = outpath + strlen(outpath);
            strcpy(dot, ".mp3");
            if (encode_wav_to_mp3(inpath, outpath, enc_mode, bitrate, abr_kbps,
                                  (vbrq>=0?vbrq:2), chan_mode_opt, quality)!=0){
                fprintf(stderr, "Encode failed: %s\n", inpath);
                errors++;
            }
        }

        double t1 = now_sec();
        printf("Parallel %d files with %d threads: %.3f s, avg: %.3f s, errors: %d\n", files.count, nthreads, t1-t0, (t1-t0)/files.count, errors);
    }

    sl_free(&files);
    return 0;
}