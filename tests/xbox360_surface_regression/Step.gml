// Attach this to obj_surface_regression's Step event.

frame_id += 1;

marker_x += marker_dx;
if (marker_x < 8) {
    marker_x = 8;
    marker_dx = abs(marker_dx);
}
if (marker_x > 272) {
    marker_x = 272;
    marker_dx = -abs(marker_dx);
}

if (!surface_exists(surface_id)) {
    surface_id = surface_create(320, 240);
    show_debug_message("SURFACE-REGRESSION: recreated surface=" + string(surface_id));
}
