// Switch Info (graphical) - page 1: system, page 2: controller test
// L+R = switch page, + and - together = exit
// /switch/fan.txt enables fan reading, /switch/noclk.txt disables clocks
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <ctype.h>
#include <math.h>
#include <unistd.h>
#include <sys/statvfs.h>
#include <switch.h>

#define W 1280
#define H 720
#define NA INT32_MIN
#define RGB(r,g,b) ((u32)(r) | ((u32)(g) << 8) | ((u32)(b) << 16) | 0xFF000000u)

#define C_BG   RGB(18,22,28)
#define C_HDR  RGB(13,16,21)
#define C_CARD RGB(28,34,43)
#define C_BAR  RGB(46,54,66)
#define C_TXT  RGB(230,235,241)
#define C_DIM  RGB(139,150,163)
#define C_ACC  RGB(76,201,240)
#define C_GRN  RGB(95,211,141)
#define C_YEL  RGB(242,193,78)
#define C_RED  RGB(239,91,91)
#define C_DARK RGB(12,15,20)

static bool ok_ts, ok_tc, ok_clk, ok_psm, ok_set, ok_fan, clk_new;
static int st_ts, st_tc, st_clk, st_psm, st_set, st_fan; // 0 off, 1 ok, 2 failed
static ClkrstSession sCpu, sGpu, sMem;
static FanController fanCtl;
static SetSysProductModel g_model = SetSysProductModel_Invalid;
static char g_fw[32] = "?";

static s32 t_soc = NA, t_pcb = NA, t_skin = NA;
static u32 f_cpu, f_gpu, f_mem;
static u32 bat_pct;
static double bat_raw = -1;
static PsmChargerType chg = PsmChargerType_Unconnected;
static float fan_lvl = -1;
static double sd_free_gb, sd_total_gb;
static u64 mem_total, mem_used;
static double watts_est = NAN;
static u64 est_t0;
static double est_raw0 = -1;
static PsmChargerType est_chg;

static FILE* g_log;
static bool g_first = true;
static void L(const char* m) {
    if (!g_log) g_log = fopen("sdmc:/switch/switchinfo_log.txt", "a");
    if (g_log) { fprintf(g_log, "%s\n", m); fflush(g_log); fsync(fileno(g_log)); }
}
#define STEP(m) do { if (g_first) L(m); } while (0)
static bool flag(const char* name) {
    char p[96];
    snprintf(p, sizeof(p), "sdmc:/switch/%s", name);
    FILE* f = fopen(p, "r");
    if (f) { fclose(f); return true; }
    return false;
}

static HidSixAxisSensorHandle hHand, hDual[2], hFull, hLeft, hRight;

/* ---------- drawing ---------- */
static u32* g_fb;
static u32 g_stride;

static void rect(int x, int y, int w, int h, u32 c) {
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + w > W ? W : x + w, y1 = y + h > H ? H : y + h;
    for (int j = y0; j < y1; j++) {
        u32* row = g_fb + (size_t)j * g_stride;
        for (int i = x0; i < x1; i++) row[i] = c;
    }
}
static void disc(int cx, int cy, int r, u32 c) {
    for (int dy = -r; dy <= r; dy++)
        for (int dx = -r; dx <= r; dx++)
            if (dx * dx + dy * dy <= r * r) rect(cx + dx, cy + dy, 1, 1, c);
}
static void ring(int cx, int cy, int r, int t, u32 c) {
    int ri = (r - t) * (r - t);
    for (int dy = -r; dy <= r; dy++)
        for (int dx = -r; dx <= r; dx++) {
            int d = dx * dx + dy * dy;
            if (d <= r * r && d >= ri) rect(cx + dx, cy + dy, 1, 1, c);
        }
}

