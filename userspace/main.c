// Compile: gcc tb_draw.c -o tb_draw $(pkg-config --cflags --libs libdrm)
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

int main(void) {
    int fd = open("/dev/dri/card1", O_RDWR | O_CLOEXEC); // Check your cardX!
    drmModeRes *res = drmModeGetResources(fd);
    drmModeConnector *conn = drmModeGetConnector(fd, res->connectors[0]);
    drmModeModeInfo mode = conn->modes[0]; // 2170x60 (note: panel is rotated 90 deg in hardware: 60x2170)

    // 1. Create dumb buffer
    struct drm_mode_create_dumb creq = { .width = mode.hdisplay, .height = mode.vdisplay, .bpp = 32 };
    drmIoctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &creq);

    uint32_t fb_id;
    drmModeAddFB(fd, mode.hdisplay, mode.vdisplay, 24, 32, creq.pitch, creq.handle, &fb_id);

    // 2. Map buffer to userspace memory
    struct drm_mode_map_dumb mreq = { .handle = creq.handle };
    drmIoctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &mreq);
    uint32_t *map = mmap(0, creq.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, mreq.offset);

    // 3. Draw arbitrary XRGB8888 pixels (e.g., solid cyan: 0x0000FFFF)
    for (uint32_t i = 0; i < (creq.size / 4); i++) {
        map[i] = 0x0000FFFF;
    }

    // 4. Push to Touch Bar
    uint32_t crtc_id = res->crtcs[0];
    drmModeSetCrtc(fd, crtc_id, fb_id, 0, 0, &conn->connector_id, 1, &mode);
    drmModeDirtyFB(fd, fb_id, NULL, 0); // Required for USB DRM (appletbdrm) to flush frame!

    pause(); // Keep alive so DRM master doesn't drop the framebuffer
    return 0;
}
