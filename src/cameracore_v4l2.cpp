/* =====================================================================
   Aero Camera - ultra-lightweight V4L2 backend (32-bit / i386 friendly)
   Implements the same C API as cameracore.cpp without OpenCV.
   Dependencies: libc, libjpeg-turbo, GdkPixbuf (for fill helper).
   Capture: V4L2 MJPG via MMAP -> libjpeg decode -> RGB24
   Photo:   libjpeg encode to JPEG
   Video:   native MJPEG frames packed into a standard RIFF AVI (no encoder)
   ===================================================================== */
#include "cameracore.h"

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <linux/videodev2.h>
#include <jpeglib.h>
#include <setjmp.h>
#include <fcntl.h>
#include <unistd.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <cstring>
#include <cstdio>
#include <vector>
#include <cstdint>
#include <algorithm>

static int g_fd = -1;
static void *g_buffers[4] = {0};
static size_t g_buf_len[4] = {0};
static int g_nbuffers = 0;
static int g_width = 640, g_height = 480;
static int g_effect = 0;   /* 0..8 color-effect preset */
static bool g_hflip = false, g_vflip = false;
static char g_last_err[256] = {0};

static std::vector<uint8_t> g_last_jpeg;   /* raw MJPEG frame for recording */
static int g_fps = 30;

static void set_err(const char *s) {
    snprintf(g_last_err, sizeof(g_last_err), "%s", s);
}

/* ---------- libjpeg error handling ---------- */
struct jpeg_err_mgr {
    struct jpeg_error_mgr pub;
    jmp_buf jmp;
};
static void my_jpeg_error_exit(j_common_ptr cinfo) {
    jpeg_err_mgr *err = (jpeg_err_mgr *) cinfo->err;
    (*cinfo->err->output_message)(cinfo);
    longjmp(err->jmp, 1);
}

static bool decode_jpeg_to_rgb(const uint8_t *src, size_t len,
                               std::vector<uint8_t> &rgb, int &w, int &h) {
    struct jpeg_decompress_struct cinfo;
    struct jpeg_err_mgr jerr;
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = my_jpeg_error_exit;
    if (setjmp(jerr.jmp)) {
        jpeg_destroy_decompress(&cinfo);
        return false;
    }
    jpeg_create_decompress(&cinfo);
    jpeg_mem_src(&cinfo, src, (unsigned long) len);
    jpeg_read_header(&cinfo, TRUE);
    cinfo.out_color_space = JCS_RGB;
    jpeg_start_decompress(&cinfo);
    w = (int) cinfo.output_width;
    h = (int) cinfo.output_height;
    rgb.resize((size_t) w * h * 3);
    while (cinfo.output_scanline < cinfo.output_height) {
        JSAMPROW row = &rgb[(size_t) cinfo.output_scanline * w * 3];
        jpeg_read_scanlines(&cinfo, &row, 1);
    }
    jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);
    return true;
}

static bool encode_rgb_to_jpeg(const uint8_t *rgb, int w, int h,
                               int quality, const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) { set_err("Cannot open file for photo"); return false; }
    struct jpeg_compress_struct cinfo;
    struct jpeg_err_mgr jerr;
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = my_jpeg_error_exit;
    if (setjmp(jerr.jmp)) {
        jpeg_destroy_compress(&cinfo);
        fclose(f);
        set_err("JPEG encode failed");
        return false;
    }
    jpeg_create_compress(&cinfo);
    jpeg_stdio_dest(&cinfo, f);
    cinfo.image_width = w;
    cinfo.image_height = h;
    cinfo.input_components = 3;
    cinfo.in_color_space = JCS_RGB;
    jpeg_set_defaults(&cinfo);
    jpeg_set_quality(&cinfo, quality, TRUE);
    jpeg_start_compress(&cinfo, TRUE);
    while (cinfo.next_scanline < cinfo.image_height) {
        JSAMPROW row = (JSAMPROW) &rgb[(size_t) cinfo.next_scanline * w * 3];
        jpeg_write_scanlines(&cinfo, &row, 1);
    }
    jpeg_finish_compress(&cinfo);
    jpeg_destroy_compress(&cinfo);
    fclose(f);
    return true;
}

