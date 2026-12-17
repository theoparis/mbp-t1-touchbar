#define _GNU_SOURCE
#include <cairo/cairo.h>
#include <dirent.h>
#include <fcntl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

// Auto-locate /dev/dri/cardX belonging to appletbdrm
static int open_touchbar_drm(void) {
  char path[128], buf[256];
  for (int i = 0; i < 8; i++) {
    snprintf(path, sizeof(path), "/sys/class/drm/card%d/device/uevent", i);
    FILE *f = fopen(path, "r");
    if (!f)
      continue;
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    buf[n] = '\0';
    fclose(f);
    if (strstr(buf, "appletbdrm")) {
      snprintf(path, sizeof(path), "/dev/dri/card%d", i);
      return open(path, O_RDWR | O_CLOEXEC);
    }
  }
  return -1;
}

// Auto-locate CPU temperature sensor in /sys/class/hwmon (coretemp / k10temp /
// acpitz)
static void find_cpu_temp_path(char *out, size_t out_sz) {
  out[0] = '\0';
  DIR *d = opendir("/sys/class/hwmon");
  if (!d)
    return;
  struct dirent *ent;
  char path[256], name[64];
  while ((ent = readdir(d))) {
    if (ent->d_name[0] == '.')
      continue;
    snprintf(path, sizeof(path), "/sys/class/hwmon/%s/name", ent->d_name);
    FILE *f = fopen(path, "r");
    if (!f)
      continue;
    if (fgets(name, sizeof(name), f)) {
      if (strstr(name, "coretemp") || strstr(name, "k10temp") ||
          strstr(name, "acpitz")) {
        snprintf(out, out_sz, "/sys/class/hwmon/%s/temp1_input", ent->d_name);
        fclose(f);
        break;
      }
    }
    fclose(f);
  }
  closedir(d);
}

static double read_cpu_usage(void) {
  static unsigned long long prev_total = 0, prev_idle = 0;
  FILE *f = fopen("/proc/stat", "r");
  if (!f)
    return 0.0;

  unsigned long long user, nice, sys, idle, iowait, irq, softirq, steal;
  if (fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", &user, &nice,
             &sys, &idle, &iowait, &irq, &softirq, &steal) != 8) {
    fclose(f);
    return 0.0;
  }
  fclose(f);

  unsigned long long idle_all = idle + iowait;
  unsigned long long total =
      idle_all + user + nice + sys + irq + softirq + steal;

  if (prev_total == 0) {
    prev_total = total;
    prev_idle = idle_all;
    return 0.0;
  }

  unsigned long long totald = total - prev_total;
  unsigned long long idled = idle_all - prev_idle;

  prev_total = total;
  prev_idle = idle_all;

  if (totald == 0)
    return 0.0;
  double usage = ((double)(totald - idled) / (double)totald) * 100.0;
  return usage < 0.0 ? 0.0 : (usage > 100.0 ? 100.0 : usage);
}

static void read_ram_usage(double *used_gb, double *total_gb, double *pct) {
  FILE *f = fopen("/proc/meminfo", "r");
  if (!f)
    return;
  char key[64];
  unsigned long val, mem_total = 0, mem_avail = 0;
  while (fscanf(f, "%63s %lu kB\n", key, &val) == 2) {
    if (strcmp(key, "MemTotal:") == 0)
      mem_total = val;
    else if (strcmp(key, "MemAvailable:") == 0)
      mem_avail = val;
  }
  fclose(f);
  if (mem_total > 0) {
    *total_gb = mem_total / 1048576.0;
    *used_gb = (mem_total - mem_avail) / 1048576.0;
    *pct = ((*used_gb) / (*total_gb)) * 100.0;
  }
}

static double read_temp_c(const char *path) {
  if (!path[0])
    return -1.0;
  FILE *f = fopen(path, "r");
  if (!f)
    return -1.0;
  long milli = 0;
  if (fscanf(f, "%ld", &milli) != 1)
    milli = -1000;
  fclose(f);
  return milli / 1000.0;
}

static int read_battery_pct(void) {
  FILE *f = fopen("/sys/class/power_supply/BAT0/capacity", "r");
  if (!f)
    return -1;
  int cap = -1;
  if (fscanf(f, "%d", &cap) != 1)
    cap = -1;
  fclose(f);
  return cap;
}

