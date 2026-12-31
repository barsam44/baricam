using Gtk;
using Gdk;
using GLib;
using Cairo;

public class AeroCamera : Gtk.Window {

    /* -------- UI widgets -------- */
    private DrawingArea preview_area;
    private Box controls_box;
    private FlowBox gallery;
    private ScrolledWindow gallery_scroll;
    private Label status_label;
    private Label rec_indicator;

    private ComboBoxText camera_combo;
    private ComboBoxText res_combo;
    private Button theme_btn;
    private Button photo_btn;
    private Button record_btn;
    private ToggleButton[] effect_btns;
    private int current_effect = 0;
    private const string[] EFFECT_NAMES = {
        "Normal", "Aqua", "Warm", "Sepia", "Mono",
        "Rose", "Vivid", "Negative", "Mint"
    };
    private CheckButton flip_h_btn;
    private CheckButton flip_v_btn;

    /* -------- Camera / capture state -------- */
    private int preview_w = 640;
    private int preview_h = 480;
    private uint8[] frame_buf;           /* reusable preview buffer */
    private Pixbuf preview_pixbuf;       /* current preview pixbuf */
    private uint8[] thumb_buf = new uint8[160 * 120 * 3];
    private uint timeout_id = 0;

    private string capture_dir = "";
    private int photo_seq = 0;
    private int video_seq = 0;
    private string current_device = "/dev/video0";
    private int current_w = 640;
    private int current_h = 480;

    /* -------- Themes -------- */
    private bool theme_blue = true;   /* true = blue/aqua, false = pink/purple */
    private CssProvider css_provider;
    private const string THEME_BLUE = "aero-blue.css";
    private const string THEME_PINK = "aero-pink.css";

    public AeroCamera () {
        set_title ("Aero Camera");
        set_default_size (1000, 700);
        set_border_width (0);

        css_provider = new CssProvider ();
        frame_buf = new uint8[preview_w * preview_h * 3];

        setup_capture_dir ();
        build_ui ();
        apply_theme (theme_blue);
        update_theme_button ();

        /* Start preview */
        start_preview ();

        delete_event.connect ((w, e) => {
            stop_preview ();
            camera_close ();
            return false;
        });
    }

    /* ---------- Capture dir ---------- */
    private void setup_capture_dir () {
        string home = Environment.get_home_dir ();
        capture_dir = home + "/Pictures/AeroCamera";
        try {
            GLib.DirUtils.create_with_parents (capture_dir, 0755);
        } catch (Error e) {
            /* ignore */
        }
    }