static bool encode_rgb_to_jpeg_mem(const uint8_t *rgb, int w, int h,
                                   int quality, std::vector<uint8_t> &out) {
    unsigned char *buf = nullptr;
    unsigned long size = 0;
    struct jpeg_compress_struct cinfo;
    struct jpeg_err_mgr jerr;
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = my_jpeg_error_exit;
    if (setjmp(jerr.jmp)) {
        jpeg_destroy_compress(&cinfo);
        if (buf) std::free(buf);
        return false;
    }
    jpeg_create_compress(&cinfo);
    jpeg_mem_dest(&cinfo, &buf, &size);
    cinfo.image_width = w;
    cinfo.image_height = h;
    cinfo.input_components = 3;
    cinfo.in_color_space = JCS_RGB;
    jpeg_set_defaults(&cinfo);
    jpeg_set_quality(&cinfo, quality, TRUE);
    jpeg_start_compress(&cinfo, TRUE);
    while (cinfo.next_scanline < cinfo.image_height) {
        JSAMPROW row = (JSAMPROW) &rgb[(size_t) cinfo.next_scanline * w * 3];
        jpeg_write_scanlines(&cinfo, &row, 1);
    }
    jpeg_finish_compress(&cinfo);
    jpeg_destroy_compress(&cinfo);
    out.assign(buf, buf + size);
    std::free(buf);
    return true;
}

/* ---------- software color effects & flip ---------- */
static void apply_effect_rgb(uint8_t *rgb, int w, int h) {
    if (g_effect <= 0) return;
    /* Per-channel matrix coefficients: [R', G', B'] = M * [R, G, B] */
    static const float M[9][9] = {
        {1,0,0, 0,1,0, 0,0,1},                                       /* 0 Normal */
        {0.84f,0.02f,0.00f, 0.02f,1.14f,0.02f, 0.00f,0.04f,1.10f},  /* 1 Aqua   */
        {1.18f,0.04f,0.00f, 0.02f,1.02f,0.00f, 0.00f,0.02f,0.82f},  /* 2 Warm   */
        {0.393f,0.769f,0.189f, 0.349f,0.686f,0.168f, 0.272f,0.674f,0.131f}, /* 3 Sepia */
        {0,0,0, 0,0,0, 0,0,0},                                       /* 4 Mono   */
        {1.18f,0.04f,0.04f, 0.02f,0.84f,0.00f, 0.04f,0.02f,0.92f},  /* 5 Rose   */
        {0,0,0, 0,0,0, 0,0,0},                                       /* 6 Vivid  */
        {0,0,0, 0,0,0, 0,0,0},                                       /* 7 Negative */
        {0.82f,0.02f,0.00f, 0.02f,1.18f,0.02f, 0.00f,0.02f,0.92f},  /* 8 Mint   */
    };
    const float *m = M[std::max(0, std::min(8, g_effect))];
    size_t n = (size_t) w * h * 3;
    for (size_t i = 0; i < n; i += 3) {
        float r = rgb[i], g = rgb[i+1], b = rgb[i+2];
        float nr, ng, nb;
        switch (g_effect) {
            case 4: { /* Mono */
                float y = 0.299f * r + 0.587f * g + 0.114f * b;
                nr = ng = nb = y; break;
            }
            case 6: { /* Vivid: saturation x1.6 */
                float y = 0.299f * r + 0.587f * g + 0.114f * b;
                nr = y + 1.6f * (r - y);
                ng = y + 1.6f * (g - y);
                nb = y + 1.6f * (b - y);
                break;
            }
            case 7: nr = 255.0f - r; ng = 255.0f - g; nb = 255.0f - b; break;
            default:
                nr = m[0]*r + m[1]*g + m[2]*b;
                ng = m[3]*r + m[4]*g + m[5]*b;
                nb = m[6]*r + m[7]*g + m[8]*b;
                break;
        }
        rgb[i]   = (uint8_t) std::max(0, std::min(255, (int) (nr + 0.5f)));
        rgb[i+1] = (uint8_t) std::max(0, std::min(255, (int) (ng + 0.5f)));
        rgb[i+2] = (uint8_t) std::max(0, std::min(255, (int) (nb + 0.5f)));
    }
}