static const char GL_CHARS[] = " 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ.:%/-+()~,[]#=_?!<>";
static const u8 GL[][7] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E},
    {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E},
    {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F},
    {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E},
    {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02},
    {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E},
    {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E},
    {0x1F,0x01,0x02,0x04,0x08,0x08,0x08},
    {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E},
    {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C},
    {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11},
    {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E},
    {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E},
    {0x1E,0x11,0x11,0x11,0x11,0x11,0x1E},
    {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F},
    {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10},
    {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F},
    {0x11,0x11,0x11,0x1F,0x11,0x11,0x11},
    {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E},
    {0x07,0x02,0x02,0x02,0x02,0x12,0x0C},
    {0x11,0x12,0x14,0x18,0x14,0x12,0x11},
    {0x10,0x10,0x10,0x10,0x10,0x10,0x1F},
    {0x11,0x1B,0x15,0x15,0x11,0x11,0x11},
    {0x11,0x11,0x19,0x15,0x13,0x11,0x11},
    {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E},
    {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10},
    {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D},
    {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11},
    {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E},
    {0x1F,0x04,0x04,0x04,0x04,0x04,0x04},
    {0x11,0x11,0x11,0x11,0x11,0x11,0x0E},
    {0x11,0x11,0x11,0x11,0x11,0x0A,0x04},
    {0x11,0x11,0x11,0x15,0x15,0x1B,0x11},
    {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11},
    {0x11,0x11,0x0A,0x04,0x04,0x04,0x04},
    {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F},
    {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C},
    {0x00,0x0C,0x0C,0x00,0x0C,0x0C,0x00},
    {0x18,0x19,0x02,0x04,0x08,0x13,0x03},
    {0x01,0x01,0x02,0x04,0x08,0x10,0x10},
    {0x00,0x00,0x00,0x1F,0x00,0x00,0x00},
    {0x00,0x04,0x04,0x1F,0x04,0x04,0x00},
    {0x02,0x04,0x08,0x08,0x08,0x04,0x02},
    {0x08,0x04,0x02,0x02,0x02,0x04,0x08},
    {0x00,0x00,0x08,0x15,0x02,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x0C,0x04,0x08},
    {0x0E,0x08,0x08,0x08,0x08,0x08,0x0E},
    {0x0E,0x02,0x02,0x02,0x02,0x02,0x0E},
    {0x0A,0x0A,0x1F,0x0A,0x1F,0x0A,0x0A},
    {0x00,0x00,0x1F,0x00,0x1F,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x00,0x1F},
    {0x0E,0x11,0x01,0x02,0x04,0x00,0x04},
    {0x04,0x04,0x04,0x04,0x04,0x00,0x04},
    {0x02,0x04,0x08,0x10,0x08,0x04,0x02},
    {0x08,0x04,0x02,0x01,0x02,0x04,0x08},
};

static int tw(const char* s, int sc) { return (int)strlen(s) * 6 * sc - sc; }

static void text(int x, int y, int s, u32 col, const char* str) {
    for (; *str; str++, x += 6 * s) {
        int c = toupper((unsigned char)*str);
        const char* p = strchr(GL_CHARS, c);
        int idx = p ? (int)(p - GL_CHARS) : 0;
        for (int r = 0; r < 7; r++) {
            u8 bits = GL[idx][r];
            for (int k = 0; k < 5; k++)
                if (bits & (0x10 >> k)) rect(x + k * s, y + r * s, s, s, col);
        }
    }
}

static void card(int x, int y, int w, int h, const char* title) {
    rect(x, y, w, h, C_CARD);
    text(x + 16, y + 14, 2, C_ACC, title);
    rect(x + 16, y + 38, w - 32, 2, C_BAR);
}

static void row_bar(int x, int y, int w, const char* label, const char* val, double frac, u32 col) {
    if (frac < 0) frac = 0;
    if (frac > 1) frac = 1;
    text(x, y, 2, C_DIM, label);
    text(x + w - tw(val, 2), y, 2, C_TXT, val);
    rect(x, y + 22, w, 12, C_BAR);
    rect(x, y + 22, (int)(w * frac), 12, col);
}

static void kv(int x, int y, int w, const char* label, const char* val) {
    text(x, y, 2, C_DIM, label);
    text(x + w - tw(val, 2), y, 2, C_TXT, val);
}

