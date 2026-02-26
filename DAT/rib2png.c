/*
 * rib2png - Convert Skyworker (1994) .RAW (RIB format) images to PNG
 *
 * RIB format:
 *   Header: "RIB\0" (4 bytes) + uint16_le uncompressed_size + uint16_le (0)
 *   Data: custom LZ-style compression, decompressed BACKWARDS
 *   Uncompressed data = VGA pixels (320x200) + VGA palette (256 * 3 bytes, 6-bit)
 *
 * Compression opcodes (read backward from end of compressed data):
 *   0x00-0x0F: RLE fill, count = (low_nibble + 4), next byte = fill value
 *   0x10-0x1F: RLE fill extended, count = (low_nibble<<8 | next_byte) + 20, then fill byte
 *   0x20-0x2F: Literal copy, count = (low_nibble + 1)
 *   0x30-0x3F: Literal copy extended, count = (low_nibble<<8 | next_byte) + 17
 *   0x40:      Literal copy, count = next_word (DEC SI;LODSW;INC SI)
 *   0x41:      Back-reference, offset = next_word, count = next_word (with DEC/INC SI)
 *   0x42:      Back-reference, offset = next_word (DEC SI;LODSW), count = peek[SI+1] + 17
 *   0x43-0x4F: Back-reference, count = (low_nibble + 1), offset from next 2 bytes
 *   0x50-0x5F: Back-reference, offset from cmd + next byte, count = byte_after + 14
 *   0x60-0xFF: Back-reference, offset from cmd + next byte, count = (high_nibble - 2)
 *
 * Requires libpng. Compile with:
 *   cc -O2 -o rib2png rib2png.c -lpng
 *
 * Usage:
 *   ./rib2png input.RAW [output.png]
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <png.h>

#define WIDTH 320
#define HEIGHT 200
#define PIXELS (WIDTH * HEIGHT)
#define PALETTE_SIZE 768
#define MAX_UNCOMPRESSED 65536

static uint8_t *compressed;
static int src_pos;

static uint8_t src_read_byte(void)
{
    if (src_pos < 0) return 0;
    return compressed[src_pos--];
}

static int decompress_rib(const uint8_t *filedata, size_t filesize,
                          uint8_t *output, int uncompressed_size)
{
    int comp_size = (int)filesize - 8;
    if (comp_size <= 0) return -1;

    compressed = (uint8_t *)filedata + 8;
    src_pos = comp_size - 1;
    int dst_pos = uncompressed_size - 1;

    while (dst_pos >= 0 && src_pos >= 0) {
        uint8_t cmd = src_read_byte();
        int hn = (cmd >> 4) & 0x0F;
        int ln = cmd & 0x0F;
        int count, offset, src_ref, fill;
        uint8_t bh, bl;
        int hi, lo;

        if (cmd >= 0x80 || hn >= 6) {
            /* Back-reference, 2 bytes: count = high_nibble - 2 */
            count = hn - 2;
            bl = src_read_byte();
            offset = (ln << 8) | bl;
            src_ref = dst_pos + offset + 2;
            for (int i = 0; i < count && dst_pos >= 0; i++) {
                output[dst_pos] = (src_ref < uncompressed_size) ? output[src_ref] : 0;
                dst_pos--;
                src_ref--;
            }
        } else if (hn == 5) {
            /* Back-reference, 3 bytes: count = third_byte + 14 */
            uint8_t n1 = src_read_byte();
            uint8_t n2 = src_read_byte();
            count = n2 + 14;
            offset = (ln << 8) | n1;
            src_ref = dst_pos + offset + 2;
            for (int i = 0; i < count && dst_pos >= 0; i++) {
                output[dst_pos] = (src_ref < uncompressed_size) ? output[src_ref] : 0;
                dst_pos--;
                src_ref--;
            }
        } else if (hn == 4) {
            if (cmd < 0x41) {
                /* 0x40: Literal copy, word count (DEC SI; LODSW; INC SI) */
                if (src_pos < 1) break;
                hi = compressed[src_pos];
                lo = compressed[src_pos - 1];
                count = lo | (hi << 8);
                src_pos -= 2;
                for (int i = 0; i < count && dst_pos >= 0 && src_pos >= 0; i++) {
                    output[dst_pos--] = compressed[src_pos--];
                }
            } else if (cmd == 0x41) {
                /* Back-reference: DEC SI; LODSW -> offset; LODSW -> count; INC SI */
                if (src_pos < 1) break;
                hi = compressed[src_pos];
                lo = compressed[src_pos - 1];
                int bx_val = lo | (hi << 8);
                src_pos -= 3;
                if (src_pos < 0) break;
                lo = compressed[src_pos];
                hi = compressed[src_pos + 1];
                count = lo | (hi << 8);
                src_pos -= 2;
                src_pos += 1; /* INC SI */
                offset = bx_val;
                src_ref = dst_pos + offset;
                for (int i = 0; i < count && dst_pos >= 0; i++) {
                    output[dst_pos] = (src_ref < uncompressed_size) ? output[src_ref] : 0;
                    dst_pos--;
                    src_ref--;
                }
            } else if (cmd == 0x42) {
                /* Back-reference: DEC SI; LODSW -> offset; count = peek[SI+1] + 17 */
                if (src_pos < 1) break;
                hi = compressed[src_pos];
                lo = compressed[src_pos - 1];
                int bx_val = lo | (hi << 8);
                src_pos -= 3;
                count = (src_pos + 1 < comp_size) ? compressed[src_pos + 1] : 0;
                count += 0x11;
                offset = bx_val;
                src_ref = dst_pos + offset;
                for (int i = 0; i < count && dst_pos >= 0; i++) {
                    output[dst_pos] = (src_ref < uncompressed_size) ? output[src_ref] : 0;
                    dst_pos--;
                    src_ref--;
                }
            } else {
                /* 0x43-0x4F: Back-reference, count = low_nibble + 1 */
                count = ln + 1;
                bh = src_read_byte();
                bl = src_read_byte();
                offset = (bh << 8) | bl;
                src_ref = dst_pos + offset;
                for (int i = 0; i < count && dst_pos >= 0; i++) {
                    output[dst_pos] = (src_ref < uncompressed_size) ? output[src_ref] : 0;
                    dst_pos--;
                    src_ref--;
                }
            }
        } else if (hn == 3) {
            /* Literal copy extended: count = (low_nibble<<8 | next_byte) + 17 */
            uint8_t nb = src_read_byte();
            count = (ln << 8 | nb) + 0x11;
            for (int i = 0; i < count && dst_pos >= 0 && src_pos >= 0; i++) {
                output[dst_pos--] = compressed[src_pos--];
            }
        } else if (hn == 2) {
            /* Literal copy: count = low_nibble + 1 */
            count = ln + 1;
            for (int i = 0; i < count && dst_pos >= 0 && src_pos >= 0; i++) {
                output[dst_pos--] = compressed[src_pos--];
            }
        } else if (hn == 1) {
            /* RLE fill extended: count = (low_nibble<<8 | next_byte) + 20 */
            uint8_t nb = src_read_byte();
            count = (ln << 8 | nb) + 0x14;
            fill = src_read_byte();
            for (int i = 0; i < count && dst_pos >= 0; i++) {
                output[dst_pos--] = (uint8_t)fill;
            }
        } else {
            /* 0x00-0x0F: RLE fill: count = low_nibble + 4 */
            count = ln + 4;
            fill = src_read_byte();
            for (int i = 0; i < count && dst_pos >= 0; i++) {
                output[dst_pos--] = (uint8_t)fill;
            }
        }
    }

    return 0;
}

