// SPDX-License-Identifier: GPL-2.0-only
// seedswap-wake: SD:/kaihen/plugins/seedswap-wake.nso. Once per kaiHEN start it gives SeedSwap's own plugin FS's
// process, as opening SeedSwap does, then exits. It patches nothing and never opens ro:dmnt (RO allows only four
// sessions, and kaiHEN's LayeredFS needs one).
//
// Asking HEN goes through RO, and hangs if HEN is calling RO meanwhile. HEN does that while it installs LayeredFS,
// so this waits until HEN has written LayeredFS's status file. After that HEN calls RO when a game launches: the
// same small risk that starting any homebrew has.
#include <stdio.h>
#include <string.h>
#include <switch.h>
#include <kaihen.h>
#include <kaihen/plugin.h>

#include "sigcmd.h"

u32 __nx_applet_type = AppletType_None;
size_t __nx_heap_size = 0x200000;
void __appInit(void) {}
void __appExit(void) {}

#define LAYEREDFS_STATUS "/kaihen/layeredfs/status.txt"
#define LOG_FILE "/kaihen/seedswap-wake.txt"

static FsFileSystem g_sd;

static void write_log(const char *step, Result rc, const SigCmdStatus *st) {
    char p[FS_MAX_PATH] = LOG_FILE, t[160];
    const int n = snprintf(t, sizeof(t), "%s: 0x%x\nfound: 0x%x\non: 0x%x\n", step, rc, st->found, st->on);
    FsFile f;
    fsFsCreateFile(&g_sd, p, 0, 0);
    if (R_FAILED(fsFsOpenFile(&g_sd, p, FsOpenMode_Write, &f))) return;
    if (R_SUCCEEDED(fsFileSetSize(&f, n))) fsFileWrite(&f, 0, t, (u64)n, FsWriteOption_Flush);
    fsFileClose(&f);
}

static Result wake(const char **step, SigCmdStatus *st) {
    Service ro = {0}, hen = {0}, sig = {0};
    Handle fs = INVALID_HANDLE;
    const HenPluginName name = {SIGCMD_PLUGIN_NAME};
    *step = "open RO";
    Result rc = smGetService(&ro, "ldr:ro");
    if (R_FAILED(rc)) return rc;
    *step = "attach";
    rc = kaihenAttachProcess(&ro);
    if (R_SUCCEEDED(rc)) {
        *step = "open HEN";
        rc = kaihenOpenHomebrewSession(&ro, &hen);
    }
    serviceClose(&ro);
    if (R_FAILED(rc)) return rc;
    *step = "FS process";
    rc = henGetFilesystemProcess(&hen, &fs);
    if (R_SUCCEEDED(rc)) {
        *step = "open SeedSwap's plugin";
        rc = henOpenPlugin(&hen, &name, &sig);
    }
    serviceClose(&hen);
    if (R_SUCCEEDED(rc)) {
        *step = "status";
        rc = serviceDispatchOut(&sig, SIGCMD_GET_STATUS, *st);
        if (R_SUCCEEDED(rc) && !(st->flags & SIGCMD_HAS_FS)) {
            *step = "hand over";
            rc = serviceDispatch(&sig, SIGCMD_GIVE_FS_PROCESS, .in_num_handles = 1, .in_handles = {fs});
            if (R_SUCCEEDED(rc)) rc = serviceDispatchOut(&sig, SIGCMD_GET_STATUS, *st);
        }
        serviceClose(&sig);
    }
    if (fs != INVALID_HANDLE) svcCloseHandle(fs);
    if (R_SUCCEEDED(rc)) *step = "done";
    return rc;
}

int main(void) {
    Handle ready = INVALID_HANDLE;
    Result rc = pluginRuntimeInitialize(&ready);
    if (R_FAILED(rc)) return 0;
    char status[FS_MAX_PATH] = LAYEREDFS_STATUS;
    bool armed = false;
    if (R_SUCCEEDED(fsInitialize())) {
        if (R_SUCCEEDED(fsOpenSdCardFileSystem(&g_sd))) {
            // the last boot's file must be gone, or the wait below means nothing (0x202: it wasn't there)
            rc = fsFsDeleteFile(&g_sd, status);
            armed = R_SUCCEEDED(rc) || rc == 0x202;
        }
    }
    svcSignalEvent(ready);
    if (armed) {
        FsDirEntryType type;
        bool up = false;
        for (int i = 0; i < 1800 && !up; i++) {   // 30 minutes
            svcSleepThread(1000000000);
            up = R_SUCCEEDED(fsFsGetEntryType(&g_sd, status, &type));
        }
        const char *step = "LayeredFS never reported";
        SigCmdStatus st = {0};
        rc = up ? 0 : KERNELRESULT(TimedOut);
        for (int i = 0; up && i < 5; i++) {
            svcSleepThread(2000000000);
            rc = wake(&step, &st);
            if (R_SUCCEEDED(rc)) break;
        }
        write_log(step, rc, &st);
        fsFsClose(&g_sd);
    }
    fsExit();
    pluginRuntimeExit();
    return 0;
}