static void cbar(int x, int y, int w, int h, float v, u32 col) {
    if (v > 1) v = 1;
    if (v < -1) v = -1;
    rect(x, y, w, h, C_BAR);
    int c = w / 2;
    int len = (int)(fabsf(v) * c);
    if (v >= 0) rect(x + c, y, len, h, col);
    else rect(x + c - len, y, len, h, col);
    rect(x + c - 1, y - 3, 2, h + 6, C_DIM);
}

static u32 heat(double c) { return c < 50 ? C_GRN : (c < 65 ? C_YEL : C_RED); }

/* ---------- data ---------- */
static const char* model_name(void) {
    switch (g_model) {
        case SetSysProductModel_Nx: return "Switch (Erista)";
        case SetSysProductModel_Copper: return "Switch proto";
        case SetSysProductModel_Iowa: return "Switch (Mariko)";
        case SetSysProductModel_Hoag: return "Switch Lite";
        case SetSysProductModel_Calcio: return "Switch (Calcio)";
        case SetSysProductModel_Aula: return "Switch OLED";
        default: return "unknown";
    }
}

static const char* chg_name(PsmChargerType c) {
    switch (c) {
        case PsmChargerType_Unconnected: return "not charging";
        case PsmChargerType_EnoughPower: return "charging";
        case PsmChargerType_LowPower: return "low power";
        case PsmChargerType_NotSupported: return "unsupported";
        default: return "?";
    }
}

static u32 get_clk(PcvModule pm, PcvModuleId id, ClkrstSession* s) {
    u32 hz = 0;
    if (!ok_clk) return 0;
    if (clk_new) clkrstGetClockRate(s, &hz);
    else pcvGetClockRate(pm, &hz);
    (void)id;
    return hz;
}

static void sample_system(void) {
    s32 v;
    STEP("sample: temps");
    if (ok_ts) {
        t_soc = R_SUCCEEDED(tsGetTemperatureMilliC(TsLocation_Internal, &v)) ? v : NA;
        t_pcb = R_SUCCEEDED(tsGetTemperatureMilliC(TsLocation_External, &v)) ? v : NA;
    }
    if (ok_tc) t_skin = R_SUCCEEDED(tcGetSkinTemperatureMilliC(&v)) ? v : NA;

    STEP("sample: clocks");
    f_cpu = get_clk(PcvModule_CpuBus, PcvModuleId_CpuBus, &sCpu);
    f_gpu = get_clk(PcvModule_GPU, PcvModuleId_GPU, &sGpu);
    f_mem = get_clk(PcvModule_EMC, PcvModuleId_EMC, &sMem);

    STEP("sample: battery");
    if (ok_psm) {
        psmGetBatteryChargePercentage(&bat_pct);
        psmGetChargerType(&chg);
        double r;
        if (R_SUCCEEDED(psmGetRawBatteryChargePercentage(&r))) bat_raw = r;
    }
    STEP("sample: fan");
    if (ok_fan) {
        float f;
        fan_lvl = R_SUCCEEDED(fanControllerGetRotationSpeedLevel(&fanCtl, &f)) ? f : -1;
    }

    STEP("sample: sd+mem");
    struct statvfs sv;
    if (statvfs("sdmc:/", &sv) == 0) {
        sd_free_gb = (double)sv.f_bsize * sv.f_bavail / 1073741824.0;
        sd_total_gb = (double)sv.f_frsize * sv.f_blocks / 1073741824.0;
    }
    svcGetInfo(&mem_total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&mem_used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);

    u64 now = armGetSystemTick();
    if (est_raw0 < 0 || chg != est_chg) {
        est_raw0 = bat_raw; est_t0 = now; est_chg = chg; watts_est = NAN;
    } else if (bat_raw >= 0) {
        double dt = (double)(now - est_t0) / (double)armGetSystemTickFreq();
        double d = bat_raw - est_raw0;
        double cap_wh = (g_model == SetSysProductModel_Hoag) ? 13.0 : 16.0;
        if (dt >= 60.0 && fabs(d) >= 0.05)
            watts_est = d / 100.0 * cap_wh * 3600.0 / dt;
    }
}

