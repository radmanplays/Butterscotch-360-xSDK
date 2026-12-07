// Butterscotch Xbox 360 surface regression fixture
// Attach this to obj_surface_regression's Create event.
// Target: GameMaker: Studio 1.4 / WAD16.

application_surface_enable(true);
application_surface_draw_enable(true);

surface_id = -1;
frame_id = 0;
marker_x = 8;
marker_dx = 3;

surface_id = surface_create(320, 240);
show_debug_message("SURFACE-REGRESSION: create surface=" + string(surface_id));
