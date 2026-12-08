/*
 * Remote control, part 2: system commands (included by remote_control.c).
 *
 *   PS                          -> OK\n + "pid name titleid [app]" lines + ".\n"
 *   APP                         -> OK pid=.. tid=.. media=..   (current application)
 *   KILL <pid>                  -> terminate a process through PM (app: like closing it)
 *   TITLES [SD|NAND]            -> OK\n + "titleid productcode name" lines + ".\n"
 *   LAUNCH <tid> [SD|NAND|CARD] -> reboots straight into that title
 *   INSTALL <sdpath>            -> installs a CIA from the SD card (AM service)
 *   UNINSTALL <tid> [SD|NAND]   -> deletes a title
 *   MEMMAP <pid>                -> OK\n + "addr size perm state" lines + ".\n"
 *   MEMR <pid> <addr> <len>     -> OK <len>\n + raw bytes (len <= 0x2000)
 *   MEMW <pid> <addr> <hex>     -> OK
 *   SYSINFO                     -> OK key=value ...
 *   SHUTDOWN                    -> powers the console off
 */

#include "pmdbgext.h"
#include "csvc.h"

#define RC_MAP_ADDR 0x00100000
static u8 CTR_ALIGN(8) rcSmdh[0x36C0];   /* a full SMDH: exefs:/icon must be read in one piece */   /* scratch mapping area (also used by the process list viewer) */

static FS_MediaType rcParseMedia(const char *s, FS_MediaType def)
{
    if(s == NULL || *s == 0) return def;
    if(strncmp(s, "NAND", 4) == 0) return MEDIATYPE_NAND;
    if(strncmp(s, "CARD", 4) == 0) return MEDIATYPE_GAME_CARD;
    return MEDIATYPE_SD;
}