/* ---------- pages ---------- */
static void svc(int x, int y, int w, const char* name, int st) {
    u32 col = st == 1 ? C_GRN : (st == 2 ? C_RED : C_DIM);
    const char* s = st == 1 ? "OK" : (st == 2 ? "FAILED" : "OFF");
    disc(x + 8, y + 7, 7, col);
    text(x + 28, y, 2, C_TXT, name);
    text(x + w - tw(s, 2), y, 2, col, s);
}

static void draw_page1(void) {
    char b[96], b2[96];
    // device
    card(24, 80, 400, 250, "DEVICE");
    int ix = 40, iw = 368;
    kv(ix, 134, iw, "MODEL", model_name());
    kv(ix, 168, iw, "FIRMWARE", g_fw);
    snprintf(b, sizeof(b), "%u.%u.%u", HOSVER_MAJOR(hosversionGet()), HOSVER_MINOR(hosversionGet()), HOSVER_MICRO(hosversionGet()));
    kv(ix, 202, iw, "HOS", b);
    kv(ix, 236, iw, "MODE", appletGetOperationMode() == AppletOperationMode_Handheld ? "Handheld" : "Docked");
    double up = (double)armGetSystemTick() / (double)armGetSystemTickFreq();
    snprintf(b, sizeof(b), "%02d:%02d:%02d", (int)(up / 3600), (int)fmod(up / 60, 60), (int)fmod(up, 60));
    kv(ix, 270, iw, "UPTIME", b);

    // services
    card(24, 346, 400, 334, "SERVICES");
    svc(ix, 400, iw, "SETSYS", st_set);
    svc(ix, 436, iw, "BATTERY PSM", st_psm);
    svc(ix, 472, iw, "TEMP TS", st_ts);
    svc(ix, 508, iw, "SKIN TC", st_tc);
    svc(ix, 544, iw, "CLOCKS", st_clk);
    svc(ix, 580, iw, "FAN", st_fan);
    text(ix, 630, 2, C_DIM, "FAN.TXT ENABLES FAN");

    // temperatures
    int mx = 456, mw = 368;
    card(440, 80, 400, 300, "TEMPERATURES");
    const char* tn[3] = {"SOC", "PCB", "SKIN"};
    s32 tv[3] = {t_soc, t_pcb, t_skin};
    for (int i = 0; i < 3; i++) {
        if (tv[i] != NA) {
            snprintf(b, sizeof(b), "%.1f C", tv[i] / 1000.0);
            row_bar(mx, 134 + i * 56, mw, tn[i], b, tv[i] / 1000.0 / 90.0, heat(tv[i] / 1000.0));
        } else row_bar(mx, 134 + i * 56, mw, tn[i], "N/A", 0, C_DIM);
    }
    if (fan_lvl >= 0) {
        snprintf(b, sizeof(b), "%.0f %%", fan_lvl * 100.0f);
        row_bar(mx, 302, mw, "FAN", b, fan_lvl, C_ACC);
    } else row_bar(mx, 302, mw, "FAN", "OFF", 0, C_DIM);

    // power
    card(440, 396, 400, 284, "POWER");
    snprintf(b, sizeof(b), "%u%%", bat_pct);
    text(mx, 448, 6, C_TXT, b);
    bool charging = (chg == PsmChargerType_EnoughPower || chg == PsmChargerType_LowPower);
    u32 bc = charging ? C_ACC : (bat_pct > 30 ? C_GRN : (bat_pct > 15 ? C_YEL : C_RED));
    rect(mx, 506, mw, 28, C_BAR);
    rect(mx, 506, (int)(mw * (bat_pct > 100 ? 100 : bat_pct) / 100.0), 28, bc);
    kv(mx, 552, mw, "CHARGER", chg_name(chg));
    if (isnan(watts_est)) snprintf(b, sizeof(b), "measuring...");
    else snprintf(b, sizeof(b), "~%.1f W %s", fabs(watts_est), watts_est >= 0 ? "in" : "out");
    kv(mx, 588, mw, "POWER (EST)", b);
    snprintf(b, sizeof(b), "%.1f %%", bat_raw);
    kv(mx, 624, mw, "RAW CHARGE", b);

    // clocks
    int rx = 872, rw = 368;
    card(856, 80, 400, 300, "CLOCKS");
    const char* cn[3] = {"CPU", "GPU", "RAM"};
    u32 cv[3] = {f_cpu, f_gpu, f_mem};
    double cmax[3] = {1785e6, 1267e6, 1600e6};
    for (int i = 0; i < 3; i++) {
        if (ok_clk) {
            snprintf(b, sizeof(b), "%.0f MHz", cv[i] / 1e6);
            row_bar(rx, 134 + i * 56, rw, cn[i], b, cv[i] / cmax[i], C_ACC);
        } else row_bar(rx, 134 + i * 56, rw, cn[i], "N/A", 0, C_DIM);
    }

    // memory
    card(856, 396, 400, 284, "MEMORY AND STORAGE");
    snprintf(b, sizeof(b), "%.0f / %.0f MB", mem_used / 1048576.0, mem_total / 1048576.0);
    row_bar(rx, 450, rw, "APP RAM", b, mem_total ? (double)mem_used / (double)mem_total : 0, C_ACC);
    snprintf(b, sizeof(b), "%.1f GB free", sd_free_gb);
    double used = sd_total_gb > 0 ? 1.0 - sd_free_gb / sd_total_gb : 0;
    row_bar(rx, 506, rw, "SD CARD", b, used, used > 0.9 ? C_RED : C_GRN);
    snprintf(b2, sizeof(b2), "%.1f GB", sd_total_gb);
    kv(rx, 562, rw, "SD TOTAL", b2);
}

