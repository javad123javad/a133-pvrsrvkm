// SPDX-License-Identifier: GPL-2.0 OR MIT
/*
 * System configuration for the PowerVR GE8300 (BVNC 22.102.54.38) in the
 * Allwinner A133 (sun50iw10), for DDK 1.11 on a mainline kernel.
 *
 * Bring-up order follows the Allwinner BSP (rgx sunxi platform):
 *   reset deassert -> bus clock -> PLL -> core clock,
 * with the GPU power domain PPU at 0x07001000 put in software mode and kept
 * in the "3D on" state. Mainline has no genpd provider for this PPU yet, so
 * it is driven directly from here.
 *
 * Expected DT node:
 *   gpu@1800000 {
 *     compatible = "allwinner,sun50i-a100-gpu";
 *     reg = <0x01800000 0x80000>, <0x07001000 0x40>;
 *     reg-names = "gpu", "ppu";
 *     interrupts = <GIC_SPI 97 IRQ_TYPE_LEVEL_HIGH>;
 *     clocks = <&ccu CLK_GPU>, <&ccu CLK_BUS_GPU>, <&r_ccu CLK_R_APB1_PPU>;
 *     clock-names = "core", "bus", "ppu";
 *     resets = <&ccu RST_BUS_GPU>, <&r_ccu RST_R_APB1_PPU>;
 *     reset-names = "gpu", "ppu";
 *     gpu-supply = <&reg_dcdc4>;
 *   };
 */

#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/regulator/consumer.h>
#include <linux/reset.h>

#include "interrupt_support.h"
#include "pvrsrv_device.h"
#include "syscommon.h"
#include "sysconfig.h"
#include "physheap.h"
#include "pvr_debug.h"

/*
 * GPU power-domain PPU registers. The power-up sequence is taken from the
 * A133 BSP kernel's "allwinner,gpu-pd" genpd driver (vendor 4.9 kernel).
 */
#define PPU_RSTN		0x00
#define PPU_CLK_GATE		0x04
#define PPU_PWROFF_GATE		0x08
#define PPU_PSW			0x0c
#define PPU_STATE		0x20	/* 0: on ("3D"), 1: host, 2: all off */
#define PPU_MODE		0x24	/* 1: software, 2: hardware */
#define PPU_STATE_ACK		0x28
#define PPU_IRQ_CTRL		0x2c
#define PPU_STATE_MASK		0x3
#define PPU_STATE_ON		0x0
#define PPU_STATE_OFF		0x2
#define PPU_MODE_SW		0x1

struct a133_gpu {
	struct device *dev;
	void __iomem *ppu;
	struct clk *pll, *core, *bus, *ppu_clk;
	struct reset_control *rst, *ppu_rst;
	struct regulator *supply;
	bool powered;
	bool ppu_ready;	/* domain stays on once powered up */
};

static struct a133_gpu gsA133;
static RGX_TIMING_INFORMATION gsRGXTimingInfo;
static RGX_DATA gsRGXData;
static PVRSRV_DEVICE_CONFIG gsDevices[1];
static PHYS_HEAP_FUNCTIONS gsPhysHeapFuncs;
static PHYS_HEAP_CONFIG gsPhysHeapConfig;
static PHYS_HEAP_REGION gsHeapRegionsLocal[] = {
	{ { 0 }, { 0 }, 0, },
};

/* The GPU sees physical memory 1:1 (no IOMMU, no DMA offset) */
static void UMAPhysHeapCpuPAddrToDevPAddr(IMG_HANDLE hPrivData,
					  IMG_UINT32 ui32NumOfAddr,
					  IMG_DEV_PHYADDR *psDevPAddr,
					  IMG_CPU_PHYADDR *psCpuPAddr)
{
	IMG_UINT32 i;

	PVR_UNREFERENCED_PARAMETER(hPrivData);
	for (i = 0; i < ui32NumOfAddr; i++)
		psDevPAddr[i].uiAddr = psCpuPAddr[i].uiAddr;
}

static void UMAPhysHeapDevPAddrToCpuPAddr(IMG_HANDLE hPrivData,
					  IMG_UINT32 ui32NumOfAddr,
					  IMG_CPU_PHYADDR *psCpuPAddr,
					  IMG_DEV_PHYADDR *psDevPAddr)
{
	IMG_UINT32 i;

	PVR_UNREFERENCED_PARAMETER(hPrivData);
	for (i = 0; i < ui32NumOfAddr; i++)
		psCpuPAddr[i].uiAddr = psDevPAddr[i].uiAddr;
}

