#include "media.h"
#include "log.h"
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t* slurp_bin(const char* path, size_t* n) {
    SDL_RWops* f = SDL_RWFromFile(path, "rb");     // (SDL reads romfs: paths on the Switch too)
    if (!f) return NULL;
    Sint64 sz = SDL_RWsize(f);
    uint8_t* b = sz > 0 ? malloc((size_t)sz + AV_INPUT_BUFFER_PADDING_SIZE) : NULL;
    if (b && SDL_RWread(f, b, 1, (size_t)sz) != (size_t)sz) { free(b); b = NULL; }
    SDL_RWclose(f);
    if (b) { memset(b + sz, 0, AV_INPUT_BUFFER_PADDING_SIZE); *n = (size_t)sz; }
    return b;
}

SDL_Surface* media_load_image(const char* path) {
    size_t n = 0;
    uint8_t* data = slurp_bin(path, &n);
    if (!data) return NULL;
    const char* dot = strrchr(path, '.');
    enum AVCodecID id = dot && (!strcmp(dot, ".png") || !strcmp(dot, ".PNG")) ? AV_CODEC_ID_PNG : AV_CODEC_ID_MJPEG;
    const AVCodec* codec = avcodec_find_decoder(id);
    AVCodecContext* c = codec ? avcodec_alloc_context3(codec) : NULL;
    AVPacket* pkt = av_packet_alloc();
    AVFrame* fr = av_frame_alloc();
    SDL_Surface* s = NULL;
    if (c && pkt && fr && avcodec_open2(c, codec, NULL) == 0) {
        pkt->data = data; pkt->size = (int)n;
        if (avcodec_send_packet(c, pkt) == 0 && (avcodec_send_packet(c, NULL), avcodec_receive_frame(c, fr)) == 0) {
            s = SDL_CreateRGBSurfaceWithFormat(0, fr->width, fr->height, 32, SDL_PIXELFORMAT_RGBA32);
            struct SwsContext* sw = s ? sws_getContext(fr->width, fr->height, fr->format, fr->width, fr->height, AV_PIX_FMT_RGBA,
                                                        SWS_BILINEAR, NULL, NULL, NULL) : NULL;
            if (sw) {
                uint8_t* dst[4] = { s->pixels, NULL, NULL, NULL };
                int ls[4] = { s->pitch, 0, 0, 0 };
                sws_scale(sw, (const uint8_t* const*)fr->data, fr->linesize, 0, fr->height, dst, ls);
                sws_freeContext(sw);
            } else if (s) { SDL_FreeSurface(s); s = NULL; }
        }
    }
    if (!s) log_printf("media: couldn't read %s", path);
    av_frame_free(&fr); av_packet_free(&pkt); avcodec_free_context(&c);
    free(data);
    return s;
}

struct MediaLoop {
    uint8_t* data; size_t len;
    uint8_t** au; int* size; int nframes;        // the access units, split (and copied) once at open
    double fps;
    AVCodecContext* c; AVFrame* fr, *tmp; AVPacket* pkt;    // fr: the newest picture (tmp: receiving)
    int next;                                   // next access unit to send
    int shown;                                  // frame index on the texture (-1 none)
    SDL_Texture* tex; int tw, th;
};

