#include "cameracore.h"

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <opencv2/opencv.hpp>
#include <opencv2/videoio.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/imgcodecs.hpp>

#include <cstring>
#include <cstdio>
#include <vector>
#include <algorithm>

static cv::VideoCapture cap;
static bool g_open = false;
static int g_width = 640;
static int g_height = 480;
static int g_effect = 0;       /* 0..8 color-effect preset */
static bool g_hflip = false;
static bool g_vflip = false;

static char g_last_err[256] = {0};

static void set_err(const char *msg) {
    snprintf(g_last_err, sizeof(g_last_err), "%s", msg);
}

/* Software color effects on BGR frames - independent of webcam hardware controls.
   0 Normal, 1 Aqua, 2 Warm, 3 Sepia, 4 Mono,
   5 Rose,  6 Vivid, 7 Negative, 8 Mint */
static void apply_effect(cv::Mat &bgr) {
    if (g_effect <= 0 || bgr.empty()) return;
    switch (g_effect) {
        case 1: { /* Aqua / cool cyan */
            static const cv::Matx33f m(1.10f, 0.04f, 0.00f,
                                      0.02f, 1.14f, 0.02f,
                                      0.00f, 0.02f, 0.84f);
            cv::Mat out; cv::transform(bgr, out, m); bgr = out;
            break;
        }
        case 2: { /* Warm / golden */
            static const cv::Matx33f m(0.82f, 0.02f, 0.00f,
                                      0.00f, 1.02f, 0.02f,
                                      0.00f, 0.04f, 1.18f);
            cv::Mat out; cv::transform(bgr, out, m); bgr = out;
            break;
        }
        case 3: { /* Sepia */
            static const cv::Matx33f m(0.131f, 0.674f, 0.272f,
                                      0.168f, 0.686f, 0.349f,
                                      0.189f, 0.769f, 0.393f);
            cv::Mat out; cv::transform(bgr, out, m); bgr = out;
            break;
        }
        case 4: { /* Monochrome */
            cv::Mat gray;
            cv::cvtColor(bgr, gray, cv::COLOR_BGR2GRAY);
            cv::cvtColor(gray, bgr, cv::COLOR_GRAY2BGR);
            break;
        }
        case 5: { /* Rose / pink */
            static const cv::Matx33f m(0.92f, 0.02f, 0.04f,
                                      0.00f, 0.84f, 0.02f,
                                      0.04f, 0.04f, 1.18f);
            cv::Mat out; cv::transform(bgr, out, m); bgr = out;
            break;
        }
        case 6: { /* Vivid (boost saturation) */
            cv::Mat hsv;
            cv::cvtColor(bgr, hsv, cv::COLOR_BGR2HSV);
            cv::Mat ch[3];
            cv::split(hsv, ch);
            ch[1].convertTo(ch[1], ch[1].type(), 1.6, 0);
            cv::merge(ch, 3, hsv);
            cv::cvtColor(hsv, bgr, cv::COLOR_HSV2BGR);
            break;
        }
        case 7: /* Negative */
            cv::bitwise_not(bgr, bgr);
            break;
        case 8: { /* Mint / green */
            static const cv::Matx33f m(0.92f, 0.02f, 0.00f,
                                      0.02f, 1.18f, 0.02f,
                                      0.00f, 0.02f, 0.82f);
            cv::Mat out; cv::transform(bgr, out, m); bgr = out;
            break;
        }
        default: break;
    }
}

static cv::Size pick_closest(cv::Size req) {
    /* Common V4L2 fallback resolutions, smallest acceptable first */
    static const struct { int w, h; } presets[] = {
        {160,120}, {176,144}, {320,240}, {352,288},
        {640,480}, {800,600}, {1280,720}, {1920,1080}
    };
    int best = 0;
    long best_dist = -1;
    for (size_t i = 0; i < sizeof(presets)/sizeof(presets[0]); ++i) {
        long d = std::abs(presets[i].w - req.width) + std::abs(presets[i].h - req.height);
        if (best_dist < 0 || d < best_dist) {
            best_dist = d;
            best = (int)i;
        }
    }
    return cv::Size(presets[best].w, presets[best].h);
}