static void a133_ppu_psw(struct a133_gpu *gpu, u32 val, unsigned int us)
{
	writel(val, gpu->ppu + PPU_PSW);
	udelay(us);
}

static void a133_ppu_clear(struct a133_gpu *gpu, unsigned int reg, u32 bits)
{
	writel(readl(gpu->ppu + reg) & ~bits, gpu->ppu + reg);
}

static int a133_ppu_power_on(struct a133_gpu *gpu)
{
	static const u32 psw_late[] = {
		0x800000, 0x40000, 0x10000, 0x80000,
		0x100000, 0x200000, 0x400000, 0x20000,
	};
	unsigned int i;
	int err;

	if (!gpu->ppu || gpu->ppu_ready)
		return 0;

	err = clk_prepare_enable(gpu->ppu_clk);
	if (err)
		return err;
	err = reset_control_deassert(gpu->ppu_rst);
	if (err) {
		clk_disable_unprepare(gpu->ppu_clk);
		return err;
	}

	/* Software-controlled domain, as set up by the BSP at init */
	writel(PPU_MODE_SW, gpu->ppu + PPU_MODE);
	writel(1, gpu->ppu + PPU_IRQ_CTRL);

	if ((readl(gpu->ppu + PPU_STATE) & PPU_STATE_MASK) != PPU_STATE_OFF)
		goto out;

	/* Turn the power switches on in stages to limit inrush current */
	for (i = 0; i < 8; i++)
		a133_ppu_psw(gpu, BIT(i), 1);
	writel(1, gpu->ppu + PPU_CLK_GATE);
	udelay(1);
	a133_ppu_clear(gpu, PPU_PWROFF_GATE, BIT(0));
	for (i = 0; i < ARRAY_SIZE(psw_late); i++)
		a133_ppu_psw(gpu, psw_late[i], i < 2 ? 10 : 5);
	a133_ppu_clear(gpu, PPU_PWROFF_GATE, BIT(1));
	udelay(1);
	writel(1, gpu->ppu + PPU_RSTN);
	udelay(10);
	writel(PPU_STATE_ON, gpu->ppu + PPU_STATE);
	writel(1, gpu->ppu + PPU_STATE_ACK);
	writel(1, gpu->ppu + PPU_IRQ_CTRL);

out:
	gpu->ppu_ready = true;
	dev_info(gpu->dev, "PPU: state=%#x mode=%#x gates=%#x\n",
		 readl(gpu->ppu + PPU_STATE), readl(gpu->ppu + PPU_MODE),
		 readl(gpu->ppu + PPU_PWROFF_GATE));
	return 0;
}

static int a133_gpu_power_on(struct a133_gpu *gpu)
{
	int err;

	if (gpu->powered)
		return 0;

	if (gpu->supply) {
		err = regulator_enable(gpu->supply);
		if (err)
			return err;
	}

	err = a133_ppu_power_on(gpu);
	if (err)
		goto err_supply;

	err = reset_control_deassert(gpu->rst);
	if (err)
		goto err_supply;
	err = clk_prepare_enable(gpu->bus);
	if (err)
		goto err_reset;
	err = clk_prepare_enable(gpu->pll);
	if (err)
		goto err_bus;
	err = clk_prepare_enable(gpu->core);
	if (err)
		goto err_pll;

	gpu->powered = true;
	return 0;

err_pll:
	clk_disable_unprepare(gpu->pll);
err_bus:
	clk_disable_unprepare(gpu->bus);
err_reset:
	reset_control_assert(gpu->rst);
err_supply:
	if (gpu->supply)
		regulator_disable(gpu->supply);
	return err;
}

static void a133_gpu_power_off(struct a133_gpu *gpu)
{
	if (!gpu->powered)
		return;

	clk_disable_unprepare(gpu->core);
	clk_disable_unprepare(gpu->pll);
	clk_disable_unprepare(gpu->bus);
	reset_control_assert(gpu->rst);
	if (gpu->supply)
		regulator_disable(gpu->supply);
	gpu->powered = false;
}

static PVRSRV_ERROR A133PrePowerState(IMG_HANDLE hSysData,
				      PVRSRV_DEV_POWER_STATE eNewPowerState,
				      PVRSRV_DEV_POWER_STATE eCurrentPowerState,
				      IMG_BOOL bForced)
{
	PVR_UNREFERENCED_PARAMETER(hSysData);
	PVR_UNREFERENCED_PARAMETER(eCurrentPowerState);
	PVR_UNREFERENCED_PARAMETER(bForced);

	if (eNewPowerState == PVRSRV_DEV_POWER_STATE_ON &&
	    a133_gpu_power_on(&gsA133))
		return PVRSRV_ERROR_DEVICE_POWER_CHANGE_FAILURE;

	return PVRSRV_OK;
}

