// Attach this to obj_surface_regression's Draw event.
// Expected output: four fixed border colours, four fixed corner markers in the
// user surface, one moving white block inside that surface, and one moving
// cyan circle outside it. Neither moving object should leave trails.

draw_clear_alpha(make_color_rgb(12, 12, 24), 1);
draw_set_alpha(1);

// Screen-edge sentinels. These are deliberately different so clipping,
// viewport and clear problems are easy to distinguish in a photo.
draw_set_color(c_aqua);
draw_rectangle(0, 0, room_width, 6, false);
draw_set_color(c_fuchsia);
draw_rectangle(0, room_height - 6, room_width, room_height, false);
draw_set_color(c_yellow);
draw_rectangle(0, 0, 6, room_height, false);
draw_set_color(c_lime);
draw_rectangle(room_width - 6, 0, room_width, room_height, false);

// Moving object drawn directly into the application surface.
draw_set_color(c_aqua);
draw_circle(24 + ((frame_id * 5) mod (room_width - 48)), 48, 9, false);

// Render a separate 320x240 user surface, clearing it every frame.
if (surface_exists(surface_id)) {
    surface_set_target(surface_id);
    draw_clear_alpha(c_black, 1);

    // Fixed corner markers expose wrong target dimensions, UVs and orientation.
    draw_set_color(c_red);
    draw_rectangle(0, 0, 24, 24, false);
    draw_set_color(c_lime);
    draw_rectangle(296, 0, 320, 24, false);
    draw_set_color(c_blue);
    draw_rectangle(0, 216, 24, 240, false);
    draw_set_color(c_yellow);
    draw_rectangle(296, 216, 320, 240, false);

    // A single moving block should be visible at exactly one position per frame.
    draw_set_color(c_white);
    draw_rectangle(marker_x, 88, marker_x + 32, 120, false);

    // Stable interior guides make stretching and stale rows visible.
    draw_set_color(make_color_rgb(80, 80, 80));
    draw_rectangle(24, 48, 296, 50, false);
    draw_rectangle(24, 190, 296, 192, false);
    surface_reset_target();

    draw_surface(surface_id, 160, 120);
} else {
    draw_set_color(c_red);
    draw_text(8, 24, "surface_create failed");
}

// Frame counter is intentionally outside the user surface.
draw_set_color(c_white);
draw_text(8, 16, "SURFACE TEST frame=" + string(frame_id) +
    " id=" + string(surface_id));
