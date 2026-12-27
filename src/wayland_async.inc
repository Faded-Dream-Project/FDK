static int offer_fd=-1;

void fdk__wl_async_reset(void)
{
    if (offer_fd>=0) close(offer_fd);
    offer_fd=-1;
}

int fdk__wl_async_step(bool start,const char *mime)
{
    (void)start;
    if (wl.fatal) return -1;
    if (offer_fd<0) {
        if (!wl.paste_offer) return 0;
        int i=0;
        while (i<wl.paste_offer_n_mimes && strcmp(wl.paste_offer_mimes[i],mime)) i++;
        if (i==wl.paste_offer_n_mimes) return -1;
        int fd[2];
        if (pipe(fd)<0) return -1;
        if (fcntl(fd[0],F_SETFL,O_NONBLOCK)<0) {
            close(fd[0]); close(fd[1]);
            return -1;
        }
        offer_fd=fd[0];
        fdk__wl_proxy_marshal((struct wl_proxy *)wl.paste_offer,DATA_OFFER_RECEIVE,
                              mime,fd[1]);
        close(fd[1]);
        wl__flush_requests();
    }
    unsigned char buf[16384];
    for (int i=0;i<16;i++) {
        ssize_t n=read(offer_fd,buf,sizeof buf);
        if (n<0) return errno==EAGAIN || errno==EINTR ? 0 : -1;
        if (fdk__clip_append(buf,(size_t)n)) return -1;
        if (!n) return 1;
    }
    return 0;
}