static void btn(int x, int y, int w, int h, const char* lab, bool on) {
    rect(x, y, w, h, on ? C_ACC : C_BAR);
    text(x + (w - tw(lab, 2)) / 2, y + (h - 14) / 2, 2, on ? C_DARK : C_DIM, lab);
}

static void stick(int cx, int cy, int r, HidAnalogStickState s, bool pressed) {
    disc(cx, cy, r, C_BAR);
    ring(cx, cy, r, 3, pressed ? C_ACC : C_DIM);
    int dx = (int)(s.x / 32767.0 * (r - 14));
    int dy = -(int)(s.y / 32767.0 * (r - 14));
    disc(cx + dx, cy + dy, 14, pressed ? C_ACC : C_TXT);
}

static void motion_block(int x, int y, int w, const char* title, HidSixAxisSensorHandle h) {
    char b[48];
    text(x, y, 2, C_TXT, title);
    HidSixAxisSensorState s;
    if (hidGetSixAxisSensorStates(h, &s, 1) < 1) { text(x, y + 30, 2, C_DIM, "NO DATA"); return; }
    const char* ln[6] = {"GYRO X", "GYRO Y", "GYRO Z", "ACC X", "ACC Y", "ACC Z"};
    float val[6] = {s.angular_velocity.x, s.angular_velocity.y, s.angular_velocity.z,
                    s.acceleration.x, s.acceleration.y, s.acceleration.z};
    for (int i = 0; i < 6; i++) {
        int ry = y + 30 + i * 34;
        text(x, ry, 2, C_DIM, ln[i]);
        float n = i < 3 ? val[i] / 2.0f : val[i] / 2.0f;
        cbar(x + 90, ry, w - 190, 18, n, i < 3 ? C_ACC : C_GRN);
        snprintf(b, sizeof(b), "%.2f", val[i]);
        text(x + w - tw(b, 2), ry, 2, C_TXT, b);
    }
}