static int write_png(const char *filename, const uint8_t *pixels,
                     const uint8_t *vga_palette)
{
    FILE *fp = fopen(filename, "wb");
    if (!fp) {
        fprintf(stderr, "Error: cannot create %s\n", filename);
        return -1;
    }

    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING,
                                              NULL, NULL, NULL);
    if (!png) { fclose(fp); return -1; }

    png_infop info = png_create_info_struct(png);
    if (!info) { png_destroy_write_struct(&png, NULL); fclose(fp); return -1; }

    if (setjmp(png_jmpbuf(png))) {
        png_destroy_write_struct(&png, &info);
        fclose(fp);
        return -1;
    }

    png_init_io(png, fp);

    png_set_IHDR(png, info, WIDTH, HEIGHT, 8,
                 PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE,
                 PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);

    png_write_info(png, info);

    /* Convert indexed pixels + VGA 6-bit palette to RGB rows */
    uint8_t *row = malloc(WIDTH * 3);
    if (!row) { png_destroy_write_struct(&png, &info); fclose(fp); return -1; }

    for (int y = 0; y < HEIGHT; y++) {
        for (int x = 0; x < WIDTH; x++) {
            uint8_t idx = pixels[y * WIDTH + x];
            int r = vga_palette[idx * 3 + 0] * 4;
            int g = vga_palette[idx * 3 + 1] * 4;
            int b = vga_palette[idx * 3 + 2] * 4;
            row[x * 3 + 0] = (r > 255) ? 255 : (uint8_t)r;
            row[x * 3 + 1] = (g > 255) ? 255 : (uint8_t)g;
            row[x * 3 + 2] = (b > 255) ? 255 : (uint8_t)b;
        }
        png_write_row(png, row);
    }

    png_write_end(png, NULL);
    png_destroy_write_struct(&png, &info);
    free(row);
    fclose(fp);
    return 0;
}

