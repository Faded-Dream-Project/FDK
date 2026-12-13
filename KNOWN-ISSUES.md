# KNOWN-ISSUES.md — seen during session 4, for the next session to fix

1. XDND drop delivery crashes in the two-window X11 probe
   What: examples/dnd_probe.c (REMOVED from this commit — it core
   dumped under Xvfb before the drop was delivered) called
   fdk_drag_start + synthetic motion and crashed. Suspect
   src/platform_x11.c: the xdnd drop path's fdk__widget_at(dwin, 0, 0)
   returns the ROOT (or NULL) and fdk__dnd_deliver derefs a widget
   that has no on_drop; also the source-side motion handler calls
   xdnd_source_motion before any target enter.
   Reproduce: rebuild a two-window probe (src + dst with a drop-target
   entry), drive motion events, watch it die in xdnd_target_drop /
   fdk__dnd_deliver. The clipboard-format side (provider, TARGETS,
   INCR) is GREEN — the DnD gesture glue needs the debugging pass.
   Status: XDND atoms/state/helpers/route code IS committed (x11 half);
   the wl_data_device drag source/target is NOT yet implemented.

2. fdk_drag_start's public surface is in fdk.h (set_drop_mimes +
   drag_start + fdk_drop_cb); the widget hooks (entry accepts text
   drops, image accepts png, list rows drag out) are NOT wired yet.