static void draw_page2(PadState* pad) {
    char b[64];
    u64 held = padGetButtons(pad);
    u32 style = padGetStyleSet(pad);

    card(24, 80, 600, 600, "BUTTONS AND STICKS");
    btn(40, 130, 120, 40, "ZL", held & HidNpadButton_ZL);
    btn(170, 130, 120, 40, "L", held & HidNpadButton_L);
    btn(358, 130, 120, 40, "R", held & HidNpadButton_R);
    btn(488, 130, 120, 40, "ZR", held & HidNpadButton_ZR);
    btn(250, 200, 60, 40, "-", held & HidNpadButton_Minus);
    btn(340, 200, 60, 40, "+", held & HidNpadButton_Plus);

    btn(102, 270, 56, 56, "UP", held & HidNpadButton_Up);
    btn(46, 326, 56, 56, "LT", held & HidNpadButton_Left);
    btn(158, 326, 56, 56, "RT", held & HidNpadButton_Right);
    btn(102, 382, 56, 56, "DN", held & HidNpadButton_Down);

    btn(498, 270, 56, 56, "X", held & HidNpadButton_X);
    btn(442, 326, 56, 56, "Y", held & HidNpadButton_Y);
    btn(554, 326, 56, 56, "A", held & HidNpadButton_A);
    btn(498, 382, 56, 56, "B", held & HidNpadButton_B);

    HidAnalogStickState l = padGetStickPos(pad, 0), r = padGetStickPos(pad, 1);
    stick(150, 560, 60, l, held & HidNpadButton_StickL);
    stick(474, 560, 60, r, held & HidNpadButton_StickR);
    snprintf(b, sizeof(b), "X %d Y %d", l.x, l.y);
    text(150 - tw(b, 2) / 2, 636, 2, C_DIM, b);
    snprintf(b, sizeof(b), "X %d Y %d", r.x, r.y);
    text(474 - tw(b, 2) / 2, 636, 2, C_DIM, b);

    card(640, 80, 616, 600, "MOTION SENSORS");
    int mx = 656, mw = 584;
    if (style & HidNpadStyleTag_NpadHandheld) motion_block(mx, 134, mw, "HANDHELD", hHand);
    else if (style & HidNpadStyleTag_NpadJoyDual) {
        motion_block(mx, 134, mw, "JOY-CON L", hDual[0]);
        motion_block(mx, 394, mw, "JOY-CON R", hDual[1]);
    }
    else if (style & HidNpadStyleTag_NpadFullKey) motion_block(mx, 134, mw, "PRO CONTROLLER", hFull);
    else if (style & HidNpadStyleTag_NpadJoyLeft) motion_block(mx, 134, mw, "JOY-CON L (SINGLE)", hLeft);
    else if (style & HidNpadStyleTag_NpadJoyRight) motion_block(mx, 134, mw, "JOY-CON R (SINGLE)", hRight);
    else text(mx, 134, 2, C_DIM, "NO CONTROLLER DETECTED");
}

static void draw_frame(int page, PadState* pad) {
    rect(0, 0, W, H, C_BG);
    rect(0, 0, W, 64, C_HDR);
    text(24, 18, 4, C_TXT, "SWITCH INFO");
    text(880, 24, 2, page == 0 ? C_ACC : C_DIM, "1 SYSTEM");
    text(1010, 24, 2, page == 1 ? C_ACC : C_DIM, "2 CONTROLLER");
    if (page == 0) rect(880, 54, 96, 4, C_ACC);
    else rect(1010, 54, 144, 4, C_ACC);
    if (page == 0) draw_page1(); else draw_page2(pad);
    text(24, 696, 2, C_DIM, "L+R: SWITCH PAGE     + AND -: EXIT");
}