bool camera_open(const char *device, int width, int height, int fps) {
    camera_close();
    cap.open(device, cv::CAP_V4L2);
    if (!cap.isOpened()) {
        set_err("Cannot open video device");
        g_open = false;
        return false;
    }
    /* Prefer MJPG for low CPU (most webcams encode natively) */
    cap.set(cv::CAP_PROP_FOURCC, cv::VideoWriter::fourcc('M','J','P','G'));
    cap.set(cv::CAP_PROP_FRAME_WIDTH,  width);
    cap.set(cv::CAP_PROP_FRAME_HEIGHT, height);
    cap.set(cv::CAP_PROP_FPS,          fps);

    g_width  = (int)cap.get(cv::CAP_PROP_FRAME_WIDTH);
    g_height = (int)cap.get(cv::CAP_PROP_FRAME_HEIGHT);

    g_open = true;
    return true;
}

void camera_close(void) {
    if (g_open) {
        cap.release();
        g_open = false;
    }
}

bool camera_is_open(void) { return g_open; }

bool camera_grab_frame(unsigned char *rgb_buf, int buf_width, int buf_height,
                       int *out_w, int *out_h) {
    if (out_w) *out_w = 0;
    if (out_h) *out_h = 0;
    if (!g_open || !rgb_buf) {
        set_err("Camera not open or null buffer");
        return false;
    }
    cv::Mat frame;
    if (!cap.read(frame) || frame.empty()) {
        set_err("Failed to read frame from camera");
        return false;
    }

    cv::Mat proc = frame;
    /* Flip if requested */
    if (g_hflip || g_vflip) {
        int flipCode = (g_hflip && g_vflip) ? -1 : (g_hflip ? 1 : 0);
        cv::flip(proc, proc, flipCode);
    }
    apply_effect(proc);

    /* Convert BGR -> RGB */
    cv::cvtColor(proc, proc, cv::COLOR_BGR2RGB);

    /* Resize to fit buffer if camera res differs from buffer */
    cv::Mat out;
    if (proc.cols == buf_width && proc.rows == buf_height) {
        out = proc;
    } else {
        cv::resize(proc, out, cv::Size(buf_width, buf_height), 0, 0, cv::INTER_LINEAR);
    }

    /* Ensure continuous */
    if (!out.isContinuous()) {
        cv::Mat tmp = out.clone();
        out = tmp;
    }

    int bytes = out.cols * out.rows * out.channels();
    std::memcpy(rgb_buf, out.data, bytes);

    if (out_w) *out_w = out.cols;
    if (out_h) *out_h = out.rows;
    return true;
}

bool camera_set_resolution(int width, int height) {
    if (!g_open) { set_err("Camera not open"); return false; }
    bool ok = cap.set(cv::CAP_PROP_FRAME_WIDTH,  width) &&
              cap.set(cv::CAP_PROP_FRAME_HEIGHT, height);
    if (ok) {
        g_width  = (int)cap.get(cv::CAP_PROP_FRAME_WIDTH);
        g_height = (int)cap.get(cv::CAP_PROP_FRAME_HEIGHT);
    } else {
        set_err("Failed to set resolution");
    }
    return ok;
}

void camera_get_current_resolution(int *w, int *h) {
    if (w) *w = g_width;
    if (h) *h = g_height;
}

int camera_list_resolutions(int *out_w, int *out_h, int max_count) {
    static const int list[][2] = {
        {160,120}, {176,144}, {320,240}, {352,288},
        {640,480}, {800,600}, {1280,720}, {1920,1080}
    };
    int n = sizeof(list) / sizeof(list[0]);
    if (n > max_count) n = max_count;
    for (int i = 0; i < n; ++i) {
        out_w[i] = list[i][0];
        out_h[i] = list[i][1];
    }
    return n;
}

void camera_set_effect(int effect) {
    g_effect = std::max(0, std::min(8, effect));
}

int camera_get_effect(void) { return g_effect; }

void camera_set_flip(bool hflip, bool vflip) {
    g_hflip = hflip;
    g_vflip = vflip;
}

