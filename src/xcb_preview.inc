/* An override-redirect window with a background pixmap survives exposes
 * without routing an extra window through the widget dispatcher. */
static xcb_window_t preview_window;

static void preview_close(void)
{
    if (server.c && preview_window) xcb_destroy_window(server.c,preview_window);
    preview_window=0;
}

static void preview_open(void)
{
    const fdk_image *img=fdk__dnd_preview();
    if (!img || !img->pixels || img->w<1 || img->h<1 ||
        img->w>2048 || img->h>2048) return;
    xcb_pixmap_t pix=xcb_generate_id(server.c);
    xcb_gcontext_t gc=xcb_generate_id(server.c);
    xcb_create_pixmap(server.c,server.screen->root_depth,pix,server.screen->root,img->w,img->h);
    xcb_create_gc(server.c,gc,pix,0,NULL);
    for (int y=0;y<img->h;y++)
        xcb_put_image(server.c,XCB_IMAGE_FORMAT_Z_PIXMAP,pix,gc,img->w,1,0,y,0,
                      server.screen->root_depth,img->w*4,(uint8_t *)(img->pixels+y*img->w));
    preview_window=xcb_generate_id(server.c);
    xcb_create_window(server.c,XCB_COPY_FROM_PARENT,preview_window,server.screen->root,
        0,0,img->w,img->h,0,XCB_WINDOW_CLASS_INPUT_OUTPUT,server.screen->root_visual,
        XCB_CW_BACK_PIXMAP|XCB_CW_OVERRIDE_REDIRECT,(uint32_t[]){pix,1});
    set_property(preview_window,atom("_NET_WM_WINDOW_TYPE"),XCB_ATOM_ATOM,32,1,
                 (uint32_t[]){atom("_NET_WM_WINDOW_TYPE_DND")});
#ifdef FDK_HAVE_XCB_SHAPE
    xcb_shape_rectangles(server.c,XCB_SHAPE_SO_SET,XCB_SHAPE_SK_INPUT,
                         XCB_CLIP_ORDERING_UNSORTED,preview_window,0,0,0,NULL);
#endif
    xcb_free_gc(server.c,gc);
    xcb_free_pixmap(server.c,pix);
    fdk_drag_set_preview(NULL);
}

static void preview_move(int x,int y)
{
    if (!preview_window) return;
    xcb_configure_window(server.c,preview_window,XCB_CONFIG_WINDOW_X|
        XCB_CONFIG_WINDOW_Y|XCB_CONFIG_WINDOW_STACK_MODE,
        (uint32_t[]){x+12,y+12,XCB_STACK_MODE_ABOVE});
    xcb_map_window(server.c,preview_window);
}