static void apply_adjustments(uint8_t *rgb, int w, int h) {
    apply_effect_rgb(rgb, w, h);
    if (g_hflip || g_vflip) {
        std::vector<uint8_t> tmp((size_t) w * h * 3);
        for (int y = 0; y < h; ++y) {
            int sy = g_vflip ? (h - 1 - y) : y;
            for (int x = 0; x < w; ++x) {
                int sx = g_hflip ? (w - 1 - x) : x;
                memcpy(&tmp[((size_t) y * w + x) * 3],
                       &rgb[((size_t) sy * w + sx) * 3], 3);
            }
        }
        memcpy(rgb, tmp.data(), tmp.size());
    }
}

static void downscale_rgb(const std::vector<uint8_t> &src, int sw, int sh,
                          uint8_t *dst, int dw, int dh) {
    if (sw == dw && sh == dh) {
        memcpy(dst, src.data(), (size_t) dw * dh * 3);
        return;
    }
    for (int y = 0; y < dh; ++y) {
        int sy = (int) ((int64_t) y * sh / dh);
        for (int x = 0; x < dw; ++x) {
            int sx = (int) ((int64_t) x * sw / dw);
            memcpy(&dst[((size_t) y * dw + x) * 3],
                   &src[((size_t) sy * sw + sx) * 3], 3);
        }
    }
}

/* ---------- AVI MJPEG writer ---------- */
static FILE *g_avi = nullptr;
static uint32_t g_avi_movi_start = 0;
static uint32_t g_avi_frames = 0;
static std::vector<uint32_t> g_avi_offsets;
static std::vector<uint32_t> g_avi_sizes;
static uint32_t g_avi_movi_size_pos = 0;
static uint32_t g_avi_riff_size_pos = 4;
static uint32_t g_avi_avih_frames_pos = 0;
static uint32_t g_avi_strh_frames_pos = 0;

static inline void wr32(FILE *f, uint32_t v) { fwrite(&v, 1, 4, f); }
static inline void wr16(FILE *f, uint16_t v) { fwrite(&v, 1, 2, f); }

static bool avi_start(const char *path, int w, int h, int fps) {
    g_avi = fopen(path, "wb");
    if (!g_avi) { set_err("Cannot open AVI file"); return false; }
    /* RIFF header */
    fwrite("RIFF", 1, 4, g_avi);
    g_avi_riff_size_pos = (uint32_t) ftell(g_avi); wr32(g_avi, 0);
    fwrite("AVI ", 1, 4, g_avi);

    /* hdrl list */
    fwrite("LIST", 1, 4, g_avi);
    uint32_t hdrl_size_pos = (uint32_t) ftell(g_avi); wr32(g_avi, 0);
    fwrite("hdrl", 1, 4, g_avi);

    /* avih (56 bytes) */
    fwrite("avih", 1, 4, g_avi); wr32(g_avi, 56);
    wr32(g_avi, (uint32_t) (1000000 / fps));  /* microseconds per frame */
    wr32(g_avi, 0);                           /* max bytes/sec */
    wr32(g_avi, 0);                           /* padding granularity */
    wr32(g_avi, 0x10);                        /* AVIF_HASINDEX */
    g_avi_avih_frames_pos = (uint32_t) ftell(g_avi); wr32(g_avi, 0);
    wr32(g_avi, 0);                           /* initial frames */
    wr32(g_avi, 1);                           /* streams */
    wr32(g_avi, 0);                           /* suggested buffer size */
    wr32(g_avi, (uint32_t) w);
    wr32(g_avi, (uint32_t) h);
    for (int i = 0; i < 4; ++i) wr32(g_avi, 0);

    /* strl list */
    fwrite("LIST", 1, 4, g_avi);
    uint32_t strl_size_pos = (uint32_t) ftell(g_avi); wr32(g_avi, 0);
    fwrite("strl", 1, 4, g_avi);

    /* strh (56 bytes) */
    fwrite("strh", 1, 4, g_avi); wr32(g_avi, 56);
    fwrite("vids", 1, 4, g_avi);
    fwrite("MJPG", 1, 4, g_avi);
    wr32(g_avi, 0); wr16(g_avi, 0); wr16(g_avi, 0);
    wr32(g_avi, 0);                           /* initial frames */
    wr32(g_avi, 1);                           /* scale */
    wr32(g_avi, (uint32_t) fps);              /* rate */
    wr32(g_avi, 0);                           /* start */
    g_avi_strh_frames_pos = (uint32_t) ftell(g_avi); wr32(g_avi, 0); /* length */
    wr32(g_avi, 0);                           /* suggested buffer */
    wr32(g_avi, 10000);                       /* quality */
    wr32(g_avi, 0);                           /* sample size */
    wr16(g_avi, 0); wr16(g_avi, 0); wr16(g_avi, (uint16_t) w); wr16(g_avi, (uint16_t) h);

    /* strf BITMAPINFOHEADER (40 bytes) */
    fwrite("strf", 1, 4, g_avi); wr32(g_avi, 40);
    wr32(g_avi, 40);
    wr32(g_avi, (uint32_t) w);
    wr32(g_avi, (uint32_t) h);
    wr16(g_avi, 1); wr16(g_avi, 24);
    fwrite("MJPG", 1, 4, g_avi);
    wr32(g_avi, (uint32_t) (w * h * 3));
    wr32(g_avi, 0); wr32(g_avi, 0); wr32(g_avi, 0); wr32(g_avi, 0);

    uint32_t end = (uint32_t) ftell(g_avi);
    fseek(g_avi, strl_size_pos, SEEK_SET); wr32(g_avi, end - strl_size_pos - 4);
    fseek(g_avi, hdrl_size_pos, SEEK_SET); wr32(g_avi, end - hdrl_size_pos - 4);
    fseek(g_avi, end, SEEK_SET);

    /* movi list */
    fwrite("LIST", 1, 4, g_avi);
    g_avi_movi_size_pos = (uint32_t) ftell(g_avi); wr32(g_avi, 0);
    fwrite("movi", 1, 4, g_avi);
    g_avi_movi_start = (uint32_t) ftell(g_avi) - 4; /* 'movi' tag position */
    g_avi_frames = 0;
    g_avi_offsets.clear();
    g_avi_sizes.clear();
    return true;
}