bool camera_capture_photo(const char *path) {
    if (!g_open) { set_err("Camera not open"); return false; }
    cv::Mat frame;
    if (!cap.read(frame) || frame.empty()) {
        set_err("Failed to capture photo");
        return false;
    }
    cv::Mat proc = frame;
    if (g_hflip || g_vflip) {
        int flipCode = (g_hflip && g_vflip) ? -1 : (g_hflip ? 1 : 0);
        cv::flip(proc, proc, flipCode);
    }
    apply_effect(proc);
    bool ok = cv::imwrite(path, proc);
    if (!ok) set_err("Failed to write image file");
    return ok;
}

static cv::VideoWriter writer;
static bool g_recording = false;

bool camera_start_recording(const char *path, const char *codec) {
    if (g_recording) return true;
    if (!g_open) { set_err("Camera not open"); return false; }
    int fourcc;
    if (std::strcmp(codec, "MJPG") == 0)
        fourcc = cv::VideoWriter::fourcc('M','J','P','G');
    else if (std::strcmp(codec, "DIVX") == 0)
        fourcc = cv::VideoWriter::fourcc('D','I','V','X');
    else if (std::strcmp(codec, "XVID") == 0)
        fourcc = cv::VideoWriter::fourcc('X','V','I','D');
    else
        fourcc = cv::VideoWriter::fourcc('M','J','P','G');

    writer.open(path, fourcc, 30.0, cv::Size(g_width, g_height), true);
    if (!writer.isOpened()) {
        set_err("Failed to open video writer");
        return false;
    }
    g_recording = true;
    return true;
}

void camera_stop_recording(void) {
    if (g_recording) {
        writer.release();
        g_recording = false;
    }
}

bool camera_is_recording(void) { return g_recording; }

/* Grab+write frame into recorder if active; call from UI loop when recording. */
extern "C" bool camera_write_frame(const unsigned char *rgb_buf, int width, int height) {
    if (!g_recording) return true;
    cv::Mat frame(height, width, CV_8UC3, const_cast<unsigned char *>(rgb_buf));
    cv::Mat bgr;
    cv::cvtColor(frame, bgr, cv::COLOR_RGB2BGR);
    writer.write(bgr);
    return true;
}

void camera_fill_pixbuf(void *pixbuf, const unsigned char *rgb, int w, int h) {
    if (!pixbuf || !rgb) return;
    GdkPixbuf *pb = (GdkPixbuf *) pixbuf;
    int rowstride = gdk_pixbuf_get_rowstride (pb);
    guchar *pixels  = gdk_pixbuf_get_pixels (pb);
    int pb_w = gdk_pixbuf_get_width (pb);
    int pb_h = gdk_pixbuf_get_height (pb);
    int copy_w = (w < pb_w) ? w : pb_w;
    int copy_h = (h < pb_h) ? h : pb_h;
    for (int y = 0; y < copy_h; ++y) {
        std::memcpy (pixels + y * rowstride, rgb + y * w * 3, (size_t) copy_w * 3);
    }
}

const char *camera_last_error(void) { return g_last_err; }

bool camera_load_thumb(const char *path, unsigned char *rgb_buf,
                       int buf_w, int buf_h, int *out_w, int *out_h) {
    if (out_w) *out_w = 0;
    if (out_h) *out_h = 0;
    if (!path || !rgb_buf || buf_w <= 0 || buf_h <= 0) return false;
    cv::Mat img = cv::imread(path, cv::IMREAD_COLOR);
    if (img.empty()) return false;
    double scale = std::min((double) buf_w / img.cols, (double) buf_h / img.rows);
    int tw = std::max(1, (int) (img.cols * scale));
    int th = std::max(1, (int) (img.rows * scale));
    cv::Mat small;
    cv::resize(img, small, cv::Size(tw, th), 0, 0, cv::INTER_AREA);
    cv::Mat rgb;
    cv::cvtColor(small, rgb, cv::COLOR_BGR2RGB);
    std::memcpy(rgb_buf, rgb.data, (size_t) tw * th * 3);
    if (out_w) *out_w = tw;
    if (out_h) *out_h = th;
    return true;
}
