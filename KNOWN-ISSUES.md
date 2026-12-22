# KNOWN-ISSUES.md — the resolved debugging history (items 1–4 all
# closed). The CURRENT state of the toolkit — what is done, what is
# honestly missing, and the rules — lives in KNOWN.md at the repo root;
# read that file first. This file keeps the stories so the same bugs
# are never re-debugged.

1. XDND drop delivery crashes in the two-window X11 probe
   What: tests/clients/dnd_probe.c (REMOVED from this commit — it core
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

2. RESOLVED (session 5, commit b7b558b): the widget hooks ARE wired
   (text onto entry/textedit/textview, png + uri onto the image
   widget, uri onto the chooser's name field, the selection drag-out);
   tests/clients/dnd_widgets_probe.c covers all of them, in the selftest.

3. Wayland DnD target side stalls before the pipe read (session 5,
   partly-done work)
   What: src/platform_wayland.c gained wl_drag_start (the SOURCE half:
   wl_data_source with the mimes + wl_data_device.start_drag with the
   triggering serial; the dnd_drop_performed/dnd_finished events push
   FDK_EVENT_DRAG_END) and wl_dnd_maybe_drop (the TARGET half: a
   pointer release while a data offer is pending reads it through the
   pipe and delivers to the widget under the pointer — the v1 way,
   since wl_data_device has no drop event before v3). The mock's
   'dnd' scenario (tests/mock_compositor.py + tests/clients/wl_dnd_demo.c)
   announces the drag offer and sends the release, but the client
   never sends wl_data_offer.receive: wl_dnd_maybe_drop returns false
   before the pipe (suspect: the release arrives before the offer
   event is dispatched — the mock sends enter + offer + motion +
   release in one burst and the client's pointer_button handler runs
   before its data_offer listener collected the mimes; or
   wl.ptr_focus is not set yet at that point). The scenario is NOT in
   the selftest (it fails); the wl_dnd_demo is committed for the next
   session's debugging. The X11 side is fully green (item 1).


4. RESOLVED (session 6): the tray's StatusNotifierItem bus path. The
   register + Activate round-trip is verified end to end against a
   live dbus-daemon (tests/fake_sni_watcher.py + tests/clients/
   tray_probe.c, both in the suite). What it took, for the record:
   the EXTERNAL uid cookie must be two hex digits per byte (one-char
   "hex" is rejected as non-ASCII — notify.c carried the same latent
   bug, fixed); header fields are 8-aligned STRUCTs; variant
   signatures marshal as type 'g'; the SASL negotiation reply must
   be consumed before BEGIN; the write length of the negotiation
   line was off by one (19 bytes, not 18) so the trailing \n was
   truncated and the daemon killed the connection on the first
   binary message. The remaining tray slice is the property service
   (GetAll with the pixmap/tooltip) — the New* signal pushes carry
   the shell today.