static void avi_add_frame(const uint8_t *jpeg, uint32_t len) {
    if (!g_avi) return;
    uint32_t offset = (uint32_t) ftell(g_avi) - g_avi_movi_start;
    fwrite("00dc", 1, 4, g_avi);
    wr32(g_avi, len);
    fwrite(jpeg, 1, len, g_avi);
    if (len & 1) fwrite("", 1, 1, g_avi);   /* word align */
    g_avi_offsets.push_back(offset);
    g_avi_sizes.push_back(len);
    g_avi_frames++;
}

static void avi_stop() {
    if (!g_avi) return;
    uint32_t end = (uint32_t) ftell(g_avi);
    /* idx1 */
    fwrite("idx1", 1, 4, g_avi);
    wr32(g_avi, g_avi_frames * 16);
    for (uint32_t i = 0; i < g_avi_frames; ++i) {
        fwrite("00dc", 1, 4, g_avi);
        wr32(g_avi, 0x10);                   /* AVIIF_KEYFRAME */
        wr32(g_avi, g_avi_offsets[i]);
        wr32(g_avi, g_avi_sizes[i]);
    }
    uint32_t final_end = (uint32_t) ftell(g_avi);
    fseek(g_avi, g_avi_riff_size_pos, SEEK_SET); wr32(g_avi, final_end - 8);
    fseek(g_avi, g_avi_movi_size_pos, SEEK_SET); wr32(g_avi, end - g_avi_movi_size_pos - 4);
    fseek(g_avi, g_avi_avih_frames_pos, SEEK_SET); wr32(g_avi, g_avi_frames);
    fseek(g_avi, g_avi_strh_frames_pos, SEEK_SET); wr32(g_avi, g_avi_frames);
    fclose(g_avi);
    g_avi = nullptr;
}

