[CCode (cname = "camera_open")]
public extern bool camera_open (string device, int width, int height, int fps);

[CCode (cname = "camera_close")]
public extern void camera_close ();

[CCode (cname = "camera_is_open")]
public extern bool camera_is_open ();

[CCode (cname = "camera_grab_frame")]
public extern bool camera_grab_frame ([CCode (array_length = false)] uint8[] rgb_buf, int buf_width, int buf_height, out int out_w, out int out_h);

[CCode (cname = "camera_set_resolution")]
public extern bool camera_set_resolution (int width, int height);

[CCode (cname = "camera_get_current_resolution")]
public extern void camera_get_current_resolution (out int w, out int h);

[CCode (cname = "camera_list_resolutions")]
public extern int camera_list_resolutions ([CCode (array_length = false)] int[] out_w, [CCode (array_length = false)] int[] out_h, int max_count);

[CCode (cname = "camera_set_effect")]
public extern void camera_set_effect (int effect);

[CCode (cname = "camera_get_effect")]
public extern int camera_get_effect ();

[CCode (cname = "camera_set_flip")]
public extern void camera_set_flip (bool hflip, bool vflip);

[CCode (cname = "camera_capture_photo")]
public extern bool camera_capture_photo (string path);

[CCode (cname = "camera_start_recording")]
public extern bool camera_start_recording (string path, string codec);

[CCode (cname = "camera_stop_recording")]
public extern void camera_stop_recording ();

[CCode (cname = "camera_is_recording")]
public extern bool camera_is_recording ();

[CCode (cname = "camera_write_frame")]
public extern bool camera_write_frame ([CCode (array_length = false)] uint8[] rgb_buf, int width, int height);

[CCode (cname = "camera_load_thumb")]
public extern bool camera_load_thumb (string path,
                                     [CCode (array_length = false)] uint8[] rgb_buf,
                                     int buf_w, int buf_h, out int out_w, out int out_h);

[CCode (cname = "camera_fill_pixbuf")]
public extern void camera_fill_pixbuf (void* pixbuf, [CCode (array_length = false)] uint8[] rgb, int w, int h);

[CCode (cname = "camera_last_error")]
public extern string camera_last_error ();