static void draw_card(cairo_t *cr, double x, double w, const char *label,
                      const char *val, double pct, double r, double g,
                      double b) {
  // Dark pill background
  double pad = 6.0, h = 60.0 - pad * 2, rad = 10.0;
  cairo_new_sub_path(cr);
  cairo_arc(cr, x + w - rad, pad + rad, rad, -M_PI / 2, 0);
  cairo_arc(cr, x + w - rad, pad + h - rad, rad, 0, M_PI / 2);
  cairo_arc(cr, x + rad, pad + h - rad, rad, M_PI / 2, M_PI);
  cairo_arc(cr, x + rad, pad + rad, rad, M_PI, 3 * M_PI / 2);
  cairo_close_path(cr);
  cairo_set_source_rgb(cr, 0.13, 0.14, 0.17);
  cairo_fill(cr);

  // Optional bottom progress bar inside pill
  if (pct >= 0.0) {
    if (pct > 100.0)
      pct = 100.0;
    cairo_set_source_rgba(cr, r, g, b, 0.85);
    cairo_rectangle(cr, x + 12, pad + h - 7, (w - 24) * (pct / 100.0), 4);
    cairo_fill(cr);
  }

  // Label (left)
  cairo_select_font_face(cr, "sans-serif", CAIRO_FONT_SLANT_NORMAL,
                         CAIRO_FONT_WEIGHT_BOLD);
  cairo_set_font_size(cr, 18.0);
  cairo_set_source_rgb(cr, 0.60, 0.65, 0.72);
  cairo_move_to(cr, x + 16, 35);
  cairo_show_text(cr, label);

  // Value (right-aligned)
  cairo_text_extents_t ext;
  cairo_set_font_size(cr, 22.0);
  cairo_text_extents(cr, val, &ext);
  cairo_set_source_rgb(cr, r, g, b);
  cairo_move_to(cr, x + w - ext.width - 18, 36);
  cairo_show_text(cr, val);
}

int main(void) {
  int drm_fd = open_touchbar_drm();
  if (drm_fd < 0) {
    perror("open_touchbar_drm");
    return 1;
  }

  drmModeRes *res = drmModeGetResources(drm_fd);
  drmModeConnector *conn = drmModeGetConnector(drm_fd, res->connectors[0]);
  drmModeModeInfo mode = conn->modes[0]; // Hardware: 60 x 2170

  struct drm_mode_create_dumb creq = {
      .width = mode.hdisplay, .height = mode.vdisplay, .bpp = 32};
  drmIoctl(drm_fd, DRM_IOCTL_MODE_CREATE_DUMB, &creq);

  uint32_t fb_id;
  drmModeAddFB(drm_fd, mode.hdisplay, mode.vdisplay, 24, 32, creq.pitch,
               creq.handle, &fb_id);

  struct drm_mode_map_dumb mreq = {.handle = creq.handle};
  drmIoctl(drm_fd, DRM_IOCTL_MODE_MAP_DUMB, &mreq);
  uint8_t *fb = mmap(0, creq.size, PROT_READ | PROT_WRITE, MAP_SHARED, drm_fd,
                     mreq.offset);

  drmModeSetCrtc(drm_fd, res->crtcs[0], fb_id, 0, 0, &conn->connector_id, 1,
                 &mode);

  // Wrap DRM buffer in Cairo surface and rotate into logical 2170x60 landscape
  cairo_surface_t *surf = cairo_image_surface_create_for_data(
      fb, CAIRO_FORMAT_ARGB32, mode.hdisplay, mode.vdisplay, creq.pitch);
  cairo_t *cr = cairo_create(surf);

  cairo_translate(cr, 60, 0);
  cairo_rotate(cr, M_PI / 2.0);

  char temp_path[256];
  find_cpu_temp_path(temp_path, sizeof(temp_path));
  read_cpu_usage(); // Prime delta counter

  while (1) {
    double cpu = read_cpu_usage();
    double ram_used = 0, ram_tot = 0, ram_pct = 0;
    read_ram_usage(&ram_used, &ram_tot, &ram_pct);
    double temp = read_temp_c(temp_path);
    int bat = read_battery_pct();

    time_t now = time(NULL);
    struct tm *tm_info = localtime(&now);
    char time_str[32], cpu_str[32], ram_str[48], temp_str[32], bat_str[32];

    strftime(time_str, sizeof(time_str), "%a %b %d  %H:%M:%S", tm_info);
    snprintf(cpu_str, sizeof(cpu_str), "%.1f%%", cpu);
    snprintf(ram_str, sizeof(ram_str), "%.1f / %.1fG", ram_used, ram_tot);
    if (temp >= 0)
      snprintf(temp_str, sizeof(temp_str), "%.0f°C", temp);
    else
      snprintf(temp_str, sizeof(temp_str), "N/A");
    if (bat >= 0)
      snprintf(bat_str, sizeof(bat_str), "%d%%", bat);
    else
      snprintf(bat_str, sizeof(bat_str), "AC");

    // Clear background
    cairo_set_source_rgb(cr, 0.04, 0.04, 0.05);
    cairo_paint(cr);

    // Color temp dynamically (green -> amber -> red)
    double tr = temp > 80 ? 0.95 : (temp > 65 ? 0.96 : 0.35);
    double tg = temp > 80 ? 0.30 : (temp > 65 ? 0.70 : 0.85);
    double tb = temp > 80 ? 0.30 : (temp > 65 ? 0.25 : 0.55);

    // 5 equal-ish cards spanning 2170px width
    draw_card(cr, 10, 410, "CPU", cpu_str, cpu, 0.38, 0.75, 0.98);
    draw_card(cr, 430, 420, "TEMP", temp_str, temp, tr, tg, tb);
    draw_card(cr, 860, 470, "RAM", ram_str, ram_pct, 0.68, 0.55, 0.96);
    draw_card(cr, 1340, 340, "BAT", bat_str, bat, 0.35, 0.85, 0.55);
    draw_card(cr, 1690, 470, "TIME", time_str, -1.0, 0.92, 0.94, 0.96);

    cairo_surface_flush(surf);
    drmModeDirtyFB(drm_fd, fb_id, NULL, 0);

    sleep(1);
  }
  return 0;
}
