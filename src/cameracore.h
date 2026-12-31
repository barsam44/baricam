#ifndef CAMERACORE_H
#define CAMERACORE_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

bool camera_open(const char *device, int width, int height, int fps);
void camera_close(void);
bool camera_is_open(void);

bool camera_grab_frame(unsigned char *rgb_buf, int buf_width, int buf_height,
                       int *out_w, int *out_h);

bool camera_set_resolution(int width, int height);
void camera_get_current_resolution(int *w, int *h);
int camera_list_resolutions(int *out_w, int *out_h, int max_count);

/* Software color-effect presets:
   0 Normal, 1 Aqua, 2 Warm, 3 Sepia, 4 Mono,
   5 Rose,  6 Vivid, 7 Negative, 8 Mint */
void camera_set_effect(int effect);
int camera_get_effect(void);

void camera_set_flip(bool hflip, bool vflip);
bool camera_capture_photo(const char *path);

bool camera_start_recording(const char *path, const char *codec);
void camera_stop_recording(void);
bool camera_is_recording(void);
bool camera_write_frame(const unsigned char *rgb_buf, int width, int height);

/* Decode an image file into a small RGB24 thumbnail, fitted into buf_w x buf_h. */
bool camera_load_thumb(const char *path, unsigned char *rgb_buf,
                       int buf_w, int buf_h, int *out_w, int *out_h);

/* Copy an RGB24 buffer into an existing GdkPixbuf (zero-allocation frame update). */
void camera_fill_pixbuf(void *pixbuf, const unsigned char *rgb, int w, int h);

const char *camera_last_error(void);

#ifdef __cplusplus
}
#endif

#endif /* CAMERACORE_H */