int main(int argc, char* argv[]) {
    L("=== start (gui) ===");
    L("init setsys");
    ok_set = R_SUCCEEDED(setsysInitialize());
    st_set = ok_set ? 1 : 2;
    if (ok_set) {
        SetSysFirmwareVersion fw;
        if (R_SUCCEEDED(setsysGetFirmwareVersion(&fw))) snprintf(g_fw, sizeof(g_fw), "%s", fw.display_version);
        setsysGetProductModel(&g_model);
    }
    L("init psm");
    ok_psm = R_SUCCEEDED(psmInitialize());
    st_psm = ok_psm ? 1 : 2;
    L("init ts");
    ok_ts = R_SUCCEEDED(tsInitialize());
    st_ts = ok_ts ? 1 : 2;
    L("init tc");
    ok_tc = R_SUCCEEDED(tcInitialize());
    st_tc = ok_tc ? 1 : 2;

    if (!flag("fan.txt") || g_model == SetSysProductModel_Hoag) {
        L("fan skipped");
        st_fan = 0;
    } else {
        L("init fan");
        ok_fan = R_SUCCEEDED(fanInitialize()) && R_SUCCEEDED(fanOpenController(&fanCtl, 0x3D000001));
        st_fan = ok_fan ? 1 : 2;
    }
    if (flag("noclk.txt")) { L("clocks skipped"); st_clk = 0; }
    else if (hosversionAtLeast(8, 0, 0)) {
        L("init clkrst");
        clk_new = true;
        ok_clk = R_SUCCEEDED(clkrstInitialize());
        if (ok_clk) {
            clkrstOpenSession(&sCpu, PcvModuleId_CpuBus, 3);
            clkrstOpenSession(&sGpu, PcvModuleId_GPU, 3);
            clkrstOpenSession(&sMem, PcvModuleId_EMC, 3);
        }
        st_clk = ok_clk ? 1 : 2;
    } else {
        L("init pcv");
        ok_clk = R_SUCCEEDED(pcvInitialize());
        st_clk = ok_clk ? 1 : 2;
    }
    L("services done");

    L("init framebuffer");
    Framebuffer fb;
    framebufferCreate(&fb, nwindowGetDefault(), W, H, PIXEL_FORMAT_RGBA_8888, 2);
    framebufferMakeLinear(&fb);

    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);

    L("init sixaxis");
    hidGetSixAxisSensorHandles(&hHand, 1, HidNpadIdType_Handheld, HidNpadStyleTag_NpadHandheld);
    hidGetSixAxisSensorHandles(hDual, 2, HidNpadIdType_No1, HidNpadStyleTag_NpadJoyDual);
    hidGetSixAxisSensorHandles(&hFull, 1, HidNpadIdType_No1, HidNpadStyleTag_NpadFullKey);
    hidGetSixAxisSensorHandles(&hLeft, 1, HidNpadIdType_No1, HidNpadStyleTag_NpadJoyLeft);
    hidGetSixAxisSensorHandles(&hRight, 1, HidNpadIdType_No1, HidNpadStyleTag_NpadJoyRight);
    hidStartSixAxisSensor(hHand);
    hidStartSixAxisSensor(hDual[0]); hidStartSixAxisSensor(hDual[1]);
    hidStartSixAxisSensor(hFull);
    hidStartSixAxisSensor(hLeft); hidStartSixAxisSensor(hRight);

    int page = 0;
    unsigned frame = 0;
    L("first sample");
    sample_system();
    g_first = false;
    L("main loop");

    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 held = padGetButtons(&pad), down = padGetButtonsDown(&pad);
        if ((held & HidNpadButton_Plus) && (held & HidNpadButton_Minus)) break;
        if ((held & HidNpadButton_L) && (held & HidNpadButton_R) &&
            (down & (HidNpadButton_L | HidNpadButton_R)))
            page ^= 1;

        if (frame % 30 == 0) sample_system();
        frame++;

        u32 stride;
        g_fb = (u32*)framebufferBegin(&fb, &stride);
        g_stride = stride / sizeof(u32);
        draw_frame(page, &pad);
        framebufferEnd(&fb);
    }

    framebufferClose(&fb);
    hidStopSixAxisSensor(hHand);
    hidStopSixAxisSensor(hDual[0]); hidStopSixAxisSensor(hDual[1]);
    hidStopSixAxisSensor(hFull);
    hidStopSixAxisSensor(hLeft); hidStopSixAxisSensor(hRight);

    if (ok_fan) { fanControllerClose(&fanCtl); fanExit(); }
    if (ok_clk) {
        if (clk_new) { clkrstCloseSession(&sCpu); clkrstCloseSession(&sGpu); clkrstCloseSession(&sMem); clkrstExit(); }
        else pcvExit();
    }
    if (ok_set) setsysExit();
    if (ok_psm) psmExit();
    if (ok_tc) tcExit();
    if (ok_ts) tsExit();
    return 0;
}
