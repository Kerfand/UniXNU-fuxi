// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once

struct FuxiGpuHud {
    char open[2][80];
    char hang[80];
    char recovery[80];
    char check[64];
};

extern "C" bool fuxi_adreno_copy_hud(FuxiGpuHud &snapshot);