/* ---------- public API ---------- */
bool camera_open(const char *device, int width, int height, int fps) {
    camera_close();
    g_fd = open(device, O_RDWR | O_NONBLOCK);
    if (g_fd < 0) { set_err("Cannot open video device"); return false; }

    struct v4l2_capability cap;
    memset(&cap, 0, sizeof(cap));
    if (ioctl(g_fd, VIDIOC_QUERYCAP, &cap) < 0) {
        set_err("Not a V4L2 device"); camera_close(); return false;
    }
    if (!(cap.capabilities & V4L2_CAP_VIDEO_CAPTURE)) {
        set_err("Device does not support capture"); camera_close(); return false;
    }

    struct v4l2_format fmt;
    memset(&fmt, 0, sizeof(fmt));
    fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    fmt.fmt.pix.width = width;
    fmt.fmt.pix.height = height;
    fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_MJPEG;
    fmt.fmt.pix.field = V4L2_FIELD_NONE;
    if (ioctl(g_fd, VIDIOC_S_FMT, &fmt) < 0) {
        set_err("Failed to set MJPG format"); camera_close(); return false;
    }
    g_width  = fmt.fmt.pix.width;
    g_height = fmt.fmt.pix.height;
    g_fps = fps;

    struct v4l2_streamparm parm;
    memset(&parm, 0, sizeof(parm));
    parm.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    parm.parm.capture.timeperframe.numerator = 1;
    parm.parm.capture.timeperframe.denominator = fps;
    ioctl(g_fd, VIDIOC_S_PARM, &parm);

    struct v4l2_requestbuffers req;
    memset(&req, 0, sizeof(req));
    req.count = 4;
    req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    req.memory = V4L2_MEMORY_MMAP;
    if (ioctl(g_fd, VIDIOC_REQBUFS, &req) < 0 || req.count < 2) {
        set_err("Failed to request capture buffers"); camera_close(); return false;
    }
    g_nbuffers = req.count;
    for (int i = 0; i < g_nbuffers; ++i) {
        struct v4l2_buffer buf;
        memset(&buf, 0, sizeof(buf));
        buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index = i;
        if (ioctl(g_fd, VIDIOC_QUERYBUF, &buf) < 0) {
            set_err("Failed to query buffer"); camera_close(); return false;
        }
        g_buf_len[i] = buf.length;
        g_buffers[i] = mmap(NULL, buf.length, PROT_READ | PROT_WRITE,
                            MAP_SHARED, g_fd, buf.m.offset);
        if (g_buffers[i] == MAP_FAILED) {
            g_buffers[i] = nullptr;
            set_err("Failed to mmap buffer"); camera_close(); return false;
        }
    }
    for (int i = 0; i < g_nbuffers; ++i) {
        struct v4l2_buffer buf;
        memset(&buf, 0, sizeof(buf));
        buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index = i;
        ioctl(g_fd, VIDIOC_QBUF, &buf);
    }
    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl(g_fd, VIDIOC_STREAMON, &type) < 0) {
        set_err("Failed to start stream"); camera_close(); return false;
    }
    return true;
}

void camera_close(void) {
    if (g_fd >= 0) {
        enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        ioctl(g_fd, VIDIOC_STREAMOFF, &type);
        for (int i = 0; i < g_nbuffers; ++i)
            if (g_buffers[i]) munmap(g_buffers[i], g_buf_len[i]);
        close(g_fd);
        g_fd = -1;
    }
    g_nbuffers = 0;
    camera_stop_recording();
}

bool camera_is_open(void) { return g_fd >= 0; }

static int g_last_dq_index = -1;
static bool dq_frame(const uint8_t **data, uint32_t *len) {
    if (g_fd < 0) { set_err("Camera not open"); return false; }
    struct pollfd pfd = { g_fd, POLLIN, 0 };
    if (poll(&pfd, 1, 2000) <= 0) { set_err("Frame timeout"); return false; }
    struct v4l2_buffer buf;
    memset(&buf, 0, sizeof(buf));
    buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    buf.memory = V4L2_MEMORY_MMAP;
    if (ioctl(g_fd, VIDIOC_DQBUF, &buf) < 0) { set_err("DQBUF failed"); return false; }
    *data = (const uint8_t *) g_buffers[buf.index];
    *len = buf.bytesused;
    g_last_dq_index = buf.index;
    return true;
}
static void rq_frame() {
    if (g_fd < 0 || g_last_dq_index < 0) return;
    struct v4l2_buffer buf;
    memset(&buf, 0, sizeof(buf));
    buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    buf.memory = V4L2_MEMORY_MMAP;
    buf.index = g_last_dq_index;
    ioctl(g_fd, VIDIOC_QBUF, &buf);
    g_last_dq_index = -1;
}