    /* ---------- UI construction ---------- */
    private void build_ui () {
        var root = new Box (Orientation.VERTICAL, 0);
        add (root);

        /* --- HeaderBar --- */
        var hb = new HeaderBar ();
        hb.set_show_close_button (true);
        hb.set_title ("Aero Camera");
        hb.set_subtitle ("Frutiger Aero");

        camera_combo = new ComboBoxText ();
        camera_combo.append ("/dev/video0", "Camera 1 (/dev/video0)");
        camera_combo.append ("/dev/video1", "Camera 2 (/dev/video1)");
        camera_combo.set_active (0);
        camera_combo.changed.connect (on_camera_changed);
        hb.pack_start (camera_combo);

        res_combo = new ComboBoxText ();
        int[] ws = new int[16];
        int[] hs = new int[16];
        int n = camera_list_resolutions (ws, hs, 16);
        for (int i = 0; i < n; i++) {
            string label = ws[i].to_string () + "×" + hs[i].to_string ();
            string id = ws[i].to_string () + "," + hs[i].to_string ();
            res_combo.append (id, label);
            if (ws[i] == 640 && hs[i] == 480)
                res_combo.set_active (i);
        }
        res_combo.changed.connect (on_res_changed);
        hb.pack_start (res_combo);

        theme_btn = new Button.with_label ("Theme: Pink/Purple ▸");
        theme_btn.clicked.connect (on_theme_toggled);
        hb.pack_start (theme_btn);

        var sep = new Separator (Orientation.VERTICAL);
        hb.pack_start (sep);

        set_titlebar (hb);

        /* --- Main paned: preview | controls+gallery --- */
        var paned = new Paned (Orientation.HORIZONTAL);
        paned.set_wide_handle (true);
        paned.set_position (640);
        root.add (paned);

        /* ---- Left: preview ---- */
        var preview_frame = new Frame (null);
        preview_frame.set_shadow_type (ShadowType.NONE);
        preview_frame.set_hexpand (true);
        preview_frame.set_vexpand (true);
        paned.add1 (preview_frame);

        var preview_box = new Box (Orientation.VERTICAL, 6);
        preview_box.set_margin_top (10);
        preview_box.set_margin_bottom (10);
        preview_box.set_margin_start (10);
        preview_box.set_margin_end (10);
        preview_frame.add (preview_box);

        preview_area = new DrawingArea ();
        preview_area.set_size_request (preview_w, preview_h);
        preview_area.set_hexpand (true);
        preview_area.set_vexpand (true);
        preview_area.draw.connect (on_preview_draw);
        preview_box.add (preview_area);

        status_label = new Label ("Ready");
        status_label.set_xalign (0);
        status_label.set_margin_top (6);
        preview_box.add (status_label);

        /* ---- Right: controls ---- */
        var right = new Box (Orientation.VERTICAL, 0);
        paned.add2 (right);

        var ctrl_scroll = new ScrolledWindow (null, null);
        ctrl_scroll.set_policy (PolicyType.NEVER, PolicyType.AUTOMATIC);
        ctrl_scroll.set_hexpand (true);
        ctrl_scroll.set_vexpand (true);
        right.add (ctrl_scroll);

        controls_box = new Box (Orientation.VERTICAL, 12);
        controls_box.set_margin_top (12);
        controls_box.set_margin_bottom (12);
        controls_box.set_margin_start (12);
        controls_box.set_margin_end (12);
        ctrl_scroll.add (controls_box);

        /* Quick resolution row */
        var res_label = new Label ("Quick resolution:");
        res_label.set_xalign (0);
        controls_box.add (res_label);

        var res_row = new Box (Orientation.HORIZONTAL, 6);
        string[] quick_ids  = {"320,240", "640,480", "1280,720"};
        string[] quick_labs = {"320×240", "640×480", "720p"};
        for (int i = 0; i < quick_ids.length; i++) {
            var b = new Button.with_label (quick_labs[i]);
            string id = quick_ids[i];
            b.clicked.connect (() => { on_quick_res (id); });
            res_row.add (b);
        }
        controls_box.add (res_row);

        /* Color effects */
        var fx_frame = new Frame (null);
        fx_frame.set_label ("Color effects");
        controls_box.add (fx_frame);
        var fx_box = new Box (Orientation.VERTICAL, 8);
        fx_box.set_margin_top (10);
        fx_box.set_margin_bottom (10);
        fx_box.set_margin_start (10);
        fx_box.set_margin_end (10);
        fx_frame.add (fx_box);

        var fx_grid = new FlowBox ();
        fx_grid.set_selection_mode (SelectionMode.NONE);
        fx_grid.set_column_spacing (6);
        fx_grid.set_row_spacing (6);
        fx_grid.set_homogeneous (true);
        fx_grid.set_max_children_per_line (3);
        effect_btns = new ToggleButton[EFFECT_NAMES.length];
        for (int i = 0; i < EFFECT_NAMES.length; i++) {
            var b = new ToggleButton.with_label (EFFECT_NAMES[i]);
            b.get_style_context ().add_class ("effect-btn");
            if (i == 0) b.active = true;
            int idx = i;
            b.toggled.connect (() => { on_effect_selected (idx); });
            fx_grid.add (b);
            effect_btns[i] = b;
        }
        fx_box.add (fx_grid);

        /* Flip */
        var adj_box = fx_box;
        var flip_box = new Box (Orientation.HORIZONTAL, 12);
        flip_box.set_margin_top (6);
        flip_h_btn = new CheckButton.with_label ("Mirror horizontal");
        flip_h_btn.toggled.connect (on_flip_changed);
        flip_box.add (flip_h_btn);
        flip_v_btn = new CheckButton.with_label ("Mirror vertical");
        flip_v_btn.toggled.connect (on_flip_changed);
        flip_box.add (flip_v_btn);
        adj_box.add (flip_box);

        /* Actions */
        var act_frame = new Frame (null);
        act_frame.set_label ("Capture");
        controls_box.add (act_frame);
        var act_box = new Box (Orientation.VERTICAL, 8);
        act_box.set_margin_top (10);
        act_box.set_margin_bottom (10);
        act_box.set_margin_start (10);
        act_box.set_margin_end (10);
        act_frame.add (act_box);

        photo_btn = new Button.with_label ("📷  Capture photo");
        photo_btn.set_hexpand (true);
        photo_btn.clicked.connect (on_capture_photo);
        act_box.add (photo_btn);

        record_btn = new Button.with_label ("🎥  Start recording");
        record_btn.set_hexpand (true);
        record_btn.clicked.connect (on_toggle_record);
        act_box.add (record_btn);

        rec_indicator = new Label ("");
        rec_indicator.set_halign (Align.CENTER);
        act_box.add (rec_indicator);

        /* Gallery */
        var gal_frame = new Frame (null);
        gal_frame.set_label ("Gallery");
        controls_box.add (gal_frame);
        var gal_box = new Box (Orientation.VERTICAL, 6);
        gal_box.set_margin_top (10);
        gal_box.set_margin_bottom (10);
        gal_box.set_margin_start (10);
        gal_box.set_margin_end (10);
        gal_frame.add (gal_box);

        gallery_scroll = new ScrolledWindow (null, null);
        gallery_scroll.set_policy (PolicyType.AUTOMATIC, PolicyType.AUTOMATIC);
        gallery_scroll.set_min_content_height (200);
        gal_box.add (gallery_scroll);

        gallery = new FlowBox ();
        gallery.set_selection_mode (SelectionMode.NONE);
        gallery.set_column_spacing (8);
        gallery.set_row_spacing (8);
        gallery.set_homogeneous (true);
        gallery.set_max_children_per_line (4);
        gallery_scroll.add (gallery);

        refresh_gallery ();
    }

