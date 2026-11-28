#ifndef PCIE_GEN2_DIAG_H
#define PCIE_GEN2_DIAG_H

/* Standard PCI/PCIe registers below byte 256. Use dword reads so each
 * control/status pair is sampled together. Reading leaves RW1C flags set. */
struct pcie_diag_port {
    UINTN dev, fn;
    UINT32 cap, linkCap;
};

static BOOLEAN pcie_diag_endpoint_ready(const struct pcie_diag_port *port)
{
    UINT32 pair, status, speed, width;
    if (port->linkCap == 0xffffffffu)
        return FALSE;
    pair = u40x_pci_rbdf(0, port->dev, port->fn, port->cap + PCIE_LINK_CTL, 2);
    status = pair >> 16;
    speed = status & 0xf;
    width = (status >> 4) & 0x3f;
    return pair != 0xffffffffu && !(pair & PCIE_LINK_DISABLE) &&
           status != 0xffff && !(status & PCIE_LINK_TRAINING) &&
           speed && speed <= 7 && width && width <= 32 &&
           (width == 12 || !(width & (width - 1))) &&
           (!(port->linkCap & PCIE_DLL_ACTIVE_REPORTING) || (status & PCIE_LINK_ACTIVE));
}

static UINT32 pcie_diag_read(const struct pcie_diag_port *port, BOOLEAN gpu, UINT32 offset)
{
    /* CF8 masks the register index to eight bits. Never wrap into the header. */
    if (offset > 0xfcu || (offset & 3))
        return 0xffffffffu;
    if (!gpu)
        return u40x_pci_rbdf(0, port->dev, port->fn, offset, 2);
    if (!pcie_diag_endpoint_ready(port))
        return 0xffffffffu;
    return u40x_pci_rbdf(gBus, gDev, gFn, offset, 2);
}

static BOOLEAN pcie_diag_side(struct pcie_diag_port *port, BOOLEAN gpu, UINT32 cap)
{
    const CHAR16 *side = gpu ? L"GPU" : L"port";
    UINT32 header, flags, linkCap, link, pci, dev, slot, secondary;
    if (cap < 0x40 || cap > 0xec || (cap & 3)) {
        Print(L"[gen2] %s invalid PCIe capability offset 0x%x\n", side, cap);
        return FALSE;
    }
    header = pcie_diag_read(port, gpu, cap);
    flags = header >> 16;
    if ((header & 0xff) != 0x10 || flags == 0xffff || !(flags & 0xf)) {
        Print(L"[gen2] %s PCIe capability unavailable (header=0x%08x)\n", side, header);
        return FALSE;
    }
    linkCap = pcie_diag_read(port, gpu, cap + PCIE_LINK_CAP);
    if (!gpu)
        port->linkCap = linkCap;
    link = pcie_diag_read(port, gpu, cap + PCIE_LINK_CTL);
    pci = pcie_diag_read(port, gpu, 0x04);        /* Command / Status */
    dev = pcie_diag_read(port, gpu, cap + 0x08);  /* Device Control / Status */
    Print(L"[gen2] %s flags=%04x PCI_STA=%04x DEVSTA=%04x LNKCAP=%08x LNKCTL=%04x LNKSTA=%04x\n",
          side, flags, pci >> 16, dev >> 16, linkCap, link & 0xffff, link >> 16);
    if ((flags & 0xf) >= 2) {
        UINT32 cap2 = pcie_diag_read(port, gpu, cap + PCIE_LINK_CAP2);
        if (cap <= 0xfc - PCIE_LINK_CTL2) {
            UINT32 link2 = pcie_diag_read(port, gpu, cap + PCIE_LINK_CTL2);
            Print(L"[gen2] %s LNKCAP2=%08x LNKCTL2=%04x LNKSTA2=%04x\n",
                  side, cap2, link2 & 0xffff, link2 >> 16);
        } else {
            Print(L"[gen2] %s LNKCAP2=%08x LNKCTL2/LNKSTA2 outside CF8 range\n", side, cap2);
        }
    }
    if (!gpu && (((flags >> 4) & 0xf) == 4 || ((flags >> 4) & 0xf) == 6)) {
        secondary = pcie_diag_read(port, FALSE, 0x1c) >> 16;
        if (flags & 0x100) { /* Slot Implemented */
            slot = pcie_diag_read(port, FALSE, cap + 0x18) >> 16;
            Print(L"[gen2] port SECSTA=%04x SLTSTA=%04x\n", secondary, slot);
        } else {
            Print(L"[gen2] port SECSTA=%04x\n", secondary);
        }
    }
    return TRUE;
}

static void pcie_diag_snapshot(const CHAR16 *stage, UINTN rd, UINTN rf,
                               UINT32 gpuCap, UINT32 portCap)
{
    struct pcie_diag_port port = {rd, rf, portCap, 0xffffffffu};
    Print(L"[gen2] snapshot %s port=00:%02x.%x GPU=%02x:%02x.%x\n",
          stage, (UINT32)rd, (UINT32)rf, (UINT32)gBus, (UINT32)gDev, (UINT32)gFn);
    if (!pcie_diag_side(&port, FALSE, portCap) || !pcie_diag_endpoint_ready(&port)) {
        Print(L"[gen2] snapshot GPU skipped; port link unavailable or training\n");
        return;
    }
    pcie_diag_side(&port, TRUE, gpuCap);
}

#endif