bool camera_grab_frame(unsigned char *rgb_buf, int buf_width, int buf_height,
                       int *out_w, int *out_h) {
    if (out_w) *out_w = 0;
    if (out_h) *out_h = 0;
    const uint8_t *jpeg = nullptr;
    uint32_t len = 0;
    if (!dq_frame(&jpeg, &len)) return false;

    std::vector<uint8_t> rgb;
    int w = 0, h = 0;
    bool ok = decode_jpeg_to_rgb(jpeg, len, rgb, w, h);
    if (ok) {
        g_last_jpeg.assign(jpeg, jpeg + len);
        apply_adjustments(rgb.data(), w, h);
        downscale_rgb(rgb, w, h, rgb_buf, buf_width, buf_height);
        if (out_w) *out_w = buf_width;
        if (out_h) *out_h = buf_height;
        if (g_avi) {
            if (g_effect > 0) {
                std::vector<uint8_t> jpg;
                if (encode_rgb_to_jpeg_mem(rgb.data(), w, h, 88, jpg))
                    avi_add_frame(jpg.data(), (uint32_t) jpg.size());
            } else {
                avi_add_frame(g_last_jpeg.data(), (uint32_t) g_last_jpeg.size());
            }
        }
    }
    rq_frame();
    return ok;
}

bool camera_set_resolution(int width, int height) {
    if (g_fd < 0) { set_err("Camera not open"); return false; }
    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    ioctl(g_fd, VIDIOC_STREAMOFF, &type);
    for (int i = 0; i < g_nbuffers; ++i)
        if (g_buffers[i]) { munmap(g_buffers[i], g_buf_len[i]); g_buffers[i] = nullptr; }
    struct v4l2_format fmt;
    memset(&fmt, 0, sizeof(fmt));
    fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    fmt.fmt.pix.width = width;
    fmt.fmt.pix.height = height;
    fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_MJPEG;
    fmt.fmt.pix.field = V4L2_FIELD_NONE;
    if (ioctl(g_fd, VIDIOC_S_FMT, &fmt) < 0) {
        set_err("Failed to set resolution"); return false;
    }
    g_width = fmt.fmt.pix.width;
    g_height = fmt.fmt.pix.height;
    struct v4l2_requestbuffers req;
    memset(&req, 0, sizeof(req));
    req.count = 4; req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    req.memory = V4L2_MEMORY_MMAP;
    ioctl(g_fd, VIDIOC_REQBUFS, &req);
    g_nbuffers = req.count;
    for (int i = 0; i < g_nbuffers; ++i) {
        struct v4l2_buffer buf;
        memset(&buf, 0, sizeof(buf));
        buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index = i;
        ioctl(g_fd, VIDIOC_QUERYBUF, &buf);
        g_buf_len[i] = buf.length;
        g_buffers[i] = mmap(NULL, buf.length, PROT_READ | PROT_WRITE,
                            MAP_SHARED, g_fd, buf.m.offset);
    }
    for (int i = 0; i < g_nbuffers; ++i) {
        struct v4l2_buffer buf;
        memset(&buf, 0, sizeof(buf));
        buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index = i;
        ioctl(g_fd, VIDIOC_QBUF, &buf);
    }
    ioctl(g_fd, VIDIOC_STREAMON, &type);
    return true;
}

void camera_get_current_resolution(int *w, int *h) {
    if (w) *w = g_width;
    if (h) *h = g_height;
}

int camera_list_resolutions(int *out_w, int *out_h, int max_count) {
    static const int sizes[][2] = {
        {160,120}, {176,144}, {320,240}, {352,288},
        {640,480}, {800,600}, {1280,720}, {1920,1080}
    };
    int n = sizeof(sizes) / sizeof(sizes[0]);
    if (n > max_count) n = max_count;
    for (int i = 0; i < n; ++i) { out_w[i] = sizes[i][0]; out_h[i] = sizes[i][1]; }
    return n;
}

void camera_set_effect(int effect) {
    g_effect = std::max(0, std::min(8, effect));
}

int camera_get_effect(void) { return g_effect; }

void camera_set_flip(bool hflip, bool vflip) { g_hflip = hflip; g_vflip = vflip; }