    /* ---------- Theme ---------- */
    private string resolve_theme_path (string name) {
        string rel = "data/themes/" + name;
        string[] candidates = { rel };
        string? appdir = Environment.get_variable ("APPDIR");
        if (appdir != null) {
            candidates += appdir + "/" + rel;
            candidates += appdir + "/usr/share/aero-camera/themes/" + name;
        }
        try {
            string exe = FileUtils.read_link ("/proc/self/exe");
            string exedir = GLib.Path.get_dirname (exe);
            candidates += exedir + "/" + rel;
            candidates += exedir + "/../share/aero-camera/themes/" + name;
        } catch (Error e) {
            /* ignore */
        }
        foreach (string c in candidates) {
            if (FileUtils.test (c, FileTest.EXISTS)) return c;
        }
        return rel;
    }

    private void apply_theme (bool blue) {
        string path = resolve_theme_path (blue ? THEME_BLUE : THEME_PINK);
        try {
            css_provider.load_from_path (path);
            var screen = Gdk.Screen.get_default ();
            StyleContext.add_provider_for_screen (screen, css_provider, 600);
        } catch (Error e) {
            set_status ("Theme load error: " + e.message);
        }
        update_theme_button ();
    }

    private void update_theme_button () {
        theme_btn.label = theme_blue ? "Theme: Pink/Purple ▸" : "Theme: Blue/Aqua ▸";
    }

    private void on_theme_toggled (Button b) {
        theme_blue = !theme_blue;
        apply_theme (theme_blue);
    }

    /* ---------- Preview loop ---------- */
    private bool start_preview () {
        if (!camera_open (current_device, current_w, current_h, 30)) {
            set_status ("Camera error: " + camera_last_error ());
            return false;
        }
        int w, h;
        camera_get_current_resolution (out w, out h);
        current_w = w;
        current_h = h;

        int need = w * h * 3;
        if (frame_buf == null || frame_buf.length < need) {
            frame_buf = new uint8[need];
        }
        preview_w = w;
        preview_h = h;

        /* Keep the widget's size request modest; the draw handler fits the
           native-resolution pixbuf into the allocated area preserving aspect. */
        int rw = w, rh = h;
        if (rw > 960 || rh > 540) {
            double s = ((double) 960 / w < (double) 540 / h)
                       ? (double) 960 / w : (double) 540 / h;
            rw = (int) (w * s);
            rh = (int) (h * s);
        }
        preview_area.set_size_request (rw, rh);

        /* Allocate one reusable Pixbuf for the whole session at this resolution */
        preview_pixbuf = new Gdk.Pixbuf (Colorspace.RGB, false, 8, w, h);

        timeout_id = Timeout.add (33, on_preview_tick);
        set_status ("Preview on " + current_device + " " + w.to_string () + "×" + h.to_string ());
        return true;
    }

