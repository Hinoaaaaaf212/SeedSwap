// SPDX-License-Identifier: GPL-2.0-only
#include "compat_game.h"
#include "convert.h"
#include "gfx.h"
#include "home_prebuild.h"
#include "model.h"
#include "platform.h"
#include "ui.h"
#include "util.h"

int main(void) {
    if (!plat_init()) return 1;
    ss_paths_init();
    app_log("SeedSwap %s started", SEEDSWAP_VERSION);
    app_log("files in SD:%s, config.ini and log.txt in SD:%s", SS_ROOT, SS_CONFIG);
    lib_log_error_reports();
    /* Recover HOME prebuild/staging placeholders and interrupted TF-card conversions
     * left behind by a power loss or forced termination. */
    home_prebuild_cleanup_orphans();
    convert_cleanup_temp_dirs();
    char err[200];
    compat_ensure_patcher(true, err, sizeof(err));
    ui_init();
    while (plat_loop()) {
        if (!ui_input(plat_buttons_down())) break;
        Canvas *c = plat_frame_begin();
        gfx_begin(c);
        ui_draw();
        plat_frame_end();
    }
    ui_exit();
    app_log("SeedSwap closed");
    plat_exit();
    return 0;
}
