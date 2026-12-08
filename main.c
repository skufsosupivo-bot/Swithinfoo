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
        sd_total_gb = (double)sv.f_frsize * sv.f_blocks / 1073741824.0;
    }
    svcGetInfo(&mem_total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&mem_used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);

    // rough power estimate from battery % change (resets when charger state changes)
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

static void draw_page1(void) {
    printf("\x1b[1;1H=== SWITCH INFO  [1/2] ===  (L+R: page, +&-: exit)\n\n");
    printf("Model:    %s\n", model_name());
    printf("Firmware: %s   HOS: %u.%u.%u\n", g_fw, HOSVER_MAJOR(hosversionGet()),
           HOSVER_MINOR(hosversionGet()), HOSVER_MICRO(hosversionGet()));
    printf("Mode:     %s\n", appletGetOperationMode() == AppletOperationMode_Handheld ? "Handheld" : "Docked");
    double up = (double)armGetSystemTick() / (double)armGetSystemTickFreq();
    printf("Uptime:   %02d:%02d:%02d\n\n", (int)(up / 3600), (int)fmod(up / 60, 60), (int)fmod(up, 60));

    printf("-- Temperatures --\n");
    if (t_soc != NA) printf("SoC:  %5.1f C\n", t_soc / 1000.0); else printf("SoC:  n/a\n");
    if (t_pcb != NA) printf("PCB:  %5.1f C\n", t_pcb / 1000.0); else printf("PCB:  n/a\n");
    if (t_skin != NA) printf("Skin: %5.1f C\n", t_skin / 1000.0); else printf("Skin: n/a\n");
    if (fan_lvl >= 0) printf("Fan:  %5.0f %%\n", fan_lvl * 100.0f); else printf("Fan:  n/a (Lite has none)\n");

    printf("\n-- Clocks --\n");
    printf("CPU: %7.1f MHz\n", f_cpu / 1e6);
    printf("GPU: %7.1f MHz\n", f_gpu / 1e6);
    printf("RAM: %7.1f MHz\n", f_mem / 1e6);

    printf("\n-- Power --\n");
    printf("Battery: %u %% (raw %.1f %%)\n", bat_pct, bat_raw);
    printf("Charger: %s\n", chg_name(chg));
    if (isnan(watts_est)) printf("Power:   measuring... (needs ~1 min)\n");
    else printf("Power:   ~%.1f W (%s, rough estimate)\n", fabs(watts_est), watts_est >= 0 ? "into battery" : "from battery");

    printf("\n-- Memory / Storage --\n");
    printf("App RAM: %.0f / %.0f MB\n", mem_used / 1048576.0, mem_total / 1048576.0);
    printf("SD card: %.1f GB free of %.1f GB\n", sd_free_gb, sd_total_gb);
}

static const struct { u64 mask; const char* name; } BTN[] = {
    {HidNpadButton_A, "A"}, {HidNpadButton_B, "B"}, {HidNpadButton_X, "X"}, {HidNpadButton_Y, "Y"},
    {HidNpadButton_L, "L"}, {HidNpadButton_R, "R"}, {HidNpadButton_ZL, "ZL"}, {HidNpadButton_ZR, "ZR"},
    {HidNpadButton_Plus, "+"}, {HidNpadButton_Minus, "-"},
    {HidNpadButton_Up, "Up"}, {HidNpadButton_Down, "Down"}, {HidNpadButton_Left, "Left"}, {HidNpadButton_Right, "Right"},
    {HidNpadButton_StickL, "L3"}, {HidNpadButton_StickR, "R3"},
};

static void print_gyro(const char* label, HidSixAxisSensorHandle h) {
    HidSixAxisSensorState s;
    printf("%s\n", label);
    if (hidGetSixAxisSensorStates(h, &s, 1) < 1) { printf("  no data\n"); return; }
    printf(" gyro X %7.2f ", s.angular_velocity.x); bar(s.angular_velocity.x, 20); putchar('\n');
    printf(" gyro Y %7.2f ", s.angular_velocity.y); bar(s.angular_velocity.y, 20); putchar('\n');
    printf(" gyro Z %7.2f ", s.angular_velocity.z); bar(s.angular_velocity.z, 20); putchar('\n');
    printf(" acc  X %7.2f ", s.acceleration.x); bar(s.acceleration.x / 2.0f, 20); putchar('\n');
    printf(" acc  Y %7.2f ", s.acceleration.y); bar(s.acceleration.y / 2.0f, 20); putchar('\n');
    printf(" acc  Z %7.2f ", s.acceleration.z); bar(s.acceleration.z / 2.0f, 20); putchar('\n');
}

