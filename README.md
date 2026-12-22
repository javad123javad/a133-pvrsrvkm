# PowerVR GE8300 kernel module for the Allwinner A133, on mainline Linux

Imagination's Rogue kernel driver (DDK 1.11@5516664) ported to Linux 7.4 as an out-of-tree module
for the Allwinner A133 (GE8300, BVNC 22.102.54.38).

- Based on the source MediaTek published in its coral kernel tree
  (`coral.googlesource.com/linux-mtk`, commit 7b93b0fb4fe5, `drivers/misc/mediatek/gpu/gpu_rgx/m1.11_5516664`).
- The first commit imports that source; the later commits are the port and the A133 platform code.
- It needs a kernel with the GPU device tree node and clock change:
  https://github.com/javad123javad/linux, branch `a133-display-test`.
- It also needs the GPU firmware `rgx.fw.22.102.54.38`. That is a vendor file and is **not** included;
  it is part of the Android system of A133 devices.
- User space: https://github.com/javad123javad/a133-img-pvr (Vulkan).

Build:

    make -C /path/to/linux M=$PWD ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- modules

Status: experimental, tested on one tablet board. No frequency scaling or suspend.

Licence: see the header of each file (dual MIT/GPLv2, MIT, or GPLv2).