static PVRSRV_ERROR A133PostPowerState(IMG_HANDLE hSysData,
				       PVRSRV_DEV_POWER_STATE eNewPowerState,
				       PVRSRV_DEV_POWER_STATE eCurrentPowerState,
				       IMG_BOOL bForced)
{
	PVR_UNREFERENCED_PARAMETER(hSysData);
	PVR_UNREFERENCED_PARAMETER(eCurrentPowerState);
	PVR_UNREFERENCED_PARAMETER(bForced);

	if (eNewPowerState == PVRSRV_DEV_POWER_STATE_OFF)
		a133_gpu_power_off(&gsA133);

	return PVRSRV_OK;
}

static int a133_gpu_get_resources(struct platform_device *pdev,
				  struct a133_gpu *gpu)
{
	struct device *dev = &pdev->dev;
	unsigned long rate;
	u32 khz;
	int err;

	gpu->dev = dev;

	gpu->ppu = devm_platform_ioremap_resource_byname(pdev, "ppu");
	if (IS_ERR(gpu->ppu)) {
		dev_warn(dev, "no PPU registers, assuming GPU domain is on\n");
		gpu->ppu = NULL;
	}

	/* Optional: mainline sets the PLL through the core clock */
	gpu->pll = devm_clk_get_optional(dev, "pll");
	if (IS_ERR(gpu->pll))
		return dev_err_probe(dev, PTR_ERR(gpu->pll), "pll clock\n");
	gpu->core = devm_clk_get(dev, "core");
	if (IS_ERR(gpu->core))
		return dev_err_probe(dev, PTR_ERR(gpu->core), "core clock\n");
	gpu->bus = devm_clk_get(dev, "bus");
	if (IS_ERR(gpu->bus))
		return dev_err_probe(dev, PTR_ERR(gpu->bus), "bus clock\n");
	gpu->rst = devm_reset_control_get_exclusive(dev, "gpu");
	if (IS_ERR(gpu->rst))
		return dev_err_probe(dev, PTR_ERR(gpu->rst), "reset\n");

	if (gpu->ppu) {
		gpu->ppu_clk = devm_clk_get(dev, "ppu");
		if (IS_ERR(gpu->ppu_clk))
			return dev_err_probe(dev, PTR_ERR(gpu->ppu_clk),
					     "ppu clock\n");
		gpu->ppu_rst = devm_reset_control_get_exclusive(dev, "ppu");
		if (IS_ERR(gpu->ppu_rst))
			return dev_err_probe(dev, PTR_ERR(gpu->ppu_rst),
					     "ppu reset\n");
	}

	gpu->supply = devm_regulator_get_optional(dev, "gpu");
	if (IS_ERR(gpu->supply)) {
		if (PTR_ERR(gpu->supply) == -EPROBE_DEFER)
			return -EPROBE_DEFER;
		gpu->supply = NULL;
	}

	if (of_property_read_u32(dev->of_node, "pll_rate", &khz))
		rate = RGX_A133_DEFAULT_CLOCK_SPEED;
	else
		rate = (unsigned long)khz * 1000;

	if (gpu->pll) {
		err = clk_set_rate(gpu->pll, rate);
		if (err)
			dev_warn(dev, "failed to set PLL to %lu Hz: %d\n",
				 rate, err);
	}
	err = clk_set_rate(gpu->core, rate);
	if (err)
		dev_warn(dev, "failed to set core clock to %lu Hz: %d\n",
			 rate, err);

	return 0;
}

