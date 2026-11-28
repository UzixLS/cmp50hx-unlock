# CMP 50HX Gen2 on TELLUR

On 2026-11-30, the MSI CMP 50HX (`1462:371f`) in slot `PCI_E3` ran at Gen1 x4 both in EFI and during sustained CUDA transfers in Windows. The observations below distinguish the speed requested by software, the capabilities reported by the GPU, and the speed negotiated by the link.

## Windows measurements

The GPU was `07:00.0`, driver `616.92`, GSP `615.71.08`. A CUDA context on that PCI device copied a 32 MiB pinned host buffer for 2.5 seconds in each direction. A second thread queried NVML during the copies. All queries succeeded.

| Observation | Idle | Host to GPU | GPU to host |
|---|---:|---:|---:|
| Samples | 1 | 61 | 63 |
| Performance state | P8 | 11 at P8, 50 at P0 | 63 at P0 |
| Current link | Gen1 x4 | Gen1 x4 | Gen1 x4 |
| GPU-only maximum generation | 1 | 1 | 1 |
| Device-and-system maximum generation | 2 | 2 | 2 |
| Transfer bandwidth (GB/s) | — | 0.834 | 0.837 |

The two maxima came from separate calls to `nvmlDeviceGetGpuMaxPcieLinkGeneration` and `nvmlDeviceGetMaxPcieLinkGeneration`. The current speed was 2500 in every `nvmlDeviceGetPcieSpeed` sample. The same driver's `nvidia-smi -q -x` reported `max_host_link_gen=3`. The Gen1 result persisted through P0. The source and lifetime of the driver's GPU-only maximum remain unknown. [NVIDIA NVML API declarations](https://github.com/NVIDIA/go-nvml/blob/main/pkg/nvml/nvml.h)

The EFI v2 capture predates these Windows measurements. After endpoint preparation, the GPU reported `LNKCAP=00453d02` and `LNKCAP2=00000006`. At OS handoff the target was 2 at both ends, with `LNKSTA=7041` on the port and `1041` on the GPU. The low ten bits of both status words encode Gen1 x4. EFI capability readback and the GPU-only NVML maximum are observations from different interfaces at different stages of startup.

## The 5 GT/s request in GSP 610.43.03

The IDA database `NEW_gsp_tu10x_610.43.03.elf.i64` records original ELF SHA-256 `c10c2866e360154e822087957bc4269168e44f8d45922110e67fd751355806f9`. The command table identifies `BUS_SET_PCIE_SPEED` by ID `0x20801805`. The record layout also resolves the independently named `BUS_GET_UPHY_DLN_CFG_SPACE` handler. The SDK defines the 5 GT/s selector as 2. [NVIDIA control definition](https://github.com/NVIDIA/open-gpu-kernel-modules/blob/610.43.03/src/common/sdk/nvidia/inc/ctrl/ctrl2080/ctrl2080bus.h#L683)

Both dispatch paths for selector 2 reach the same checks. Missing runtime objects, or a failed support check on the 5 GT/s path, can return `NV_ERR_NOT_SUPPORTED` before the speed-change method is invoked. On the accepted path the handler passes 2 to an indirect method and preserves that method's returned status. One dispatch path also calls a common helper before and after the operation. The handler has no link-status poll after the method returns. Its indirect target on TELLUR and the execution of this command during the successful Linux boot are both unverified. [NVIDIA status definitions](https://github.com/NVIDIA/open-gpu-kernel-modules/blob/610.43.03/src/common/sdk/nvidia/inc/nvstatuscodes.h#L115)

The project's Linux first-open patch explicitly checks endpoint policy and advertised speed, then requests retraining on the upstream port. That function contains no direct call to this control. The documented Linux run measured 1.70/1.71 GB/s at Gen2 x4 on another host. [Linux first-open patch](../patches/cmp50hx/04-cmp50-pcie-gen2.patch) · [Linux measurements](CMP50HX.md#pcie-gen2-x4-result-2026-08-13)

## RP05 in the MSI firmware

The MSI image `E7D42IMS.1M0` has SHA-256 `03864e84d91338b9ce972628b2f7135e6161153441a3c2217fd4194d41d1d4fe`. In the Setup form `PCI Express Root Port 5`, the `PCIe Speed` question uses the fifth element of the per-port speed array in `PchSetup`. Its factory default is `Auto`. The current user setting was unavailable.

The `PlatformInitPostMem` PEI module (FFS `59ADD62D-A1C0-44C5-A90F-A1168770468C`) iterates the ports starting at index zero. At RVA `0x1012c` it loads the indexed speed byte and copies it into that port's policy record. The adjacent indexed reads match the Setup fields for ASPM and L1 substates. The copy preserves the selected byte, including `Auto`. This traces a Setup selection into early chipset policy. It does not establish how silicon initialization resolves `Auto` for this particular endpoint.

The DSDT from the ROM and the DSDT read from running Windows both have valid checksums and are 654988 bytes long. Their decompiled `RP05` initialization scopes match. The firmware declares `\_SB.PC00.RP05._ADR = 0x001C0004`, matching the port in the EFI log. Its `_INI` reads latency-tolerance and power-management settings and conditionally invokes a platform hook. There is no explicit Gen2 target or retrain in the body of that method. MSI specifies this slot as PCIe 3.0 x4 from the B660 chipset. [MSI slot specification](https://www.msi.com/Motherboard/MAG-B660M-MORTAR-WIFI-DDR4/Specification)

The remaining comparison is the GPU-only maximum reported on a confirmed Gen2 Linux run. A value of 1 there would show that this field can coexist with a trained Gen2 link. A value of 2 would identify a difference between the two driver environments worth tracing to its source. Neither result alone establishes which EFI initialization step controls the physical link.