MediaLoop* media_loop_open(const char* path, double fps) {
    MediaLoop* l = calloc(1, sizeof(MediaLoop));
    if (!l) return NULL;
    l->data = slurp_bin(path, &l->len);
    l->fps = fps > 0 ? fps : 24;
    l->shown = -1;
    const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_H264);
    AVCodecParserContext* pc = av_parser_init(AV_CODEC_ID_H264);
    l->c = codec ? avcodec_alloc_context3(codec) : NULL;
    if (!l->data || !pc || !l->c || avcodec_open2(l->c, codec, NULL) != 0) { if (pc) av_parser_close(pc); media_loop_close(l); return NULL; }
    int cap = 64;
    l->au = malloc(sizeof(uint8_t*) * cap); l->size = malloc(sizeof(int) * cap);
    size_t pos = 0;
    while (pos < l->len) {                      // one packet per frame
        uint8_t* out; int outn;
        int used = av_parser_parse2(pc, l->c, &out, &outn, l->data + pos, (int)(l->len - pos), AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
        if (used <= 0 && !outn) break;
        if (outn) {
            if (l->nframes == cap) { cap *= 2; l->au = realloc(l->au, sizeof(uint8_t*) * cap); l->size = realloc(l->size, sizeof(int) * cap); }
            l->au[l->nframes] = malloc((size_t)outn + AV_INPUT_BUFFER_PADDING_SIZE);
            if (!l->au[l->nframes]) break;
            memcpy(l->au[l->nframes], out, (size_t)outn);
            memset(l->au[l->nframes] + outn, 0, AV_INPUT_BUFFER_PADDING_SIZE);
            l->size[l->nframes++] = outn;
        }
        pos += (size_t)used;
    }
    {   // the last frame comes out on a flush
        uint8_t* out; int outn;
        av_parser_parse2(pc, l->c, &out, &outn, NULL, 0, AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
        if (outn && l->nframes < cap && (l->au[l->nframes] = malloc((size_t)outn + AV_INPUT_BUFFER_PADDING_SIZE))) {
            memcpy(l->au[l->nframes], out, (size_t)outn);
            memset(l->au[l->nframes] + outn, 0, AV_INPUT_BUFFER_PADDING_SIZE);
            l->size[l->nframes++] = outn;
        }
    }
    free(l->data); l->data = NULL; l->len = 0;
    av_parser_close(pc);
    l->fr = av_frame_alloc(); l->tmp = av_frame_alloc(); l->pkt = av_packet_alloc();
    if (!l->nframes || !l->fr || !l->tmp || !l->pkt) { log_printf("media: no frames in %s", path); media_loop_close(l); return NULL; }
    return l;
}

// Decode until frame `want` is out (baseline, no reordering: one in, one out).
static bool decode_to(MediaLoop* l, int want) {
    if (want < l->shown || l->next >= l->nframes) {                  // wrapped around: start over
        avcodec_flush_buffers(l->c);
        l->next = 0; l->shown = -1;
    }
    bool got = false;
    while (l->shown < want && l->next < l->nframes) {
        l->pkt->data = l->au[l->next]; l->pkt->size = l->size[l->next];
        l->next++;
        if (avcodec_send_packet(l->c, l->pkt) != 0) continue;
        while (avcodec_receive_frame(l->c, l->tmp) == 0) {      // (a failed receive clears its frame: keep the last good one)
            av_frame_unref(l->fr); av_frame_move_ref(l->fr, l->tmp);
            l->shown++; got = true;
        }
    }
    return got;
}

SDL_Texture* media_loop_texture(MediaLoop* l, SDL_Renderer* r, double t) {
    if (!l) return NULL;
    int want = (int)(t * l->fps) % l->nframes;
    if (want == l->shown && l->tex) return l->tex;
    if (!decode_to(l, want) || (l->fr->format != AV_PIX_FMT_YUV420P && l->fr->format != AV_PIX_FMT_YUVJ420P)) return l->tex;
    if (!l->tex || l->tw != l->fr->width || l->th != l->fr->height) {
        if (l->tex) SDL_DestroyTexture(l->tex);
        l->tw = l->fr->width; l->th = l->fr->height;
        l->tex = SDL_CreateTexture(r, SDL_PIXELFORMAT_IYUV, SDL_TEXTUREACCESS_STREAMING, l->tw, l->th);
    }
    if (l->tex) SDL_UpdateYUVTexture(l->tex, NULL, l->fr->data[0], l->fr->linesize[0], l->fr->data[1], l->fr->linesize[1], l->fr->data[2], l->fr->linesize[2]);
    return l->tex;
}

void media_loop_close(MediaLoop* l) {
    if (!l) return;
    if (l->tex) SDL_DestroyTexture(l->tex);
    av_frame_free(&l->fr); av_frame_free(&l->tmp); av_packet_free(&l->pkt);
    avcodec_free_context(&l->c);
    for (int i = 0; i < l->nframes; i++) free(l->au[i]);
    free(l->au); free(l->size); free(l->data);
    free(l);
}