PVRSRV_ERROR SysDevInit(void *pvOSDevice, PVRSRV_DEVICE_CONFIG **ppsDevConfig)
{
	struct platform_device *pdev = to_platform_device(pvOSDevice);
	struct resource *res;
	int irq, err;

	err = a133_gpu_get_resources(pdev, &gsA133);
	if (err)
		return err == -EPROBE_DEFER ? PVRSRV_ERROR_PROBE_DEFER :
					      PVRSRV_ERROR_INIT_FAILURE;

	res = platform_get_resource_byname(pdev, IORESOURCE_MEM, "gpu");
	if (!res)
		res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	irq = platform_get_irq(pdev, 0);
	if (!res || irq < 0)
		return PVRSRV_ERROR_INIT_FAILURE;

	/* The GPU must be clocked before the DDK reads the BVNC registers */
	err = a133_gpu_power_on(&gsA133);
	if (err) {
		dev_err(&pdev->dev, "power on failed: %d\n", err);
		return PVRSRV_ERROR_INIT_FAILURE;
	}

	gsPhysHeapFuncs.pfnCpuPAddrToDevPAddr = UMAPhysHeapCpuPAddrToDevPAddr;
	gsPhysHeapFuncs.pfnDevPAddrToCpuPAddr = UMAPhysHeapDevPAddrToCpuPAddr;

	gsPhysHeapConfig.ui32PhysHeapID = 0;
	gsPhysHeapConfig.pszPDumpMemspaceName = "SYSMEM";
	gsPhysHeapConfig.eType = PHYS_HEAP_TYPE_UMA;
	gsPhysHeapConfig.psMemFuncs = &gsPhysHeapFuncs;
	gsPhysHeapConfig.hPrivData = (IMG_HANDLE)&gsDevices[0];
	gsPhysHeapConfig.pasRegions = &gsHeapRegionsLocal[0];

	gsDevices[0].pvOSDevice = pvOSDevice;
	gsDevices[0].pasPhysHeaps = &gsPhysHeapConfig;
	gsDevices[0].ui32PhysHeapCount = 1;

	gsDevices[0].eBIFTilingMode = RGXFWIF_BIFTILINGMODE_256x16;
	gsDevices[0].pui32BIFTilingHeapConfigs = gauiBIFTilingHeapXStrides;
	gsDevices[0].ui32BIFTilingHeapCount =
		ARRAY_SIZE(gauiBIFTilingHeapXStrides);

	gsRGXTimingInfo.ui32CoreClockSpeed = clk_get_rate(gsA133.core);
	/*
	 * Keep the GPU powered for the first bring-up: active power management
	 * needs the PPU power-off path, which is not validated yet.
	 */
	gsRGXTimingInfo.bEnableActivePM = IMG_FALSE;
	gsRGXTimingInfo.bEnableRDPowIsland = IMG_FALSE;
	gsRGXTimingInfo.ui32ActivePMLatencyms = SYS_RGX_ACTIVE_POWER_LATENCY_MS;

	gsRGXData.psRGXTimingInfo = &gsRGXTimingInfo;

	gsDevices[0].pszName = "sunxi";
	gsDevices[0].pszVersion = NULL;
	gsDevices[0].sRegsCpuPBase.uiAddr = res->start;
	gsDevices[0].ui32RegsSize = resource_size(res);
	gsDevices[0].ui32IRQ = irq;

	gsDevices[0].pfnPrePowerState = A133PrePowerState;
	gsDevices[0].pfnPostPowerState = A133PostPowerState;
	gsDevices[0].pfnClockFreqGet = NULL;
	gsDevices[0].hDevData = &gsRGXData;
	gsDevices[0].eCacheSnoopingMode = PVRSRV_DEVICE_SNOOP_NONE;

	dev_info(&pdev->dev, "regs %pR irq %d core clock %u Hz\n", res, irq,
		 gsRGXTimingInfo.ui32CoreClockSpeed);

	*ppsDevConfig = &gsDevices[0];
	return PVRSRV_OK;
}

void SysDevDeInit(PVRSRV_DEVICE_CONFIG *psDevConfig)
{
	a133_gpu_power_off(&gsA133);
	psDevConfig->pvOSDevice = NULL;
}

PVRSRV_ERROR SysInstallDeviceLISR(IMG_HANDLE hSysData,
				  IMG_UINT32 ui32IRQ,
				  const IMG_CHAR *pszName,
				  PFN_LISR pfnLISR,
				  void *pvData,
				  IMG_HANDLE *phLISRData)
{
	PVR_UNREFERENCED_PARAMETER(hSysData);

	/* Trigger type comes from the DT (level high) */
	return OSInstallSystemLISR(phLISRData, ui32IRQ, pszName, pfnLISR, pvData,
				   SYS_IRQ_FLAG_TRIGGER_DEFAULT);
}

PVRSRV_ERROR SysUninstallDeviceLISR(IMG_HANDLE hLISRData)
{
	return OSUninstallSystemLISR(hLISRData);
}

PVRSRV_ERROR SysDebugInfo(PVRSRV_DEVICE_CONFIG *psDevConfig,
			  DUMPDEBUG_PRINTF_FUNC *pfnDumpDebugPrintf,
			  void *pvDumpDebugFile)
{
	PVR_UNREFERENCED_PARAMETER(psDevConfig);
	PVR_UNREFERENCED_PARAMETER(pfnDumpDebugPrintf);
	PVR_UNREFERENCED_PARAMETER(pvDumpDebugFile);
	return PVRSRV_OK;
}
