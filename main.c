// Switch Info — page 1: system info, page 2: buttons/sticks/gyro test
// Controls: L+R = switch page, + and - together = exit
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <unistd.h>
#include <sys/statvfs.h>
#include <switch.h>

#define NA INT32_MIN

static bool ok_ts, ok_tc, ok_clk, ok_psm, ok_set, ok_fan, clk_new;
static ClkrstSession sCpu, sGpu, sMem;
static FanController fanCtl;
static SetSysProductModel g_model = SetSysProductModel_Invalid;
static char g_fw[32] = "?";

// cached samples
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

static void bar(float v, int w) {
    if (v > 1) v = 1;
    if (v < -1) v = -1;
    int c = w / 2;
    int p = c + (int)lroundf(v * c);
    putchar('[');
    for (int i = 0; i <= w; i++) putchar(i == p ? '#' : (i == c ? '|' : '-'));
    putchar(']');
}

static const char* model_name(void) {
    switch (g_model) {
        case SetSysProductModel_Nx: return "Switch (Erista)";
        case SetSysProductModel_Copper: return "Switch (Erista, proto)";
        case SetSysProductModel_Iowa: return "Switch (Mariko v2)";
        case SetSysProductModel_Hoag: return "Switch Lite";
        case SetSysProductModel_Calcio: return "Switch (Calcio)";
        case SetSysProductModel_Aula: return "Switch OLED";
        default: return "unknown";
    }
}

static const char* chg_name(PsmChargerType c) {
    switch (c) {
        case PsmChargerType_Unconnected: return "not charging";
        case PsmChargerType_EnoughPower: return "charging (enough power)";
        case PsmChargerType_LowPower: return "charging (low power)";
        case PsmChargerType_NotSupported: return "unsupported charger";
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
