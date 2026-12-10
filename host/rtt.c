// SPDX-License-Identifier: CC0-1.0
// Round-trip latency over a vendor bulk pair: write N bytes, read N bytes back.
// usage: rtt [size] [count]
#include <libusb-1.0/libusb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e6 + t.tv_nsec / 1e3;
}

static int cmp(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

int main(int argc, char **argv)
{
    int size = argc > 1 ? atoi(argv[1]) : 8;
    int count = argc > 2 ? atoi(argv[2]) : 2000;
    libusb_context *ctx;
    libusb_init(&ctx);
    libusb_device_handle *h = libusb_open_device_with_vid_pid(ctx, 0x1d50, 0x6171);
    if (!h) { fprintf(stderr, "device 1d50:6171 not found or no permission\n"); return 1; }
    libusb_device *dev = libusb_get_device(h);
    static const char *sp[] = {"?", "low", "full", "high", "super", "super+"};
    int s = libusb_get_device_speed(dev);
    libusb_claim_interface(h, 0);

    unsigned char *tx = malloc(size), *rx = malloc(size + 512);
    for (int i = 0; i < size; i++) tx[i] = i;
    double *t = malloc(sizeof(double) * count);
    int got;
    for (int i = 0; i < count + 50; i++) {
        double t0 = now_us();
        if (libusb_bulk_transfer(h, 0x01, tx, size, &got, 1000)) { fprintf(stderr, "out failed\n"); return 1; }
        int total = 0;
        while (total < size) {
            if (libusb_bulk_transfer(h, 0x81, rx + total, size + 512 - total, &got, 1000)) { fprintf(stderr, "in failed\n"); return 1; }
            total += got;
        }
        if (i >= 50) t[i - 50] = now_us() - t0;
        if (memcmp(tx, rx, size)) { fprintf(stderr, "data mismatch\n"); return 1; }
    }
    qsort(t, count, sizeof(double), cmp);
    double sum = 0;
    for (int i = 0; i < count; i++) sum += t[i];
    printf("speed %-5s size %5d  avg %7.1f us  min %7.1f  p50 %7.1f  p99 %7.1f  max %7.1f\n",
           sp[s < 6 ? s : 0], size, sum / count, t[0], t[count / 2], t[count * 99 / 100], t[count - 1]);
    return 0;
}
