/*
 * exif_dump — an image as FDK loads it (upright), written as raw RGB:
 * "W H\n" then three bytes a pixel, rows top to bottom. The FDK side of
 * the self test's comparison of the EXIF orientation with Pillow.
 * usage: exif_dump IMAGE OUT.rgb
 */
#include <fdk/fdk.h>

#include <stdio.h>

int main(int argc, char **argv)
{
    if (argc < 3)
        return 2;
    fdk_image img;
    if (fdk_image_load(argv[1], &img) != 0) {
        fprintf(stderr, "exif_dump: %s\n", fdk_last_error());
        return 1;
    }
    FILE *out = fopen(argv[2], "wb");
    if (!out)
        return 1;
    fprintf(out, "%d %d\n", img.w, img.h);
    for (int i = 0; i < img.w * img.h; i++) {
        unsigned char rgb[3] = { fdk_color_r(img.pixels[i]), fdk_color_g(img.pixels[i]),
                                 fdk_color_b(img.pixels[i]) };
        fwrite(rgb, 1, 3, out);
    }
    fclose(out);
    fdk_image_free(&img);
    return 0;
}