int main(int argc, char *argv[])
{
    if (argc < 2) {
        fprintf(stderr, "Usage: %s input.RAW [output.png]\n", argv[0]);
        return 1;
    }

    const char *infile = argv[1];
    char outfile[512];
    if (argc >= 3) {
        snprintf(outfile, sizeof(outfile), "%s", argv[2]);
    } else {
        /* Replace .RAW with .png */
        snprintf(outfile, sizeof(outfile), "%s", infile);
        char *dot = strrchr(outfile, '.');
        if (dot) strcpy(dot, ".png");
        else strcat(outfile, ".png");
    }

    /* Read input file */
    FILE *fp = fopen(infile, "rb");
    if (!fp) {
        fprintf(stderr, "Error: cannot open %s\n", infile);
        return 1;
    }
    fseek(fp, 0, SEEK_END);
    long filesize = ftell(fp);
    fseek(fp, 0, SEEK_SET);

    uint8_t *filedata = malloc(filesize);
    if (!filedata) { fclose(fp); return 1; }
    fread(filedata, 1, filesize, fp);
    fclose(fp);

    /* Verify magic */
    if (filesize < 8 || memcmp(filedata, "RIB", 3) != 0) {
        fprintf(stderr, "Error: %s is not a RIB file\n", infile);
        free(filedata);
        return 1;
    }

    uint16_t uncompressed_size = filedata[4] | (filedata[5] << 8);
    if (uncompressed_size < PIXELS + PALETTE_SIZE) {
        fprintf(stderr, "Error: uncompressed size %u too small (need %d)\n",
                uncompressed_size, PIXELS + PALETTE_SIZE);
        free(filedata);
        return 1;
    }

    /* Decompress */
    uint8_t *output = calloc(1, uncompressed_size);
    if (!output) { free(filedata); return 1; }

    if (decompress_rib(filedata, filesize, output, uncompressed_size) != 0) {
        fprintf(stderr, "Error: decompression failed\n");
        free(output);
        free(filedata);
        return 1;
    }

    /* Split into pixels and palette */
    uint8_t *pixels = output;
    uint8_t *palette = output + PIXELS;

    /* Write PNG */
    if (write_png(outfile, pixels, palette) != 0) {
        fprintf(stderr, "Error: failed to write %s\n", outfile);
        free(output);
        free(filedata);
        return 1;
    }

    printf("%s -> %s (%dx%d)\n", infile, outfile, WIDTH, HEIGHT);

    free(output);
    free(filedata);
    return 0;
}