    private void stop_preview () {
        if (timeout_id != 0) {
            Source.remove (timeout_id);
            timeout_id = 0;
        }
        camera_stop_recording ();
        recording = false;
        update_record_ui ();
        camera_close ();
    }

    private bool on_preview_tick () {
        if (!camera_is_open ()) return false;

        int fw, fh;
        if (!camera_grab_frame (frame_buf, preview_w, preview_h, out fw, out fh)) {
            set_status ("Grab error: " + camera_last_error ());
            return true;
        }

        if (preview_pixbuf == null ||
            preview_pixbuf.get_width () != fw ||
            preview_pixbuf.get_height () != fh) {
            preview_pixbuf = new Gdk.Pixbuf (Colorspace.RGB, false, 8, fw, fh);
        }
        camera_fill_pixbuf (preview_pixbuf, frame_buf, fw, fh);
        preview_area.queue_draw ();

        if (recording) {
            camera_write_frame (frame_buf, fw, fh);
        }

        return true;
    }

    private bool on_preview_draw (Widget area, Context cr) {
        if (preview_pixbuf != null) {
            int aw = area.get_allocated_width ();
            int ah = area.get_allocated_height ();
            int pw = preview_pixbuf.get_width ();
            int ph = preview_pixbuf.get_height ();

            cr.set_source_rgb (0.90, 0.90, 0.90);
            cr.rectangle (0, 0, aw, ah);
            cr.fill ();

            double scale = ((double) aw / pw < (double) ah / ph)
                           ? (double) aw / pw : (double) ah / ph;
            double dw = pw * scale;
            double dh = ph * scale;
            double dx = (aw - dw) / 2.0;
            double dy = (ah - dh) / 2.0;

            /* Scale CTM first, then place the pixbuf in scaled user space so
               the pattern and the clip rectangle stay aligned (fixed aspect). */
            cr.scale (scale, scale);
            Gdk.cairo_set_source_pixbuf (cr, preview_pixbuf, dx / scale, dy / scale);
            cr.rectangle (dx / scale, dy / scale, pw, ph);
            cr.fill ();
        }
        return false;
    }

    /* ---------- Controls ---------- */
    private void on_camera_changed (ComboBox combo) {
        string id = combo.get_active_id ();
        if (id == null || id == current_device) return;
        stop_preview ();
        current_device = id;
        start_preview ();
    }

    private void on_res_changed (ComboBox combo) {
        string id = combo.get_active_id ();
        if (id == null) return;
        var parts = id.split (",");
        if (parts.length != 2) return;
        int w = int.parse (parts[0]);
        int h = int.parse (parts[1]);
        if (w == current_w && h == current_h) return;
        stop_preview ();
        current_w = w;
        current_h = h;
        start_preview ();
    }

    private void on_quick_res (string id) {
        var parts = id.split (",");
        int w = int.parse (parts[0]);
        int h = int.parse (parts[1]);
        if (w == current_w && h == current_h) return;
        stop_preview ();
        current_w = w;
        current_h = h;
        start_preview ();
    }

    private void on_effect_selected (int idx) {
        if (idx < 0 || idx >= effect_btns.length) return;
        if (!effect_btns[idx].active) return;
        current_effect = idx;
        for (int i = 0; i < effect_btns.length; i++) {
            if (i != idx) effect_btns[i].active = false;
        }
        camera_set_effect (idx);
        set_status ("Effect: " + EFFECT_NAMES[idx]);
    }

    private void on_flip_changed (ToggleButton b) {
        camera_set_flip (flip_h_btn.active, flip_v_btn.active);
    }