static u64 rcParseHex64(const char *s, char **end)
{
    u64 v = 0;
    while(*s == ' ') s++;
    if(s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    for(;; s++)
    {
        char c = *s;
        u32 d;
        if(c >= '0' && c <= '9') d = c - '0';
        else if(c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if(c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else break;
        v = (v << 4) | d;
    }
    if(end) *end = (char *)s;
    return v;
}

static u32 rcParseDec(const char *s, char **end)
{
    u32 v = 0;
    while(*s == ' ') s++;
    if(s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
        return (u32)rcParseHex64(s, end);
    while(*s >= '0' && *s <= '9') v = v * 10 + (u32)(*s++ - '0');
    if(end) *end = (char *)s;
    return v;
}

/* ---------------------------------------------------------------- processes */

static bool rcSendProcessList(int fd)
{
    u32 pids[0x40];
    s32 n = 0;
    FS_ProgramInfo app = {0};
    u32 appPid = 0xFFFFFFFF, flags = 0;
    if(R_FAILED(PMDBG_GetCurrentAppInfo(&app, &appPid, &flags)) || app.programId == 0)
        appPid = 0xFFFFFFFF;

    Result res = svcGetProcessList(&n, pids, 0x40);
    if(R_FAILED(res))
        return rcSendErr(fd, res, "ps");
    bool ok = rcSendStr(fd, "OK\n");
    for(s32 i = 0; i < n && ok; i++)
    {
        Handle h;
        char name[9] = {0};
        u64 tid = 0;
        if(R_FAILED(svcOpenProcess(&h, pids[i])))
            continue;
        svcGetProcessInfo((s64 *)name, h, 0x10000);
        svcGetProcessInfo((s64 *)&tid, h, 0x10001);
        svcCloseHandle(h);
        char line[80];
        sprintf(line, "%lu %s %016llx%s\n", pids[i], name, tid, pids[i] == appPid ? " app" : "");
        ok = rcSendStr(fd, line);
    }
    return ok && rcSendStr(fd, ".\n");
}

static bool rcSendCurrentApp(int fd)
{
    FS_ProgramInfo app = {0};
    u32 pid = 0, flags = 0;
    Result res = PMDBG_GetCurrentAppInfo(&app, &pid, &flags);
    if(R_FAILED(res) || app.programId == 0)
        return rcSendStr(fd, "OK none\n");
    char line[96];
    sprintf(line, "OK pid=%lu tid=%016llx media=%u flags=%lx\n", pid, app.programId, app.mediaType, flags);
    return rcSendStr(fd, line);
}

static bool rcKill(int fd, char *args)
{
    u32 pid = rcParseDec(args, NULL);
    FS_ProgramInfo app = {0};
    u32 appPid = 0xFFFFFFFF, flags = 0;
    if(R_FAILED(PMDBG_GetCurrentAppInfo(&app, &appPid, &flags)) || app.programId == 0)
        appPid = 0xFFFFFFFF;
    Result res;
    if(pid == appPid)
    {
        /* terminating the foreground app behind NS/APT's back can leave the
         * system without a foreground process (it powered off in testing):
         * close it with a clean reboot to the HOME Menu instead */
        rcSendStr(fd, "OK closing app: rebooting to HOME Menu\n");
        svcSleepThread(200 * 1000 * 1000LL);
        APT_HardwareResetAsync();
        return false;
    }
    res = PMAPP_TerminateProcess(pid, 3 * 1000 * 1000 * 1000LL);
    if(R_FAILED(res))
    {
        /* last resort */
        Handle h;
        if(R_SUCCEEDED(svcOpenProcess(&h, pid)))
        {
            res = svcTerminateProcess(h);
            svcCloseHandle(h);
        }
    }
    return R_SUCCEEDED(res) ? rcSendStr(fd, "OK\n") : rcSendErr(fd, res, "kill");
}

/* ---------------------------------------------------------------- titles */

/* English (else Japanese, else German) short title from the title's SMDH */
static void rcTitleName(u64 tid, FS_MediaType media, char *out, u32 cap)
{
    static const u32 filePath[5] = { 0x0, 0x0, 0x2, 0x6E6F6369, 0x0 };   /* exefs:/icon */
    u32 archPath[4] = { (u32)tid, (u32)(tid >> 32), media, 0 };
    FS_Path ap = { PATH_BINARY, sizeof(archPath), archPath };
    FS_Path fp = { PATH_BINARY, sizeof(filePath), filePath };
    Handle f;
    out[0] = 0;
    Result ores = FSUSER_OpenFileDirectly(&f, ARCHIVE_SAVEDATA_AND_CONTENT, ap, fp, FS_OPEN_READ, 0);
    if(R_FAILED(ores))
    {
        sprintf(out, "(icon %08lx)", ores);
        return;
    }
    u32 got = 0;
    u8 *smdh = rcSmdh;
    Result res = FSFILE_Read(f, &got, 0, smdh, sizeof(rcSmdh));
    FSFILE_Close(f);
    if(R_FAILED(res) || got < 0x8 + 0x200 || memcmp(smdh, "SMDH", 4) != 0)
    {
        sprintf(out, "(smdh %08lx %lu)", res, got);
        return;
    }
    static const int order[3] = { 1, 0, 3 };
    for(int k = 0; k < 3 && !out[0]; k++)
    {
        if((u32)(0x8 + (order[k] + 1) * 0x200) > got) continue;
        const u16 *t = (const u16 *)(smdh + 0x8 + order[k] * 0x200);
        ssize_t units = utf16_to_utf8((u8 *)out, t, cap - 1);
        if(units < 0) units = 0;
        out[units] = 0;
        for(char *p = out; *p; p++) if(*p == '\n' || *p == '\r') *p = ' ';
    }
}

static bool rcSendTitles(int fd, char *args)
{
    FS_MediaType media = rcParseMedia(args, MEDIATYPE_SD);
    Result res = amInit();
    if(R_FAILED(res))
        return rcSendErr(fd, res, "am");
    u32 count = 0, read = 0;
    res = AM_GetTitleCount(media, &count);
    u64 *ids = (u64 *)rcBuf;          /* first 0x1000 bytes: up to 512 titles */
    if(count > 0x1000 / 8) count = 0x1000 / 8;
    if(R_SUCCEEDED(res))
        res = AM_GetTitleList(&read, media, count, ids);
    if(R_FAILED(res))
    {
        amExit();
        return rcSendErr(fd, res, "titles");
    }
    bool ok = rcSendStr(fd, "OK\n");
    for(u32 i = 0; i < read && ok; i++)
    {
        char code[16] = {0}, name[0x100], line[0x180];
        AM_GetTitleProductCode(media, ids[i], code);
        rcTitleName(ids[i], media, name, sizeof(name));
        sprintf(line, "%016llx %s %s\n", ids[i], code[0] ? code : "-", name);
        ok = rcSendStr(fd, line);
    }
    amExit();
    return ok && rcSendStr(fd, ".\n");
}

static bool rcLaunch(int fd, char *args)
{
    char *end = NULL;
    u64 tid = rcParseHex64(args, &end);
    while(end && *end == ' ') end++;
    FS_MediaType media = rcParseMedia(end, (tid >> 32) == 0x00040000 ? MEDIATYPE_SD : MEDIATYPE_NAND);
    if(tid == 0)
        return rcSendStr(fd, "ERR syntax\n");
    Result res = nsInit();
    if(R_FAILED(res))
        return rcSendErr(fd, res, "ns");
    rcSendStr(fd, "OK rebooting into title\n");
    svcSleepThread(300 * 1000 * 1000LL);
    res = NS_RebootToTitle(media, tid, 0);
    nsExit();
    if(R_FAILED(res))
        return rcSendErr(fd, res, "launch");
    return false;
}

static bool rcInstallCia(int fd, char *path)
{
    IFile f = {0};
    u64 size = 0, done = 0, n = 0;
    Result res = IFile_Open(&f, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""), fsMakePath(PATH_ASCII, path), FS_OPEN_READ);
    if(R_FAILED(res))
        return rcSendErr(fd, res, "open");
    IFile_GetSize(&f, &size);
    res = amInit();
    if(R_FAILED(res))
    {
        IFile_Close(&f);
        return rcSendErr(fd, res, "am");
    }
    Handle cia;
    /* overwrite mode replaces an installed title of the same version (like FBI does) */
    res = AM_StartCiaInstallOverwrite(&cia, MEDIATYPE_SD);
    if(R_FAILED(res))
        res = AM_StartCiaInstall(MEDIATYPE_SD, &cia);
    if(R_SUCCEEDED(res))
    {
        while(done < size)
        {
            res = IFile_Read(&f, &n, rcBuf, RC_BUF_SIZE);
            if(R_FAILED(res) || n == 0)
                break;
            u32 written = 0;
            res = FSFILE_Write(cia, &written, done, rcBuf, (u32)n, 0);
            if(R_FAILED(res))
                break;
            done += n;
        }
        if(R_SUCCEEDED(res) && done == size)
            res = AM_FinishCiaInstall(cia);
        else
            AM_CancelCIAInstall(cia);
    }
    amExit();
    IFile_Close(&f);
    if(R_FAILED(res))
        return rcSendErr(fd, res, "install");
    char msg[48];
    sprintf(msg, "OK installed %llu\n", done);
    return rcSendStr(fd, msg);
}

static bool rcUninstall(int fd, char *args)
{
    char *end = NULL;
    u64 tid = rcParseHex64(args, &end);
    FS_MediaType media = rcParseMedia(end && *end == ' ' ? end + 1 : NULL, MEDIATYPE_SD);
    Result res = amInit();
    if(R_FAILED(res))
        return rcSendErr(fd, res, "am");
    res = AM_DeleteTitle(media, tid);
    amExit();
    return R_SUCCEEDED(res) ? rcSendStr(fd, "OK\n") : rcSendErr(fd, res, "uninstall");
}

/* ---------------------------------------------------------------- memory */

static bool rcMemMap(int fd, char *args)
{
    u32 pid = rcParseDec(args, NULL);
    Handle h;
    Result res = svcOpenProcess(&h, pid);
    if(R_FAILED(res))
        return rcSendErr(fd, res, "open");
    bool ok = rcSendStr(fd, "OK\n");
    u32 addr = 0x00100000;
    while(ok && addr < 0x40000000)
    {
        MemInfo mi;
        PageInfo pi;
        if(R_FAILED(svcQueryProcessMemory(&mi, &pi, h, addr)) || mi.size == 0)
            break;
        if(mi.state != MEMSTATE_FREE)
        {
            char line[64];
            sprintf(line, "%08lx %08lx %c%c%c %lu\n", mi.base_addr, mi.size,
                    (mi.perm & MEMPERM_READ) ? 'r' : '-', (mi.perm & MEMPERM_WRITE) ? 'w' : '-',
                    (mi.perm & MEMPERM_EXECUTE) ? 'x' : '-', mi.state);
            ok = rcSendStr(fd, line);
        }
        addr = mi.base_addr + mi.size;
    }
    svcCloseHandle(h);
    return ok && rcSendStr(fd, ".\n");
}

/* map the pages covering [addr, addr+len) of process pid at RC_MAP_ADDR */
static Result rcMapRange(Handle h, u32 addr, u32 len, u32 *mapBase, u32 *mapSize)
{
    u32 start = addr & ~0xFFF;
    u32 end = (addr + len + 0xFFF) & ~0xFFF;
    *mapBase = start;
    *mapSize = end - start;
    return svcMapProcessMemoryEx(CUR_PROCESS_HANDLE, RC_MAP_ADDR, h, start, end - start, 0);
}

static bool rcMemRead(int fd, char *args)
{
    char *p;
    u32 pid = rcParseDec(args, &p);
    u32 addr = (u32)rcParseHex64(p, &p);
    u32 len = rcParseDec(p, &p);
    if(len == 0 || len > 0x2000)
        return rcSendStr(fd, "ERR length (1..0x2000)\n");
    Handle h;
    Result res = svcOpenProcess(&h, pid);
    if(R_FAILED(res))
        return rcSendErr(fd, res, "open");
    u32 base, size;
    res = rcMapRange(h, addr, len, &base, &size);
    if(R_FAILED(res))
    {
        svcCloseHandle(h);
        return rcSendErr(fd, res, "map");
    }
    memcpy(rcBuf, (u8 *)RC_MAP_ADDR + (addr - base), len);
    svcUnmapProcessMemoryEx(CUR_PROCESS_HANDLE, RC_MAP_ADDR, size);
    svcCloseHandle(h);
    char hdr[24];
    sprintf(hdr, "OK %lu\n", len);
    return rcSendStr(fd, hdr) && rcSendAll(fd, rcBuf, len);
}

static bool rcMemWrite(int fd, char *args)
{
    char *p;
    u32 pid = rcParseDec(args, &p);
    u32 addr = (u32)rcParseHex64(p, &p);
    while(*p == ' ') p++;
    u32 len = 0;
    while(p[0] && p[1] && len < 0x100)
    {
        char b[3] = { p[0], p[1], 0 };
        rcBuf[len++] = (u8)rcParseHex64(b, NULL);
        p += 2;
    }
    if(len == 0)
        return rcSendStr(fd, "ERR syntax\n");
    Handle h;
    Result res = svcOpenProcess(&h, pid);
    if(R_FAILED(res))
        return rcSendErr(fd, res, "open");
    u32 base, size;
    res = rcMapRange(h, addr, len, &base, &size);
    if(R_SUCCEEDED(res))
    {
        memcpy((u8 *)RC_MAP_ADDR + (addr - base), rcBuf, len);
        svcFlushProcessDataCache(CUR_PROCESS_HANDLE, RC_MAP_ADDR + (addr - base), len);
        svcUnmapProcessMemoryEx(CUR_PROCESS_HANDLE, RC_MAP_ADDR, size);
        svcInvalidateEntireInstructionCache();
    }
    svcCloseHandle(h);
    return R_SUCCEEDED(res) ? rcSendStr(fd, "OK\n") : rcSendErr(fd, res, "map");
}

/* ---------------------------------------------------------------- system */

static bool rcSysInfo(int fd)
{
    char msg[320];
    u8 battery = 0, charging = 0, plugged = 0;
    u32 sdFreeMb = 0, sdTotalMb = 0;
    FS_ProgramInfo app = {0};
    u32 appPid = 0, flags = 0;
    s64 appUsed = 0, sysUsed = 0, baseUsed = 0;

    if(R_SUCCEEDED(mcuHwcInit()))
    {
        MCUHWC_GetBatteryLevel(&battery);
        u8 st = 0;
        if(R_SUCCEEDED(MCUHWC_ReadRegister(0x0F, &st, 1)))
        {
            plugged = (st >> 3) & 1;
            charging = (st >> 4) & 1;
        }
        mcuHwcExit();
    }
    FS_ArchiveResource sd;
    if(R_SUCCEEDED(FSUSER_GetSdmcArchiveResource(&sd)))
    {
        sdFreeMb = (u32)((u64)sd.freeClusters * sd.clusterSize / (1024 * 1024));
        sdTotalMb = (u32)((u64)sd.totalClusters * sd.clusterSize / (1024 * 1024));
    }
    bool haveApp = R_SUCCEEDED(PMDBG_GetCurrentAppInfo(&app, &appPid, &flags)) && app.programId != 0;
    svcGetSystemInfo(&appUsed, 0, 1);
    svcGetSystemInfo(&sysUsed, 0, 2);
    svcGetSystemInfo(&baseUsed, 0, 3);
    u64 up = svcGetSystemTick() / SYSCLOCK_ARM11;

    sprintf(msg, "OK battery=%u%% plugged=%u charging=%u wifi=%u sd_free_mb=%lu sd_total_mb=%lu app=%016llx app_pid=%ld "
                 "mem_app_kb=%lld mem_sys_kb=%lld mem_base_kb=%lld uptime=%llus n3ds=%d\n",
            battery, plugged, charging, osGetWifiStrength(), sdFreeMb, sdTotalMb, haveApp ? app.programId : 0ULL,
            haveApp ? (long)appPid : -1L, appUsed / 1024, sysUsed / 1024, baseUsed / 1024, up, isN3DS ? 1 : 0);
    return rcSendStr(fd, msg);
}

static bool rcShutdown(int fd)
{
    rcSendStr(fd, "OK\n");
    svcSleepThread(200 * 1000 * 1000LL);
    if(R_SUCCEEDED(ptmSysmInit()))
    {
        PTMSYSM_ShutdownAsync(0);
        ptmSysmExit();
    }
    return false;
}

/* returns -1 when the command is not one of ours, else 0/1 like rcHandleCommand */
static int rcSystemCommand(int fd, const char *cmd, char *args)
{
    if(strcmp(cmd, "PS") == 0) return rcSendProcessList(fd);
    if(strcmp(cmd, "APP") == 0) return rcSendCurrentApp(fd);
    if(strcmp(cmd, "KILL") == 0) return rcKill(fd, args);
    if(strcmp(cmd, "TITLES") == 0) return rcSendTitles(fd, args);
    if(strcmp(cmd, "LAUNCH") == 0) return rcLaunch(fd, args);
    if(strcmp(cmd, "INSTALL") == 0) return rcInstallCia(fd, args);
    if(strcmp(cmd, "UNINSTALL") == 0) return rcUninstall(fd, args);
    if(strcmp(cmd, "MEMMAP") == 0) return rcMemMap(fd, args);
    if(strcmp(cmd, "MEMR") == 0) return rcMemRead(fd, args);
    if(strcmp(cmd, "MEMW") == 0) return rcMemWrite(fd, args);
    if(strcmp(cmd, "SYSINFO") == 0) return rcSysInfo(fd);
    if(strcmp(cmd, "SHUTDOWN") == 0) return rcShutdown(fd);
    return -1;
}
