# Build a desktop app with FDK

Use a C17 compiler and make on Linux. Install the libxcb development
headers for the default build. Wayland uses the installed client library at runtime. Use a
system with a TrueType font. No fonts are bundled.

## Install into a private directory

From the repository root, run these commands in one shell.

```sh
prefix="$PWD/build/local"
make -j3
make install PREFIX="$prefix"
export PKG_CONFIG_PATH="$prefix/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
export LD_LIBRARY_PATH="$prefix/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
cp -R templates/desktop build/my-app
make -C build/my-app
build/my-app/app
```

The [template](../templates/desktop/main.c) creates a window with a label and
a focused button. Press Space to close it. Use `FDK_BACKEND=x11` or
`FDK_BACKEND=wayland` to select the display server. On a headless machine
run the application under Xvfb with `--test` for one frame and a clean exit.
For XIM, install the Xlib development headers and pass `X11=xlib` to
both repository make invocations. Both builds use `build/`. Keep headers
and libraries from the same build.

To link the archive, use `pkg-config --static --libs fdk` for the
private backend and thread flags. Select `libfdk.a` explicitly or use
an archive-only library path. The flags alone still allow a shared link.

## Make the first change

In `main.c`, replace the label's string and rebuild the app. Add widgets
to the root before the initial frame. To handle clicks, put a function in
`fdk_widget_handlers.on_click` and pass its context to
`fdk_widget_set_handlers`. Keep that context alive for the lifetime of the
widget. A window owns its widget tree.

Keep UI operations on the thread running the event loop. Dispatch the
event returned by `fdk_wait_event`, including the first one after an idle
period. With several windows, dispatch to the event's window. A tick can
have no window. Finish a frame after changes. Reacquire the canvas after
resize. When a close event reaches the app, the close flag is already set.
Use `fdk_window_cancel_close` if a save prompt is cancelled.

## Applications

- Run `build/examples/text_editor notes.txt` to open an existing text file.
  Ctrl+N creates a tab, Ctrl+O opens a file, Ctrl+S saves,
  Ctrl+Shift+S opens Save As, Ctrl+F opens find and replace, F3 finds the
  next match and Ctrl+Q
  requests quit. Save into a disposable directory when experimenting.
- Run `build/examples/file_manager .` to browse the current directory.
  Enter a path or activate a row. Up visits the parent. Creating a folder
  writes to the displayed directory. Opening a document invokes the desktop opener.
- Run `build/examples/settings` to change the editor's line wrapping and the
  file manager's hidden-file preference. Save and reopen the other apps.
  Set `XDG_CONFIG_HOME` to a private, existing directory to isolate settings.

See the [API guide](api-guide.md), [declaration index](api-reference.md)
and [desktop report](desktop-report.md) for examples and limits.
