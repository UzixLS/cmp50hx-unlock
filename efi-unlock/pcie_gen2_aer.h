/* Read-only Advanced Error Reporting for the directly attached B660/50HX pair.
 * Extended config accesses go through the firmware's PCI I/O handle. */
#ifndef PCIE_GEN2_AER_H
#define PCIE_GEN2_AER_H

typedef struct {
    EFI_PCI_IO_PROTOCOL *io;
    UINT32 offset;
    BOOLEAN searched;
} PCIE_AER_FUNCTION;

typedef struct {
    PCIE_AER_FUNCTION port, gpu;
    BOOLEAN identified;
} PCIE_AER_CAPTURE;

static void pcie_aer_find_handles(PCIE_AER_CAPTURE *capture, UINTN rd, UINTN rf)
{
    EFI_HANDLE handles[256];
    UINTN bytes = sizeof(handles);
    EFI_STATUS status = uefi_call_wrapper(BS->LocateHandle, 5, ByProtocol,
                                         &gEfiPciIoProtocolGuid, NULL, &bytes, handles);
    if (EFI_ERROR(status) || bytes > sizeof(handles)) {
        Print(L"[gen2] AER PCI I/O handle list unavailable (status=%r bytes=%u)\n",
              (unsigned long long)status, (UINT32)bytes);
        return;
    }
    for (UINTN i = 0; i < bytes / sizeof(handles[0]); ++i) {
        EFI_PCI_IO_PROTOCOL *io = NULL;
        UINTN segment, bus, dev, fn;
        status = uefi_call_wrapper(BS->HandleProtocol, 3, handles[i], &gEfiPciIoProtocolGuid,
                                   (VOID **)&io);
        if (EFI_ERROR(status) || !io || !io->GetLocation || !io->Pci.Read)
            continue;
        status = uefi_call_wrapper(io->GetLocation, 5, io, &segment, &bus, &dev, &fn);
        if (EFI_ERROR(status) || segment != 0)
            continue;
        if (bus == 0 && dev == rd && fn == rf)
            capture->port.io = io;
        else if (bus == gBus && dev == gDev && fn == gFn)
            capture->gpu.io = io;
        if (capture->port.io && capture->gpu.io)
            break;
    }
}

/* Capabilities need not appear in address order. Track every visited DWORD
 * and bound discovery time even if the firmware exposes a malformed chain. */
static EFI_STATUS pcie_aer_find_cap(EFI_PCI_IO_PROTOCOL *io, BOOLEAN port, UINT32 *found)
{
    UINT32 visited[32] = {0};
    UINT32 offset = 0x100, size = port ? 0x38 : 0x1c;
    for (UINTN i = 0; i < 128; ++i) {
        UINT32 header, next, index, bit;
        EFI_STATUS status;
        if (offset < 0x100 || offset > 0xffc || (offset & 3))
            return EFI_COMPROMISED_DATA;
        index = offset >> 7;
        bit = 1u << ((offset >> 2) & 31);
        if (visited[index] & bit)
            return EFI_COMPROMISED_DATA;
        visited[index] |= bit;
        status = uefi_call_wrapper(io->Pci.Read, 5, io, EfiPciIoWidthUint32, offset, 1, &header);
        if (EFI_ERROR(status))
            return status;
        if (header == 0 || header == 0xffffffffu)
            return EFI_NOT_FOUND;
        next = header >> 20;
        if (next && (next < 0x100 || (next & 3) || next == offset))
            return EFI_COMPROMISED_DATA;
        if ((header & 0xffff) == 1) {
            if (!((header >> 16) & 0xf) || offset + size > 0x1000 ||
                (next > offset && next < offset + size))
                return EFI_COMPROMISED_DATA;
            *found = offset;
            return EFI_SUCCESS;
        }
        if (!next)
            return EFI_NOT_FOUND;
        offset = next;
    }
    return EFI_COMPROMISED_DATA;
}

static void pcie_aer_read_side(PCIE_AER_FUNCTION *side, BOOLEAN port, const CHAR16 *stage)
{
    const CHAR16 *name = port ? L"port" : L"GPU";
    UINT32 regs[6], root[2];
    EFI_STATUS status;
    if (!side->searched) {
        side->searched = TRUE;
        if (!side->io) {
            Print(L"[gen2] AER %s: no PCI I/O handle\n", name);
            return;
        }
        status = pcie_aer_find_cap(side->io, port, &side->offset);
        if (EFI_ERROR(status)) {
            Print(L"[gen2] AER %s: extended capability unavailable (status=%r)\n",
                  name, (unsigned long long)status);
            return;
        }
    }
    if (!side->offset)
        return;
    status = uefi_call_wrapper(side->io->Pci.Read, 5, side->io, EfiPciIoWidthUint32,
                               side->offset + 4, 6, regs);
    if (EFI_ERROR(status) || regs[0] == 0xffffffffu || regs[3] == 0xffffffffu) {
        Print(L"[gen2] AER %s %s error registers unavailable (status=%r)\n",
              stage, name, (unsigned long long)status);
        return;
    }
    Print(L"[gen2] AER %s %s +0x%03x UE=%08x mask=%08x sev=%08x CE=%08x mask=%08x capctl=%08x\n",
          stage, name, side->offset, regs[0], regs[1], regs[2], regs[3], regs[4], regs[5]);
    if (port) {
        status = uefi_call_wrapper(side->io->Pci.Read, 5, side->io, EfiPciIoWidthUint32,
                                   side->offset + 0x30, 2, root);
        if (EFI_ERROR(status) || root[0] == 0xffffffffu)
            Print(L"[gen2] AER %s root error status unavailable (status=%r)\n",
                  stage, (unsigned long long)status);
        else
            Print(L"[gen2] AER %s root status=%08x source=%08x\n", stage, root[0], root[1]);
    }
}

static void pcie_aer_snapshot(PCIE_AER_CAPTURE *capture, UINTN rd, UINTN rf,
                              UINT32 portCap, const CHAR16 *stage)
{
    UINT32 link;
    BOOLEAN up;
    if (rd != 0x1c || rf != 4 || gDev != 0 || gFn != 0 || !gBus ||
        !portCap || (portCap & 3) || portCap > 0xfe - PCIE_LINK_STA ||
        u40x_pci_rbdf(0, rd, rf, 0, 2) != 0x7abc8086u)
        return;
    link = u40x_pci_r16(0, rd, rf, portCap + PCIE_LINK_STA);
    up = link != 0xffff && !(link & PCIE_LINK_TRAINING) && (link & PCIE_LINK_ACTIVE);
    if (!capture->identified) {
        UINT32 buses;
        if (!up)
            return;
        buses = u40x_pci_rbdf(0, rd, rf, 0x18, 2);
        if (buses == 0xffffffffu || ((buses >> 8) & 0xff) != gBus ||
            u40x_pci_rbdf(gBus, gDev, gFn, 0, 2) != 0x1e0910deu ||
            u40x_pci_rbdf(gBus, gDev, gFn, 0x2c, 2) != 0x371f1462u)
            return;
        capture->identified = TRUE;
        pcie_aer_find_handles(capture, rd, rf);
    }
    pcie_aer_read_side(&capture->port, TRUE, stage);
    link = u40x_pci_r16(0, rd, rf, portCap + PCIE_LINK_STA);
    if (link != 0xffff && !(link & PCIE_LINK_TRAINING) && (link & PCIE_LINK_ACTIVE))
        pcie_aer_read_side(&capture->gpu, FALSE, stage);
    else
        Print(L"[gen2] AER %s GPU skipped, port LNKSTA=%04x\n", stage, link);
}
#endif