    /* ---------- Capture photo ---------- */
    private bool recording = false;

    private void on_capture_photo (Button b) {
        if (!camera_is_open ()) return;
        photo_seq++;
        string path = capture_dir + "/photo_" + photo_seq.to_string () + ".jpg";
        if (camera_capture_photo (path)) {
            set_status ("Saved: " + path);
            refresh_gallery ();
        } else {
            set_status ("Capture failed: " + camera_last_error ());
        }
    }

    /* ---------- Video recording ---------- */
    private void on_toggle_record (Button b) {
        if (!camera_is_open ()) return;
        if (!recording) {
            video_seq++;
            string path = capture_dir + "/video_" + video_seq.to_string () + ".avi";
            if (camera_start_recording (path, "MJPG")) {
                recording = true;
                update_record_ui ();
                set_status ("Recording: " + path);
            } else {
                set_status ("Record failed: " + camera_last_error ());
            }
        } else {
            camera_stop_recording ();
            recording = false;
            update_record_ui ();
            set_status ("Recording stopped.");
        }
    }

    private void update_record_ui () {
        if (recording) {
            record_btn.label = "🛑  Stop recording";
            record_btn.get_style_context ().add_class ("recording");
            rec_indicator.set_markup ("<span foreground='red'><b>● REC</b></span>");
        } else {
            record_btn.label = "🎥  Start recording";
            record_btn.get_style_context ().remove_class ("recording");
            rec_indicator.set_text ("");
        }
    }

    /* ---------- Gallery ---------- */
    private void refresh_gallery () {
        foreach (Widget child in gallery.get_children ())
            gallery.remove (child);

        try {
            var dir = GLib.File.new_for_path (capture_dir);
            var enumerator = dir.enumerate_children ("standard::name",
                                                     FileQueryInfoFlags.NONE,
                                                     null);
            FileInfo info;
            while ((info = enumerator.next_file (null)) != null) {
                string? name = info.get_name ();
                if (name == null) continue;
                string nm = name ?? "";
                if (!nm.has_suffix (".jpg") && !nm.has_suffix (".png") &&
                    !nm.has_suffix (".avi"))
                    continue;
                string full = capture_dir + "/" + nm;
                add_thumbnail (full, nm);
            }
        } catch (Error e) {
            /* ignore */
        }
    }

    private void add_thumbnail (string path, string name) {
        var box = new Box (Orientation.VERTICAL, 4);
        box.set_halign (Align.CENTER);
        box.set_margin_start (4);
        box.set_margin_end (4);

        var evt = new EventBox ();
        evt.set_above_child (false);

        Pixbuf pb = null;
        int tw = 0, th = 0;
        if (camera_load_thumb (path, thumb_buf, 160, 120, out tw, out th)) {
            pb = new Gdk.Pixbuf (Colorspace.RGB, false, 8, tw, th);
            camera_fill_pixbuf (pb, thumb_buf, tw, th);
        }
        var img = new Image ();
        img.set_from_pixbuf (pb);
        evt.add (img);
        box.add (evt);

        var lab = new Label (name);
        lab.set_max_width_chars (14);
        lab.set_ellipsize (Pango.EllipsizeMode.END);
        lab.set_halign (Align.CENTER);
        box.add (lab);

        evt.button_press_event.connect ((w, e) => {
            open_file (path);
            return true;
        });

        gallery.add (box);
    }

    private void open_file (string path) {
        string uri = "file://" + path;
        try {
            Gtk.show_uri (Gdk.Screen.get_default (), uri, Gdk.CURRENT_TIME);
        } catch (Error e) {
            set_status ("Cannot open file: " + e.message);
        }
    }

    /* ---------- Status ---------- */
    private void set_status (string msg) {
        status_label.set_text (msg);
    }
}

public int main (string[] args) {
    Gtk.init (ref args);

    var app = new Gtk.Application ("com.aerocamera.app",
                               GLib.ApplicationFlags.FLAGS_NONE);
    app.activate.connect ((a) => {
        var win = new AeroCamera ();
        var gtk_app = (Gtk.Application) a;
        gtk_app.add_window (win);
        win.show_all ();
    });
    return app.run (args);
}