bool camera_capture_photo(const char *path) {
    const uint8_t *jpeg = nullptr;
    uint32_t len = 0;
    if (!dq_frame(&jpeg, &len)) return false;
    std::vector<uint8_t> rgb;
    int w = 0, h = 0;
    bool ok = decode_jpeg_to_rgb(jpeg, len, rgb, w, h);
    rq_frame();
    if (!ok) { set_err("Failed to decode frame"); return false; }
    apply_adjustments(rgb.data(), w, h);
    return encode_rgb_to_jpeg(rgb.data(), w, h, 92, path);
}

bool camera_start_recording(const char *path, const char *codec) {
    (void) codec;
    if (g_avi) return true;
    return avi_start(path, g_width, g_height, g_fps);
}
void camera_stop_recording(void) { avi_stop(); }
bool camera_is_recording(void) { return g_avi != nullptr; }

bool camera_write_frame(const unsigned char *rgb_buf, int width, int height) {
    /* Frames already written in camera_grab_frame for MJPEG AVI */
    (void) rgb_buf; (void) width; (void) height;
    return true;
}

void camera_fill_pixbuf(void *pixbuf, const unsigned char *rgb, int w, int h) {
    if (!pixbuf || !rgb) return;
    GdkPixbuf *pb = (GdkPixbuf *) pixbuf;
    int rowstride = gdk_pixbuf_get_rowstride(pb);
    guchar *pixels = gdk_pixbuf_get_pixels(pb);
    int pw = gdk_pixbuf_get_width(pb), ph = gdk_pixbuf_get_height(pb);
    int cw = (w < pw) ? w : pw, ch = (h < ph) ? h : ph;
    for (int y = 0; y < ch; ++y)
        memcpy(pixels + y * rowstride, rgb + y * w * 3, (size_t) cw * 3);
}

const char *camera_last_error(void) { return g_last_err; }

/* Fit src (sw x sh) into (max_w x max_h), preserving aspect ratio. */
static void fit_rgb(const std::vector<uint8_t> &src, int sw, int sh,
                    uint8_t *dst, int max_w, int max_h, int &dw, int &dh) {
    double scale = std::min((double) max_w / sw, (double) max_h / sh);
    dw = std::max(1, (int) (sw * scale));
    dh = std::max(1, (int) (sh * scale));
    for (int y = 0; y < dh; ++y) {
        int sy = (int) ((int64_t) y * sh / dh);
        for (int x = 0; x < dw; ++x) {
            int sx = (int) ((int64_t) x * sw / dw);
            memcpy(&dst[((size_t) y * dw + x) * 3],
                   &src[((size_t) sy * sw + sx) * 3], 3);
        }
    }
}

bool camera_load_thumb(const char *path, unsigned char *rgb_buf,
                       int buf_w, int buf_h, int *out_w, int *out_h) {
    if (out_w) *out_w = 0;
    if (out_h) *out_h = 0;
    if (!path || !rgb_buf || buf_w <= 0 || buf_h <= 0) return false;
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 8 * 1024 * 1024) { fclose(f); return false; }
    std::vector<uint8_t> data((size_t) sz);
    if (fread(data.data(), 1, (size_t) sz, f) != (size_t) sz) { fclose(f); return false; }
    fclose(f);

    const uint8_t *jpeg = data.data();
    size_t jlen = data.size();

    /* For AVI, grab the first embedded JPEG frame (00dc chunk). */
    if (sz >= 4 && memcmp(data.data(), "RIFF", 4) == 0) {
        jpeg = nullptr; jlen = 0;
        for (size_t i = 0; i + 8 <= data.size(); ++i) {
            if (data[i] == 0xFF && data[i+1] == 0xD8) {
                size_t e = i + 2;
                while (e + 1 < data.size() && !(data[e] == 0xFF && data[e+1] == 0xD9)) ++e;
                if (e + 1 < data.size()) { jpeg = &data[i]; jlen = e + 2 - i; break; }
            }
        }
        if (!jpeg) return false;
    }

    std::vector<uint8_t> rgb;
    int w = 0, h = 0;
    if (!decode_jpeg_to_rgb(jpeg, jlen, rgb, w, h)) return false;
    int dw = 0, dh = 0;
    fit_rgb(rgb, w, h, rgb_buf, buf_w, buf_h, dw, dh);
    if (out_w) *out_w = dw;
    if (out_h) *out_h = dh;
    return true;
}