static void draw_page2(PadState* pad) {
    u64 held = padGetButtons(pad);
    u32 style = padGetStyleSet(pad);
    printf("\x1b[1;1H=== CONTROLLER TEST [2/2] ===  (L+R: page, +&-: exit)\n\n");

    printf("Buttons:\n ");
    for (size_t i = 0; i < sizeof(BTN) / sizeof(BTN[0]); i++) {
        printf("%s%s ", (held & BTN[i].mask) ? "[#]" : "[ ]", BTN[i].name);
        if (i == 7) printf("\n ");
    }
    printf("\n\n");

    HidAnalogStickState l = padGetStickPos(pad, 0), r = padGetStickPos(pad, 1);
    printf("L stick %6d %6d ", l.x, l.y); bar(l.x / 32767.0f, 12); putchar('\n');
    printf("                      "); bar(l.y / 32767.0f, 12); putchar('\n');
    printf("R stick %6d %6d ", r.x, r.y); bar(r.x / 32767.0f, 12); putchar('\n');
    printf("                      "); bar(r.y / 32767.0f, 12); printf("\n\n");

    printf("-- Gyro / accelerometer --\n");
    if (style & HidNpadStyleTag_NpadHandheld) print_gyro("Handheld:", hHand);
    else if (style & HidNpadStyleTag_NpadJoyDual) { print_gyro("Joy-Con L:", hDual[0]); print_gyro("Joy-Con R:", hDual[1]); }
    else if (style & HidNpadStyleTag_NpadFullKey) print_gyro("Pro Controller:", hFull);
    else if (style & HidNpadStyleTag_NpadJoyLeft) print_gyro("Joy-Con L (single):", hLeft);
    else if (style & HidNpadStyleTag_NpadJoyRight) print_gyro("Joy-Con R (single):", hRight);
    else printf("No controller detected\n");
}

int main(int argc, char* argv[]) {
    consoleInit(NULL);

    L("=== start ===");
    L("init setsys");
    ok_set = R_SUCCEEDED(setsysInitialize());
    if (ok_set) {
        SetSysFirmwareVersion fw;
        if (R_SUCCEEDED(setsysGetFirmwareVersion(&fw))) snprintf(g_fw, sizeof(g_fw), "%s", fw.display_version);
        setsysGetProductModel(&g_model);
    }
    L("init psm");
    ok_psm = R_SUCCEEDED(psmInitialize());
    L("init ts");
    ok_ts = R_SUCCEEDED(tsInitialize());
    L("init tc");
    ok_tc = R_SUCCEEDED(tcInitialize());
    if (flag("nofan.txt")) L("fan skipped (nofan.txt)");
    else {
        L("init fan");
        ok_fan = R_SUCCEEDED(fanInitialize()) && R_SUCCEEDED(fanOpenController(&fanCtl, 0x3D000001));
    }
    if (flag("noclk.txt")) L("clocks skipped (noclk.txt)");
    else if (hosversionAtLeast(8, 0, 0)) {
        L("init clkrst");
        clk_new = true;
        ok_clk = R_SUCCEEDED(clkrstInitialize());
        if (ok_clk) {
            clkrstOpenSession(&sCpu, PcvModuleId_CpuBus, 3);
            clkrstOpenSession(&sGpu, PcvModuleId_GPU, 3);
            clkrstOpenSession(&sMem, PcvModuleId_EMC, 3);
        }
    } else {
        L("init pcv");
        ok_clk = R_SUCCEEDED(pcvInitialize());
    }
    L("services done");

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
            (down & (HidNpadButton_L | HidNpadButton_R))) {
            page ^= 1;
            consoleClear();
        }

        if (frame % 30 == 0) sample_system();
        frame++;

        if (page == 0) draw_page1(); else draw_page2(&pad);
        consoleUpdate(NULL);
    }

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
    consoleExit(NULL);
    return 0;
}
